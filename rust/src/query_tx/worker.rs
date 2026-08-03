use std::time::{Duration, Instant};

use anyhow::{Context, Result};
use tokio::task::JoinSet;
use ydb::{
    QueryClient, TopicClient, TopicReader, TopicWriterTxOptions, Transaction, YdbError, closure,
};

use crate::metrics::LatencyRecorder;
use crate::payload;
use crate::query_tx::{make_payload, row_id, topic_message};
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

#[derive(Default, derive_more::AddAssign)]
pub(super) struct WorkerMetrics {
    pub(super) transaction: LatencyRecorder,
    pub(super) end_to_end: LatencyRecorder,
}

pub(super) async fn run(
    workers: Vec<Worker>,
    schedule: BenchmarkSchedule,
    payload_size_bytes: usize,
) -> Result<WorkerMetrics> {
    let mut tasks = JoinSet::new();
    for worker in workers {
        tasks.spawn(run_worker(worker, schedule, payload_size_bytes));
    }

    let mut combined = WorkerMetrics::default();
    while let Some(joined) = tasks.join_next().await {
        let worker_metrics = joined.context("QueryTx worker task panicked or was cancelled")??;
        combined += worker_metrics;
    }
    Ok(combined)
}

async fn run_worker(
    mut worker: Worker,
    schedule: BenchmarkSchedule,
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
    let mut metrics = WorkerMetrics::default();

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
                    let next_id = previous_id + 1;
                    let successor_sent_at_ns = schedule.now_ns();
                    let next_payload =
                        make_payload(*payload_size_bytes, next_id, successor_sent_at_ns);

                    tx.exec(replace.as_str())
                        .param("$previous_id", previous_id)
                        .param("$next_id", next_id)
                        .param("$payload", next_payload.clone())
                        .await?;

                    let mut writer = topic_client
                        .create_writer_tx_with_params(writer_options.clone(), tx)
                        .await?;
                    writer.write(topic_message(next_payload)).await?;

                    let input_sent_at_ns = payload::read_timestamp(&input)
                        .map_err(|error| YdbError::Custom(error.to_string()))?;
                    Ok((input_sent_at_ns, input_received_at_ns))
                }
            ))
            .await?;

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
