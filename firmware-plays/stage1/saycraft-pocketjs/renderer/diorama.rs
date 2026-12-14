// SPDX-License-Identifier: Apache-2.0
//! Original badge scenes backed by PocketJS' Diorama physics and image layers.

use alloc::{boxed::Box, vec::Vec};
use pocket_diorama::Diorama;
use pocket_spec::{NodeType, PosType, ROOT_ID, physics as ph, prop, psm};
use pocketjs_core::Ui;

const PLATE_SIDE: usize = 256;
const PLATE_BYTES: usize = PLATE_SIDE * PLATE_SIDE * 2;
const NET_WIDTH: usize = 512;
const NET_HEIGHT: usize = 32;
const NET_BYTES: usize = NET_WIDTH * NET_HEIGHT * 4;
const BALL_SIDE: u32 = 32;
const BALL_OFFSET: usize = 3 * PLATE_BYTES + NET_BYTES;
const NEAR_OFFSET: usize = BALL_OFFSET + BALL_SIDE as usize * BALL_SIDE as usize * 4;
const SWING_FRAMES: usize = 4;
const NEAR_WIDTH: usize = 128;
const NEAR_HEIGHT: usize = 64;
const NEAR_FRAME_BYTES: usize = NEAR_WIDTH * NEAR_HEIGHT * 4;
const FAR_OFFSET: usize = NEAR_OFFSET + SWING_FRAMES * NEAR_FRAME_BYTES;
const FAR_SIDE: usize = 64;
const PINBALL_ART: usize = FAR_OFFSET + FAR_SIDE * FAR_SIDE * 4;
const FLIP_WIDTH: usize = 128;
const FLIP_HEIGHT: usize = 64;
const FLIP_FRAMES: usize = 3;
const FLIP_BYTES: usize = FLIP_WIDTH * FLIP_HEIGHT * 4;
const FLIP_PULSE_MS: u32 = 80;
const PINBALL_BALL_ART: usize = PINBALL_ART + 2 * FLIP_FRAMES * FLIP_BYTES;
const MAZE_ART: usize = PINBALL_BALL_ART + BALL_SIDE as usize * BALL_SIDE as usize * 4;
const MAZE_TEXTURES: [(usize, usize); 5] = [(64, 16), (16, 64), (16, 16), (32, 32), (32, 32)];
const MAZE_PIXEL_BYTES: usize = (2 * 64 * 16 + 16 * 16 + 2 * 32 * 32) * 2;
const MAZE_ORIGIN: f64 = 15.5;
const MAZE_TILE: f64 = 47.0;
const MAZE_RADIUS: f64 = 9.5;
const PINBALL_RADIUS: f64 = 9.5;
const TABLE_LEFT: f64 = 66.0;
const TABLE_RIGHT: f64 = 414.0;
const APRON_Y: f64 = 398.0;
const DRAIN_LIP_Y: f64 = 443.0;
const DRAIN_LEFT: f64 = 196.0;
const DRAIN_RIGHT: f64 = 270.0;
const DRAIN_EXIT_Y: f64 = 461.0;
const SAUCER_X: f64 = 166.0;
const SAUCER_Y: f64 = 254.0;
const SAUCER_HOLD_MS: u32 = 700;
const SCREEN_SIDE: f64 = 360.0;
const TENNIS_SCALE: f64 = SCREEN_SIDE / 466.0;
const TENNIS_START_Y: f64 = 290.0;
const TENNIS_FAR_Y: f64 = 143.0;
const PINBALL_GRAVITY: f64 = 480.0;
const PINBALL_HZ: u32 = 40;
#[cfg(not(target_arch = "xtensa"))]
const ASSETS: &[u8; MAZE_ART + MAZE_PIXEL_BYTES] = include_bytes!("boards.bin");

#[cfg(target_arch = "xtensa")]
fn unpack_artwork() -> Option<Vec<u8>> {
    unsafe extern "C" {
        fn saycraft_pocket_inflate(input: *const u8, in_len: usize, output: *mut u8, out_len: usize) -> bool;
    }
    const PACKED: &[u8] = include_bytes!("boards.zlib");
    const SIZE: usize = MAZE_ART + MAZE_PIXEL_BYTES;
    let mut pixels = Vec::new();
    pixels.try_reserve_exact(SIZE).ok()?;
    pixels.resize(SIZE, 0);
    let valid = unsafe {
        saycraft_pocket_inflate(PACKED.as_ptr(), PACKED.len(), pixels.as_mut_ptr(), pixels.len())
    };
    valid.then_some(pixels)
}

const MAZE: [&[u8; 7]; 7] = [
    b"#######", b"#S#   #", b"# # # #", b"#   # #", b"### # #", b"#   #E#", b"#######",
];

fn table_coord(source: f64) -> f64 {
    source * SCREEN_SIDE / 466.0
}

pub(crate) fn box_node(ui: &mut Ui, kind: NodeType, x: f64, y: f64, w: f64, h: f64) -> i32 {
    let id = ui.create_node(kind as u8);
    for (key, value) in [
        (prop::POS_TYPE, PosType::Absolute as u8 as f64),
        (prop::INSET_L, x),
        (prop::INSET_T, y),
        (prop::WIDTH, w),
        (prop::HEIGHT, h),
    ] {
        ui.set_prop(id, key, value);
    }
    ui.insert_before(ROOT_ID, id, 0);
    id
}

pub(crate) fn sprite(ui: &mut Ui, texture: i32, x: f64, y: f64, w: f64, h: f64) -> i32 {
    let id = box_node(ui, NodeType::Image, x, y, w, h);
    ui.set_image(id, texture);
    id
}

fn create(ui: &mut Ui, kind: u32, pairs: &[(u32, f64)]) -> i32 {
    let parameters: Vec<f64> = pairs
        .iter()
        .flat_map(|&(key, value)| [f64::from(key), value])
        .collect();
    ui.physics_create(kind, &parameters)
}

fn command(ui: &mut Ui, handle: i32, command: u32, args: &[f64]) {
    let mut record = [0.0; 8];
    record[0] = f64::from(handle);
    record[1] = f64::from(command);
    record[2] = args.len() as f64;
    record[3..3 + args.len()].copy_from_slice(args);
    ui.physics_apply(&record[..3 + args.len()]);
}

