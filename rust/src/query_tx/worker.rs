use std::time::{Duration, Instant};

use anyhow::{Context, Result};
use tokio::task::JoinSet;
use ydb::{
    Bytes, QueryClient, TopicClient, TopicReader, TopicWriterMessage, TopicWriterTxOptions,
    Transaction, YdbError, closure,
};

use crate::config::QueryTxWorkload;
use crate::metrics::LatencyRecorder;
use crate::payload;
use crate::query_tx::{row_id, write_payload_header};
use crate::schedule::BenchmarkSchedule;

pub(super) struct Worker {
    query_client: QueryClient,
    topic_client: TopicClient,
    reader: TopicReader,
    writer_options: TopicWriterTxOptions,
    table_path: String,
}

impl Worker {
    pub(super) fn new(
        query_client: QueryClient,
        topic_client: TopicClient,
        reader: TopicReader,
        writer_options: TopicWriterTxOptions,
        table_path: String,
    ) -> Self {
        Self {
            query_client,
            topic_client,
            reader,
            writer_options,
            table_path,
        }
    }
}

pub(super) struct WorkerMetrics {
    pub(super) transaction: LatencyRecorder,
    pub(super) end_to_end: LatencyRecorder,
}

impl WorkerMetrics {
    fn new() -> Self {
        Self {
            transaction: LatencyRecorder::new(),
            end_to_end: LatencyRecorder::new(),
        }
    }

    fn merge(&mut self, other: &Self) {
        self.transaction.merge(&other.transaction);
        self.end_to_end.merge(&other.end_to_end);
    }
}

pub(super) async fn run(
    workers: Vec<Worker>,
    schedule: BenchmarkSchedule,
    workload: &QueryTxWorkload,
) -> Result<WorkerMetrics> {
    let mut tasks = JoinSet::new();
    let worker_count = workers.len() as u64;
    for worker in workers {
        tasks.spawn(run_worker(
            worker,
            schedule,
            worker_count,
            workload.payload_size_bytes,
        ));
    }

    let mut combined = WorkerMetrics::new();
    while let Some(joined) = tasks.join_next().await {
        let worker_metrics = joined.context("QueryTx worker task panicked or was cancelled")??;
        combined.merge(&worker_metrics);
    }
    Ok(combined)
}

async fn run_worker(
    mut worker: Worker,
    schedule: BenchmarkSchedule,
    worker_count: u64,
    payload_size_bytes: usize,
) -> Result<WorkerMetrics> {
    let replace = format!(
        "DELETE FROM `{table}`
         WHERE id = $previous_id;

         UPSERT INTO `{table}` (id, payload)
         VALUES ($next_id, $payload);",
        table = worker.table_path,
    );
    let measurement_start_ns = schedule.ns_at(schedule.measurement_start);
    let mut metrics = WorkerMetrics::new();

    loop {
        let started_at = Instant::now();
        if started_at >= schedule.measurement_end {
            break;
        }

        let (input_sent_at_ns, input_received_at_ns) = worker
            .query_client
            .retry_tx(closure!(
                [
                    &replace,
                    &mut reader = &mut worker.reader,
                    &mut topic_client = &mut worker.topic_client,
                    &writer_options = &worker.writer_options,
                    worker_count,
                    payload_size_bytes,
                    &schedule,
                ],
                async |tx: &mut Transaction| {
                    let batch = reader.tx_reader(tx).await?.read_batch().await?;
                    let input_received_at_ns = schedule.now_ns();
                    let mut message = batch.messages.into_iter().next().ok_or_else(|| {
                        YdbError::Custom("QueryTx topic reader returned an empty batch".to_owned())
                    })?;
                    let input = message.read_and_take().await?.ok_or_else(|| {
                        YdbError::Custom("QueryTx topic message has no payload".to_owned())
                    })?;
                    let previous_id = row_id(&input);
                    let next_id = previous_id + *worker_count;
                    let mut next_payload = payload::allocate(*payload_size_bytes);
                    let successor_sent_at_ns = schedule.now_ns();
                    write_payload_header(&mut next_payload, next_id, successor_sent_at_ns);
                    let next_payload = Bytes::from(next_payload);

                    tx.exec(replace.as_str())
                        .param("$previous_id", previous_id)
                        .param("$next_id", next_id)
                        .param("$payload", next_payload.clone())
                        .await?;

                    let mut writer = topic_client
                        .create_writer_tx_with_params(writer_options.clone(), tx)
                        .await?;
                    let message_data: Vec<u8> = next_payload.into();
                    writer
                        .write(TopicWriterMessage::builder().data(message_data).build())
                        .await?;

                    let input_sent_at_ns = payload::read_timestamp(&input)
                        .map_err(|error| YdbError::Custom(error.to_string()))?;
                    Ok((input_sent_at_ns, input_received_at_ns))
                }
            ))
            .await
            .map_err(anyhow::Error::msg)?;

        if schedule.is_measurement_instant(started_at) {
            metrics.transaction.record(started_at.elapsed())?;
        }
        if input_sent_at_ns >= measurement_start_ns {
            let latency_ns = input_received_at_ns
                .checked_sub(input_sent_at_ns)
                .context("QueryTx payload timestamp is ahead of the benchmark clock")?;
            metrics
                .end_to_end
                .record(Duration::from_nanos(latency_ns))?;
        }
    }

    Ok(metrics)
}
