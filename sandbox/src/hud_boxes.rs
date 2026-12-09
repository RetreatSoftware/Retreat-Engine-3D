//! A demo of HUD bars and maps (crawler phase 4): two hidden bars at the bottom center
//! (`demo_bar_a`, `demo_bar_b`) and a hidden map at the bottom right (`demo_map`). A script shows
//! them with `ui.show_widget` and fills them with `ui.set_fill`, `ui.map_rect`, `ui.map_marker`.
//! Checked by `scripts/verify/hud_boxes.cmds`. And (2026-12-09) a hidden stack at the bottom left:
//! a level badge (`demo_stack_0_level`) beside three bars of the stack `demo_vitals`
//! (`demo_stack_1_xp`, `demo_stack_2_mana`, `demo_stack_3_health`, lowest first), checked by
//! `scripts/verify/hud_stack.cmds` and `ui_theme.cmds`.

use bevy::prelude::*;
use retreat_engine_api::{AppHudExt, HudAnchor, HudKind, HudWidget};

/// The demo stack's name.
const DEMO_STACK: &str = "demo_vitals";

pub struct HudBoxesPlugin;

impl Plugin for HudBoxesPlugin {
    fn build(&self, app: &mut App) {
        let bar = HudKind::Bar {
            width: 320.0,
            height: 18.0,
            stack: None,
        };
        let stacked = |height: f32| HudKind::Bar {
            width: 220.0,
            height,
            stack: Some(DEMO_STACK),
        };
        for (id, kind) in [
            (
                "demo_stack_0_level",
                HudKind::Badge {
                    size: 44.0,
                    stack: DEMO_STACK,
                },
            ),
            ("demo_stack_1_xp", stacked(5.0)),
            ("demo_stack_2_mana", stacked(9.0)),
            ("demo_stack_3_health", stacked(16.0)),
        ] {
            app.register_hud_widget(HudWidget {
                id,
                anchor: HudAnchor::BottomLeft,
                kind,
                visible: false,
            });
        }
        app.register_hud_widget(HudWidget {
            id: "demo_bar_a",
            anchor: HudAnchor::BottomCenter,
            kind: bar,
            visible: false,
        })
        .register_hud_widget(HudWidget {
            id: "demo_bar_b",
            anchor: HudAnchor::BottomCenter,
            kind: bar,
            visible: false,
        })
        .register_hud_widget(HudWidget {
            id: "demo_map",
            anchor: HudAnchor::BottomRight,
            kind: HudKind::Map { size: 200.0 },
            visible: false,
        });
    }
}