fn wall(ui: &mut Ui, world: i32, x: f64, y: f64, w: f64, h: f64) {
    create(
        ui,
        ph::KIND_COLLIDER,
        &[
            (ph::KEY_WORLD, f64::from(world)),
            (ph::KEY_SHAPE, f64::from(ph::SHAPE_BOX)),
            (ph::KEY_X, x),
            (ph::KEY_Y, y),
            (ph::KEY_HALF_WIDTH, w / 2.0),
            (ph::KEY_HALF_HEIGHT, h / 2.0),
        ],
    );
}

struct Maze {
    goal: i32,
    hole: i32,
}

impl Maze {
    fn new(ui: &mut Ui, world: i32, assets: &[u8]) -> Option<Self> {
        let mut offset = MAZE_ART;
        let mut textures = [0; MAZE_TEXTURES.len()];
        for ((width, height), texture) in MAZE_TEXTURES.into_iter().zip(&mut textures) {
            let end = offset + width * height * 2;
            *texture = ui.upload_texture(&assets[offset..end], width as u32, height as u32, psm::PSM_4444);
            offset = end;
        }
        let [horizontal, vertical, post, goal_tile, hole_tile] = textures;
        if textures.iter().any(|&texture| texture < 0) {
            return None;
        }
        let mut posts = [[false; 8]; 8];
        let mut goal = 0;
        let mut hole = 0;
        for row in 1..MAZE.len() - 1 {
            for col in 1..MAZE[row].len() - 1 {
                let tile = MAZE[row][col];
                if tile == b'#' {
                    continue;
                }
                let x = MAZE_ORIGIN + col as f64 * MAZE_TILE;
                let y = MAZE_ORIGIN + row as f64 * MAZE_TILE;
                for (neighbor, edge, texture, vertical) in [
                    (MAZE[row - 1][col], (col, row), horizontal, false),
                    (MAZE[row + 1][col], (col, row + 1), horizontal, false),
                    (MAZE[row][col - 1], (col, row), vertical, true),
                    (MAZE[row][col + 1], (col + 1, row), vertical, true),
                ] {
                    if neighbor != b'#' {
                        continue;
                    }
                    let (gx, gy) = edge;
                    let left = MAZE_ORIGIN + gx as f64 * MAZE_TILE;
                    let top = MAZE_ORIGIN + gy as f64 * MAZE_TILE;
                    let (x, y, w, h) = if vertical {
                        posts[gy + 1][gx] = true;
                        (left - 4.0, top, 8.0, MAZE_TILE)
                    } else {
                        posts[gy][gx + 1] = true;
                        (left, top - 4.0, MAZE_TILE, 8.0)
                    };
                    posts[gy][gx] = true;
                    sprite(ui, texture, x, y, w, h);
                    wall(ui, world, x + w / 2.0, y + h / 2.0, w, h);
                }
                let center = [x + MAZE_TILE / 2.0, y + MAZE_TILE / 2.0];
                if tile == b'E' {
                    sprite(ui, goal_tile, center[0] - 12.0, center[1] - 12.0, 24.0, 24.0);
                    goal = Self::zone(ui, world, center, 10.0);
                } else if (row, col) == (5, 1) {
                    sprite(ui, hole_tile, center[0] - 10.0, center[1] - 10.0, 20.0, 20.0);
                    hole = Self::zone(ui, world, center, 6.0);
                }
            }
        }
        for (row, cells) in posts.iter().enumerate() {
            for (col, &used) in cells.iter().enumerate() {
                if used {
                    sprite(ui, post, MAZE_ORIGIN + col as f64 * MAZE_TILE - 5.0,
                           MAZE_ORIGIN + row as f64 * MAZE_TILE - 5.0, 10.0, 10.0);
                }
            }
        }
        (goal != 0 && hole != 0).then_some(Self { goal, hole })
    }

    fn zone(ui: &mut Ui, world: i32, center: [f64; 2], radius: f64) -> i32 {
        create(ui, ph::KIND_ZONE, &[
            (ph::KEY_WORLD, world.into()), (ph::KEY_SHAPE, ph::SHAPE_CIRCLE.into()),
            (ph::KEY_X, center[0]), (ph::KEY_Y, center[1]), (ph::KEY_RADIUS, radius),
        ])
    }
}

struct Flipper {
    body: i32,
    image: i32,
    frames: [i32; FLIP_FRAMES],
    rest: f64,
    raised: f64,
    shown: usize,
}

impl Flipper {
    fn new(ui: &mut Ui, world: i32, assets: &[u8], side: usize) -> Option<Self> {
        let (x, anchor, rest, raised) = if side == 0 {
            (165.0, 24.0, 26.0, -24.0)
        } else {
            (285.0, 104.0, 154.0, 204.0)
        };
        let body = create(
            ui,
            ph::KIND_BODY,
            &[
                (ph::KEY_WORLD, world.into()),
                (ph::KEY_X, table_coord(x)),
                (ph::KEY_Y, table_coord(400.0)),
                (ph::KEY_SHAPE, ph::SHAPE_BOX.into()),
                (ph::KEY_HALF_WIDTH, table_coord(23.0)),
                (ph::KEY_HALF_HEIGHT, table_coord(6.5)),
                (ph::KEY_SHAPE_X, table_coord(23.0)),
                (ph::KEY_CORNER, table_coord(6.5)),
                (ph::KEY_DRIVE, ph::DRIVE_TURN.into()),
                (ph::KEY_DRIVE_REST, rest),
                (ph::KEY_DRIVE_ACTIVE, raised),
                (ph::KEY_RESTITUTION, 0.52),
                (ph::KEY_BOUNCE_SPEED, 8.0),
                (ph::KEY_DRIVE_SPEED, 1500.0),
                (ph::KEY_DRIVE_RETURN, 900.0),
                (ph::KEY_DRIVE_BUTTONS, (1_u32 << side).into()),
            ],
        );
        let mut frames = [0; FLIP_FRAMES];
        for (index, frame) in frames.iter_mut().enumerate() {
            let offset = PINBALL_ART + (side * FLIP_FRAMES + index) * FLIP_BYTES;
            *frame = ui.upload_texture(
                &assets[offset..offset + FLIP_BYTES],
                FLIP_WIDTH as u32,
                FLIP_HEIGHT as u32,
                psm::PSM_8888,
            );
        }
        if body == 0 || frames.iter().any(|&frame| frame < 0) {
            return None;
        }
        let left = table_coord(x - anchor);
        let top = table_coord(400.0 - 28.0);
        let width = table_coord(FLIP_WIDTH as f64);
        let height = table_coord(FLIP_HEIGHT as f64);
        let image = sprite(ui, frames[0], left, top, width, height);
        Some(Self { body, image, frames, rest, raised, shown: 0 })
    }

