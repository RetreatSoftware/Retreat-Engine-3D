//! How game code and modules ask a model to play animation clips, without naming Bevy's
//! animation types.
//!
//! Put an [`AnimationPlayback`] on the entity of a glTF model (the one `model.spawn` creates).
//! It lists the clips that should play right now, each with a weight, a speed and whether it
//! loops; the engine plays exactly that. One clip is a plain animation; two or more clips with
//! weights are a blend (a walk that fades into a run). A module changes what plays by editing
//! the list, it never touches Bevy's `AnimationPlayer` or `AnimationGraph`.
//!
//! Time is simulation time: the engine advances every clip by the fixed tick (and frozen
//! while a command script holds), so a script gets the same pose on the same tick on every
//! machine and can assert it (`assert.animation_time`). A module that runs its own clock (phase
//! sync between gaits, attacks scaled to a weapon) gives each clip its exact `time` instead.
//!
//! **Layers (bone masks).** A model may name bone masks in its [`AnimationSetup`] (`upper`: the
//! spine and everything above it). A clip with `mask: None` is the base: all base clips blend by
//! their weights (normalized, a crossfade). Clips with a mask form that mask's layer, applied over
//! everything below it in the order the masks are listed in the setup: the layer replaces the
//! bones of its mask by the sum of its clips' weights (at most 1), so an attack on `upper` at 1
//! fully replaces the walk's arms and spine while the legs keep walking. See
//! [`masked_layer_weight`].
//!
//! **Clips from another file.** A skinned body without animations can play the clips of a
//! separate glTF file (`AnimationSetup::clips_from`) whose node tree has the same names: each
//! clip drives the body's node at the same path of names from the scene's root.

use bevy::prelude::*;

/// Largest clip speed the engine accepts (1.0 is the speed the clip was made for).
pub const MAX_CLIP_SPEED: f32 = 4.0;

/// One clip of a model's current animation.
#[derive(Clone, Debug, PartialEq)]
pub struct ClipPlayback {
    /// The clip's name in the glTF file (`Walk`). `animation.list <model>` shows them.
    pub clip: String,
    /// How strongly the clip counts against the others, from 0 to 1. A single clip uses 1.
    pub weight: f32,
    /// Playback speed from 0 (frozen) to [`MAX_CLIP_SPEED`].
    pub speed: f32,
    /// Start again when it ends. A clip that does not loop is removed from the list at its
    /// end and the model keeps the last pose (unless it has a `time`, see below).
    pub looping: bool,
    /// The bone mask (named in the model's [`AnimationSetup`]) this clip plays on, or `None` for
    /// the whole body (the base).
    pub mask: Option<String>,
    /// The clip's time in seconds, set by the caller every time it changes the list: the engine
    /// shows exactly this time (wrapped for loops, held before the end for one-shots) and neither
    /// advances it nor removes a finished one-shot. `None`: the engine's own clock, from 0 when
    /// the clip joins the list, at `speed`.
    pub time: Option<f32>,
}

impl ClipPlayback {
    /// A clip that plays once at full weight and normal speed.
    pub fn once(clip: impl Into<String>) -> Self {
        Self {
            clip: clip.into(),
            weight: 1.0,
            speed: 1.0,
            looping: false,
            mask: None,
            time: None,
        }
    }

    /// A clip that loops at full weight and normal speed.
    pub fn looping(clip: impl Into<String>) -> Self {
        Self {
            looping: true,
            ..Self::once(clip)
        }
    }
}

/// The clips a model plays now. An empty list means the model holds its current pose.
/// A clip's own time starts when the clip first appears in the list and keeps running while it
/// stays there, so changing weights every tick (a blend driven by speed) never restarts it.
#[derive(Component, Clone, Debug, PartialEq, Default)]
pub struct AnimationPlayback {
    pub clips: Vec<ClipPlayback>,
}

