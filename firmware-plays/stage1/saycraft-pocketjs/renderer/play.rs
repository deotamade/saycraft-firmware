// SPDX-License-Identifier: Apache-2.0
//! Retained PocketJS nodes for the generated play's widgets and touch targets.

use crate::diorama::Arcade;
use crate::spinner::Spinner;
use crate::wide_stack;
use alloc::{boxed::Box, vec::Vec};
use pocket_drivers::{DamageRect, PixelFormat, Rect, Surface};
use pocket_render::DrawOps;
use pocket_render::damage::{DamagePlan, DamagePolicy, DamageTarget, DamageTracker};
use pocket_spec::{Display, NodeType, PosType, ROOT_ID, prop};
use pocketjs_core::Ui;

const SIDE: i32 = 360;
const ARCADE_TARGET: DamageTarget = DamageTarget::new(SIDE as u32, SIDE as u32, 1, 0);
const ARCADE_VIEWPORT: DamageRect = DamageRect::new(0, 0, SIDE, SIDE);

#[repr(C)]
pub struct PlayBox {
    x: i16,
    y: i16,
    width: u16,
    height: u16,
    fill: u32,
    border: u32,
    radius: u8,
    border_width: u8,
    hit: bool,
}

pub struct Play {
    /// Boxed and built on a PSRAM task stack because `Ui` is about 11.7 KB and
    /// constructing one costs about 33 KB of stack, far more than the 16 KB the
    /// host task that calls in here has. See [`crate::wide_stack`].
    ui: Box<Ui>,
    nodes: Vec<i32>,
    ring: [i32; 2],
    arcade: Option<BuiltIn>,
    arcade_tracker: DamageTracker,
    arcade_plan: Option<DamagePlan>,
    dirty: bool,
    arcade_dirty: bool,
}

enum BuiltIn {
    Arcade(Arcade),
    Spinner(Spinner),
}

impl BuiltIn {
    fn ui(&mut self) -> &mut Ui {
        match self {
            Self::Arcade(game) => &mut game.ui,
            Self::Spinner(game) => &mut game.ui,
        }
    }

    fn readout(&self) -> [u32; 3] {
        match self {
            Self::Arcade(game) => [game.score(), 0, 0],
            Self::Spinner(game) => game.stats(),
        }
    }
}

fn node(ui: &mut Ui) -> i32 {
    let id = ui.create_node(NodeType::View as u8);
    ui.set_prop(id, prop::POS_TYPE, PosType::Absolute as u8 as f64);
    ui.set_prop(id, prop::HIT_PASS, 1.0);
    ui.insert_before(ROOT_ID, id, 0);
    id
}

fn position(ui: &mut Ui, id: i32, x: i16, y: i16, w: u16, h: u16) {
    ui.set_prop(
        id,
        prop::DISPLAY,
        if w == 0 || h == 0 {
            Display::None
        } else {
            Display::Flex
        } as u8 as f64,
    );
    ui.set_prop(id, prop::INSET_L, x.into());
    ui.set_prop(id, prop::INSET_T, y.into());
    ui.set_prop(id, prop::WIDTH, w.into());
    ui.set_prop(id, prop::HEIGHT, h.into());
}

fn abgr(argb: u32) -> f64 {
    ((argb & 0xff00_ff00) | ((argb & 0xff) << 16) | ((argb >> 16) & 0xff)).into()
}

#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_new(count: usize) -> *mut Play {
    let Some(mut ui) = wide_stack::new_ui() else {
        return core::ptr::null_mut();
    };
    ui.set_viewport(SIDE as f32, SIDE as f32);
    ui.set_prop(ROOT_ID, prop::HIT_PASS, 1.0);
    let ring = [node(&mut ui), node(&mut ui)];
    for id in ring {
        position(&mut ui, id, 6, 6, 348, 348);
        ui.set_prop(id, prop::ARC_START, 270.0);
        ui.set_prop(id, prop::ARC_WIDTH, 7.0);
    }
    let nodes = (0..count).map(|_| node(&mut ui)).collect();
    Box::into_raw(Box::new(Play {
        ui,
        nodes,
        ring,
        arcade: None,
        arcade_tracker: DamageTracker::new(),
        arcade_plan: None,
        dirty: true,
        arcade_dirty: false,
    }))
}

