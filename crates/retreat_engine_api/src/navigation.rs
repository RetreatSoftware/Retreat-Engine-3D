//! Navigation for AI (crawler plan CE4): paths on a grid made from the map's fixed boxes.
//!
//! A [`NavGrid`] covers a rectangle of floor (x and z) at one floor height, cut into square cells. A
//! cell is blocked when a fixed box stands in it: the box reaches above the floor by more than the
//! agent's step height and below the agent's head, and it touches the cell grown by the agent's
//! radius (so a path keeps the agent's body clear of walls). [`NavGrid::find_path`] is A* over the
//! eight neighbours (no cutting of blocked corners), shortened to the fewest straight legs that stay
//! on walkable cells. Everything is pure and deterministic (integer costs, ties by cell index), so a
//! server and a replay find the same path.
//!
//! [`nav_boxes_from_world`] collects the boxes of every fixed cuboid `PhysicsBody` of a world;
//! build a grid once per map (a module does it when it needs one) and keep it.
//!
//! Limits: one floor height per grid (no stairs or bridges), boxes only, no moving obstacles.

use bevy::math::ops;
use bevy::prelude::*;
use std::cmp::Reverse;
use std::collections::BinaryHeap;

use crate::{PhysicsBody, PhysicsBodyKind, PhysicsShape, RetiredEntity};

/// What a grid covers and for which agent (metres).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct NavGridSettings {
    /// Smallest x and z covered.
    pub min: Vec2,
    /// Largest x and z covered.
    pub max: Vec2,
    /// Side of one cell.
    pub cell: f32,
    /// Height of the floor the agents walk on.
    pub floor_y: f32,
    pub agent_radius: f32,
    pub agent_height: f32,
    /// Anything lower than this above the floor is walked over.
    pub step_height: f32,
}

impl NavGridSettings {
    /// What is wrong, naming the field.
    pub fn validate(&self) -> Result<(), String> {
        if !(self.min.is_finite() && self.max.is_finite() && self.min.cmplt(self.max).all()) {
            return Err("min must be below max on x and z".to_string());
        }
        for (field, value) in [("cell", self.cell), ("agent_height", self.agent_height)] {
            if !(value.is_finite() && value > 0.0) {
                return Err(format!("{field} must be more than 0, got {value}"));
            }
        }
        for (field, value) in [
            ("agent_radius", self.agent_radius),
            ("step_height", self.step_height),
        ] {
            if !(value.is_finite() && value >= 0.0) {
                return Err(format!("{field} must be 0 or more, got {value}"));
            }
        }
        if !self.floor_y.is_finite() {
            return Err("floor_y must be finite".to_string());
        }
        let cells = ((self.max - self.min) / self.cell).ceil();
        if cells.x * cells.y > MAX_NAV_CELLS as f32 {
            return Err(format!(
                "{} cells, more than {MAX_NAV_CELLS}; use larger cells or a smaller area",
                cells.x * cells.y
            ));
        }
        Ok(())
    }
}

/// Most cells one grid may have (memory and search time stay small).
pub const MAX_NAV_CELLS: usize = 262_144;

/// A walkability grid (see the module docs).
#[derive(Debug, Clone, PartialEq)]
pub struct NavGrid {
    pub settings: NavGridSettings,
    pub columns: u32,
    pub rows: u32,
    /// Row by row (z), then column (x).
    blocked: Vec<bool>,
}

/// Cost of a straight and a diagonal step (10 and 14: whole numbers, so every machine agrees).
const STRAIGHT_COST: u32 = 10;
const DIAGONAL_COST: u32 = 14;

