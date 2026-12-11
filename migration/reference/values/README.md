# Values from the frozen Rust engine

Rust commit: `a65adb6` (CoreSDK `c0baf38`). Produced by `cargo run -- <out>` of a throwaway Cargo project that
depends on `retreat_engine_api`, `retreat_engine` and `retreat_rng`; its source is in `dump_source/` (renamed so
nothing compiles it), with the engine's `Cargo.lock` versions.

Number format: floats in JSON are the shortest round-trip form of the value widened to f64; fields named
`*_bits` are f32 bit patterns in hex. Object keys in every `written_text` are sorted (serde_json without
`preserve_order`, in the engine and in the games).

| File | Proves | C++ task |
|---|---|---|
| `derived_streams.json` | `SimulationSeed::stream(stream, key)`: first 4 `next_u64` for many seeds, streams and keys | E2 |
| `save_documents.json` | Byte-exact save text (`encode_save`), including escapes and float formatting | E4 |
| `save_errors.json` | `decode_save` error messages, version and module-id errors, valid module ids | E4 |
| `record_documents.json` | Byte-exact server record text (`encode_record`) | E4, DC3 |
| `record_errors.json` | `decode_record` errors, valid segments and owner depth, conflict message | E4, DC3 |
| `record_journal.json` | Commit journal text and record folder layout (encoder copied from `platform/native_records.rs`) | E4 |
| `command_errors.json` | `CommandArgs::parse` for good and bad f32/f64/integer/bool inputs (Rust parse reasons), count errors, unknown command, command line splitting | E2 |
| `nav_grid.json` | `NavGrid`: walkable rows (`.`/`#`), 40 paths per grid with lengths and `line_is_clear`, settings errors | P6 |
| `quantization.json` | `quantize_vec3` / `quantize_rotation` and back, bit-exact in and out | N4 |
| `interest.json` | `InterestGrid::audience` for fixed entities and viewers | N4 |
| `tick_pacing.json` | `drain_time_scale`, `ClientPacing::on_report` sequences, `schedule_input` | N5 |
| `panel_layout.json` | `compute_panel_layout` over viewports, anchors, directions, counts | U1 |
| `panel_stacking.json` | `UiPanels::layouts` (stacking, hidden and debug panels), text field fit and submit line | U1, U2 |
| `grid_layout.json` | Item grid layout, item and tooltip rects, hit tests, free spot, fit, drop origin, view errors | U2 |
| `hud_layout.json` | `compute_hud_layout` blocks over viewports and occupied areas | U1 |

Not captured: wire messages and state deltas (the C++ wire format is new), physics results and `state.hash`
(our own physics re-records them), and rules private to the Rust crates that are only observable through the
game (their `.cmds` logs in `../scripts/` and `../network/` show them).
