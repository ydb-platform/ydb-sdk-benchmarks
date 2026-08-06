use std::time::{Duration, Instant};

use crate::config::Execution;

#[derive(Clone, Copy)]
pub(crate) struct BenchmarkSchedule {
    origin: Instant,
    pub(crate) measurement_start: Instant,
    pub(crate) measurement_end: Instant,
    pub(crate) completion_deadline: Instant,
}

#[derive(Clone, Copy)]
pub(crate) enum AckLatencyStart {
    Warmup,
    Measured(Instant),
}

impl BenchmarkSchedule {
    pub(crate) fn from_execution(execution: &Execution) -> Self {
        Self::new(
            Duration::from_secs(execution.warmup_seconds),
            Duration::from_secs(execution.measurement_seconds),
            Duration::from_secs(execution.drain_timeout_seconds),
        )
    }

    pub(crate) fn new(
        warmup_duration: Duration,
        measurement_duration: Duration,
        drain_timeout: Duration,
    ) -> Self {
        let origin = Instant::now();
        let measurement_start = origin + warmup_duration;
        let measurement_end = measurement_start + measurement_duration;
        let completion_deadline = measurement_end + drain_timeout;

        Self {
            origin,
            measurement_start,
            measurement_end,
            completion_deadline,
        }
    }

    pub(crate) fn is_measurement_instant(&self, instant: Instant) -> bool {
        instant >= self.measurement_start && instant < self.measurement_end
    }

    pub(crate) fn measurement_seconds(&self) -> f64 {
        self.measurement_end
            .duration_since(self.measurement_start)
            .as_secs_f64()
    }

    pub(crate) fn ns_at(&self, instant: Instant) -> u64 {
        instant.duration_since(self.origin).as_nanos() as u64
    }

    pub(crate) fn now_ns(&self) -> u64 {
        self.ns_at(Instant::now())
    }
}
