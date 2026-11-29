//! Inputs are repeated until the server has them (fixed 2026-11-28, crawler phase 6; pure, no
//! `World`).
//!
//! Datagrams are unreliable. Before this, a client sent each tick's input once, so one lost
//! datagram lost its command lines for good: a held key is sent again next tick, but a one-shot
//! request (`chest.open`, a trade confirmation, a button) never ran on the server. Found as the
//! Dungeon-Crawler network check failing now and then under load (`client_c.cmds`: the chest never
//! opened); the in-process tests had worked around it by sending requests again.
//!
//! **The rule.** The client keeps every input that carries command lines in
//! [`UnacknowledgedInputs`] and puts all of them, oldest first, into every `Input` message (as
//! many as fit [`INPUT_MESSAGE_BUDGET_BYTES`]). Every `State` tells the client the highest input
//! tick the server has received (`inputs_received`), and the client forgets inputs up to it.
//! Because a message always carries every unacknowledged input older than its newest entry, the
//! server holding entry `t` means it holds every earlier one too: one number acknowledges them
//! all. The server's [`ReceivedInputs`] keeps that number per connection and passes on only
//! entries above it, so each tick's input runs exactly once however often it arrives.
//!
//! Inputs without lines (most ticks) are not kept: the message's own `tick` still reports the
//! client's timing every tick.

use std::collections::VecDeque;

use super::{ClientMessage, InputEntry, wire};

/// Most bytes of an encoded `Input` message. Below every transport's datagram size (QUIC allows
/// about 1200 on a plain local network; the server refuses more than `max_datagram_bytes`).
pub const INPUT_MESSAGE_BUDGET_BYTES: usize = 1100;

/// The client's inputs the server has not acknowledged yet.
#[derive(Debug, Default, Clone)]
pub struct UnacknowledgedInputs {
    entries: VecDeque<InputEntry>,
    acknowledged: u64,
    /// Inputs dropped because one alone does not fit a message (also logged).
    pub too_large_dropped: u64,
}

impl UnacknowledgedInputs {
    /// Keeps the input of `tick` until it is acknowledged (nothing to keep without lines). An
    /// input that cannot fit one message on its own is dropped and reported.
    pub fn push(&mut self, tick: u64, lines: Vec<String>) -> Result<(), String> {
        if lines.is_empty() || tick <= self.acknowledged {
            return Ok(());
        }
        let entry = InputEntry { tick, lines };
        let alone = encoded_len(tick, std::slice::from_ref(&entry));
        if alone > INPUT_MESSAGE_BUDGET_BYTES {
            self.too_large_dropped += 1;
            return Err(format!(
                "the input of tick {tick} takes {alone} bytes, more than one datagram carries \
                 ({INPUT_MESSAGE_BUDGET_BYTES}); its lines are not sent: {:?}",
                entry.lines
            ));
        }
        self.entries.push_back(entry);
        Ok(())
    }

