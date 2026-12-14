// SPDX-License-Identifier: Apache-2.0
//! Pointer capture on the visible, clipped Sugarat hit regions, in paint order.
use alloc::{boxed::Box, vec::Vec};
use pocket_spec::{NodeType, PosType, ROOT_ID, prop};
use pocketjs_core::Ui;

pub struct Input {
    ui: Box<Ui>,
    ids: Vec<i32>,
    active: Option<i32>,
}

#[unsafe(no_mangle)]
pub extern "C" fn pocket_input_new() -> *mut Input {
    let Some(mut ui) = crate::wide_stack::new_ui() else {
        return core::ptr::null_mut();
    };
    ui.set_viewport(360., 360.);
    ui.set_prop(ROOT_ID, prop::HIT_PASS, 1.);
    Box::into_raw(Box::new(Input {
        ui,
        ids: Vec::new(),
        active: None,
    }))
}

#[unsafe(no_mangle)]
pub extern "C" fn pocket_input_release(input: &mut Input) {
    if let Some(id) = input.active.take() {
        input.ui.set_active(id, false);
    }
}

/// The host holds four inclusive coordinates per visible target for the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pocket_input_press(
    input: &mut Input,
    areas: *const [i16; 4],
    count: usize,
    x: i16,
    y: i16,
) -> i32 {
    pocket_input_release(input);
    let areas = unsafe { core::slice::from_raw_parts(areas, count) };
    let ui = &mut input.ui;
    while input.ids.len() < count {
        let id = ui.create_node(NodeType::View as u8);
        ui.set_prop(id, prop::POS_TYPE, PosType::Absolute as u8 as f64);
        ui.insert_before(ROOT_ID, id, 0);
        input.ids.push(id);
    }
    for (index, &id) in input.ids.iter().enumerate() {
        ui.set_prop(id, prop::HIT_PASS, if index < count { 0. } else { 1. });
        if let Some(&[left, top, right, bottom]) = areas.get(index) {
            ui.set_prop(id, prop::INSET_L, left.into());
            ui.set_prop(id, prop::INSET_T, top.into());
            ui.set_prop(id, prop::WIDTH, (right - left + 1).into());
            ui.set_prop(id, prop::HEIGHT, (bottom - top + 1).into());
        }
    }
    let hit = ui.hit_test_bounds(x.into(), y.into());
    if let Some(index) = input.ids[..count].iter().position(|&id| id == hit) {
        ui.set_active(hit, true);
        input.active = Some(hit);
        index as i32
    } else {
        -1
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn front_layer_wins_until_removed() {
        let mut input = unsafe { Box::from_raw(pocket_input_new()) };
        let areas = [[0, 0, 359, 359], [25, 25, 45, 45]];
        unsafe {
            assert_eq!(pocket_input_press(&mut input, areas.as_ptr(), 2, 30, 30), 1);
            assert_eq!(pocket_input_press(&mut input, areas.as_ptr(), 1, 30, 30), 0);
            assert_eq!(pocket_input_press(&mut input, areas.as_ptr(), 2, 46, 45), 0);
            assert_eq!(pocket_input_press(&mut input, areas.as_ptr(), 2, 45, 45), 1);
        }
        pocket_input_release(&mut input);
        assert!(input.active.is_none());
    }
}
