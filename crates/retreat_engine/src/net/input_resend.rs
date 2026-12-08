//! Inputs are repeated until the server has them (fixed 2026-11-28, crawler phase 6; numbered and
//! swept 2026-11-29; pure, no `World`).
//!
//! Datagrams are unreliable. Before this, a client sent each tick's input once, so one lost
//! datagram lost its command lines for good: a held key is sent again next tick, but a one-shot
//! request (`chest.open`, a trade confirmation, a button) never ran on the server. Found as the
//! Dungeon-Crawler network check failing now and then under load (`client_c.cmds`: the chest never
//! opened); the in-process tests had worked around it by sending requests again.
//!
//! **The rule.** Every input that carries command lines gets the next number (`seq`, from 1) and
//! is kept in [`UnacknowledgedInputs`] until acknowledged. Each `Input` message carries a run of
//! consecutive kept inputs, as many as fit [`INPUT_MESSAGE_BUDGET_BYTES`], and the client's newest
//! number (`newest`). The server's [`ReceivedInputs`] passes inputs on strictly in number order,
//! each once: it holds an input that arrives before an earlier one (at most [`MAX_HELD_INPUTS`]
//! ahead; beyond, it is dropped and comes again), and every `State` tells the client the highest
//! number up to which it has every input (`inputs_received`); the client forgets those.
//!
//! **The sweep (2026-11-29).** Consecutive messages carry consecutive runs: a message starts where
//! the previous one ended and, past the newest input, starts again at the oldest kept one. When
//! everything kept fits one message (the usual case) every message repeats all of it; a client
//! that holds more (a slow frame of a client that sends a line every tick) sends all of it within
//! a few messages instead of the same oldest run until the next acknowledgement. Before the sweep a
//! browser at about one frame a second (64 ticks a frame, one movement line a tick, about 30
//! inputs a datagram, acknowledged once a frame) fell further behind every frame: its swings and
//! button presses reached the server tens of seconds late (Dungeon-Crawler full loop in the
//! browser; `a_client_at_one_frame_a_second_gets_a_request_through_at_once`).
//!
//! Inputs without lines (most ticks) are not kept: the message's own `tick` still reports the
//! client's timing every tick.

use std::collections::{BTreeMap, VecDeque};

use super::{ClientMessage, InputEntry, wire};

/// Most bytes of an encoded `Input` message. Below every transport's datagram size (QUIC allows
/// about 1200 on a plain local network, a browser measured 1211; the server refuses more than
/// `max_datagram_bytes`).
pub const INPUT_MESSAGE_BUDGET_BYTES: usize = 1100;

/// How far beyond its acknowledged inputs the server holds inputs that came before an earlier one
/// (a run whose message was lost). More are dropped; the sweep sends them again. A bound on what a
/// connection can make the server keep.
pub const MAX_HELD_INPUTS: u64 = 512;

/// The client's inputs the server has not acknowledged yet.
#[derive(Debug, Default, Clone)]
pub struct UnacknowledgedInputs {
    /// Each kept input with its encoded size (measured once, so a message is built in one pass).
    entries: VecDeque<(InputEntry, usize)>,
    /// The number of the newest input kept so far (0 before the first).
    newest: u64,
    /// Every input up to this number is in the server's hands.
    acknowledged: u64,
    /// The number the next message starts at (the sweep; 0: the oldest kept).
    next_to_send: u64,
    /// Inputs dropped because one alone does not fit a message (also logged).
    pub too_large_dropped: u64,
}

