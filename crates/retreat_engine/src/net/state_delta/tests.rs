//! The send budget, priority, removals and roster of `state_delta.rs` (scaling plan S3).

use super::*;
use retreat_engine_api::{PhysicsBody, Replicated};

fn body(name: &str, x: f32) -> BodyState {
    BodyState {
        name: name.to_string(),
        description: PhysicsBody::dynamic_cube(1.0),
        translation: Vec3::new(x, 0.0, 0.0),
        rotation: Quat::IDENTITY,
        linear_velocity: Vec3::ZERO,
        angular_velocity: Vec3::ZERO,
        sleeping: false,
        synced: Replicated::full().kinds.into_iter().collect(),
    }
}

fn item(entity: &str, value: u8, length: usize) -> ModuleState {
    ModuleState {
        entity: entity.to_string(),
        id: "test.value".to_string(),
        version: 1,
        data: vec![value; length],
    }
}

fn world(bodies: &[BodyState], states: &[ModuleState]) -> ReplicatedState {
    let mut state = ReplicatedState {
        bodies: bodies.to_vec(),
        states: states.to_vec(),
    };
    state.bodies.sort_by(|a, b| a.name.cmp(&b.name));
    state
        .states
        .sort_by(|a, b| (&a.entity, &a.id).cmp(&(&b.entity, &b.id)));
    state
}

/// A context with no budget limit.
fn unlimited<'a>() -> SendContext<'a> {
    SendContext {
        budget: usize::MAX,
        ..SendContext::default()
    }
}

fn encode(encoder: &mut DeltaEncoder, state: &ReplicatedState, context: &SendContext) -> Encoded {
    let prepared = PreparedState::of(state);
    encoder.encode_view(&StateView::of(&prepared), context)
}

/// One broadcast as a client receives it (all chunks joined).
fn received(tick: u64, encoded: &Encoded) -> ReceivedState {
    let mut joined = ReceivedState {
        tick,
        full: encoded.full,
        roster: encoded.roster,
        ..ReceivedState::default()
    };
    for chunk in split_into_chunks(encoded.clone()) {
        joined.bodies.extend(chunk.bodies);
        joined.states.extend(chunk.states);
        joined.removed.extend(chunk.removed);
        joined.deferred.extend(chunk.deferred);
    }
    joined
}

/// What a client holds of a state: bodies as quantized on the wire.
fn as_received(state: &ReplicatedState) -> ReplicatedState {
    ReplicatedState {
        bodies: state
            .bodies
            .iter()
            .map(|body| dequantize_body(&quantize_body(body)))
            .collect(),
        states: state.states.clone(),
    }
}

#[test]
fn a_resting_body_is_listed_a_few_times_then_omitted() {
    let mut encoder = DeltaEncoder::default();
    let state = world(&[body("a", 0.0), body("b", 1.0)], &[]);
    let first = encode(&mut encoder, &state, &unlimited());
    assert!(
        first.full && first.bodies.len() == 2,
        "the first broadcast is full"
    );
    for _ in 0..LISTED_UNCHANGED_BROADCASTS {
        let listed = encode(&mut encoder, &state, &unlimited());
        assert!(!listed.full);
        assert_eq!(
            listed.body_names(),
            ["a", "b"],
            "still listed while the guard lasts"
        );
    }
    let listed = encode(&mut encoder, &state, &unlimited());
    assert!(
        !listed.full && listed.bodies.is_empty(),
        "resting bodies are omitted"
    );
    let moved = world(&[body("a", 0.5), body("b", 1.0)], &[]);
    let listed = encode(&mut encoder, &moved, &unlimited());
    assert_eq!(
        listed.body_names(),
        ["a"],
        "only the body that changed is listed"
    );
    assert!(
        listed.bodies[0].0.shape.is_none(),
        "the client knows its shape: not sent again"
    );
    for _ in 0..100 {
        assert!(
            !encode(&mut encoder, &moved, &unlimited()).full,
            "no periodic full state"
        );
    }
}