    fn update(&mut self, ui: &mut Ui) {
        let angle = ui.physics_query(ph::QUERY_ANGLE, self.body, 0.0, 0.0, 0.0, 0.0);
        let moved = (angle - self.rest) / (self.raised - self.rest);
        let index = (moved.clamp(0.0, 1.0) * (FLIP_FRAMES - 1) as f64 + 0.5) as usize;
        if self.shown != index {
            self.shown = index;
            ui.set_image(self.image, self.frames[index]);
        }
    }
}

struct Pinball {
    flippers: [Flipper; 2],
    saucer: i32,
    eject_at: Option<u32>,
    pressed_side: usize,
    pulse_until: u32,
    ball_pixel: [i16; 2],
}

impl Pinball {
    fn new(ui: &mut Ui, world: i32, assets: &[u8], start: [f64; 2]) -> Option<Self> {
        // The side walls continue into a funnel with one central exit.
        let mut rail = alloc::vec![
            ph::KEY_WORLD as f64, world.into(),
            ph::KEY_SHAPE as f64, ph::SHAPE_CHAIN.into(),
            ph::KEY_PAD as f64, table_coord(4.0),
            ph::KEY_RESTITUTION as f64, 0.58,
            ph::KEY_FRICTION as f64, 0.12,
        ];
        for (x, y) in [
            (DRAIN_LEFT, 469.0), (DRAIN_LEFT, DRAIN_LIP_Y), (TABLE_LEFT, APRON_Y),
            (TABLE_LEFT, 190.0), (80.0, 134.0), (117.0, 85.0),
            (174.0, 54.0), (240.0, 40.0), (306.0, 54.0), (363.0, 85.0),
            (400.0, 134.0), (TABLE_RIGHT, 190.0), (TABLE_RIGHT, APRON_Y),
            (DRAIN_RIGHT, DRAIN_LIP_Y), (DRAIN_RIGHT, 469.0),
        ] {
            rail.extend([ph::KEY_POINT_X.into(), table_coord(x), ph::KEY_POINT_Y.into(), table_coord(y)]);
        }
        if ui.physics_create(ph::KIND_COLLIDER, &rail) == 0 {
            return None;
        }
        // The right-hand shooter lane meets the outer arch above the inner rail.
        let lane = create(
            ui,
            ph::KIND_COLLIDER,
            &[
                (ph::KEY_WORLD, world.into()),
                (ph::KEY_SHAPE, ph::SHAPE_CHAIN.into()),
                (ph::KEY_POINT_X, table_coord(382.0)),
                (ph::KEY_POINT_Y, table_coord(168.0)),
                (ph::KEY_POINT_X, table_coord(382.0)),
                (ph::KEY_POINT_Y, table_coord(425.0)),
                (ph::KEY_PAD, table_coord(2.0)),
                (ph::KEY_RESTITUTION, 0.5),
            ],
        );
        if lane == 0 {
            return None;
        }
        for (x, y) in [(198.0, 140.0), (282.0, 140.0), (240.0, 190.0)] {
            create(
                ui,
                ph::KIND_COLLIDER,
                &[
                    (ph::KEY_WORLD, world.into()),
                    (ph::KEY_SHAPE, ph::SHAPE_CIRCLE.into()),
                    (ph::KEY_X, table_coord(x)),
                    (ph::KEY_Y, table_coord(y)),
                    (ph::KEY_RADIUS, table_coord(15.0)),
                    (ph::KEY_RESTITUTION, 0.68),
                    (ph::KEY_KICK, 360.0),
                    (ph::KEY_KICK_SPEED, 24.0),
                    (ph::KEY_KICK_COOLDOWN, 0.13),
                ],
            );
        }
        // The inward-facing rubber edge under each plastic slingshot.
        for (outer, inner) in [(118.0, 148.0), (332.0, 302.0)] {
            create(
                ui,
                ph::KIND_COLLIDER,
                &[
                    (ph::KEY_WORLD, world.into()),
                    (ph::KEY_SHAPE, ph::SHAPE_CHAIN.into()),
                    (ph::KEY_POINT_X, table_coord(outer)),
                    (ph::KEY_POINT_Y, table_coord(307.0)),
                    (ph::KEY_POINT_X, table_coord(inner)),
                    (ph::KEY_POINT_Y, table_coord(363.0)),
                    (ph::KEY_PAD, table_coord(4.0)),
                    (ph::KEY_RESTITUTION, 0.75),
                    (ph::KEY_KICK, 220.0),
                    (ph::KEY_KICK_SPEED, 38.0),
                    (ph::KEY_KICK_COOLDOWN, 0.16),
                ],
            );
        }
        for y in [204.0, 230.0, 256.0] {
            create(
                ui,
                ph::KIND_COLLIDER,
                &[
                    (ph::KEY_WORLD, world.into()),
                    (ph::KEY_SHAPE, ph::SHAPE_BOX.into()),
                    (ph::KEY_X, table_coord(373.0)),
                    (ph::KEY_Y, table_coord(y)),
                    (ph::KEY_HALF_WIDTH, table_coord(3.0)),
                    (ph::KEY_HALF_HEIGHT, table_coord(10.0)),
                    (ph::KEY_RESTITUTION, 0.65),
                    (ph::KEY_KICK, 95.0),
                    (ph::KEY_KICK_SPEED, 24.0),
                    (ph::KEY_KICK_COOLDOWN, 0.23),
                ],
            );
        }
        // The short supports at the raised ramp's entrance touch the playfield.
        for (upper, lower) in [(96.0, 111.0), (121.0, 137.0)] {
            create(
                ui,
                ph::KIND_COLLIDER,
                &[
                    (ph::KEY_WORLD, world.into()),
                    (ph::KEY_SHAPE, ph::SHAPE_CHAIN.into()),
                    (ph::KEY_POINT_X, table_coord(upper)),
                    (ph::KEY_POINT_Y, table_coord(200.0)),
                    (ph::KEY_POINT_X, table_coord(lower)),
                    (ph::KEY_POINT_Y, table_coord(235.0)),
                    (ph::KEY_PAD, table_coord(3.0)),
                    (ph::KEY_RESTITUTION, 0.74),
                ],
            );
        }
        let saucer = create(
            ui,
            ph::KIND_ZONE,
            &[
                (ph::KEY_WORLD, world.into()),
                (ph::KEY_SHAPE, ph::SHAPE_CIRCLE.into()),
                (ph::KEY_X, table_coord(SAUCER_X)),
                (ph::KEY_Y, table_coord(SAUCER_Y)),
                (ph::KEY_RADIUS, table_coord(16.0)),
                (ph::KEY_PULL, 1600.0),
                (ph::KEY_SINK_RADIUS, table_coord(8.0)),
                (ph::KEY_SINK_SPEED, 285.0),
            ],
        );
        if saucer == 0 {
            return None;
        }
        Some(Self {
            flippers: [Flipper::new(ui, world, assets, 0)?, Flipper::new(ui, world, assets, 1)?],
            saucer,
            eject_at: None,
            pressed_side: 0,
            pulse_until: 0,
            ball_pixel: [start[0] as i16, start[1] as i16],
        })
    }

