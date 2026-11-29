//! How long the server takes to simulate one tick (crawler plan CE6, for load runs; pure apart from
//! reading the clock).
//!
//! The server measures the wall-clock time from the start of its tick (`FixedFirst`, before inputs
//! run) to the end (`FixedLast`, after the state went out), so it is the work one tick costs, not
//! the frame's wait, in three parts: receiving and running inputs, the simulation (every module
//! and physics) and sending the state. At 64 Hz a tick has [`TICK_BUDGET_MS`]; a server above that
//! falls behind real time. `net.tick_time` logs `net-tick-time ticks=<n> avg_ms=<a> max_ms=<m>
//! recent_avg_ms=<a> recent_max_ms=<m> over_budget=<n> recent_inputs_ms=<a> recent_simulation_ms=<a>
//! recent_send_ms=<a>` (recent: the last [`RECENT_TICKS`] ticks); `assert.net_tick_time_below <ms>`
//! checks the recent average.

use std::collections::VecDeque;
use std::time::Duration;

use bevy::platform::time::Instant;

/// One tick of the 64 Hz fixed clock, in milliseconds.
pub const TICK_BUDGET_MS: f64 = 1000.0 / 64.0;

/// How many of the newest ticks the "recent" numbers cover (10 s at 64 Hz).
pub const RECENT_TICKS: usize = 640;

/// The server's tick times so far.
#[derive(Debug, Default, Clone)]
pub struct TickTimes {
    ticks: u64,
    total: Duration,
    max: Duration,
    over_budget: u64,
    /// The newest ticks, each split into its parts (inputs, simulation, send).
    recent: VecDeque<[Duration; 3]>,
    started: Option<Instant>,
    /// Parts of the running tick so far, and when the current part started.
    parts: [Duration; 3],
    part: usize,
    part_started: Option<Instant>,
}

/// What [`TickTimes::summary`] reports, in milliseconds.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct TickTimeSummary {
    pub ticks: u64,
    pub avg_ms: f64,
    pub max_ms: f64,
    pub recent_avg_ms: f64,
    pub recent_max_ms: f64,
    /// Ticks that took longer than [`TICK_BUDGET_MS`].
    pub over_budget: u64,
    /// The recent average of each part: inputs, simulation, send.
    pub recent_parts_ms: [f64; 3],
}

impl TickTimes {
    /// The tick starts now (its inputs part).
    pub fn start(&mut self) {
        let now = Instant::now();
        self.started = Some(now);
        self.parts = [Duration::ZERO; 3];
        self.part = 0;
        self.part_started = Some(now);
    }

    /// The running part ends now and the next begins (inputs, then simulation, then send).
    pub fn next_part(&mut self) {
        if let Some(started) = self.part_started {
            self.parts[self.part.min(2)] += started.elapsed();
            self.part = (self.part + 1).min(2);
            self.part_started = Some(Instant::now());
        }
    }

    /// The tick that started last ends now (nothing when none started).
    pub fn finish(&mut self) {
        if let Some(started) = self.part_started.take() {
            self.parts[self.part.min(2)] += started.elapsed();
        }
        if self.started.take().is_some() {
            self.record(self.parts);
        }
    }

    /// Counts one tick whose parts (inputs, simulation, send) took `parts`.
    pub fn record(&mut self, parts: [Duration; 3]) {
        let took: Duration = parts.iter().sum();
        self.ticks += 1;
        self.total += took;
        self.max = self.max.max(took);
        if took.as_secs_f64() * 1000.0 > TICK_BUDGET_MS {
            self.over_budget += 1;
        }
        self.recent.push_back(parts);
        while self.recent.len() > RECENT_TICKS {
            self.recent.pop_front();
        }
    }

    /// The numbers so far (zeros before the first tick).
    pub fn summary(&self) -> TickTimeSummary {
        let ms = |duration: Duration| duration.as_secs_f64() * 1000.0;
        let totals: Vec<Duration> = self.recent.iter().map(|parts| parts.iter().sum()).collect();
        let recent_total: Duration = totals.iter().sum();
        let count = self.recent.len().max(1) as f64;
        let part_avg = |index: usize| {
            ms(self
                .recent
                .iter()
                .map(|parts| parts[index])
                .sum::<Duration>())
                / count
        };
        TickTimeSummary {
            ticks: self.ticks,
            avg_ms: if self.ticks == 0 {
                0.0
            } else {
                ms(self.total) / self.ticks as f64
            },
            max_ms: ms(self.max),
            recent_avg_ms: if self.recent.is_empty() {
                0.0
            } else {
                ms(recent_total) / self.recent.len() as f64
            },
            recent_max_ms: totals.iter().copied().max().map_or(0.0, ms),
            over_budget: self.over_budget,
            recent_parts_ms: [part_avg(0), part_avg(1), part_avg(2)],
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_summary_counts_averages_and_the_ticks_over_budget() {
        let mut times = TickTimes::default();
        assert_eq!(times.summary().ticks, 0);
        assert_eq!(times.summary().avg_ms, 0.0);
        let one = |ms| [Duration::ZERO, Duration::from_millis(ms), Duration::ZERO];
        times.record(one(2));
        times.record(one(4));
        times.record([
            Duration::from_millis(10),
            Duration::from_millis(15),
            Duration::from_millis(5),
        ]);
        let summary = times.summary();
        assert_eq!(summary.ticks, 3);
        assert!((summary.avg_ms - 12.0).abs() < 1e-9);
        assert!((summary.max_ms - 30.0).abs() < 1e-9);
        assert_eq!(summary.over_budget, 1);
        let parts = summary.recent_parts_ms;
        assert!((parts[0] - 10.0 / 3.0).abs() < 1e-9, "{parts:?}");
        assert!((parts[1] - 7.0).abs() < 1e-9, "{parts:?}");
        assert!((parts[2] - 5.0 / 3.0).abs() < 1e-9, "{parts:?}");
    }

    #[test]
    fn recent_numbers_cover_only_the_newest_ticks() {
        let mut times = TickTimes::default();
        times.record([Duration::from_millis(50), Duration::ZERO, Duration::ZERO]);
        for _ in 0..RECENT_TICKS {
            times.record([Duration::ZERO, Duration::from_millis(1), Duration::ZERO]);
        }
        let summary = times.summary();
        assert!((summary.recent_max_ms - 1.0).abs() < 1e-9);
        assert!((summary.recent_avg_ms - 1.0).abs() < 1e-9);
        assert!((summary.max_ms - 50.0).abs() < 1e-9);
    }

    #[test]
    fn finish_without_start_records_nothing() {
        let mut times = TickTimes::default();
        times.finish();
        assert_eq!(times.summary().ticks, 0);
        times.start();
        times.next_part();
        times.next_part();
        times.next_part();
        times.finish();
        assert_eq!(times.summary().ticks, 1);
    }
}
