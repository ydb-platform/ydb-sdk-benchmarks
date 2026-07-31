mod worker;

use anyhow::{Context, Result};
use tokio::task::JoinSet;
use tokio::time::timeout_at;
use ydb::{
    Bytes, Codec, ConsumerBuilder, CreateTopicOptionsBuilder, PartitioningStrategy, QueryClient,
    RetrySettings, TopicClient, TopicReaderOptions, TopicSelector, TopicWriterMessage,
    TopicWriterOptions, TopicWriterTxOptionsBuilder,
};

use crate::config::{QueryTxWorkload, Scenario};
use crate::connection;
use crate::payload;
use crate::result::{BenchmarkResult, QueryTxMetrics};
use crate::schedule::BenchmarkSchedule;

pub(crate) const HEADER_SIZE_BYTES: usize = payload::HEADER_SIZE_BYTES + size_of::<u64>();

pub(crate) async fn run(
    scenario: &Scenario,
    workload: &QueryTxWorkload,
) -> Result<BenchmarkResult> {
    let client = connection::connect(Some(workload.concurrent_transactions)).await?;
    let client = client.clone_with_retry_settings(RetrySettings::dont_retry());
    let database = client.database();
    let database = database.trim_end_matches('/');
    let table_path = format!("{database}/{}", workload.table_name);
    let topic_path = format!("{database}/{}", workload.topic_name);
    let query_client = client.query_client();
    let mut topic_client = client.topic_client();

    create_table(&query_client, &table_path).await?;
    let workload_result = async {
        create_topic(&mut topic_client, &topic_path, workload).await?;
        initialize_chains(
            &query_client,
            &mut topic_client,
            &table_path,
            &topic_path,
            workload,
        )
        .await?;
        run_workload(
            query_client.clone(),
            topic_client.clone(),
            table_path.clone(),
            topic_path.clone(),
            scenario,
            workload,
        )
        .await
    }
    .await;

    let drop_topic_result = drop_topic(&mut topic_client, &topic_path).await;
    let drop_table_result = drop_table(&query_client, &table_path).await;
    let result = workload_result?;
    drop_topic_result?;
    drop_table_result?;
    Ok(result)
}

async fn create_table(query_client: &QueryClient, table_path: &str) -> Result<()> {
    query_client
        .clone()
        .exec(format!(
            "CREATE TABLE `{table_path}` (
                id Uint64 NOT NULL,
                payload String NOT NULL,
                PRIMARY KEY (id)
            )"
        ))
        .await
        .with_context(|| format!("failed to create QueryTx table {table_path}"))
}

async fn create_topic(
    topic_client: &mut TopicClient,
    topic_path: &str,
    workload: &QueryTxWorkload,
) -> Result<()> {
    let consumer = ConsumerBuilder::default()
        .name(workload.consumer_name.clone())
        .important(true)
        .build()
        .context("failed to build QueryTx consumer")?;
    let partition_count = workload.concurrent_transactions as i64;
    let options = CreateTopicOptionsBuilder::default()
        .min_active_partitions(partition_count)
        .partition_count_limit(partition_count)
        .supported_codecs(vec![Codec::RAW])
        .consumers(vec![consumer])
        .build()
        .context("failed to build QueryTx topic options")?;
    topic_client
        .create_topic(topic_path.to_owned(), options)
        .await
        .with_context(|| format!("failed to create QueryTx topic {topic_path}"))
}

