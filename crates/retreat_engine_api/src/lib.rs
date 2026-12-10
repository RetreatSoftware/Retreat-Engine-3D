//! Retreat engine contract: the only engine crate that gameplay modules depend on.
//!
//! Commands: every user-visible action is a command with a unique id (`area.verb`),
//! registered in [`CommandRegistry`] and run through [`run_command_line`]. Command
//! scripts, UI buttons, keys and the browser bridge all dispatch through that one function,
//! which is what makes every feature drivable by an agent.
//!
//! Randomness: anything a command script can observe draws from [`SimulationRng`].
//!
//! Input: named actions bound to keys in data ([`InputAction`], [`InputActions`]); a key press runs
//! the action's command, and [`InputActions::is_held`] serves continuous input.
//!
//! Analog input: [`AnalogInput`] (mouse look and axes per fixed tick) and [`CursorCapture`].
//!
//! Character motion: [`CharacterStepping`] climbs stairs and slopes, [`CharacterGround`] says what a
//! character stands on, [`PhysicsTeleport`] puts a body somewhere else.
//!
//! Lag compensation: [`NetViewTick`] and [`cast_ray_at`] judge a shot against what the shooter
//! saw.
//!
//! Swings: [`cast_arc_at`] sweeps balls across an arc at a lag-compensated tick.
//!
//! Navigation: [`NavGrid`] finds paths on a grid made from the fixed boxes ([`nav_boxes_from_world`]).
//!
//! Readouts: [`UiHud`] text lines and a crosshair that a module changes while the game runs.
//!
//! Looks (render only): [`EntityColor`], [`CharacterVisual`] and what it wears
//! ([`CharacterOutfit`]), [`SphereVisual`],
//! [`RenderSmoothing`], and one-shot [`VisualEffects`].
//!
//! Projectiles: [`spawn_predicted`] creates an entity on the shooter's client before the server
//! does, [`NetPose`] moves an entity without a body, [`Intangible`] switches collisions off.
//!
//! Camera: an entity with a [`GameCamera`] is a perspective camera; the engine maps it onto
//! Bevy's camera components, modules only edit the description.
//!
//! Audio: an entity with a [`SoundPlayback`] is a sound that plays; whether it is playing is
//! decided by simulation time, so scripts can assert it without hearing it.
//!
//! Animation: an entity with an [`AnimationPlayback`] plays the listed glTF clips (one clip, or a
//! weighted blend) on simulation time; the engine maps it onto Bevy's animation.
//!
//! Networking (what a module sees): [`NetCommandSender`], [`NetClientJoined`], [`NetClientLeft`],
//! [`NetAllowedCommands`], [`NetInputQueue`].
//!
//! Interest: [`NetInterestZone`], [`NetViewer`] and [`NetInterestRadius`] decide which entities
//! the server sends to which client; [`NetServerDriven`] entities are never predicted.
//!
//! Module state: a component that implements [`NetState`] and is registered with
//! [`AppNetStateExt::register_net_state`] is rolled back and replicated.
//!
//! Server records: [`RecordStore`] keeps versioned JSON documents per owner (account, character)
//! and module, with atomic multi-record writes; it exists only where the game is decided, never
//! on a network client.
//!
//! Saving: [`SaveStore`] keeps one versioned JSON document per module; the engine decides where
//! it lives (file, browser storage, memory).
//!
//! UI: [`UiPanel`] declares a panel of text fields ([`UiTextField`]) and buttons that run command
//! lines; its layout is the pure [`compute_panel_layout`]; [`UiTextFields`] holds what was typed.
//! [`UiGrids`] shows item grid windows (icons, drag and drop with rotation, scrolling, tooltips);
//! their layout is the pure [`compute_grid_layout`].
//!
//! Platform: [`PlatformLink`] is the platform adapter (FRAMEWORK.md §7): a game server declares item
//! types and reports granted items to the website through it, never touching balances.
//!
//! Physics: an entity with a [`PhysicsBody`] becomes a rigid body; the types name no physics
//! library, so modules do not depend on one. [`PhysicsVelocity`] reads a body's velocity,
//! [`cast_ray`] and [`cast_shape`] query the bodies, and systems that drive bodies run in
//! [`PhysicsControlSystems`].