    fn input(&mut self, ui: &mut Ui, elapsed: u32, down: bool, held: bool, x: i16) {
        if down {
            self.pressed_side = usize::from(x >= 180);
            self.pulse_until = elapsed.saturating_add(FLIP_PULSE_MS);
        }
        let bits = if held || elapsed < self.pulse_until {
            1_u32 << self.pressed_side
        } else {
            0
        };
        ui.physics_input(ph::INPUT_BUTTONS, &[bits as f32]);
    }

}

fn pinball_position(ui: &mut Ui, ball: i32, x: f64, y: f64) -> Option<[f64; 2]> {
    let (left, right) = (table_coord(DRAIN_LEFT), table_coord(DRAIN_RIGHT));
    if (left..=right).contains(&x) && y >= table_coord(DRAIN_EXIT_Y) {
        return None;
    }
    let min_x = table_coord(TABLE_LEFT);
    let max_x = table_coord(TABLE_RIGHT);
    let catch_x = x.clamp(min_x, max_x);
    let apron = table_coord(APRON_Y);
    let lip_height = table_coord(DRAIN_LIP_Y - APRON_Y);
    let bottom = if catch_x < left {
        apron + (catch_x - min_x) / (left - min_x) * lip_height
    } else if catch_x > right {
        apron + (max_x - catch_x) / (max_x - right) * lip_height
    } else {
        table_coord(DRAIN_EXIT_Y)
    };
    let top = table_coord(40.0);
    let catch_y = y.clamp(top, bottom);
    if catch_x == x && catch_y == y {
        return Some([x, y]);
    }

    // Return a ball that skipped through a rail to the playfield.
    let mut vx = ui.physics_query(ph::QUERY_VX, ball, 0.0, 0.0, 0.0, 0.0);
    let mut vy = ui.physics_query(ph::QUERY_VY, ball, 0.0, 0.0, 0.0, 0.0);
    if x < min_x {
        vx = vx.abs().max(90.0);
    } else if x > max_x {
        vx = -vx.abs().max(90.0);
    }
    if y < top {
        vy = vy.abs().max(90.0);
    } else if y > bottom {
        vy = -vy.abs().max(90.0) * 0.7;
        vx += if catch_x < left { 80.0 } else { -80.0 };
    }
    let safe = [
        catch_x.clamp(min_x + PINBALL_RADIUS + 4.0, max_x - PINBALL_RADIUS - 4.0),
        catch_y.clamp(top + PINBALL_RADIUS + 4.0, bottom - PINBALL_RADIUS - 4.0),
    ];
    command(ui, ball, ph::CMD_TELEPORT, &safe);
    command(ui, ball, ph::CMD_VELOCITY, &[vx, vy]);
    Some(safe)
}

struct Tennis {
    near: i32,
    far: i32,
    swing_textures: [i32; SWING_FRAMES],
    last_swing: Option<u32>,
}

impl Tennis {
    fn new(ui: &mut Ui, assets: &[u8]) -> Option<Self> {
        let net = ui.upload_texture(
            &assets[3 * PLATE_BYTES..BALL_OFFSET],
            NET_WIDTH as u32,
            NET_HEIGHT as u32,
            psm::PSM_8888,
        );
        let far_texture = ui.upload_texture(
            &assets[FAR_OFFSET..],
            FAR_SIDE as u32,
            FAR_SIDE as u32,
            psm::PSM_8888,
        );
        let mut swing_textures = [0; SWING_FRAMES];
        for (index, texture) in swing_textures.iter_mut().enumerate() {
            let offset = NEAR_OFFSET + index * NEAR_FRAME_BYTES;
            *texture = ui.upload_texture(
                &assets[offset..offset + NEAR_FRAME_BYTES],
                NEAR_WIDTH as u32,
                NEAR_HEIGHT as u32,
                psm::PSM_8888,
            );
        }
        if net < 0 || far_texture < 0 || swing_textures.iter().any(|&texture| texture < 0) {
            return None;
        }
        // The original court camera projects the net's anchor to (233, 255).
        sprite(ui, net, (233.0 - 256.0) * TENNIS_SCALE, (255.0 - 29.0) * TENNIS_SCALE,
               NET_WIDTH as f64 * TENNIS_SCALE, NET_HEIGHT as f64 * TENNIS_SCALE);
        let far = sprite(ui, far_texture, 180.0 - 32.0 * TENNIS_SCALE,
                         TENNIS_FAR_Y - 61.0 * TENNIS_SCALE, 64.0 * TENNIS_SCALE, 64.0 * TENNIS_SCALE);
        let near = sprite(ui, swing_textures[0], 180.0 - 128.0 * TENNIS_SCALE,
                          326.0 - 146.0 * TENNIS_SCALE, 256.0 * TENNIS_SCALE, 128.0 * TENNIS_SCALE);
        Some(Self { near, far, swing_textures, last_swing: None })
    }