impl AnimationPlayback {
    /// `Ok` when the list makes sense, otherwise a message saying what is wrong. Whether each
    /// clip exists in the model's file is checked by the engine, which knows the file.
    pub fn validate(&self) -> Result<(), String> {
        for (index, clip) in self.clips.iter().enumerate() {
            if clip.clip.trim().is_empty() {
                return Err("an animation clip name must not be empty".to_string());
            }
            if !(clip.weight.is_finite() && (0.0..=1.0).contains(&clip.weight)) {
                return Err(format!(
                    "weight of clip `{}` must be from 0 to 1, got {}",
                    clip.clip, clip.weight
                ));
            }
            if !(clip.speed.is_finite() && (0.0..=MAX_CLIP_SPEED).contains(&clip.speed)) {
                return Err(format!(
                    "speed of clip `{}` must be from 0 to {MAX_CLIP_SPEED}, got {}",
                    clip.clip, clip.speed
                ));
            }
            if clip
                .time
                .is_some_and(|time| !(time.is_finite() && time >= 0.0))
            {
                return Err(format!(
                    "time of clip `{}` must be 0 or more seconds, got {:?}",
                    clip.clip, clip.time
                ));
            }
            if clip
                .mask
                .as_ref()
                .is_some_and(|mask| mask.trim().is_empty())
            {
                return Err(format!(
                    "mask of clip `{}` must be a mask name or None, got an empty name",
                    clip.clip
                ));
            }
            if self.clips[..index]
                .iter()
                .any(|other| other.clip == clip.clip)
            {
                return Err(format!(
                    "clip `{}` is listed twice; list each clip once",
                    clip.clip
                ));
            }
        }
        Ok(())
    }
}

/// One named set of joints a layer may move (`upper`: `spine_01` and every joint above it).
#[derive(Clone, Debug, PartialEq, Default)]
pub struct BoneMask {
    /// The name clips use in [`ClipPlayback::mask`].
    pub name: String,
    /// The joints' node names as written in the glTF file (not the engine's `<model>/<node>`
    /// names).
    pub joints: Vec<String>,
}

/// How a model's animation is put together, read when its rig is built (changing it rebuilds the
/// rig). Put it on the model entity (`model.spawn`'s entity) or in
/// `CharacterVisual::animation`. The default plays the model file's own clips with no masks.
#[derive(Component, Clone, Debug, PartialEq, Default)]
pub struct AnimationSetup {
    /// A glTF file (path in the app's assets) whose clips the model plays instead of its own.
    /// Its node tree must use the model's node names; the engine animates the model's nodes by
    /// their path of names from the scene's root, and fails naming any node a clip moves that
    /// the model lacks.
    pub clips_from: Option<String>,
    /// The bone masks, bottom layer first: a mask listed later is applied over earlier ones.
    pub masks: Vec<BoneMask>,
}

impl AnimationSetup {
    /// `Ok` when the masks make sense: named once each, at most [`MAX_BONE_MASKS`], none empty.
    pub fn validate(&self) -> Result<(), String> {
        if self.masks.len() > MAX_BONE_MASKS {
            return Err(format!(
                "at most {MAX_BONE_MASKS} bone masks, got {}",
                self.masks.len()
            ));
        }
        for (index, mask) in self.masks.iter().enumerate() {
            if mask.name.trim().is_empty() {
                return Err(format!("bone mask {index} has no name"));
            }
            if mask.joints.is_empty() {
                return Err(format!("bone mask `{}` lists no joints", mask.name));
            }
            if self.masks[..index]
                .iter()
                .any(|other| other.name == mask.name)
            {
                return Err(format!("bone mask `{}` is listed twice", mask.name));
            }
        }
        Ok(())
    }

    /// The layer of a mask: 0 for `None` (the base), `n` for the n-th listed mask.
    pub fn layer_of(&self, mask: Option<&str>) -> Option<usize> {
        match mask {
            None => Some(0),
            Some(name) => self
                .masks
                .iter()
                .position(|mask| mask.name == name)
                .map(|index| index + 1),
        }
    }
}

/// Most bone masks one model may have (each needs one of Bevy's 64 mask groups).
pub const MAX_BONE_MASKS: usize = 8;

/// The share of a layer at full weight, so its blend stays finite (the rest, 1e-5, is the layers
/// below).
const FULL_LAYER_SHARE: f32 = 1.0 - 1.0e-5;

