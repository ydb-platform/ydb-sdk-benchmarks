mod reader;
mod writer;

use std::time::Duration;

use anyhow::{Context, Result};
use tokio::time::timeout_at;
use ydb::{Codec, ConsumerBuilder, CreateTopicOptions, CreateTopicOptionsBuilder, TopicClient};

use crate::config::{Scenario, TopicWorkload};
use crate::connection;
use crate::fixture::TopicFixture;
use crate::result::{BenchmarkResult, TopicMetrics};
use crate::schedule::BenchmarkSchedule;

pub(crate) async fn run(scenario: &Scenario, workload: &TopicWorkload) -> Result<BenchmarkResult> {
    let client = connection::connect().call().await?;
    let mut topic =
        TopicFixture::recreate(&client, &workload.topic_name, topic_options(workload)?).await?;
    let topic_path = topic.path().to_owned();

    let result = run_workload(topic.client(), &topic_path, scenario, workload).await;
    topic.cleanup().await;
    result
}

fn topic_options(workload: &TopicWorkload) -> Result<CreateTopicOptions> {
    let partition_count = i64::from(workload.partition_count);
    let consumer = ConsumerBuilder::default()
        .name(workload.consumer_name.clone())
        .important(true)
        .build()
        .context("failed to build benchmark consumer")?;

    CreateTopicOptionsBuilder::default()
        .min_active_partitions(partition_count)
        .partition_count_limit(partition_count)
        .supported_codecs(vec![Codec::RAW])
        .partition_write_speed_bytes_per_second(workload.partition_write_speed_bytes_per_second)
        .consumers(vec![consumer])
        .build()
        .context("failed to build topic options")
}

async fn run_workload(
    topic_client: &mut TopicClient,
    topic_path: &str,
    scenario: &Scenario,
    workload: &TopicWorkload,
) -> Result<BenchmarkResult> {
    let drain_timeout = Duration::from_secs(scenario.execution.drain_timeout_seconds);
    let measurement_duration = Duration::from_secs(scenario.execution.measurement_seconds);

    // Open every SDK session before the benchmark clock starts.
    let writers = writer::open(topic_client, topic_path, workload).await?;
    let readers = reader::open(topic_client, topic_path, workload).await?;
    let schedule = BenchmarkSchedule::new(
        Duration::from_secs(scenario.execution.warmup_seconds),
        measurement_duration,
        drain_timeout,
    );

    // Run readers and writers continuously across the warm-up/measurement boundary.
    let worker_run = async {
        tokio::try_join!(
            writer::run(writers, schedule, workload),
            reader::run(readers, schedule),
        )
    };
    let (writer_metrics, reader_metrics) =
        timeout_at(schedule.completion_deadline.into(), worker_run)
            .await
            .context("benchmark drain timed out")??;

    let seconds = measurement_duration.as_secs_f64();
    let message_size = workload.message_size_bytes as f64;
    let write_messages_per_second = writer_metrics.write_ack.count() as f64 / seconds;
    let read_messages_per_second = reader_metrics.end_to_end.count() as f64 / seconds;

    Ok(BenchmarkResult::topic(
        scenario.clone(),
        TopicMetrics {
            write_ack: writer_metrics.write_ack.summary(),
            end_to_end: reader_metrics.end_to_end.summary(),
            commit_ack: reader_metrics.commit_ack.summary(),
            write_messages_per_second,
            write_bytes_per_second: write_messages_per_second * message_size,
            read_messages_per_second,
            read_bytes_per_second: read_messages_per_second * message_size,
        },
    ))
}