    fn update(&mut self, ui: &mut Ui, elapsed: u32, ball_x: f64) {
        ui.set_prop(self.far, prop::INSET_L, ball_x.clamp(115.0, 245.0) - 32.0 * TENNIS_SCALE);
        ui.set_prop(self.near, prop::INSET_L, ball_x.clamp(105.0, 255.0) - 128.0 * TENNIS_SCALE);
        let frame = self.last_swing
            .map_or(0, |time| (elapsed.saturating_sub(time) / 52) as usize + 1);
        ui.set_image(self.near, self.swing_textures.get(frame).copied().unwrap_or(self.swing_textures[0]));
    }
}

pub struct Arcade {
    /// Boxed and built on a PSRAM task stack for the same reason as
    /// [`crate::play::Play::ui`]: the host task stack cannot hold a `Ui`.
    pub ui: Box<Ui>,
    kind: u8,
    world: i32,
    ball: i32,
    ball_node: i32,
    ball_draw_radius: f64,
    tennis: Option<Tennis>,
    pinball: Option<Pinball>,
    start: [f64; 2],
    maze: Option<Maze>,
    score: u32,
    feedback: i32,
    ticks: u32,
    pressed: bool,
    awaiting_launch: bool,
    contact: Option<(i16, i16)>,
    events: Vec<f64>,
}

impl Arcade {
    /// Builds one of the three baked-in plays on a `Ui` the caller already
    /// constructed; `kind` must be 1, 2 or 3.
    pub fn with_ui(kind: u8, mut ui: Box<Ui>) -> Option<Self> {
        #[cfg(target_arch = "xtensa")]
        let decoded = unpack_artwork()?;
        #[cfg(target_arch = "xtensa")]
        let assets = decoded.as_slice();
        #[cfg(not(target_arch = "xtensa"))]
        let assets = ASSETS;
        ui.set_viewport(360.0, 360.0);
        ui.set_tick_rate(if kind == 2 { PINBALL_HZ } else { 30 });
        ui.set_physics(Box::new(Diorama::new()));
        let start = match kind {
            1 => [MAZE_ORIGIN + 1.5 * MAZE_TILE; 2],
            2 => [table_coord(398.0), table_coord(332.0)],
            _ => [180.0, TENNIS_START_Y],
        };
        let offset = (kind - 1) as usize * PLATE_BYTES;
        let texture = ui.upload_texture(
            &assets[offset..offset + PLATE_BYTES],
            PLATE_SIDE as u32,
            PLATE_SIDE as u32,
            psm::PSM_5650,
        );
        if texture < 0 {
            return None;
        }
        sprite(&mut ui, texture, 0.0, 0.0, SCREEN_SIDE, SCREEN_SIDE);
        let world = create(
            &mut ui,
            ph::KIND_WORLD,
            &[
                (ph::KEY_GRAVITY_X, 0.0),
                (ph::KEY_GRAVITY_Y, 0.0),
                (ph::KEY_GRAVITY_Z, if kind == 3 { 420.0 } else { 0.0 }),
                (ph::KEY_TILT, (kind == 1) as u8 as f64),
                // The badge supplies screen-space gravity. PocketJS expects
                // accelerometer axes and negates them to recover gravity.
                (ph::KEY_TILT_AXIS_X, -1.0),
                (ph::KEY_TILT_AXIS_Y, -2.0),
                (ph::KEY_TILT_GAIN, 590.0),
                (ph::KEY_TILT_DEADZONE, 0.04),
                (ph::KEY_TILT_SMOOTHING, 14.0),
                (ph::KEY_MAX_TRAVEL, 3.0),
                (ph::KEY_SUBSTEPS, 2.0),
            ],
        );
        if world == 0 {
            return None;
        }
        let maze = if kind == 1 { Some(Maze::new(&mut ui, world, assets)?) } else { None };
        let pinball = if kind == 2 { Some(Pinball::new(&mut ui, world, assets, start)?) } else { None };
        let tennis = if kind == 3 { Some(Tennis::new(&mut ui, assets)?) } else { None };
        let (ball_pixels, ball_draw_radius, ball_collision_radius) = match kind {
            1 => (&assets[PINBALL_BALL_ART..MAZE_ART], MAZE_RADIUS, MAZE_RADIUS),
            2 => (&assets[PINBALL_BALL_ART..MAZE_ART], PINBALL_RADIUS, PINBALL_RADIUS),
            _ => (&assets[BALL_OFFSET..NEAR_OFFSET], 8.0, 6.0),
        };
        let ball_tex = ui.upload_texture(ball_pixels, BALL_SIDE, BALL_SIDE, psm::PSM_8888);
        if ball_tex < 0 {
            return None;
        }
        let ball_node = sprite(
            &mut ui,
            ball_tex,
            start[0] - ball_draw_radius,
            start[1] - ball_draw_radius,
            2.0 * ball_draw_radius,
            2.0 * ball_draw_radius,
        );
        let ball = create(
            &mut ui,
            ph::KIND_BODY,
            &[
                (ph::KEY_WORLD, world.into()),
                (ph::KEY_SHAPE, ph::SHAPE_CIRCLE.into()),
                (ph::KEY_RADIUS, ball_collision_radius),
                (ph::KEY_X, start[0]),
                (ph::KEY_Y, start[1]),
                (ph::KEY_RESTITUTION, if kind == 2 { 0.9 } else { 0.25 }),
                (ph::KEY_BOUNCE_SPEED, if kind == 2 { 8.0 } else { 110.0 }),
                (ph::KEY_LINEAR_DAMPING, match kind { 1 => 1.05, 2 => 0.12, _ => 0.0 }),
                (ph::KEY_BALLISTIC, (kind == 3) as u8 as f64),
                (ph::KEY_GROUND_RESTITUTION, 0.55),
                (ph::KEY_GROUND_FRICTION, 0.05),
                (ph::KEY_HIT_SPEED, 20.0),
            ],
        );
        if ball == 0 {
            return None;
        }
        Some(Self {
            ui,
            kind,
            world,
            ball,
            ball_node,
            ball_draw_radius,
            tennis,
            pinball,
            start,
            maze,
            score: 0,
            feedback: 0,
            ticks: 0,
            pressed: false,
            awaiting_launch: kind == 2,
            contact: None,
            events: Vec::new(),
        })
    }