#[test]
fn every_broadcast_fits_the_budget_except_what_must_arrive() {
    let mut encoder = DeltaEncoder::default();
    let budget = 300;
    for tick in 0..200u64 {
        // Forty bodies that all move every tick.
        let bodies: Vec<BodyState> = (0..40)
            .map(|index| {
                body(
                    &format!("body_{index:02}"),
                    tick as f32 * 0.1 + index as f32,
                )
            })
            .collect();
        let encoded = encode(
            &mut encoder,
            &world(&bodies, &[]),
            &SendContext {
                budget,
                ..SendContext::default()
            },
        );
        if !encoded.full {
            assert!(
                encoded.bytes <= budget,
                "tick {tick}: {} bytes",
                encoded.bytes
            );
            assert!(!encoded.bodies.is_empty(), "always at least one");
            assert_eq!(encoded.bodies.len() + encoded.deferred.len(), 40);
        }
    }
}

#[test]
fn the_own_character_comes_first_then_near_before_far() {
    let mut encoder = DeltaEncoder::default();
    let positions: BTreeMap<String, Vec3> = [
        ("own", Vec3::new(500.0, 0.0, 0.0)),
        ("near", Vec3::new(2.0, 0.0, 0.0)),
        ("far", Vec3::new(90.0, 0.0, 0.0)),
    ]
    .into_iter()
    .map(|(name, at)| (name.to_string(), at))
    .collect();
    let one_body = PreparedBody::of(&body("near", 0.0)).size + 2;
    let context = SendContext {
        budget: one_body * 2,
        viewer: Some(Vec3::ZERO),
        must: ["own"].into_iter().collect(),
        positions: Some(&positions),
    };
    let state_at = |x: f32| world(&[body("own", x), body("near", x), body("far", x)], &[]);
    encode(&mut encoder, &state_at(0.0), &context);
    let listed = encode(&mut encoder, &state_at(1.0), &context);
    assert_eq!(
        listed.body_names(),
        ["near", "own"],
        "own (must) and the nearer one fit"
    );
    assert_eq!(listed.deferred, [name_tag("far")]);
}

#[test]
fn a_far_entity_that_never_fits_beside_near_ones_is_still_listed_regularly() {
    let mut encoder = DeltaEncoder::default();
    let positions: BTreeMap<String, Vec3> = (0..10)
        .map(|index| (format!("near_{index}"), Vec3::new(index as f32, 0.0, 0.0)))
        .chain([("far".to_string(), Vec3::new(200.0, 0.0, 0.0))])
        .collect();
    let one_body = PreparedBody::of(&body("near_0", 0.0)).size + 2;
    let context = SendContext {
        // Three bodies, plus the deferred tags of the others (part of the budget).
        budget: one_body * 3 + positions.len() * DEFERRED_TAG_BYTES,
        viewer: Some(Vec3::ZERO),
        must: BTreeSet::new(),
        positions: Some(&positions),
    };
    let mut last_listed: BTreeMap<String, u64> = BTreeMap::new();
    let mut longest_wait: BTreeMap<String, u64> = BTreeMap::new();
    for tick in 1..=400u64 {
        let bodies: Vec<BodyState> = positions
            .keys()
            .map(|name| body(name, tick as f32))
            .collect();
        let encoded = encode(&mut encoder, &world(&bodies, &[]), &context);
        for name in encoded.body_names() {
            let since = last_listed.insert(name.to_string(), tick).unwrap_or(0);
            let wait = longest_wait.entry(name.to_string()).or_default();
            *wait = (*wait).max(tick - since);
        }
    }
    for name in positions.keys() {
        let wait = longest_wait.get(name).copied().unwrap_or(u64::MAX);
        assert!(wait <= 80, "`{name}` waited {wait} broadcasts at most");
    }
    assert!(
        longest_wait["far"] > longest_wait["near_0"],
        "the far one waits longer: {longest_wait:?}"
    );
}

