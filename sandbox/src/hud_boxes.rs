//! A demo of HUD bars and maps (crawler phase 4): two hidden bars at the bottom center
//! (`demo_bar_a`, `demo_bar_b`) and a hidden map at the bottom right (`demo_map`). A script shows
//! them with `ui.show_widget` and fills them with `ui.set_fill`, `ui.map_rect`, `ui.map_marker`.
//! Checked by `scripts/verify/hud_boxes.cmds`.

use bevy::prelude::*;
use retreat_engine_api::{AppHudExt, HudAnchor, HudKind, HudWidget};

pub struct HudBoxesPlugin;

impl Plugin for HudBoxesPlugin {
    fn build(&self, app: &mut App) {
        let bar = HudKind::Bar {
            width: 320.0,
            height: 18.0,
        };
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