    fn reset(&mut self) {
        command(
            &mut self.ui,
            self.ball,
            ph::CMD_TELEPORT,
            &[self.start[0], self.start[1]],
        );
        command(&mut self.ui, self.ball, ph::CMD_VELOCITY, &[0.0, 0.0]);
        if self.kind == 1 {
            command(&mut self.ui, self.world, ph::CMD_CALIBRATE, &[]);
        } else if self.kind == 2 {
            self.awaiting_launch = true;
            if let Some(pinball) = &mut self.pinball {
                pinball.eject_at = None;
            }
            command(&mut self.ui, self.world, ph::CMD_GRAVITY, &[0.0, 0.0]);
        } else {
            command(&mut self.ui, self.ball, ph::CMD_LOFT, &[6.0, 0.0, 0.0]);
        }
    }

    pub fn tick(
        &mut self,
        elapsed: u32,
        g: &[f32; 3],
        ready: bool,
        held: bool,
        x: i16,
        y: i16,
    ) -> bool {
        if self.kind == 1 && ready {
            self.ui.physics_input(ph::INPUT_TILT, g);
        }
        let down = !self.pressed && held;
        let up = self.pressed && !held;
        if down {
            self.contact = Some((x, y));
        }
        if let Some(pinball) = &mut self.pinball {
            pinball.input(&mut self.ui, elapsed, down, held, x);
            if pinball.eject_at.is_some_and(|deadline| elapsed >= deadline) {
                pinball.eject_at = None;
                command(&mut self.ui, self.ball, ph::CMD_TELEPORT,
                        &[table_coord(SAUCER_X) + 14.0, table_coord(SAUCER_Y) + 9.0]);
                command(&mut self.ui, self.ball, ph::CMD_VELOCITY, &[115.0, 215.0]);
                self.feedback = 1;
            }
        }
        if up {
            match self.kind {
                1 => self.reset(),
                2 if self.awaiting_launch => {
                    self.awaiting_launch = false;
                    command(&mut self.ui, self.world, ph::CMD_GRAVITY, &[0.0, PINBALL_GRAVITY]);
                    command(&mut self.ui, self.ball, ph::CMD_VELOCITY, &[0.0, -560.0]);
                }
                3 if self
                    .ui
                    .physics_query(ph::QUERY_Y, self.ball, 0.0, 0.0, 0.0, 0.0)
                    >= 202.0 =>
                {
                    if let Some(tennis) = &mut self.tennis {
                        tennis.last_swing = Some(elapsed);
                    }
                    let from = self.contact.unwrap_or((x, y));
                    let direction = f64::from(x - from.0).clamp(-70.0, 70.0);
                    command(
                        &mut self.ui,
                        self.ball,
                        ph::CMD_VELOCITY,
                        &[direction * 0.95, -174.0],
                    );
                    command(&mut self.ui, self.ball, ph::CMD_LOFT, &[8.0, 200.0, 0.0]);
                }
                _ => {}
            }
            self.contact = None;
        }
        self.pressed = held;
        let frame = if self.pinball.is_some() { elapsed / (1000 / PINBALL_HZ) } else { elapsed / 33 };
        if frame == self.ticks && (self.pinball.is_some() || !(down || up)) {
            return false;
        }
        for _ in 0..frame.saturating_sub(self.ticks).clamp(1, 3) {
            self.ui.tick();
        }
        self.ticks = frame;
        if let Some(pinball) = &mut self.pinball {
            for flipper in &mut pinball.flippers {
                flipper.update(&mut self.ui);
            }
        }
        self.ui.physics_take_events(&mut self.events);
        for event in self.events.chunks_exact(ph::EVENT_WORDS) {
            let kind = event[0] as u32;
            let captured = self.pinball.as_mut().is_some_and(|pinball| {
                if kind == ph::EVENT_SINK && event[1] as i32 == pinball.saucer
                    && event[2] as i32 == self.ball
                {
                    pinball.eject_at = Some(elapsed.saturating_add(SAUCER_HOLD_MS));
                    true
                } else {
                    false
                }
            });
            let goal = self.maze.as_ref().is_some_and(|maze| {
                kind == ph::EVENT_ENTER && event[1] as i32 == maze.goal && event[2] as i32 == self.ball
            });
            let hole = self.maze.as_ref().is_some_and(|maze| {
                kind == ph::EVENT_ENTER && event[1] as i32 == maze.hole && event[2] as i32 == self.ball
            });
            if goal || hole {
                command(&mut self.ui, self.ball, ph::CMD_TELEPORT, &self.start);
                command(&mut self.ui, self.ball, ph::CMD_VELOCITY, &[0.0, 0.0]);
                self.feedback = 1;
            }
            if goal || (self.kind == 2 && kind == ph::EVENT_KICK && event[2] as i32 == self.ball) || captured
            {
                self.score = self.score.saturating_add(1);
                self.feedback = 1;
            }
        }
        self.events.clear();
        let bx = self
            .ui
            .physics_query(ph::QUERY_X, self.ball, 0.0, 0.0, 0.0, 0.0);
        let by = self
            .ui
            .physics_query(ph::QUERY_Y, self.ball, 0.0, 0.0, 0.0, 0.0);
        let z = self
            .ui
            .physics_query(ph::QUERY_ALTITUDE, self.ball, 0.0, 0.0, 0.0, 0.0)
            .max(0.0);
        if let Some(tennis) = &mut self.tennis {
            tennis.update(&mut self.ui, elapsed, bx);
            let vy = self
                .ui
                .physics_query(ph::QUERY_VY, self.ball, 0.0, 0.0, 0.0, 0.0);
            if by <= TENNIS_FAR_Y && vy < -20.0 && (92.0..=268.0).contains(&bx) {
                command(
                    &mut self.ui,
                    self.ball,
                    ph::CMD_VELOCITY,
                    &[(180.0 - bx) * 0.6, 151.0],
                );
                command(&mut self.ui, self.ball, ph::CMD_LOFT, &[7.0, 160.0, 0.0]);
                self.score = self.score.saturating_add(1);
                self.feedback = 1;
            }
        }
        let [bx, by] = if self.pinball.is_some() {
            if let Some(point) = pinball_position(&mut self.ui, self.ball, bx, by) {
                point
            } else {
                self.reset();
                self.start
            }
        } else {
            let outside = if self.tennis.is_some() {
                !(113.0..=341.0).contains(&by) || !(28.0..=332.0).contains(&bx)
            } else {
                !(52.0..=308.0).contains(&by) || !(52.0..=308.0).contains(&bx)
            };
            if outside {
                self.reset();
            }
            [bx, by]
        };
        if let Some(pinball) = &mut self.pinball {
            let point = [bx as i16, by as i16];
            if pinball.ball_pixel != point {
                pinball.ball_pixel = point;
                self.ui.set_prop(self.ball_node, prop::INSET_L, f64::from(point[0]) - self.ball_draw_radius);
                self.ui.set_prop(self.ball_node, prop::INSET_T, f64::from(point[1]) - self.ball_draw_radius);
            }
        } else {
            self.ui.set_prop(self.ball_node, prop::INSET_L, bx - self.ball_draw_radius);
            self.ui.set_prop(self.ball_node, prop::INSET_T, by - z * 0.3 - self.ball_draw_radius);
        }
        true
    }

