//! Frame art of a UI theme: images a game draws over the engine's flat frames (carved corners,
//! metal rims, rivets, recessed item cells), decided 2026-12-09 for Dungeon-Crawler's polish pass
//! ("looks too basic"): colors, borders and gradients alone could not show material or depth.
//!
//! Each [`UiFrameArt`] is one PNG drawn as a **9-slice** over the node's fill and under its
//! content: the four corners keep their size, the four sides stretch along their edge, the middle
//! stretches over the rest (usually transparent, so the theme's fill or gradient shows). Bevy draws
//! a corner at its image pixel size unless the node is smaller than the whole image, when every
//! slice shrinks, so an image must not be bigger than the smallest node it frames (a 24 px high
//! button image for 25 px rows). `slice` 0 stretches the whole image (a bar's shading).
//!
//! Every field is `None` in [`UiArt::default`], which draws exactly what the engine drew before
//! (no image is loaded or added). Snapshots wait until the art is loaded, like the theme's fonts.
//!
//! Not framed by art: text fields (the editable text lives on the field's own node, and an image
//! there would take over its measured size).

/// One 9-slice image (see the module docs).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct UiFrameArt {
    /// A `.png` asset path inside the game's assets folder (`ui/window.png`).
    pub image: &'static str,
    /// Image pixels at each edge that form the corners and sides; 0 stretches the whole image.
    pub slice: f32,
}

impl UiFrameArt {
    pub const fn new(image: &'static str, slice: f32) -> Self {
        Self { image, slice }
    }
}

/// Which UI parts a theme draws art on (`None`: the theme's colors only).
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct UiArt {
    /// Behind a centered menu, over `UiTheme::menu`.
    pub menu: Option<UiFrameArt>,
    /// The title band of a centered menu and the plaque under a corner panel's title.
    pub header: Option<UiFrameArt>,
    /// Item windows, over `UiTheme::window`.
    pub window: Option<UiFrameArt>,
    /// Item tooltips, over `UiTheme::tooltip`. Keep its outer pixel transparent: the tooltip's
    /// border (an item's rarity color, `tooltip_border`) is drawn under the art.
    pub tooltip: Option<UiFrameArt>,
    /// Panel buttons in each state (a missing hovered or pressed image keeps the normal one).
    pub button: Option<UiFrameArt>,
    pub button_hovered: Option<UiFrameArt>,
    pub button_pressed: Option<UiFrameArt>,
    /// Each cell of a `Cells` item window (bag, chest).
    pub cell: Option<UiFrameArt>,
    /// Each slot of a `Slots` item window (equipment).
    pub slot: Option<UiFrameArt>,
    /// HUD text panels (a module's readout on a panel color).
    pub hud_panel: Option<UiFrameArt>,
    /// The frame around a stack of HUD bars.
    pub stack: Option<UiFrameArt>,
    /// Over a bar's filled part, multiplied by the bar's color (light top, dark bottom: a grey
    /// image shades every bar the same way).
    pub bar_fill: Option<UiFrameArt>,
    /// The badge's square, turned 45 degrees with it.
    pub badge: Option<UiFrameArt>,
    /// Over a HUD map, above its rectangles and markers (a frame with a transparent middle).
    pub map: Option<UiFrameArt>,
}

impl UiArt {
    /// Every part with its name (for messages) and art.
    pub fn parts(&self) -> [(&'static str, Option<UiFrameArt>); 14] {
        [
            ("menu", self.menu),
            ("header", self.header),
            ("window", self.window),
            ("tooltip", self.tooltip),
            ("button", self.button),
            ("button_hovered", self.button_hovered),
            ("button_pressed", self.button_pressed),
            ("cell", self.cell),
            ("slot", self.slot),
            ("hud_panel", self.hud_panel),
            ("stack", self.stack),
            ("bar_fill", self.bar_fill),
            ("badge", self.badge),
            ("map", self.map),
        ]
    }

    /// The image paths to load, in part order, without repeats.
    pub fn image_paths(&self) -> Vec<&'static str> {
        let mut paths: Vec<&'static str> = Vec::new();
        for (_, art) in self.parts() {
            if let Some(art) = art
                && !paths.contains(&art.image)
            {
                paths.push(art.image);
            }
        }
        paths
    }

    /// Problems that would draw broken art (not a `.png` path inside the assets, a slice that is
    /// negative or not a number), each naming the part. Empty when valid.
    pub fn problems(&self) -> Vec<String> {
        let mut problems = Vec::new();
        for (part, art) in self.parts() {
            let Some(art) = art else {
                continue;
            };
            let lower = art.image.to_ascii_lowercase();
            if !lower.ends_with(".png") || art.image.contains("..") || art.image.is_empty() {
                problems.push(format!(
                    "UiTheme::art.{part} image `{}` must be a .png path inside the assets folder \
                     (e.g. `ui/window.png`)",
                    art.image
                ));
            }
            if !(art.slice.is_finite() && art.slice >= 0.0) {
                problems.push(format!(
                    "UiTheme::art.{part} slice must be 0 or more, got {}",
                    art.slice
                ));
            }
        }
        problems
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_default_art_draws_nothing_and_loads_nothing() {
        let art = UiArt::default();
        assert!(art.parts().iter().all(|(_, art)| art.is_none()));
        assert!(art.image_paths().is_empty());
        assert!(art.problems().is_empty());
    }

    #[test]
    fn image_paths_are_listed_once_in_part_order() {
        let art = UiArt {
            window: Some(UiFrameArt::new("ui/frame.png", 12.0)),
            menu: Some(UiFrameArt::new("ui/frame.png", 12.0)),
            cell: Some(UiFrameArt::new("ui/cell.png", 4.0)),
            ..default_art()
        };
        assert_eq!(art.image_paths(), vec!["ui/frame.png", "ui/cell.png"]);
    }

    #[test]
    fn a_bad_path_or_slice_is_named_by_its_part() {
        let art = UiArt {
            button: Some(UiFrameArt::new("ui/button.jpg", 4.0)),
            badge: Some(UiFrameArt::new("../badge.png", 4.0)),
            stack: Some(UiFrameArt::new("ui/stack.png", -1.0)),
            bar_fill: Some(UiFrameArt::new("ui/bar.png", f32::NAN)),
            map: Some(UiFrameArt::new("ui/map.png", 0.0)),
            ..default_art()
        };
        let problems = art.problems();
        assert_eq!(problems.len(), 4, "{problems:?}");
        assert!(problems[0].contains("art.button") && problems[0].contains(".png"));
        assert!(problems[1].contains("art.stack") && problems[1].contains("0 or more"));
        assert!(problems[2].contains("art.bar_fill"));
        assert!(problems[3].contains("art.badge") && problems[3].contains("inside"));
    }

    fn default_art() -> UiArt {
        UiArt::default()
    }
}
