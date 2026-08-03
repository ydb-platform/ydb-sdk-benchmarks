use std::ops::AddAssign;
use std::time::Duration;

use anyhow::{Context, Result};
use hdrhistogram::Histogram;
use serde::Serialize;

const LOWEST_LATENCY_US: u64 = 1;
const HIGHEST_LATENCY_US: u64 = 300_000_000;
const SIGNIFICANT_DIGITS: u8 = 3;

pub(crate) struct LatencyRecorder {
    histogram: Histogram<u64>,
}

impl Default for LatencyRecorder {
    fn default() -> Self {
        let histogram =
            Histogram::new_with_bounds(LOWEST_LATENCY_US, HIGHEST_LATENCY_US, SIGNIFICANT_DIGITS)
                .expect("latency histogram configuration is valid");
        Self { histogram }
    }
}

impl AddAssign for LatencyRecorder {
    fn add_assign(&mut self, other: Self) {
        self.histogram
            .add(&other.histogram)
            .expect("latency histograms have identical configurations");
    }
}

impl LatencyRecorder {
    pub(crate) fn record(&mut self, latency: Duration) -> Result<()> {
        let latency_us = latency.as_micros().max(1) as u64;
        self.histogram
            .record(latency_us)
            .with_context(|| format!("latency {latency_us} us is outside histogram bounds"))
    }

    pub(crate) fn count(&self) -> u64 {
        self.histogram.len()
    }

    pub(crate) fn summary(&self) -> LatencyMetric {
        let count = self.count();
        let latency_us = (count > 0).then(|| LatencySummary {
            min: self.histogram.min(),
            max: self.histogram.max(),
            mean: self.histogram.mean(),
            p50: self.histogram.value_at_quantile(0.5),
            p95: self.histogram.value_at_quantile(0.95),
            p99: self.histogram.value_at_quantile(0.99),
            p99_9: self.histogram.value_at_quantile(0.999),
        });

        LatencyMetric { count, latency_us }
    }
}

#[derive(Debug, Serialize)]
pub(crate) struct LatencyMetric {
    pub(crate) count: u64,
    pub(crate) latency_us: Option<LatencySummary>,
}

#[derive(Debug, Serialize)]
pub(crate) struct LatencySummary {
    pub(crate) min: u64,
    pub(crate) max: u64,
    pub(crate) mean: f64,
    pub(crate) p50: u64,
    pub(crate) p95: u64,
    pub(crate) p99: u64,
    pub(crate) p99_9: u64,
}