impl NavGrid {
    /// A grid from axis-aligned boxes `(min corner, max corner)`. Panics on invalid settings (check
    /// them with [`NavGridSettings::validate`] first).
    pub fn from_boxes(settings: NavGridSettings, boxes: &[(Vec3, Vec3)]) -> NavGrid {
        if let Err(problem) = settings.validate() {
            panic!("invalid NavGridSettings: {problem}");
        }
        let size = ((settings.max - settings.min) / settings.cell).ceil();
        let (columns, rows) = (size.x as u32, size.y as u32);
        let mut grid = NavGrid {
            settings,
            columns,
            rows,
            blocked: vec![false; (columns * rows) as usize],
        };
        let low = settings.floor_y + settings.step_height;
        let high = settings.floor_y + settings.agent_height;
        for (min, max) in boxes {
            if max.y <= low || min.y >= high {
                continue;
            }
            let grow = Vec2::splat(settings.agent_radius);
            let from = min.xz() - grow;
            let to = max.xz() + grow;
            for row in 0..rows {
                for column in 0..columns {
                    let cell_min =
                        settings.min + Vec2::new(column as f32, row as f32) * settings.cell;
                    let cell_max = cell_min + Vec2::splat(settings.cell);
                    if cell_min.x < to.x
                        && from.x < cell_max.x
                        && cell_min.y < to.y
                        && from.y < cell_max.y
                    {
                        grid.blocked[(row * columns + column) as usize] = true;
                    }
                }
            }
        }
        grid
    }

    /// The cell `position` (any height) is in, if inside the grid.
    pub fn cell_of(&self, position: Vec3) -> Option<UVec2> {
        let local = (position.xz() - self.settings.min) / self.settings.cell;
        if !(local.x >= 0.0 && local.y >= 0.0) {
            return None;
        }
        let cell = UVec2::new(local.x as u32, local.y as u32);
        (cell.x < self.columns && cell.y < self.rows).then_some(cell)
    }

    /// The middle of a cell, at floor height.
    pub fn center(&self, cell: UVec2) -> Vec3 {
        let flat = self.settings.min + (cell.as_vec2() + 0.5) * self.settings.cell;
        Vec3::new(flat.x, self.settings.floor_y, flat.y)
    }

    pub fn is_walkable(&self, cell: UVec2) -> bool {
        cell.x < self.columns
            && cell.y < self.rows
            && !self.blocked[(cell.y * self.columns + cell.x) as usize]
    }

    /// Whether `position` is on a walkable cell.
    pub fn is_walkable_at(&self, position: Vec3) -> bool {
        self.cell_of(position)
            .is_some_and(|cell| self.is_walkable(cell))
    }

    /// Whether the straight line from `from` to `to` stays on walkable cells (sampled every quarter
    /// cell).
    pub fn line_is_clear(&self, from: Vec3, to: Vec3) -> bool {
        let flat = to.xz() - from.xz();
        let steps = (flat.length() / (self.settings.cell * 0.25))
            .ceil()
            .max(1.0) as u32;
        (0..=steps).all(|step| {
            let t = step as f32 / steps as f32;
            self.is_walkable_at(from + (to - from) * t)
        })
    }

    /// The points to walk through from `from` to `to` (floor height, the last one `to` on the
    /// floor), or `None` when either end is not on a walkable cell or no path exists. The first leg
    /// starts at `from`, which is not listed.
    pub fn find_path(&self, from: Vec3, to: Vec3) -> Option<Vec<Vec3>> {
        let start = self.cell_of(from).filter(|cell| self.is_walkable(*cell))?;
        let goal = self.cell_of(to).filter(|cell| self.is_walkable(*cell))?;
        let goal_point = Vec3::new(to.x, self.settings.floor_y, to.z);
        if start == goal {
            return Some(vec![goal_point]);
        }
        let cells = self.cells(self.search(start, goal)?);
        Some(self.shorten(from, cells, goal_point))
    }

    fn index(&self, cell: UVec2) -> usize {
        (cell.y * self.columns + cell.x) as usize
    }

    fn cell_at(&self, index: usize) -> UVec2 {
        UVec2::new(index as u32 % self.columns, index as u32 / self.columns)
    }

    fn heuristic(a: UVec2, b: UVec2) -> u32 {
        let dx = a.x.abs_diff(b.x);
        let dy = a.y.abs_diff(b.y);
        STRAIGHT_COST * dx.max(dy) + (DIAGONAL_COST - STRAIGHT_COST) * dx.min(dy)
    }

