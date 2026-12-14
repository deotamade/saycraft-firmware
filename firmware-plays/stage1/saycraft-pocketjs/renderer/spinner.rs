// SPDX-License-Identifier: Apache-2.0
//! StopWatch spinner artwork and touch-driven spin, adapted to the round badge.

use crate::diorama::{box_node, sprite};
use alloc::{boxed::Box, vec::Vec};
use pocket_spec::{NodeType, prop, psm};
use pocketjs_core::Ui;

const SIDE: usize = 128;
const PALETTE: usize = 1024;
const FRAME_BYTES: usize = PALETTE + SIDE * SIDE;
const LEVELS: [(f64, usize, usize); 6] = [
    (2.5, 0, 48), (3.0, 48, 40), (4.0, 88, 30),
    (8.0, 118, 15), (10.0, 133, 12), (10.0, 145, 12),
];
const ENTER: [f64; 6] = [0.0, 3.0, 6.0, 12.0, 24.0, 36.0];
const HUB: usize = 157;
const CENTER: f64 = 180.0;
const BODY_SIDE: f64 = 198.0;
const HUB_RADIUS: f64 = 34.0;
const MAX_SPEED: f64 = 18_000.0;

#[cfg(target_arch = "xtensa")]
unsafe extern "C" {
    fn saycraft_pocket_inflate(input: *const u8, in_len: usize, output: *mut u8, out_len: usize) -> bool;
    fn atan2(y: f64, x: f64) -> f64;
    fn exp(x: f64) -> f64;
}

fn finger_angle(x: f64, y: f64) -> f64 {
    #[cfg(target_arch = "xtensa")]
    let radians = unsafe { atan2(y, x) };
    #[cfg(not(target_arch = "xtensa"))]
    let radians = y.atan2(x);
    radians.to_degrees()
}

fn phase_step(turn: f64) -> f64 {
    if turn <= 20.0 {
        return turn;
    }
    let decay = (20.0 - turn) / 50.0;
    #[cfg(target_arch = "xtensa")]
    let decay = unsafe { exp(decay) };
    #[cfg(not(target_arch = "xtensa"))]
    let decay = decay.exp();
    20.0 + 26.0 * (1.0 - decay)
}

/// Decode one frame into the scratch buffer shared by the body and hub.
fn frame_pixels(index: usize, pixels: &mut [u8]) -> bool {
    #[cfg(target_arch = "xtensa")]
    {
        const PACK: &[u8] = include_bytes!("spinner.zlib");
        const DIRECTORY: usize = (HUB + 2) * 4;
        let offset = |i: usize| {
            let i = i * 4;
            u32::from_le_bytes(PACK[i..i + 4].try_into().unwrap()) as usize
        };
        let input = &PACK[DIRECTORY + offset(index)..DIRECTORY + offset(index + 1)];
        unsafe { saycraft_pocket_inflate(input.as_ptr(), input.len(), pixels.as_mut_ptr(), pixels.len()) }
    }
    #[cfg(not(target_arch = "xtensa"))]
    {
        const PACK: &[u8; (HUB + 1) * FRAME_BYTES] = include_bytes!("spinner.bin");
        pixels.copy_from_slice(&PACK[index * FRAME_BYTES..(index + 1) * FRAME_BYTES]);
        true
    }
}

#[derive(Clone, Copy)]
enum Contact {
    Hub,
    Outside,
    Body { angle: f64, speed: f64, initial: f64 },
}

pub struct Spinner {
    pub ui: Box<Ui>,
    body: i32,
    ticks: [i32; 60],
    pixels: Vec<u8>,
    contact: Option<Contact>,
    omega: f64,
    best: f64,
    turns: f64,
    phase: f64,
    level: usize,
    frame: usize,
    last_tick: Option<u32>,
    last_readout: u32,
    stats: [u32; 3],
    feedback: bool,
}

impl Spinner {
    pub fn new(mut ui: Box<Ui>) -> Option<Self> {
        ui.set_viewport(360.0, 360.0);
        let mut pixels = Vec::new();
        pixels.try_reserve_exact(FRAME_BYTES).ok()?;
        pixels.resize(FRAME_BYTES, 0);

        let mut image = |index| {
            if !frame_pixels(index, &mut pixels) {
                return None;
            }
            let id = ui.upload_texture(&pixels, SIDE as u32, SIDE as u32, psm::PSM_T8);
            (id >= 0).then_some(id)
        };
        let body = image(0)?;
        let hub = image(HUB)?;
        let background = box_node(&mut ui, NodeType::View, 0.0, 0.0, 360.0, 360.0);
        ui.set_prop(background, prop::BG_COLOR, 0xff000000u32.into());
        sprite(&mut ui, body, 81.0, 81.0, BODY_SIDE, BODY_SIDE);
        sprite(&mut ui, hub, 130.5, 130.5, 99.0, 99.0);
        let ticks = core::array::from_fn(|index| {
            let id = box_node(&mut ui, NodeType::View, 178.5, 6.0, 3.0, 10.0);
            ui.set_prop(id, prop::ROTATE, index as f64 * 6.0);
            ui.set_prop(id, prop::ORIGIN_X, 0.5);
            ui.set_prop(id, prop::ORIGIN_Y, 17.4);
            ui.set_prop(id, prop::BG_COLOR, 0xff32221bu32.into());
            id
        });

        Some(Self {
            ui, body, ticks, pixels, contact: None, omega: 0.0, best: 0.0, turns: 0.0,
            phase: 0.0, level: 0, frame: 0, last_tick: None, last_readout: 0, stats: [0; 3],
            feedback: false,
        })
    }

