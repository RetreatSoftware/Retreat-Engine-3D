// The C++ lists of the engine's gate list (`all.mjs`): what a C++ task adds to. In their own file so that
// adding a C++ verify script or simulation library is not a Rust input (`scripts/checks/rust_inputs.mjs`).

/** C++ verify scripts: `scripts/verify/<stem>.cmds` that the C++ sandbox passes, natively and in the browser. New ones are named `cpp_*` so the Rust `each` gate leaves them out; a ported Rust script (model_spawn, material_change) runs unchanged in both. */
export const CPP_VERIFY_SCRIPTS = ["cpp_snapshot", "cpp_render", "cpp_casts", "cpp_audio", "cpp_sound_events", "cpp_input", "cpp_cursor", "cursor", "cpp_ui_toolbar", "cpp_ui_menu", "cpp_ui_hud_boxes", "cpp_ui_hud_stack", "cpp_ui_theme", "cpp_ui_debug", "cpp_ui_item_grids", "cpp_ui_text_field", "cpp_ui_hide_all", "cpp_models", "model_spawn", "material_change", "sandbox_basic", "camera", "cpp_lighting", "cpp_physics_boxes", "cpp_stairs", "cpp_character", "cpp_combat", "cpp_rocket", "animation", "skinned_layers", "outfit", "prefab", "perf", "cpp_visuals", "disc_glow", "ground_rect", "hit_flash", "shader_stripes", "cpp_input_actions", "cpp_module_state", "cpp_motion", "cpp_pickups", "visuals", "records", "storage", "commands_smoke", "cpp_moods"];

/** C++ paths where a change can alter simulation bits: the release tests then run at low risk (`cppGates`). */
export const CPP_SIMULATION_MATH = ["engine/spikes/physics/**", "engine/retreat_engine_physics*/**", "engine/retreat_engine_math*/**", "engine/retreat_engine_nav*/**", "engine/coresdk.pin", "engine/CMakePresets.json", "engine/retreat_deps.cmake"];

/** C++ simulation code: it may not call libm (gate `cpp_libm`). A new simulation library is added here. */
export const CPP_SIMULATION_FOLDERS = ["engine/retreat_engine_physics", "engine/retreat_engine_physics_app", "engine/retreat_engine_nav"];