    /// A*: the cell indexes from `start` to `goal`, both included.
    fn search(&self, start: UVec2, goal: UVec2) -> Option<Vec<usize>> {
        let count = self.blocked.len();
        let mut cost = vec![u32::MAX; count];
        let mut came_from = vec![usize::MAX; count];
        let mut open = BinaryHeap::new();
        let start_index = self.index(start);
        let goal_index = self.index(goal);
        cost[start_index] = 0;
        open.push(Reverse((Self::heuristic(start, goal), start_index)));
        while let Some(Reverse((_, index))) = open.pop() {
            if index == goal_index {
                let mut path = vec![index];
                let mut at = index;
                while at != start_index {
                    at = came_from[at];
                    path.push(at);
                }
                path.reverse();
                return Some(path);
            }
            let cell = self.cell_at(index);
            for (dx, dy) in [
                (-1, -1),
                (0, -1),
                (1, -1),
                (-1, 0),
                (1, 0),
                (-1, 1),
                (0, 1),
                (1, 1),
            ] {
                let x = cell.x as i64 + dx;
                let y = cell.y as i64 + dy;
                if x < 0 || y < 0 || x >= self.columns as i64 || y >= self.rows as i64 {
                    continue;
                }
                let next = UVec2::new(x as u32, y as u32);
                if !self.is_walkable(next) {
                    continue;
                }
                let diagonal = dx != 0 && dy != 0;
                // No cutting a blocked corner.
                if diagonal
                    && (!self.is_walkable(UVec2::new(next.x, cell.y))
                        || !self.is_walkable(UVec2::new(cell.x, next.y)))
                {
                    continue;
                }
                let step = if diagonal {
                    DIAGONAL_COST
                } else {
                    STRAIGHT_COST
                };
                let next_index = self.index(next);
                let next_cost = cost[index] + step;
                if next_cost < cost[next_index] {
                    cost[next_index] = next_cost;
                    came_from[next_index] = index;
                    open.push(Reverse((
                        next_cost + Self::heuristic(next, goal),
                        next_index,
                    )));
                }
            }
        }
        None
    }

    fn cells(&self, path: Vec<usize>) -> Vec<Vec3> {
        path.into_iter()
            .map(|index| self.center(self.cell_at(index)))
            .collect()
    }

    /// Keeps only the corners a straight walk needs: from each point, the farthest later point in
    /// clear sight.
    fn shorten(&self, from: Vec3, mut points: Vec<Vec3>, goal: Vec3) -> Vec<Vec3> {
        if let Some(last) = points.last_mut() {
            *last = goal;
        }
        let mut result = Vec::new();
        let mut at = Vec3::new(from.x, self.settings.floor_y, from.z);
        let mut index = 0;
        while index < points.len() {
            let mut farthest = index;
            for later in (index..points.len()).rev() {
                if self.line_is_clear(at, points[later]) {
                    farthest = later;
                    break;
                }
            }
            result.push(points[farthest]);
            at = points[farthest];
            index = farthest + 1;
        }
        result
    }
}

/// The boxes `(min corner, max corner)` of every live fixed cuboid body of `world` (rotated boxes
/// count with the box around their corners), sorted by name. The input of [`NavGrid::from_boxes`].
pub fn nav_boxes_from_world(world: &mut World) -> Vec<(Vec3, Vec3)> {
    let mut bodies =
        world.query_filtered::<(&Name, &PhysicsBody, &Transform), Without<RetiredEntity>>();
    let mut found: Vec<(String, Vec3, Vec3)> = bodies
        .iter(world)
        .filter_map(|(name, body, transform)| {
            let PhysicsShape::Cuboid { half_extents } = body.shape else {
                return None;
            };
            if body.kind != PhysicsBodyKind::Fixed {
                return None;
            }
            let center = transform.translation + transform.rotation * body.shape_offset;
            let mut min = Vec3::splat(f32::MAX);
            let mut max = Vec3::splat(f32::MIN);
            for corner in 0..8 {
                let sign = Vec3::new(
                    if corner & 1 == 0 { -1.0 } else { 1.0 },
                    if corner & 2 == 0 { -1.0 } else { 1.0 },
                    if corner & 4 == 0 { -1.0 } else { 1.0 },
                );
                let point = center + transform.rotation * (half_extents * sign);
                min = min.min(point);
                max = max.max(point);
            }
            Some((name.as_str().to_string(), min, max))
        })
        .collect();
    found.sort_by(|a, b| a.0.cmp(&b.0));
    found.into_iter().map(|(_, min, max)| (min, max)).collect()
}

