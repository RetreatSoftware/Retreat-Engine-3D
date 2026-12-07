//! The seeded random-number source for everything a command script can observe.

use bevy::prelude::*;
use retreat_rng::RetreatRng;

/// The one shared RNG for simulation (spawn positions, AI choices...). It is seeded from the
/// `--seed` launch argument, so a command script gives the same result on every run and on every
/// platform. Do not create other RNGs for anything that changes game state, except the derived
/// streams of [`SimulationSeed::stream`]: other numbers would not be reproducible.
#[derive(Resource, Debug, Clone, PartialEq, Eq)]
pub struct SimulationRng(pub RetreatRng);

impl SimulationRng {
    pub fn from_seed(seed: u64) -> Self {
        Self(RetreatRng::from_seed(seed))
    }
}

/// The seed the simulation started from (`--seed`), for **derived streams** (2026-12-07): a roll
/// that must not depend on how many numbers other systems drew from the shared [`SimulationRng`]
/// before it (a monster's drop must not move when an extraction portal rolled once more on a slow
/// machine) takes its own stream, named by a fixed `stream` id and a `key` that names the one event
/// (for example a monster's spot and life). The same seed, stream and key give the same numbers on
/// every machine and run, whatever else happened. Inserted with the `SimulationRng` by the engine.
#[derive(Resource, Debug, Clone, Copy, PartialEq, Eq)]
pub struct SimulationSeed(pub u64);

impl SimulationSeed {
    /// The RNG of `stream` for `key` (pure: FNV-1a over the seed, the stream id and the key, so a
    /// stream id never collides with a key that contains it).
    pub fn stream(&self, stream: &str, key: &str) -> RetreatRng {
        let mut hash: u64 = 0xcbf2_9ce4_8422_2325;
        let mut mix = |byte: u8| {
            hash ^= u64::from(byte);
            hash = hash.wrapping_mul(0x0000_0100_0000_01b3);
        };
        for byte in self.0.to_le_bytes() {
            mix(byte);
        }
        for byte in (stream.len() as u64).to_le_bytes() {
            mix(byte);
        }
        stream.bytes().for_each(&mut mix);
        key.bytes().for_each(&mut mix);
        RetreatRng::from_seed(hash)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_stream_is_the_same_for_the_same_seed_stream_and_key_and_differs_otherwise() {
        let first = SimulationSeed(7)
            .stream("monsters.drop", "east_rat/1")
            .next_u64();
        assert_eq!(
            first,
            SimulationSeed(7)
                .stream("monsters.drop", "east_rat/1")
                .next_u64()
        );
        for other in [
            SimulationSeed(8).stream("monsters.drop", "east_rat/1"),
            SimulationSeed(7).stream("monsters.drops", "east_rat/1"),
            SimulationSeed(7).stream("monsters.drop", "east_rat/2"),
            SimulationSeed(7).stream("monsters.dro", "pseast_rat/1"),
        ] {
            assert_ne!(first, other.clone().next_u64(), "{other:?}");
        }
    }
}