impl UnacknowledgedInputs {
    /// Keeps the input of `tick` until it is acknowledged (nothing to keep without lines). An
    /// input that cannot fit one message on its own is dropped and reported (it gets no number).
    pub fn push(&mut self, tick: u64, lines: Vec<String>) -> Result<(), String> {
        if lines.is_empty() {
            return Ok(());
        }
        let entry = InputEntry {
            seq: self.newest + 1,
            tick,
            lines,
        };
        let size = entry_len(&entry);
        let alone = message_len(tick, entry.seq, 1, size);
        if alone > INPUT_MESSAGE_BUDGET_BYTES {
            self.too_large_dropped += 1;
            return Err(format!(
                "the input of tick {tick} takes {alone} bytes, more than one datagram carries \
                 ({INPUT_MESSAGE_BUDGET_BYTES}); its lines are not sent: {:?}",
                entry.lines
            ));
        }
        self.newest = entry.seq;
        self.entries.push_back((entry, size));
        Ok(())
    }

    /// The server has every input up to number `received`: they need no more sending.
    pub fn acknowledge(&mut self, received: u64) {
        self.acknowledged = self.acknowledged.max(received.min(self.newest));
        while self
            .entries
            .front()
            .is_some_and(|(entry, _)| entry.seq <= self.acknowledged)
        {
            self.entries.pop_front();
        }
    }

    /// How many inputs wait for an acknowledgement.
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    /// Whether every kept input was acknowledged.
    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// The `Input` message of client tick `tick`: the run of kept inputs where the sweep stands,
    /// as many as fit the budget (module docs). One pass over the sizes kept by `push`.
    pub fn message(&mut self, tick: u64) -> ClientMessage {
        let start = self
            .entries
            .iter()
            .position(|(entry, _)| entry.seq >= self.next_to_send)
            .unwrap_or(0);
        let mut count = 0;
        let mut entries_bytes = 0;
        for (_, size) in self.entries.iter().skip(start) {
            if message_len(tick, self.newest, count + 1, entries_bytes + size)
                > INPUT_MESSAGE_BUDGET_BYTES
            {
                break;
            }
            count += 1;
            entries_bytes += size;
        }
        let entries: Vec<InputEntry> = self
            .entries
            .iter()
            .skip(start)
            .take(count)
            .map(|(entry, _)| entry.clone())
            .collect();
        // A run that reached the newest input ends the sweep: the next message starts again at
        // the oldest kept one (so with everything fitting, every message repeats all of it).
        self.next_to_send = match entries.last() {
            Some(last) if last.seq < self.newest => last.seq + 1,
            _ => 0,
        };
        ClientMessage::Input {
            tick,
            newest: self.newest,
            entries,
            // Set by the client after (`NetClient::full_wanted`); the budget's margin to a
            // datagram holds its few bytes.
            full_wanted: 0,
        }
    }
}

/// Encoded bytes of one entry on its own (postcard writes a list's items one after another).
fn entry_len(entry: &InputEntry) -> usize {
    postcard::to_allocvec(entry).map_or(usize::MAX, |bytes| bytes.len())
}

/// Encoded bytes of an `Input` message of `tick` and `newest` with `count` entries taking
/// `entries_bytes`: the empty message, plus the entries, plus the longer list length (postcard: 7
/// bits a byte).
fn message_len(tick: u64, newest: u64, count: usize, entries_bytes: usize) -> usize {
    let empty = wire::encode_client_message(&ClientMessage::Input {
        tick,
        newest,
        entries: Vec::new(),
        full_wanted: 0,
    })
    .len();
    let length_bytes = (usize::BITS - count.max(1).leading_zeros()).div_ceil(7) as usize;
    empty - 1 + length_bytes + entries_bytes
}

/// What the server has received from one connection (module docs).
#[derive(Debug, Default, Clone, PartialEq)]
pub struct ReceivedInputs {
    /// Every input up to this number has been passed on (0 before the first); sent back with every
    /// state.
    pub through: u64,
    /// Inputs that arrived before an earlier one, by number.
    held: BTreeMap<u64, InputEntry>,
}