/// The horizontal distance a path walks from `from` through `points`.
pub fn path_length(from: Vec3, points: &[Vec3]) -> f32 {
    let mut at = from;
    let mut total = 0.0;
    for point in points {
        total += ops::sqrt((point.xz() - at.xz()).length_squared());
        at = *point;
    }
    total
}

#[cfg(test)]
mod tests {
    use super::*;

    fn settings() -> NavGridSettings {
        NavGridSettings {
            min: Vec2::new(0.0, 0.0),
            max: Vec2::new(20.0, 10.0),
            cell: 0.5,
            floor_y: 0.0,
            agent_radius: 0.4,
            agent_height: 1.6,
            step_height: 0.3,
        }
    }

    /// A wall across the middle (x 9..11) with a gap near z 9..10.
    fn wall() -> Vec<(Vec3, Vec3)> {
        vec![(Vec3::new(9.0, 0.0, 0.0), Vec3::new(11.0, 3.0, 8.0))]
    }

    #[test]
    fn a_path_goes_around_a_wall_and_stays_clear_of_it() {
        let grid = NavGrid::from_boxes(settings(), &wall());
        let from = Vec3::new(2.0, 0.0, 2.0);
        let to = Vec3::new(18.0, 0.0, 2.0);
        let path = grid.find_path(from, to).expect("a way through the gap");
        assert_eq!(*path.last().unwrap(), to);
        let mut at = from;
        for point in &path {
            assert!(grid.line_is_clear(at, *point), "leg {at} -> {point}");
            at = *point;
        }
        assert!(
            path.iter().any(|point| point.z > 8.0),
            "goes through the gap: {path:?}"
        );
        assert!(path.len() <= 4, "shortened to a few legs: {path:?}");
        assert!(path_length(from, &path) > 16.0);
    }

    #[test]
    fn low_boxes_are_walked_over_and_high_ones_under() {
        let boxes = vec![
            (Vec3::new(4.0, 0.0, 0.0), Vec3::new(5.0, 0.2, 10.0)),
            (Vec3::new(6.0, 2.0, 0.0), Vec3::new(7.0, 3.0, 10.0)),
        ];
        let grid = NavGrid::from_boxes(settings(), &boxes);
        let path = grid
            .find_path(Vec3::new(1.0, 0.0, 5.0), Vec3::new(18.0, 0.0, 5.0))
            .expect("straight");
        assert_eq!(path.len(), 1, "one straight leg: {path:?}");
    }

    #[test]
    fn no_path_when_closed_off_or_outside() {
        let closed = vec![(Vec3::new(9.0, 0.0, -1.0), Vec3::new(11.0, 3.0, 11.0))];
        let grid = NavGrid::from_boxes(settings(), &closed);
        assert_eq!(
            grid.find_path(Vec3::new(2.0, 0.0, 2.0), Vec3::new(18.0, 0.0, 2.0)),
            None
        );
        assert_eq!(
            grid.find_path(Vec3::new(-5.0, 0.0, 2.0), Vec3::new(2.0, 0.0, 2.0)),
            None
        );
        assert_eq!(
            grid.find_path(Vec3::new(2.0, 0.0, 2.0), Vec3::new(10.0, 0.0, 5.0)),
            None,
            "the goal is inside the wall"
        );
    }

    #[test]
    fn the_same_question_gets_the_same_path() {
        let grid = NavGrid::from_boxes(settings(), &wall());
        let ask = || grid.find_path(Vec3::new(2.0, 0.0, 5.0), Vec3::new(18.0, 0.0, 5.0));
        assert_eq!(ask(), ask());
    }

    #[test]
    fn bad_settings_are_named() {
        let mut bad = settings();
        bad.cell = 0.0;
        assert!(bad.validate().unwrap_err().contains("cell"));
        bad = settings();
        bad.max = Vec2::new(-1.0, 5.0);
        assert!(bad.validate().unwrap_err().contains("min"));
    }
}