/// The weight the engine gives a masked clip so that its layer replaces `layer_weight` (the sum of
/// the layer's clip weights, at most 1) of what is below it, the clip getting `clip_weight /
/// layer_weight` of the layer. Below the layer there is one blended result of weight 1, and Bevy
/// averages by weight, so the layer's clips together weigh `share / (1 - share)`. Pure.
pub fn masked_layer_weight(clip_weight: f32, layer_weight: f32) -> f32 {
    if layer_weight <= 0.0 || clip_weight <= 0.0 {
        return 0.0;
    }
    let share = layer_weight.min(FULL_LAYER_SHARE);
    (clip_weight / layer_weight) * share / (1.0 - share)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_layer_at_weight_w_replaces_w_of_the_pose_below() {
        // Below: one result of weight 1. A layer of one clip at 0.25 weighs 1/3, so its share of
        // the average is 0.25.
        let weight = masked_layer_weight(0.25, 0.25);
        assert!((weight / (1.0 + weight) - 0.25).abs() < 1e-6);
        // Two clips of one layer split its share by their weights.
        let a = masked_layer_weight(0.3, 0.6);
        let b = masked_layer_weight(0.3, 0.6);
        assert!(((a + b) / (1.0 + a + b) - 0.6).abs() < 1e-6);
        assert!((a - b).abs() < 1e-9);
        // Full weight replaces nearly everything and stays finite.
        let full = masked_layer_weight(1.0, 1.0);
        assert!(full.is_finite() && full / (1.0 + full) > 0.9999);
        assert_eq!(masked_layer_weight(0.0, 1.0), 0.0);
        assert_eq!(masked_layer_weight(1.0, 0.0), 0.0);
    }

    #[test]
    fn setups_name_their_masks_once_and_find_layers() {
        let mask = |name: &str| BoneMask {
            name: name.to_string(),
            joints: vec!["spine".to_string()],
        };
        let setup = AnimationSetup {
            clips_from: None,
            masks: vec![mask("arms"), mask("upper")],
        };
        assert_eq!(setup.validate(), Ok(()));
        assert_eq!(setup.layer_of(None), Some(0));
        assert_eq!(setup.layer_of(Some("upper")), Some(2));
        assert_eq!(setup.layer_of(Some("legs")), None);
        let twice = AnimationSetup {
            clips_from: None,
            masks: vec![mask("arms"), mask("arms")],
        };
        assert!(twice.validate().unwrap_err().contains("listed twice"));
        let empty = AnimationSetup {
            clips_from: None,
            masks: vec![BoneMask {
                name: "arms".to_string(),
                joints: vec![],
            }],
        };
        assert!(empty.validate().unwrap_err().contains("lists no joints"));
    }

    #[test]
    fn explicit_times_must_be_finite_and_not_negative() {
        let mut clip = ClipPlayback::once("Walk");
        clip.time = Some(-1.0);
        let error = AnimationPlayback { clips: vec![clip] }
            .validate()
            .unwrap_err();
        assert!(error.contains("time of clip `Walk`"), "{error}");
    }

    #[test]
    fn constructors_set_looping_weight_and_speed() {
        let once = ClipPlayback::once("Walk");
        assert!(!once.looping);
        assert_eq!((once.weight, once.speed), (1.0, 1.0));
        let looping = ClipPlayback::looping("Walk");
        assert!(looping.looping);
        assert_eq!(looping.clip, "Walk");
    }

    #[test]
    fn a_valid_blend_passes() {
        let mut blend = AnimationPlayback::default();
        assert_eq!(
            blend.validate(),
            Ok(()),
            "an empty list is valid (hold the pose)"
        );
        blend.clips = vec![
            ClipPlayback {
                weight: 0.25,
                ..ClipPlayback::looping("Walk")
            },
            ClipPlayback {
                weight: 0.75,
                speed: 2.0,
                ..ClipPlayback::looping("Run")
            },
        ];
        assert_eq!(blend.validate(), Ok(()));
    }

    #[test]
    fn bad_weights_speeds_names_and_duplicates_are_rejected() {
        let check = |clips: Vec<ClipPlayback>| AnimationPlayback { clips }.validate().unwrap_err();
        let mut heavy = ClipPlayback::once("Walk");
        heavy.weight = 1.5;
        assert!(check(vec![heavy]).contains("weight of clip `Walk` must be from 0 to 1, got 1.5"));
        let mut fast = ClipPlayback::once("Walk");
        fast.speed = f32::NAN;
        assert!(check(vec![fast]).contains("speed of clip `Walk` must be from 0 to 4"));
        assert!(check(vec![ClipPlayback::once("  ")]).contains("must not be empty"));
        let twice = check(vec![
            ClipPlayback::once("Walk"),
            ClipPlayback::looping("Walk"),
        ]);
        assert!(twice.contains("clip `Walk` is listed twice"), "{twice}");
    }
}