impl ReceivedInputs {
    /// The inputs of a message that are next in number order (with the held ones they unblock), in
    /// order, each once; and how many of them were carried by a message of a later tick (their own
    /// was lost or is late).
    pub fn take_new(
        &mut self,
        message_tick: u64,
        entries: Vec<InputEntry>,
    ) -> (Vec<InputEntry>, u64) {
        for entry in entries {
            if entry.seq > self.through && entry.seq <= self.through + MAX_HELD_INPUTS {
                self.held.insert(entry.seq, entry);
            }
        }
        let mut fresh = Vec::new();
        let mut recovered = 0;
        while let Some(entry) = self.held.remove(&(self.through + 1)) {
            self.through = entry.seq;
            if entry.tick < message_tick {
                recovered += 1;
            }
            fresh.push(entry);
        }
        (fresh, recovered)
    }

    /// Whether every input up to the client's `newest` has been passed on.
    pub fn has_all(&self, newest: u64) -> bool {
        self.through >= newest
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn lines(text: &str) -> Vec<String> {
        vec![text.to_string()]
    }

    /// The numbers of a message's inputs.
    fn sent(message: &ClientMessage) -> Vec<u64> {
        match message {
            ClientMessage::Input { entries, .. } => entries.iter().map(|entry| entry.seq).collect(),
            ClientMessage::Hello { .. } => panic!("not an input"),
        }
    }

    /// `count` inputs, one per tick from tick 1, with lines of a few lengths (a movement line).
    fn backlog(count: u64) -> UnacknowledgedInputs {
        let mut waiting = UnacknowledgedInputs::default();
        for tick in 1..=count {
            let line = format!(
                "movement.input {} {tick}",
                "0.12345".repeat((tick % 7) as usize)
            );
            waiting.push(tick, lines(&line)).unwrap();
        }
        waiting
    }

    #[test]
    fn inputs_with_lines_are_numbered_and_repeat_until_acknowledged() {
        let mut waiting = UnacknowledgedInputs::default();
        waiting.push(5, lines("chest.open")).unwrap();
        waiting.push(6, Vec::new()).unwrap();
        waiting.push(7, lines("movement.input 1 0")).unwrap();
        let message = waiting.message(8);
        assert_eq!(sent(&message), vec![1, 2], "empty ticks get no number");
        assert!(matches!(message, ClientMessage::Input { newest: 2, .. }));
        assert_eq!(
            sent(&waiting.message(9)),
            vec![1, 2],
            "repeated in the next message"
        );
        waiting.acknowledge(1);
        assert_eq!(sent(&waiting.message(10)), vec![2]);
        waiting.acknowledge(9);
        assert!(
            waiting.is_empty(),
            "an acknowledgement beyond the newest is the newest"
        );
        waiting.push(11, lines("next")).unwrap();
        assert_eq!(sent(&waiting.message(11)), vec![3]);
    }

    #[test]
    fn consecutive_messages_sweep_a_backlog_larger_than_one_message() {
        let mut waiting = backlog(200);
        let mut covered = Vec::new();
        for tick in 201.. {
            let message = waiting.message(tick);
            assert!(wire::encode_client_message(&message).len() <= INPUT_MESSAGE_BUDGET_BYTES);
            let run = sent(&message);
            assert!(run.len() > 10 || run.last() == Some(&200), "{run:?}");
            assert!(
                run.windows(2).all(|pair| pair[1] == pair[0] + 1),
                "a run: {run:?}"
            );
            covered.extend(run);
            if covered.last() == Some(&200) {
                break;
            }
        }
        assert_eq!(
            covered,
            (1..=200).collect::<Vec<_>>(),
            "every input once per sweep, in order"
        );
        assert_eq!(
            sent(&waiting.message(999))[0],
            1,
            "then the sweep starts again at the oldest"
        );
        waiting.acknowledge(150);
        assert_eq!(
            sent(&waiting.message(1000))[0],
            151,
            "acknowledged inputs are never sent"
        );
    }

    #[test]
    fn a_message_is_the_longest_run_that_fits_whatever_the_line_lengths() {
        for (count, tick) in [(1_u64, 5_u64), (40, 300), (300, 70_000), (3000, 9_000_000)] {
            let mut waiting = backlog(count);
            let message = waiting.message(tick);
            let run = sent(&message);
            let bytes = wire::encode_client_message(&message).len();
            assert!(bytes <= INPUT_MESSAGE_BUDGET_BYTES, "{bytes} bytes");
            let sizes: usize = waiting.entries.iter().take(run.len()).map(|e| e.1).sum();
            assert_eq!(
                bytes,
                message_len(tick, count, run.len(), sizes),
                "computed = encoded"
            );
            if (run.len() as u64) < count {
                let longer = ClientMessage::Input {
                    tick,
                    newest: count,
                    entries: waiting
                        .entries
                        .iter()
                        .take(run.len() + 1)
                        .map(|e| e.0.clone())
                        .collect(),
                    full_wanted: 0,
                };
                assert!(
                    wire::encode_client_message(&longer).len() > INPUT_MESSAGE_BUDGET_BYTES,
                    "one more input would still have fitted ({count} kept)"
                );
            } else {
                assert_eq!(run, (1..=count).collect::<Vec<_>>());
            }
        }
    }

    #[test]
    fn an_input_too_large_for_one_message_is_dropped_with_a_reason() {
        let mut waiting = UnacknowledgedInputs::default();
        let huge = vec!["x".repeat(400); 4];
        let error = waiting.push(3, huge).unwrap_err();
        assert!(
            error.contains("tick 3") && error.contains("bytes"),
            "{error}"
        );
        assert_eq!(waiting.too_large_dropped, 1);
        assert!(waiting.is_empty());
        waiting.push(4, lines("small")).unwrap();
        assert_eq!(
            sent(&waiting.message(4)),
            vec![1],
            "a dropped input took no number"
        );
    }

    fn entry(seq: u64, tick: u64) -> InputEntry {
        InputEntry {
            seq,
            tick,
            lines: lines("a"),
        }
    }

    fn numbers(entries: &[InputEntry]) -> Vec<u64> {
        entries.iter().map(|entry| entry.seq).collect()
    }

    #[test]
    fn the_server_passes_each_input_on_once_and_counts_what_a_later_message_brought() {
        let mut received = ReceivedInputs::default();
        // The message of tick 4 was lost; tick 5's message carries inputs 1 and 2 (ticks 4, 5).
        let (fresh, recovered) = received.take_new(5, vec![entry(1, 4), entry(2, 5)]);
        assert_eq!(numbers(&fresh), vec![1, 2]);
        assert_eq!(recovered, 1);
        // Tick 4's own message arrives late, then tick 6's repeats 2: nothing runs twice.
        assert!(received.take_new(4, vec![entry(1, 4)]).0.is_empty());
        let (fresh, recovered) = received.take_new(6, vec![entry(2, 5), entry(3, 6)]);
        assert_eq!(numbers(&fresh), vec![3]);
        assert_eq!(recovered, 0);
        assert_eq!(received.through, 3);
        assert!(received.has_all(3) && !received.has_all(4));
    }

    #[test]
    fn the_server_holds_a_run_that_came_before_an_earlier_one_and_runs_all_in_order() {
        let mut received = ReceivedInputs::default();
        // The run 1-3 was lost; 4-6 arrives first and waits, then the sweep brings 1-3 again.
        assert!(
            received
                .take_new(10, vec![entry(4, 4), entry(5, 5), entry(6, 6)])
                .0
                .is_empty()
        );
        assert_eq!(received.through, 0, "nothing is acknowledged past a gap");
        let (fresh, _) = received.take_new(11, vec![entry(1, 1), entry(2, 2), entry(3, 3)]);
        assert_eq!(numbers(&fresh), vec![1, 2, 3, 4, 5, 6]);
        assert_eq!(received.through, 6);
        // Far beyond the acknowledged inputs nothing is held (a bound on what a client can make
        // the server keep); it comes again with the next sweep.
        let far = 6 + MAX_HELD_INPUTS + 1;
        assert!(received.take_new(12, vec![entry(far, 12)]).0.is_empty());
        assert!(received.held.is_empty());
    }
}