    fn contact(&mut self, dt: f64, held: bool, x: i16, y: i16) {
        if !held {
            if let Some(Contact::Body { initial, .. }) = self.contact.take() {
                self.feedback |= self.omega.abs() > initial.abs() + 120.0;
            }
            return;
        }
        let (dx, dy) = (f64::from(x) - CENTER, CENTER - f64::from(y));
        if let Some(Contact::Body { angle, speed, initial }) = self.contact {
            let current = finger_angle(dx, dy);
            let difference = current - angle;
            let difference = if difference > 180.0 { difference - 360.0 }
                else if difference <= -180.0 { difference + 360.0 } else { difference };
            let speed = speed + (difference / dt - speed) * 0.6;
            let target = speed * (1.0 + speed.abs() / 320.0);
            let gain = if speed.abs() < 30.0 { 0.18 } else { 0.45 };
            self.omega += (target - self.omega) * (gain * dt * 60.0).min(1.0);
            self.contact = Some(Contact::Body { angle: current, speed, initial });
        } else if self.contact.is_none() {
            let radius_squared = dx * dx + dy * dy;
            self.contact = Some(if radius_squared < HUB_RADIUS * HUB_RADIUS {
                Contact::Hub
            } else if radius_squared <= (BODY_SIDE / 2.0) * (BODY_SIDE / 2.0) {
                Contact::Body { angle: finger_angle(dx, dy), speed: 0.0, initial: self.omega }
            } else {
                Contact::Outside
            });
        }
    }

    fn publish_readout(&mut self, elapsed: u32) {
        if elapsed.wrapping_sub(self.last_readout) < 100 {
            return;
        }
        self.last_readout = elapsed;
        let rpm = (self.omega.abs() / 6.0 + 0.5) as u32;
        let lit = ((rpm + 25) / 50) as usize;
        let was_lit = ((self.stats[0] + 25) / 50) as usize;
        for index in lit.min(was_lit)..lit.max(was_lit) {
            let color: u32 = match (index < lit, index) {
                (false, _) => 0xff32221b,
                (true, 0..40) => 0xffff8c2f,
                (true, 40..52) => 0xffffe37f,
                (true, _) => 0xff41b3ff,
            };
            self.ui.set_prop(self.ticks[index], prop::BG_COLOR, color.into());
        }
        self.stats = [rpm, self.turns as u32, (self.best / 6.0 + 0.5) as u32];
    }

    pub fn tick(&mut self, elapsed: u32, held: bool, x: i16, y: i16) {
        let dt = self.last_tick.replace(elapsed).map_or(1.0 / 60.0, |last| {
            f64::from(elapsed.wrapping_sub(last).clamp(1, 100)) / 1000.0
        });
        let was_resting = self.omega.abs() < 1.0;
        self.contact(dt, held, x, y);
        if !matches!(self.contact, Some(Contact::Body { .. })) {
            let slow = (55.0 + 0.045 * self.omega.abs()) * dt;
            self.omega = (self.omega.abs() - slow).max(0.0).copysign(self.omega);
        }
        self.omega = self.omega.clamp(-MAX_SPEED, MAX_SPEED);
        self.best = self.best.max(self.omega.abs());
        if was_resting && self.omega.abs() >= 1.0 {
            self.turns = 0.0;
        }
        let turn = self.omega.abs() * dt;
        self.turns += turn / 360.0;
        while self.level + 1 < LEVELS.len() && turn >= ENTER[self.level + 1] {
            self.level += 1;
        }
        while self.level > 0 && turn < ENTER[self.level] * 0.85 {
            self.level -= 1;
        }
        self.phase += phase_step(turn).copysign(self.omega);
        if self.phase >= 120.0 { self.phase -= 120.0; }
        if self.phase < 0.0 { self.phase += 120.0; }
        let (step, start, count) = LEVELS[self.level];
        let next = start + ((self.phase / step + 0.5) as usize % count);
        if next != self.frame && frame_pixels(next, &mut self.pixels)
            && self.ui.update_texture_t8(self.body, &self.pixels[..PALETTE], &self.pixels[PALETTE..])
        {
            self.frame = next;
        }
        self.publish_readout(elapsed);
    }

    pub fn stats(&self) -> [u32; 3] { self.stats }

    pub fn take_feedback(&mut self) -> bool { core::mem::take(&mut self.feedback) }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn spinner_keeps_moving_under_the_hub_and_brakes_at_the_body() {
        let mut game = Spinner::new(crate::wide_stack::new_ui().unwrap()).unwrap();
        game.tick(16, true, 255, 180);
        game.tick(32, true, 230, 124);
        assert!(game.omega > 0.0);
        assert_ne!(game.frame, 0);
        game.tick(48, false, 230, 124);
        let released = game.omega;
        game.tick(64, true, 180, 180);
        game.tick(80, true, 178, 180);
        assert!(game.omega > released * 0.99 && game.omega < released);
        game.tick(96, false, 178, 180);
        game.tick(112, true, 255, 180);
        let before_brake = game.omega;
        for elapsed in (128..400).step_by(16) {
            game.tick(elapsed, true, 255, 180);
        }
        assert!(game.omega < before_brake * 0.1);
    }

    #[test]
    fn fast_spin_phase_stays_below_half_a_lobe() {
        assert_eq!(phase_step(15.0), 15.0);
        for rpm in [200.0, 600.0, 1200.0, 2400.0, 3000.0] {
            let step = phase_step(rpm * 6.0 / 60.0);
            assert!((20.0..46.0).contains(&step));
        }
    }
}
