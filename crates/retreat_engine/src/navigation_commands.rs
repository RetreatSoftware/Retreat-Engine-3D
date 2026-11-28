//! Commands for the contract's navigation grid and swing casts (crawler plan CE4, CE5), so an agent
//! can check a map's paths and a swing's reach from a script.
//!
//! - `nav.path <floor_y> <cell> <agent_radius> <from_x> <from_z> <to_x> <to_z>`: builds a grid
//!   from every fixed box of the world (covering all of them, a human-sized agent: height 1.8, step
//!   0.35) and logs `nav-path <points>`; fails when there is no path.
//! - `assert.nav_no_path` with the same arguments: fails when there is one.
//! - `assert.arc_hits <names|none> <ox> <oy> <oz> <fx> <fy> <fz> <arc_degrees> <reach> <radius>
//!   <rays>`: a level swing (about +Y) at the present touches exactly these bodies (comma
//!   separated, sorted, or `none`).

use bevy::prelude::*;
use retreat_engine_api::{
    AppCommandExt, ArcCast, CommandArgs, CommandOutcome, CommandResult, NavGrid, NavGridSettings,
    cast_arc_at, nav_boxes_from_world,
};

/// The agent `nav.path` plans for (a human).
const NAV_AGENT_HEIGHT: f32 = 1.8;
const NAV_STEP_HEIGHT: f32 = 0.35;

pub(crate) fn add_navigation_commands(app: &mut App) {
    app.register_command(
        "nav.path",
        "nav.path <floor_y> <cell> <agent_radius> <from_x> <from_z> <to_x> <to_z>",
        path_command,
    )
    .register_command(
        "assert.nav_no_path",
        "assert.nav_no_path <floor_y> <cell> <agent_radius> <from_x> <from_z> <to_x> <to_z>",
        no_path_command,
    )
    .register_command(
        "assert.arc_hits",
        "assert.arc_hits <names|none> <ox> <oy> <oz> <fx> <fy> <fz> <arc_degrees> <reach> <radius> <rays>",
        arc_hits_command,
    );
}

/// The grid and the two points of a `nav.*` line.
fn grid_question(
    world: &mut World,
    args: &CommandArgs,
) -> Result<(NavGrid, Vec3, Vec3), retreat_engine_api::CommandError> {
    args.expect_count(7)?;
    let floor_y: f32 = args.parse(0, "floor_y")?;
    let cell: f32 = args.parse(1, "cell")?;
    let agent_radius: f32 = args.parse(2, "agent_radius")?;
    let from = Vec3::new(args.parse(3, "from_x")?, floor_y, args.parse(4, "from_z")?);
    let to = Vec3::new(args.parse(5, "to_x")?, floor_y, args.parse(6, "to_z")?);
    let boxes = nav_boxes_from_world(world);
    if boxes.is_empty() {
        return Err(args.failure("the world has no fixed boxes to plan on"));
    }
    let (mut min, mut max) = (Vec2::splat(f32::MAX), Vec2::splat(f32::MIN));
    for (low, high) in &boxes {
        min = min.min(low.xz());
        max = max.max(high.xz());
    }
    let settings = NavGridSettings {
        min,
        max,
        cell,
        floor_y,
        agent_radius,
        agent_height: NAV_AGENT_HEIGHT,
        step_height: NAV_STEP_HEIGHT,
    };
    settings
        .validate()
        .map_err(|problem| args.failure(problem))?;
    Ok((NavGrid::from_boxes(settings, &boxes), from, to))
}

fn path_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    let (grid, from, to) = grid_question(world, args)?;
    let path = grid.find_path(from, to).ok_or_else(|| {
        args.failure(format!(
            "no path from {from} to {to} (an end may be inside a wall or outside the boxes)"
        ))
    })?;
    let points: Vec<String> = path
        .iter()
        .map(|point| format!("({:.2}, {:.2})", point.x, point.z))
        .collect();
    info!("nav-path {}", points.join(" "));
    Ok(CommandOutcome::Continue)
}

fn no_path_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    let (grid, from, to) = grid_question(world, args)?;
    if let Some(path) = grid.find_path(from, to) {
        return Err(args.failure(format!("expected no path, found {path:?}")));
    }
    Ok(CommandOutcome::Continue)
}

fn arc_hits_command(world: &mut World, args: &CommandArgs) -> CommandResult {
    args.expect_count(11)?;
    let expected: String = args.parse(0, "names")?;
    let number = |index: usize, what: &str| -> Result<f32, retreat_engine_api::CommandError> {
        args.parse(index, what)
    };
    let cast = ArcCast {
        origin: Vec3::new(number(1, "ox")?, number(2, "oy")?, number(3, "oz")?),
        forward: Vec3::new(number(4, "fx")?, number(5, "fy")?, number(6, "fz")?),
        up: Vec3::Y,
        arc_degrees: number(7, "arc_degrees")?,
        reach: number(8, "reach")?,
        radius: number(9, "radius")?,
        rays: args.parse(10, "rays")?,
        exclude: Vec::new(),
    };
    let hits: Vec<String> = cast_arc_at(world, &cast, 0.0)
        .into_iter()
        .map(|hit| hit.name)
        .collect();
    let actual = if hits.is_empty() {
        "none".to_string()
    } else {
        hits.join(",")
    };
    if actual != expected {
        return Err(args.failure(format!("the swing touched {actual}, expected {expected}")));
    }
    Ok(CommandOutcome::Continue)
}
