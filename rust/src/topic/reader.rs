use std::time::{Duration, Instant};

use anyhow::{Context, Result, anyhow};
use tokio::task::JoinSet;
use tokio::time::sleep_until;
use ydb::{TopicClient, TopicReader, TopicReaderMessage, TopicReaderOptions, TopicSelector};

use crate::config::TopicWorkload;
use crate::metrics::LatencyRecorder;
use crate::payload;
use crate::schedule::{AckLatencyStart, BenchmarkSchedule};

pub(super) struct ReaderMetrics {
    pub(super) end_to_end: LatencyRecorder,
    pub(super) commit_ack: LatencyRecorder,
}

impl ReaderMetrics {
    fn new() -> Self {
        Self {
            end_to_end: LatencyRecorder::new(),
            commit_ack: LatencyRecorder::new(),
        }
    }

    fn merge(&mut self, other: &Self) {
        self.end_to_end.merge(&other.end_to_end);
        self.commit_ack.merge(&other.commit_ack);
    }
}

pub(super) async fn open(
    topic_client: &mut TopicClient,
    topic_path: &str,
    workload: &TopicWorkload,
) -> Result<Vec<TopicReader>> {
    let mut readers = Vec::with_capacity(workload.reader_count);
    for reader_id in 0..workload.reader_count {
        let options = TopicReaderOptions::builder()
            .consumer(workload.consumer_name.clone())
            .topic(TopicSelector::new(topic_path))
            .build();
        let reader = topic_client
            .create_reader_with_params(options)
            .await
            .with_context(|| format!("failed to create reader {reader_id}"))?;
        readers.push(reader);
    }
    Ok(readers)
}

pub(super) async fn run(
    readers: Vec<TopicReader>,
    schedule: BenchmarkSchedule,
) -> Result<ReaderMetrics> {
    let mut tasks = JoinSet::new();
    for reader in readers {
        tasks.spawn(run_reader(reader, schedule));
    }

    let mut combined_metrics = ReaderMetrics::new();
    while let Some(joined) = tasks.join_next().await {
        let worker_metrics = joined.context("reader task panicked or was cancelled")??;
        combined_metrics.merge(&worker_metrics);
    }

    Ok(combined_metrics)
}

async fn run_reader(mut reader: TopicReader, schedule: BenchmarkSchedule) -> Result<ReaderMetrics> {
    let measurement_start_ns = schedule.ns_at(schedule.measurement_start);
    let measurement_end = schedule.measurement_end;

    // Ordered commit acknowledgements must not backpressure message delivery.
    let (pending_commits_tx, mut pending_commits_rx) = tokio::sync::mpsc::unbounded_channel();
    let ack_recorder_task = tokio::spawn(async move {
        let mut commit_ack = LatencyRecorder::new();

        while let Some(pending_commit) = pending_commits_rx.recv().await {
            let latency_start = pending_commit.await?;

            if let AckLatencyStart::Measured(started_at) = latency_start {
                commit_ack.record(started_at.elapsed())?;
            }
        }

        anyhow::Ok(commit_ack)
    });

    let mut end_to_end = LatencyRecorder::new();

    loop {
        let batch = tokio::select! {
            // Stop accepting batches at the deadline, but finish any batch already received.
            () = sleep_until(measurement_end.into()) => break,
            batch = reader.read_batch() => batch.context("reader failed")?,
        };

        let batch_received_at_ns = schedule.now_ns();
        let marker = batch.get_commit_marker();
        record_batch_end_to_end_latencies(
            batch.messages,
            batch_received_at_ns,
            measurement_start_ns,
            &mut end_to_end,
        )
        .await?;

        let commit_started_at = Instant::now();
        let latency_start = if schedule.is_measurement_instant(commit_started_at) {
            AckLatencyStart::Measured(commit_started_at)
        } else {
            AckLatencyStart::Warmup
        };
        let acknowledgement = reader.commit_with_ack(marker);
        let pending_commit = async move {
            acknowledgement
                .await
                .context("commit acknowledgement failed")?;
            anyhow::Ok(latency_start)
        };

        pending_commits_tx
            .send(pending_commit)
            .map_err(|_| anyhow!("commit acknowledgement recorder stopped"))?;
    }

    // Closing the channel lets the recorder finish after the last acknowledgement.
    drop(pending_commits_tx);
    let commit_ack = ack_recorder_task
        .await
        .context("commit acknowledgement recorder panicked or was cancelled")??;

    Ok(ReaderMetrics {
        end_to_end,
        commit_ack,
    })
}

async fn record_batch_end_to_end_latencies(
    messages: Vec<TopicReaderMessage>,
    batch_received_at_ns: u64,
    measurement_start_ns: u64,
    end_to_end: &mut LatencyRecorder,
) -> Result<()> {
    for mut message in messages {
        let message_payload = message
            .read_and_take()
            .await?
            .context("reader message has no payload")?;

        let message_sent_at_ns = payload::read_timestamp(&message_payload)
            .context("failed to decode benchmark payload")?;

        if message_sent_at_ns >= measurement_start_ns {
            let latency_ns = batch_received_at_ns
                .checked_sub(message_sent_at_ns)
                .context("payload timestamp is ahead of the benchmark clock")?;
            end_to_end.record(Duration::from_nanos(latency_ns))?;
        }
    }

    Ok(())
}