    /// The server has every input up to `received`: they need no more sending.
    pub fn acknowledge(&mut self, received: u64) {
        self.acknowledged = self.acknowledged.max(received);
        while self
            .entries
            .front()
            .is_some_and(|entry| entry.tick <= self.acknowledged)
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

    /// The `Input` message of client tick `tick`: the oldest waiting inputs that fit the budget.
    /// Only a prefix is sent, never a gap, so the acknowledgement rule holds (module docs).
    pub fn message(&self, tick: u64) -> ClientMessage {
        let mut entries: Vec<InputEntry> = self.entries.iter().cloned().collect();
        while encoded_len(tick, &entries) > INPUT_MESSAGE_BUDGET_BYTES {
            entries.pop();
        }
        ClientMessage::Input { tick, entries }
    }
}

fn encoded_len(tick: u64, entries: &[InputEntry]) -> usize {
    wire::encode_client_message(&ClientMessage::Input {
        tick,
        entries: entries.to_vec(),
    })
    .len()
}

/// What the server has received from one connection (module docs).
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct ReceivedInputs {
    /// The highest input tick received (0 before the first); sent back with every state.
    pub through: u64,
}

impl ReceivedInputs {
    /// The entries of a message the server has not had yet, in order, and how many of them
    /// arrived only through a later tick's message (their own was lost or is late).
    pub fn take_new(
        &mut self,
        message_tick: u64,
        entries: Vec<InputEntry>,
    ) -> (Vec<InputEntry>, u64) {
        let mut fresh = Vec::new();
        let mut recovered = 0;
        for entry in entries {
            if entry.tick <= self.through {
                continue;
            }
            self.through = entry.tick;
            if entry.tick < message_tick {
                recovered += 1;
            }
            fresh.push(entry);
        }
        (fresh, recovered)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn lines(text: &str) -> Vec<String> {
        vec![text.to_string()]
    }

    fn entries_of(message: &ClientMessage) -> Vec<u64> {
        match message {
            ClientMessage::Input { entries, .. } => {
                entries.iter().map(|entry| entry.tick).collect()
            }
            ClientMessage::Hello { .. } => panic!("not an input"),
        }
    }

    #[test]
    fn inputs_with_lines_repeat_until_acknowledged() {
        let mut waiting = UnacknowledgedInputs::default();
        waiting.push(5, lines("chest.open")).unwrap();
        waiting.push(6, Vec::new()).unwrap();
        waiting.push(7, lines("movement.input 1 0")).unwrap();
        assert_eq!(
            entries_of(&waiting.message(8)),
            vec![5, 7],
            "empty ticks are not kept"
        );
        assert_eq!(
            entries_of(&waiting.message(9)),
            vec![5, 7],
            "repeated in the next message"
        );
        waiting.acknowledge(5);
        assert_eq!(entries_of(&waiting.message(10)), vec![7]);
        waiting.acknowledge(9);
        assert!(waiting.is_empty());
        waiting.push(9, lines("late")).unwrap();
        assert!(
            waiting.is_empty(),
            "an input at or below the acknowledgement is already there"
        );
    }

    #[test]
    fn a_message_carries_the_oldest_inputs_that_fit_and_never_a_gap() {
        let mut waiting = UnacknowledgedInputs::default();
        for tick in 1..=200 {
            waiting
                .push(tick, lines(&format!("movement.input 0.5 0.25 {tick}")))
                .unwrap();
        }
        let message = waiting.message(201);
        let sent = entries_of(&message);
        assert!(wire::encode_client_message(&message).len() <= INPUT_MESSAGE_BUDGET_BYTES);
        assert!(
            sent.len() > 10 && sent.len() < 200,
            "{} entries",
            sent.len()
        );
        assert_eq!(
            sent,
            (1..=sent.len() as u64).collect::<Vec<_>>(),
            "oldest first, no gap"
        );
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
    }

    #[test]
    fn the_server_passes_each_tick_on_once_and_counts_what_a_later_message_brought() {
        let mut received = ReceivedInputs::default();
        let entry = |tick| InputEntry {
            tick,
            lines: lines("a"),
        };
        // The message of tick 4 was lost; tick 5's message carries 4 and 5.
        let (fresh, recovered) = received.take_new(5, vec![entry(4), entry(5)]);
        assert_eq!(fresh.iter().map(|e| e.tick).collect::<Vec<_>>(), vec![4, 5]);
        assert_eq!(recovered, 1);
        // Tick 4's own message arrives late, then tick 6's repeats 5: nothing runs twice.
        assert_eq!(received.take_new(4, vec![entry(4)]).0, Vec::new());
        let (fresh, recovered) = received.take_new(6, vec![entry(5), entry(6)]);
        assert_eq!(fresh.iter().map(|e| e.tick).collect::<Vec<_>>(), vec![6]);
        assert_eq!(recovered, 0);
        assert_eq!(received.through, 6);
    }
}