#[test]
fn private_values_arrive_every_time_they_change_whatever_the_budget() {
    let mut encoder = DeltaEncoder::default();
    let context = SendContext {
        budget: 0,
        must: ["bag"].into_iter().collect(),
        ..SendContext::default()
    };
    for tick in 0..50u8 {
        let state = world(
            &[
                body("other_a", f32::from(tick)),
                body("other_b", f32::from(tick)),
            ],
            &[item("bag", tick, 200)],
        );
        let encoded = encode(&mut encoder, &state, &context);
        assert!(
            encoded
                .states
                .iter()
                .any(|(value, _)| value.data[0] == tick),
            "tick {tick}: the bag's change is listed"
        );
    }
}

#[test]
fn a_held_back_entity_is_stale_on_the_client_until_listed_and_nothing_is_lost() {
    let mut encoder = DeltaEncoder::default();
    let mut assembler = StateAssembler::default();
    let one_body = PreparedBody::of(&body("a", 0.0)).size + 2;
    let context = SendContext {
        budget: one_body,
        ..SendContext::default()
    };
    let state = world(&[body("a", 0.0), body("b", 0.0)], &[]);
    let first = assembler
        .assemble(received(1, &encode(&mut encoder, &state, &context)))
        .unwrap();
    assert!(first.in_step && first.stale.is_empty());
    let moved = world(&[body("a", 1.0), body("b", 2.0)], &[]);
    let second = encode(&mut encoder, &moved, &context);
    assert_eq!(second.bodies.len(), 1, "one fits");
    let second = assembler.assemble(received(2, &second)).unwrap();
    assert_eq!(
        second.stale.len(),
        1,
        "the other one is older than the tick"
    );
    assert!(second.in_step, "held back is not out of step");
    let third = assembler
        .assemble(received(3, &encode(&mut encoder, &moved, &context)))
        .unwrap();
    assert!(third.in_step);
    assert_eq!(
        third.state.bodies,
        as_received(&moved).bodies,
        "the held-back change arrived one broadcast later"
    );
}

#[test]
fn removals_are_explicit_repeated_and_keep_the_roster_in_step() {
    let mut encoder = DeltaEncoder::default();
    let mut assembler = StateAssembler::default();
    let mut state = world(
        &[body("a", 0.0), body("b", 1.0)],
        &[item("a", 1, 4), item("b", 2, 4), item("c", 3, 4)],
    );
    for tick in 1..=6 {
        let whole = assembler
            .assemble(received(tick, &encode(&mut encoder, &state, &unlimited())))
            .unwrap();
        assert!(whole.in_step);
        assert_eq!(whole.state, as_received(&state));
    }
    // `b` goes (body and value) and `c` loses its value: no full state needed.
    state = world(&[body("a", 0.0)], &[item("a", 1, 4)]);
    let encoded = encode(&mut encoder, &state, &unlimited());
    assert!(!encoded.full, "a removal is not a full state any more");
    assert_eq!(
        encoded.removed,
        [
            RemovedKey::Entity("b".to_string()),
            RemovedKey::Entity("c".to_string())
        ]
    );
    let whole = assembler.assemble(received(7, &encoded)).unwrap();
    assert!(whole.in_step);
    assert_eq!(whole.state, as_received(&state));
    let mut repeats = 0;
    for _ in 0..10 {
        if !encode(&mut encoder, &state, &unlimited())
            .removed
            .is_empty()
        {
            repeats += 1;
        }
    }
    assert_eq!(
        repeats, LISTED_UNCHANGED_BROADCASTS,
        "repeated against loss, then dropped"
    );
}