async fn initialize_chains(
    query_client: &QueryClient,
    topic_client: &mut TopicClient,
    table_path: &str,
    topic_path: &str,
    workload: &QueryTxWorkload,
) -> Result<()> {
    let upsert = format!(
        "UPSERT INTO `{table_path}` (id, payload)
         VALUES ($id, $payload)"
    );
    let mut tasks = JoinSet::new();

    for worker_id in 0..workload.concurrent_transactions {
        let row_id = worker_id as u64;
        let mut initial_payload = payload::allocate(workload.payload_size_bytes);
        write_payload_header(&mut initial_payload, row_id, 0);
        let initial_payload = Bytes::from(initial_payload);
        let mut query_client = query_client.clone();
        let upsert = upsert.clone();
        let mut topic_client = topic_client.clone();
        let topic_path = topic_path.to_owned();
        tasks.spawn(async move {
            query_client
                .exec(upsert)
                .param("$id", row_id)
                .param("$payload", initial_payload.clone())
                .await?;

            let options = TopicWriterOptions::builder()
                .topic_path(topic_path)
                .producer_id(format!("sdk-compare-query-tx-init-{worker_id}"))
                .partitioning(PartitioningStrategy::PartitionId(worker_id as i64))
                .build();
            let writer = topic_client.create_writer_with_params(options).await?;
            let message_data: Vec<u8> = initial_payload.into();
            writer
                .write_with_ack(TopicWriterMessage::builder().data(message_data).build())
                .await?;
            writer.stop().await
        });
    }

    while let Some(joined) = tasks.join_next().await {
        joined.context("QueryTx initialization task panicked or was cancelled")??;
    }
    Ok(())
}

async fn run_workload(
    query_client: QueryClient,
    mut topic_client: TopicClient,
    table_path: String,
    topic_path: String,
    scenario: &Scenario,
    workload: &QueryTxWorkload,
) -> Result<BenchmarkResult> {
    let mut workers = Vec::with_capacity(workload.concurrent_transactions);
    for worker_id in 0..workload.concurrent_transactions {
        let options = TopicReaderOptions::builder()
            .consumer(workload.consumer_name.clone())
            .topic(
                TopicSelector::builder()
                    .path(topic_path.clone())
                    .partition_ids(vec![worker_id as i64])
                    .build(),
            )
            .batch_size(1)
            .build();
        let reader = topic_client
            .create_reader_with_params(options)
            .await
            .with_context(|| format!("failed to open QueryTx reader {worker_id}"))?;
        let writer_options = TopicWriterTxOptionsBuilder::default()
            .topic_path(topic_path.clone())
            .producer_id(format!("sdk-compare-query-tx-partition-{worker_id}"))
            .partitioning(PartitioningStrategy::PartitionId(worker_id as i64))
            .build()
            .context("failed to build QueryTx transactional writer options")?;
        workers.push(worker::Worker::new(
            query_client.clone(),
            topic_client.clone(),
            reader,
            writer_options,
            table_path.clone(),
        ));
    }

    let schedule = BenchmarkSchedule::from_execution(&scenario.execution);
    let worker_run = worker::run(workers, schedule, workload);
    let metrics = timeout_at(schedule.completion_deadline.into(), worker_run)
        .await
        .context("QueryTx benchmark did not complete before drain deadline")??;

    let transaction_count = metrics.transaction.count();

    Ok(BenchmarkResult::query_tx(
        scenario.clone(),
        QueryTxMetrics {
            transaction: metrics.transaction.summary(),
            end_to_end: metrics.end_to_end.summary(),
            transactions_per_second: transaction_count as f64 / schedule.measurement_seconds(),
        },
    ))
}

fn write_payload_header(data: &mut [u8], row_id: u64, sent_at_ns: u64) {
    payload::write_timestamp(data, sent_at_ns);
    data[payload::HEADER_SIZE_BYTES..HEADER_SIZE_BYTES].copy_from_slice(&row_id.to_le_bytes());
}

fn row_id(data: &[u8]) -> u64 {
    let mut bytes = [0_u8; size_of::<u64>()];
    bytes.copy_from_slice(&data[payload::HEADER_SIZE_BYTES..HEADER_SIZE_BYTES]);
    u64::from_le_bytes(bytes)
}

async fn drop_topic(topic_client: &mut TopicClient, topic_path: &str) -> Result<()> {
    topic_client
        .drop_topic(topic_path.to_owned())
        .await
        .with_context(|| format!("failed to drop QueryTx topic {topic_path}"))
}

async fn drop_table(query_client: &QueryClient, table_path: &str) -> Result<()> {
    query_client
        .clone()
        .exec(format!("DROP TABLE `{table_path}`"))
        .await
        .with_context(|| format!("failed to drop QueryTx table {table_path}"))
}
