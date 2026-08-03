mod worker;

use anyhow::{Context, Result};
use tokio::time::timeout_at;
use ydb::{
    Bytes, Codec, ConsumerBuilder, CreateTopicOptionsBuilder, PartitioningStrategy, QueryClient,
    TopicClient, TopicReaderOptions, TopicSelector, TopicWriterMessage, TopicWriterOptions,
    TopicWriterTxOptionsBuilder,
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
    let client = connection::connect()
        .query_session_pool_size(workload.concurrent_transactions)
        .call()
        .await?;
    let database = client.database();
    let table_paths = (0..workload.concurrent_transactions)
        .map(|worker_id| {
            connection::resource_path(&database, &format!("{}-{worker_id}", workload.table_name))
        })
        .collect::<Vec<_>>();
    let topic_path = connection::resource_path(&database, &workload.topic_name);
    let query_client = client.query_client();
    let mut topic_client = client.topic_client();

    let workload_result = async {
        for table_path in &table_paths {
            create_table(&query_client, table_path).await?;
        }
        create_topic(&mut topic_client, &topic_path, workload).await?;
        initialize_chains(
            &query_client,
            &mut topic_client,
            &table_paths,
            &topic_path,
            workload,
        )
        .await?;
        run_workload(
            query_client.clone(),
            topic_client.clone(),
            &table_paths,
            topic_path.clone(),
            scenario,
            workload,
        )
        .await
    }
    .await;

    let drop_topic_result = drop_topic(&mut topic_client, &topic_path).await;
    let mut drop_tables_result = Ok(());
    for table_path in &table_paths {
        let drop_table_result = drop_table(&query_client, table_path).await;
        if drop_tables_result.is_ok() {
            drop_tables_result = drop_table_result;
        }
    }
    let result = workload_result?;
    drop_topic_result?;
    drop_tables_result?;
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
    table_paths: &[String],
    topic_path: &str,
    workload: &QueryTxWorkload,
) -> Result<()> {
    for (worker_id, table_path) in table_paths.iter().enumerate() {
        let row_id = 0;
        let initial_payload = make_payload(workload.payload_size_bytes, row_id, 0);
        let upsert = format!(
            "UPSERT INTO `{table_path}` (id, payload)
             VALUES ($id, $payload)"
        );
        query_client
            .clone()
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
        writer
            .write_with_ack(topic_message(initial_payload))
            .await?;
        writer.stop().await?;
    }
    Ok(())
}

async fn run_workload(
    query_client: QueryClient,
    mut topic_client: TopicClient,
    table_paths: &[String],
    topic_path: String,
    scenario: &Scenario,
    workload: &QueryTxWorkload,
) -> Result<BenchmarkResult> {
    let mut workers = Vec::with_capacity(table_paths.len());
    for (worker_id, table_path) in table_paths.iter().enumerate() {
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
    let worker_run = worker::run(workers, schedule, workload.payload_size_bytes);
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

fn make_payload(payload_size_bytes: usize, row_id: u64, sent_at_ns: u64) -> Bytes {
    let mut data = payload::allocate(payload_size_bytes);
    payload::write_timestamp(&mut data, sent_at_ns);
    data[payload::HEADER_SIZE_BYTES..HEADER_SIZE_BYTES].copy_from_slice(&row_id.to_le_bytes());
    Bytes::from(data)
}

fn topic_message(payload: Bytes) -> TopicWriterMessage {
    let data: Vec<u8> = payload.into();
    TopicWriterMessage::builder().data(data).build()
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