/// Releases the play after its host has detached the paint callback.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn saycraft_play_free(play: *mut Play) {
    if !play.is_null() {
        drop(unsafe { Box::from_raw(play) });
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_box(play: &mut Play, index: usize, fields: &PlayBox) {
    let Some(&id) = play.nodes.get(index) else {
        return;
    };
    let ui = &mut play.ui;
    position(ui, id, fields.x, fields.y, fields.width, fields.height);
    ui.set_prop(id, prop::BG_COLOR, abgr(fields.fill));
    ui.set_prop(id, prop::RADIUS, fields.radius.into());
    ui.set_prop(id, prop::BORDER_WIDTH, fields.border_width.into());
    ui.set_prop(id, prop::BORDER_COLOR, abgr(fields.border));
    ui.set_prop(id, prop::HIT_PASS, if fields.hit { 0.0 } else { 1.0 });
    play.dirty = true;
}

#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_ring(play: &mut Play, progress: i32, track: u32, ink: u32) {
    let ui = &mut play.ui;
    for (id, sweep, color) in [
        (play.ring[0], if progress < 0 { 0.0 } else { 360.0 }, track),
        (play.ring[1], f64::from(progress.clamp(0, 1000)) * 0.36, ink),
    ] {
        ui.set_prop(id, prop::ARC_SWEEP, sweep);
        ui.set_prop(
            id,
            prop::BG_COLOR,
            if sweep == 0.0 { 0.0 } else { abgr(color) },
        );
    }
    play.dirty = true;
}

#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_hit(play: &mut Play, x: i16, y: i16) -> i32 {
    let hit = play.ui.hit_test_bounds(x.into(), y.into());
    play.nodes
        .iter()
        .position(|id| *id == hit)
        .map_or(-1, |index| index as i32)
}

#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_arcade(play: &mut Play, mode: u8) -> bool {
    play.arcade = match mode {
        1..=3 => wide_stack::new_ui().and_then(|ui| Arcade::with_ui(mode, ui)).map(BuiltIn::Arcade),
        4 => wide_stack::new_ui().and_then(Spinner::new).map(BuiltIn::Spinner),
        _ => None,
    };
    play.arcade_dirty = play.arcade.is_some();
    play.arcade_tracker.invalidate();
    play.arcade_plan = None;
    mode == 0 || play.arcade.is_some()
}

#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_arcade_tick(
    play: &mut Play,
    elapsed: u32,
    gravity: &[f32; 3],
    ready: bool,
    held: bool,
    x: i16,
    y: i16,
) -> bool {
    let Some(arcade) = play.arcade.as_mut() else { return false };
    let previous = arcade.readout();
    match arcade {
        BuiltIn::Arcade(game) => {
            if !game.tick(elapsed, gravity, ready, held, x, y) {
                return false;
            }
        }
        BuiltIn::Spinner(game) => game.tick(elapsed, held, x, y),
    }
    let current = arcade.readout();
    let spinner = matches!(arcade, BuiltIn::Spinner(_));
    let ui = arcade.ui();
    ui.draw();
    play.arcade_dirty = false;
    let words = &ui.current_draw_list().words;
    let mut plan = play.arcade_tracker.prepare(&*ui, words, ARCADE_TARGET)
        .and_then(|plan| plan.with_policy(DamagePolicy::default()))
        .unwrap_or_else(|_| DamagePlan::full(ARCADE_VIEWPORT));
    let regions = if spinner {
        [DamageRect::new(110, 31, 250, 77), DamageRect::new(82, 282, 176, 319),
         DamageRect::new(184, 282, 278, 319)]
    } else {
        [DamageRect::new(70, 26, 291, 54), DamageRect::default(), DamageRect::default()]
    };
    for ((old, new), region) in previous.into_iter().zip(current).zip(regions) {
        if old != new {
            plan.add_region(region);
        }
    }
    // The caller queues every rectangle synchronously. The display retains the
    // union of pending invalidations until it draws the latest command list.
    play.arcade_tracker.commit(&*ui, words, ARCADE_TARGET);
    let changed = !plan.is_empty();
    play.arcade_plan = Some(plan);
    changed
}