    pub fn score(&self) -> u32 {
        self.score
    }

    pub fn take_feedback(&mut self) -> bool {
        core::mem::take(&mut self.feedback) != 0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn maze_hole_restarts_without_scoring_and_the_goal_scores() {
        let ui = crate::wide_stack::new_ui().expect("retained UI");
        let mut game = Arcade::with_ui(1, ui).expect("maze");
        let y = MAZE_ORIGIN + 5.5 * MAZE_TILE;
        for (frame, col, score) in [(1, 1.5, 0), (2, 5.5, 1)] {
            let x = MAZE_ORIGIN + col * MAZE_TILE;
            command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &[x, y]);
            game.tick(frame * 33, &[0.0, 0.0, 1.0], true, false, 180, 180);
            assert_eq!(game.score(), score);
            let x = game.ui.physics_query(ph::QUERY_X, game.ball, 0.0, 0.0, 0.0, 0.0);
            let y = game.ui.physics_query(ph::QUERY_Y, game.ball, 0.0, 0.0, 0.0, 0.0);
            assert!((x - game.start[0]).abs() < 0.1 && (y - game.start[1]).abs() < 0.1);
        }
    }

    #[test]
    fn maze_tilt_moves_the_marble_and_walls_keep_it_in_the_corridor() {
        let ui = crate::wide_stack::new_ui().expect("retained UI");
        let mut game = Arcade::with_ui(1, ui).expect("maze");
        game.tick(33, &[0.0, 0.0, 1.0], true, false, 180, 180);
        game.reset();
        for frame in 2..=13 {
            game.tick(frame * 33, &[0.0, 0.48, 0.88], true, false, 180, 180);
        }
        let query = |game: &Arcade, field| {
            game.ui.physics_query(field, game.ball, 0.0, 0.0, 0.0, 0.0)
        };
        assert!(query(&game, ph::QUERY_Y) > game.start[1] + 4.0);
        command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &game.start);
        command(&mut game.ui, game.ball, ph::CMD_VELOCITY, &[170.0, 0.0]);
        for frame in 14..=21 {
            game.tick(frame * 33, &[0.0, 0.0, 1.0], true, false, 180, 180);
            assert!(query(&game, ph::QUERY_X) < MAZE_ORIGIN + 2.0 * MAZE_TILE);
        }
    }

    #[test]
    fn maze_gravity_follows_both_badge_screen_axes() {
        for (axis, sign) in [(0, -1.0), (0, 1.0), (1, -1.0), (1, 1.0)] {
            let ui = crate::wide_stack::new_ui().expect("retained UI");
            let mut game = Arcade::with_ui(1, ui).expect("maze");
            let mut sample = [0.0, 0.0, 0.88];
            sample[axis] = sign * 0.48;
            assert!(game.tick(33, &sample, true, false, 180, 180));
            let field = if axis == 0 { ph::QUERY_GRAVITY_X } else { ph::QUERY_GRAVITY_Y };
            let gravity = game.ui.physics_query(field, game.world, 0.0, 0.0, 0.0, 0.0);
            assert!(gravity * f64::from(sign) > 50.0);
        }
    }

    #[test]
    fn pinball_retains_side_shots_and_drains_through_the_middle() {
        for (x, vx, vy) in [(81.0, -30.0, 320.0), (290.0, 30.0, 320.0), (81.0, -80.0, 900.0), (290.0, 80.0, 900.0)] {
            let ui = crate::wide_stack::new_ui().expect("retained UI");
            let mut game = Arcade::with_ui(2, ui).expect("pinball");
            game.awaiting_launch = false;
            command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &[x, 272.0]);
            command(&mut game.ui, game.ball, ph::CMD_VELOCITY, &[vx, vy]);
            let mut bounced = false;
            for frame in 1..=16 {
                game.tick(frame * 33, &[0.0; 3], false, false, 180, 220);
                bounced |= game.ui.physics_query(ph::QUERY_VY, game.ball, 0.0, 0.0, 0.0, 0.0) < -45.0;
                assert!(!game.awaiting_launch, "side shot must stay in play");
            }
            assert!(bounced, "ball must rebound from the lower edge");
            let center = table_coord((DRAIN_LEFT + DRAIN_RIGHT) / 2.0);
            command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &[center, table_coord(DRAIN_EXIT_Y) - 3.0]);
            command(&mut game.ui, game.ball, ph::CMD_VELOCITY, &[0.0, 160.0]);
            game.tick(17 * 33, &[0.0; 3], false, false, 180, 220);
            assert!(game.awaiting_launch, "the middle exit drains");
        }
    }

    #[test]
    fn pinball_targets_deflect_and_the_saucer_catches_then_ejects() {
        let ui = crate::wide_stack::new_ui().expect("retained UI");
        let mut game = Arcade::with_ui(2, ui).expect("pinball");
        game.awaiting_launch = false;
        command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &[table_coord(373.0) - 30.0, table_coord(230.0)]);
        command(&mut game.ui, game.ball, ph::CMD_VELOCITY, &[180.0, 0.0]);
        for frame in 1..=7 {
            game.tick(frame * 33, &[0.0; 3], false, false, 180, 220);
        }
        assert!(game.ui.physics_query(ph::QUERY_VX, game.ball, 0.0, 0.0, 0.0, 0.0) < -50.0);

        command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &[table_coord(SAUCER_X), table_coord(SAUCER_Y)]);
        command(&mut game.ui, game.ball, ph::CMD_VELOCITY, &[0.0, 0.0]);
        game.tick(8 * 33, &[0.0; 3], false, false, 180, 220);
        let eject_at = game.pinball.as_ref().unwrap().eject_at.expect("saucer captures");
        game.tick(eject_at - 1, &[0.0; 3], false, false, 180, 220);
        assert_eq!(game.ui.physics_query(ph::QUERY_SPEED, game.ball, 0.0, 0.0, 0.0, 0.0), 0.0);
        game.tick(eject_at, &[0.0; 3], false, false, 180, 220);
        assert!(game.ui.physics_query(ph::QUERY_VY, game.ball, 0.0, 0.0, 0.0, 0.0) > 120.0);
    }

    #[test]
    fn pinball_rebounds_at_low_speed_and_bumpers_kick_the_ball() {
        let ui = crate::wide_stack::new_ui().expect("retained UI");
        let mut game = Arcade::with_ui(2, ui).expect("pinball");
        game.awaiting_launch = false;
        command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &[75.0, 220.0]);
        command(&mut game.ui, game.ball, ph::CMD_VELOCITY, &[-100.0, 0.0]);
        for frame in 1..=12 {
            game.tick(frame * 33, &[0.0; 3], false, false, 180, 220);
        }
        let vx = game.ui.physics_query(ph::QUERY_VX, game.ball, 0.0, 0.0, 0.0, 0.0);
        assert!(vx > 40.0, "the rail should reflect a slow ball: {vx}");

        command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &[table_coord(198.0), 145.0]);
        command(&mut game.ui, game.ball, ph::CMD_VELOCITY, &[0.0, -75.0]);
        for frame in 13..=24 {
            game.tick(frame * 33, &[0.0; 3], false, false, 180, 220);
        }
        let vy = game.ui.physics_query(ph::QUERY_VY, game.ball, 0.0, 0.0, 0.0, 0.0);
        assert!(vy > 250.0, "the bumper should kick the ball away: {vy}");
    }

    #[test]
    fn a_brief_pinball_tap_raises_only_the_flipper_on_that_side() {
        for (x, side) in [(100, 0), (260, 1)] {
            let ui = crate::wide_stack::new_ui().expect("retained UI");
            let mut game = Arcade::with_ui(2, ui).expect("pinball");
            game.tick(33, &[0.0; 3], false, true, x, 260);
            game.tick(43, &[0.0; 3], false, false, x, 260);
            game.tick(66, &[0.0; 3], false, false, x, 260);
            let pinball = game.pinball.as_ref().unwrap();
            for (index, flipper) in pinball.flippers.iter().enumerate() {
                let angle = game.ui.physics_query(ph::QUERY_ANGLE, flipper.body, 0.0, 0.0, 0.0, 0.0);
                if side == index {
                    assert!((angle - flipper.raised).abs() < 2.0);
                } else {
                    assert!((angle - flipper.rest).abs() < 2.0);
                }
            }
        }
    }

    #[test]
    fn pinball_can_launch_after_waiting_and_after_a_drain() {
        let ui = crate::wide_stack::new_ui().expect("retained UI");
        let mut game = Arcade::with_ui(2, ui).expect("pinball");
        for first_frame in [1, 154] {
            for frame in first_frame..first_frame + 150 {
                game.tick(frame * 33, &[0.0; 3], false, false, 250, 250);
            }
            let time = (first_frame + 150) * 33;
            let position = game.ui.physics_query(ph::QUERY_Y, game.ball, 0.0, 0.0, 0.0, 0.0);
            assert!((position - game.start[1]).abs() < 1.0);
            game.tick(time, &[0.0; 3], false, true, 250, 250);
            game.tick(time + 33, &[0.0; 3], false, false, 250, 250);
            let velocity = game.ui.physics_query(ph::QUERY_VY, game.ball, 0.0, 0.0, 0.0, 0.0);
            assert!(velocity < -100.0, "a released touch should launch upward");
            command(&mut game.ui, game.ball, ph::CMD_TELEPORT, &[180.0, table_coord(DRAIN_EXIT_Y) - 4.0]);
            command(&mut game.ui, game.ball, ph::CMD_VELOCITY, &[0.0, 180.0]);
            game.tick(time + 66, &[0.0; 3], false, false, 250, 250);
            assert!(game.awaiting_launch);
        }
    }

    #[test]
    fn original_plays_supply_retained_draws_and_launch_the_ball() {
        for kind in 1..=3 {
            let ui = crate::wide_stack::new_ui().expect("retained UI");
            let mut game = Arcade::with_ui(kind, ui).expect("built-in play");
            assert!(!game.ui.draw().words.is_empty());
            game.tick(33, &[0.0, 0.0, 1.0], true, true, 180, 239);
            game.tick(66, &[0.0, 0.0, 1.0], true, false, 180, 214);
            if kind != 1 {
                let speed = game
                    .ui
                    .physics_query(ph::QUERY_SPEED, game.ball, 0.0, 0.0, 0.0, 0.0);
                assert!(
                    speed > 30.0,
                    "play {kind} should launch on release: {speed}"
                );
            }
            assert!(!game.ui.draw().words.is_empty());
        }
    }
}