#[test]
fn a_change_whose_every_copy_was_lost_puts_the_client_out_of_step_until_a_full_state() {
    let mut encoder = DeltaEncoder::default();
    let mut assembler = StateAssembler::default();
    let state = world(&[body("a", 0.0)], &[item("a", 1, 4)]);
    for tick in 1..=6 {
        assembler.assemble(received(tick, &encode(&mut encoder, &state, &unlimited())));
    }
    let changed = world(&[body("a", 0.0)], &[item("a", 9, 4)]);
    // The change and its guard copies are all lost.
    for _ in 0..=LISTED_UNCHANGED_BROADCASTS {
        encode(&mut encoder, &changed, &unlimited());
    }
    let whole = assembler
        .assemble(received(20, &encode(&mut encoder, &changed, &unlimited())))
        .unwrap();
    assert!(
        !whole.in_step,
        "the roster shows the client missed something"
    );
    encoder.request_full_state();
    let full = encode(&mut encoder, &changed, &unlimited());
    assert!(full.full);
    let whole = assembler.assemble(received(21, &full)).unwrap();
    assert!(whole.in_step);
    assert_eq!(whole.state, as_received(&changed));
}

#[test]
fn a_body_whose_shape_the_client_never_got_puts_it_out_of_step() {
    let mut encoder = DeltaEncoder::default();
    let mut assembler = StateAssembler::default();
    let state = world(&[body("a", 0.0)], &[]);
    assembler.assemble(received(1, &encode(&mut encoder, &state, &unlimited())));
    let with_b = world(&[body("a", 0.0), body("b", 0.0)], &[]);
    encode(&mut encoder, &with_b, &unlimited()); // lost: it carried b's shape
    let moved = world(&[body("a", 0.0), body("b", 1.0)], &[]);
    let whole = assembler
        .assemble(received(3, &encode(&mut encoder, &moved, &unlimited())))
        .unwrap();
    assert!(!whole.in_step);
    assert_eq!(
        whole.state.bodies.len(),
        1,
        "b cannot be built without its shape"
    );
}

#[test]
fn the_assembler_discards_old_states_and_deltas_before_a_full_state() {
    let mut encoder = DeltaEncoder::default();
    let mut assembler = StateAssembler::default();
    let state = world(&[body("a", 0.0)], &[]);
    let full = encode(&mut encoder, &state, &unlimited());
    let delta = encode(&mut encoder, &state, &unlimited());
    assert!(
        assembler.assemble(received(2, &delta)).is_none(),
        "no baseline yet"
    );
    assert!(assembler.assemble(received(3, &full)).is_some());
    assert!(
        assembler.assemble(received(3, &delta)).is_none(),
        "not newer"
    );
}

#[test]
fn chunks_keep_order_and_fit_one_datagram() {
    let state = world(
        &(0..9)
            .map(|index| body(&format!("body_{index}"), 0.0))
            .collect::<Vec<_>>(),
        &(0..40)
            .map(|index| item(&format!("entity_{index:02}"), 7, 100))
            .collect::<Vec<_>>(),
    );
    let encoded = encode(&mut DeltaEncoder::default(), &state, &unlimited());
    let chunks = split_into_chunks(encoded.clone());
    assert!(chunks.len() > 2);
    let mut assembler = StateAssembler::default();
    let whole = assembler.assemble(received(1, &encoded)).unwrap();
    assert_eq!(whole.state, as_received(&state));
    for chunk in &chunks {
        let bytes: usize = chunk.bodies.iter().map(encoded_len).sum::<usize>()
            + chunk.states.iter().map(encoded_len).sum::<usize>();
        assert!(
            bytes <= MAX_STATE_PAYLOAD_BYTES,
            "{bytes} bytes in one chunk"
        );
        assert!(chunk.bodies.len() <= MAX_BODIES_PER_STATE_MESSAGE);
    }
    assert_eq!(
        split_into_chunks(Encoded::default()),
        [StateChunk::default()],
        "at least one message"
    );
}