/// Copies one half-open rectangle of the last PocketJS render plan.
#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_arcade_damage(play: &Play, index: usize, rect: &mut [i16; 4]) -> bool {
    let Some(region) = play.arcade_plan.as_ref().and_then(|plan| plan.regions().get(index)) else {
        return false;
    };
    *rect = [region.x0 as i16, region.y0 as i16, region.x1 as i16, region.y1 as i16];
    true
}

#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_arcade_readout(play: &Play, out: &mut [u32; 3]) -> bool {
    *out = play.arcade.as_ref().map_or([0; 3], BuiltIn::readout);
    matches!(play.arcade, Some(BuiltIn::Spinner(_)))
}

#[unsafe(no_mangle)]
pub extern "C" fn saycraft_play_arcade_feedback(play: &mut Play) -> bool {
    play.arcade.as_mut().is_some_and(|game| match game {
        BuiltIn::Arcade(game) => game.take_feedback(),
        BuiltIn::Spinner(game) => game.take_feedback(),
    })
}

fn paint(
    ui: &mut Ui,
    dirty: &mut bool,
    surface: &mut Surface<'_>,
    viewport: DamageRect,
    clip: DamageRect,
) -> bool {
    if core::mem::take(dirty) {
        ui.draw();
    }
    DrawOps::new(&ui.current_draw_list().words, viewport).all(|op| {
        let Ok(mut op) = op else { return false };
        op.clip = op.clip.intersect(clip);
        pocket_raster::render_operation(ui, &op, surface, 1).is_ok()
    })
}