mod analog_input;
mod animation_playback;
mod art_zones;
mod character_motion;
mod command_args;
mod command_error;
mod command_line;
mod command_registry;
mod game_camera;
mod input_actions;
mod intangible;
mod lag_compensation;
mod map_zones;
mod navigation;
mod net;
mod net_interest;
mod net_pose;
mod net_state;
mod physics_body;
mod physics_queries;
mod platform_link;
mod predicted_spawn;
mod record_store;
mod save_store;
mod simulation_rng;
mod sound_events;
mod sound_playback;
mod ui_art;
mod ui_grid;
mod ui_hud;
mod ui_panel;
mod ui_theme;
mod visual_effects;
mod visuals;

pub use analog_input::{AnalogInput, AppAxisExt, CursorCapture, InputAxis};
pub use animation_playback::{
    AnimationPlayback, AnimationSetup, BoneMask, ClipPlayback, MAX_BONE_MASKS, MAX_CLIP_SPEED,
    masked_layer_weight,
};
pub use art_zones::{ArtZone, ArtZoneSystems, RequiredArtZones, WantedArtZones};
pub use character_motion::{CharacterGround, CharacterStepping, PhysicsTeleport};
pub use command_args::CommandArgs;
pub use command_error::CommandError;
pub use command_line::{ParsedCommandLine, parse_command_line};
pub use command_registry::{
    AppCommandExt, CommandOutcome, CommandRegistry, CommandResult, run_command_line,
};
pub use game_camera::{
    CameraProjection, DEFAULT_FOV_DEGREES, GameCamera, MAX_FOV_DEGREES, MIN_FOV_DEGREES,
};
pub use input_actions::{
    AppInputExt, HELD_ONLY, INPUT_KEY_NAMES, InputAction, InputActionSystems, InputActions,
    InputKey, KEY_CAPTURE_LABEL, KEY_LABEL_PREFIX, KeyCapture, expand_key_labels,
    key_label_actions,
};
pub use intangible::Intangible;
pub use lag_compensation::{
    ArcCast, LagCaster, MAX_REWIND_TICKS, NetViewTick, arc_directions, cast_arc_at, cast_ray_at,
    cast_shape_at,
};
pub use map_zones::{ActiveMapZones, MapZone, MapZoneSystems};
pub use navigation::{MAX_NAV_CELLS, NavGrid, NavGridSettings, nav_boxes_from_world, path_length};
pub use net::{
    AcceptEveryone, AppNetExt, MAX_IDENTITY_TOKEN_BYTES, NetAllowedCommands, NetClientIdentity,
    NetClientJoined, NetClientLeft, NetClientRejoined, NetCommandSender, NetIdentity,
    NetIdentityCheck, NetIdentityDecision, NetIdentityRequest, NetInputQueue, NetLocalClient,
    NetPlayerIds, NetReplaying, Replicated, SyncedKind, add_net_contract,
};
pub use net_interest::{
    INTEREST_HYSTERESIS, NetInterestRadius, NetInterestZone, NetServerDriven, NetViewer,
    NetZoneWide, is_interesting,
};
pub use net_pose::NetPose;
pub use net_state::{
    AppNetStateExt, NetPrivateTo, NetState, NetStateRegistry, NetStateType, RemoveNetEntity,
    RetiredEntity, decode_net_state, encode_net_state,
};
pub use physics_body::{
    PhysicsBody, PhysicsBodyKind, PhysicsControlSystems, PhysicsShape, PhysicsVelocity,
    PhysicsVelocityChange, PhysicsVelocitySet, RemovePhysicsBody,
};
pub use physics_queries::{CastHit, PhysicsCaster, RayCast, ShapeCast, cast_ray, cast_shape};
pub use platform_link::{
    NoPlatform, PLATFORM_CALL_KINDS, PLATFORM_ERROR_NO_PLATFORM, PLATFORM_KIND_CONSUME_ITEM,
    PLATFORM_KIND_DECLARE_BOARDS, PLATFORM_KIND_DECLARE_ITEM_TYPES, PLATFORM_KIND_GRANT_ITEM,
    PLATFORM_KIND_LIST_ITEMS, PLATFORM_KIND_REPORT_SCORE, PlatformBackend, PlatformBoard,
    PlatformBoardOrder, PlatformBoardScope, PlatformCall, PlatformError, PlatformItemType,
    PlatformLink, PlatformReplied, PlatformReply, PlatformStats, RecordingPlatform,
    add_platform_contract,
};
pub use predicted_spawn::{
    NetInputTick, PREDICTION_REORDER_TICKS, PredictedSpawn, spawn_predicted,
};
pub use record_store::{
    MAX_OWNER_SEGMENTS, MAX_RECORD_SEGMENT_CHARS, MemoryRecordBackend, RECORD_FORMAT_VERSION,
    RecordBackend, RecordBatch, RecordChange, RecordCommitError, RecordError, RecordExpectation,
    RecordKey, RecordStore, SharedMemoryRecordBackend, StoredRecord, decode_record, encode_record,
    is_valid_record_owner, is_valid_record_segment,
};
pub use save_store::{
    MemorySaveBackend, SAVE_FORMAT_VERSION, SaveBackend, SaveError, SaveStore, SavedData,
    decode_save, encode_save, is_valid_module_id, serde_json,
};
pub use simulation_rng::{SimulationRng, SimulationSeed};
pub use sound_events::{
    DEFAULT_SOUND_REACH, SOUND_FULL_VOLUME_DISTANCE, SoundEvent, SoundEvents, SoundListener,
    SoundMix, SoundPosition, spatial_mix,
};
pub use sound_playback::{MAX_SOUND_VOLUME, SoundKind, SoundPlayback};
pub use ui_art::{UiArt, UiFrameArt};
pub use ui_grid::{
    GRID_CELL, GRID_FOOTER_HEIGHT, GRID_FOOTER_TEXT_SIZE, GRID_PADDING, GRID_SCROLLBAR_WIDTH,
    GRID_TITLE_HEIGHT, GRID_TITLE_TEXT_SIZE, GRID_WINDOW_GAP, GridLayout, GridWindowRect,
    MIN_GRID_CELL, TOOLTIP_LINE_HEIGHT, TOOLTIP_WIDTH, UI_FONT_ADVANCE, UiGridDrag, UiGridItem,
    UiGridShape, UiGridSlot, UiGridSystems, UiGridView, UiGrids, UiTooltipLine, cell_at,
    cells_rect, compute_grid_layout, compute_grid_layout_between, drawn_size, drop_command_line,
    drop_origin, first_free_spot, fits_at, item_at, item_rect, slot_at, tooltip_rect,
    ui_text_width,
};
pub use ui_hud::{
    AppHudExt, HUD_BADGE_GAP, HUD_LINE_HEIGHT, HUD_PANEL_PADDING, HUD_STACK_GAP, HUD_STACK_INSET,
    HUD_TEXT_WIDTH, HudAnchor, HudBlock, HudKind, HudMap, HudMapMarker, HudMapRect, HudOccupied,
    HudState, HudStyle, HudWidget, UiHud, bottom_area_height, compute_hud_layout,
    hud_occupied_by_panels, top_area_bottom,
};
pub use ui_panel::{
    AppUiExt, BUTTON_HEIGHT, ButtonRect, COLUMN_BUTTON_WIDTH, FieldRect, MIN_BUTTON_HEIGHT,
    PANEL_GAP, PANEL_MARGIN, PanelAnchor, PanelDirection, PanelLayout, PanelRect,
    ROW_MAX_BUTTON_WIDTH, TITLE_HEIGHT, UiButtonEntry, UiPanel, UiPanels, UiTextField,
    UiTextFields, compute_panel_layout, fit_text_field, text_field_submit_line, visible_entries,
};
pub use ui_theme::{
    UiButtonLook, UiFieldLook, UiFrameLook, UiGridLook, UiHudLook, UiLoadingLook, UiTheme,
    hud_panel_fill, item_tile_colors, tooltip_border,
};
pub use visual_effects::{EFFECT_MEMORY_TICKS, EffectTime, VisualEffect, VisualEffects};
pub use visuals::{
    AttachmentMount, BoxVisual, CharacterOutfit, CharacterVisual, CrystalVisual, DiscVisual,
    DrawnPose, DrawnPoseSystems, EntityColor, EntityColorFlat, GroundRectVisual,
    HIT_FLASH_RED_SECONDS, HIT_FLASH_WHITE_SECONDS, HideVisuals, HitFlash, HitFlashPhase,
    MaterialGlow, MaterialGlowFactor, RemoteInterpolation, RenderSmoothing, SphereVisual,
    VisualAttachment, VisualMotion,
};