/// Draws the native tree over the board's current RGB565 transfer strip.
/// The strip and clip are in screen coordinates, with half-open bounds.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn saycraft_play_draw(
    play: &mut Play,
    pixels: *mut u8,
    area: &[i16; 4],
    clip: &[i16; 4],
    swap: bool,
) -> bool {
    let [x, y, x1, y1] = area.map(i32::from);
    if x < 0 || y < 0 || x1 > SIDE || y1 > SIDE || x >= x1 || y >= y1 || pixels.is_null() {
        return false;
    }
    let [cx, cy, cx1, cy1] = clip.map(i32::from);
    let viewport = DamageRect::new(0, 0, SIDE, SIDE);
    let clip = DamageRect::new(cx, cy, cx1, cy1).intersect(DamageRect::new(x, y, x1, y1));
    if clip.is_empty() {
        return true;
    }
    let width = (x1 - x) as usize;
    let height = (y1 - y) as usize;
    let stride = width * 2;
    // The board lends the draw buffer for this synchronous call.
    let data = unsafe { core::slice::from_raw_parts_mut(pixels, stride * height) };
    let mut surface = Surface::new(
        data,
        Rect::new(x as u32, y as u32, width as u32, height as u32),
        stride,
        PixelFormat::Rgb565,
    )
    .expect("validated gameplay strip");
    let swap_clip = |bytes: &mut [u8]| {
        for row in clip.y0..clip.y1 {
            let start = (row - y) as usize * stride + (clip.x0 - x) as usize * 2;
            let len = (clip.x1 - clip.x0) as usize * 2;
            for pixel in bytes[start..start + len].chunks_exact_mut(2) {
                pixel.swap(0, 1);
            }
        }
    };
    if swap {
        swap_clip(surface.pixels_mut());
    }
    let ok = play.arcade.as_mut().is_none_or(|arcade| {
        paint(
            arcade.ui(),
            &mut play.arcade_dirty,
            &mut surface,
            viewport,
            clip,
        )
    }) && paint(&mut play.ui, &mut play.dirty, &mut surface, viewport, clip);
    if swap {
        swap_clip(surface.pixels_mut());
    }
    ok
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn spinner_changes_only_its_body_before_the_readout_updates() {
        let raw = saycraft_play_new(0);
        assert!(!raw.is_null());
        let play = unsafe { &mut *raw };
        assert!(saycraft_play_arcade(play, 4));
        let tick = |play: &mut Play, elapsed, held, x, y| {
            saycraft_play_arcade_tick(play, elapsed, &[0.0; 3], false, held, x, y)
        };
        assert!(tick(play, 16, false, 255, 180));
        assert!(play.arcade_plan.as_ref().unwrap().is_full_redraw());
        assert!(!tick(play, 32, true, 255, 180));
        assert!(tick(play, 48, true, 230, 124));
        let body = play.arcade_plan.as_ref().unwrap();
        assert!(!body.is_full_redraw());
        assert!(body.area() <= 200 * 200);
        tick(play, 64, false, 230, 124);
        assert!(saycraft_play_arcade_feedback(play));
        tick(play, 112, false, 230, 124);
        let mut readout = [0; 3];
        assert!(saycraft_play_arcade_readout(play, &mut readout));
        assert!(readout[0] > 0 && readout[2] >= readout[0]);
        unsafe { saycraft_play_free(raw) };
    }

    #[test]
    fn pinball_and_tennis_queue_partial_redraws_after_a_touch() {
        for mode in [2, 3] {
            let raw = saycraft_play_new(0);
            assert!(!raw.is_null());
            let play = unsafe { &mut *raw };
            assert!(saycraft_play_arcade(play, mode));
            assert!(saycraft_play_arcade_tick(play, 33, &[0.0; 3], false, false, 180, 250));
            let full = play.arcade_plan.as_ref().expect("first frame");
            assert!(full.is_full_redraw());
            saycraft_play_arcade_tick(play, 66, &[0.0; 3], false, true, 180, 250);
            assert!(saycraft_play_arcade_tick(play, 99, &[0.0; 3], false, false, 180, 221));
            let partial = play.arcade_plan.as_ref().expect("updated frame");
            assert!(!partial.is_full_redraw());
            assert!(partial.area() < 360 * 360 / 3);
            unsafe { saycraft_play_free(raw) };
        }
    }

    #[test]
    fn widgets_draw_and_receive_hits_only_in_their_own_boxes() {
        let play = saycraft_play_new(1);
        let play = unsafe { &mut *play };
        saycraft_play_box(
            play,
            0,
            &PlayBox {
                x: 28,
                y: 22,
                width: 40,
                height: 24,
                fill: 0xffff0000,
                border: 0,
                radius: 0,
                border_width: 0,
                hit: true,
            },
        );
        assert_eq!(saycraft_play_hit(play, 35, 30), 0);
        assert_eq!(saycraft_play_hit(play, 20, 30), -1);
        let mut pixels = [0u8; 80 * 60 * 2];
        assert!(unsafe {
            saycraft_play_draw(
                play,
                pixels.as_mut_ptr(),
                &[0, 0, 80, 60],
                &[32, 24, 50, 50],
                false,
            )
        });
        let pixel = |x: usize, y: usize| {
            u16::from_le_bytes([pixels[(y * 80 + x) * 2], pixels[(y * 80 + x) * 2 + 1]])
        };
        assert_eq!(pixel(35, 30), 0xf800);
        assert_eq!(pixel(29, 30), 0);
        unsafe { saycraft_play_free(play) };
    }
}
