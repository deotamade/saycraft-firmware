// SPDX-License-Identifier: Apache-2.0
//! RGB565 targets for clipped PocketJS operations and host-supplied layers.
#[cfg(not(test))]
mod platform {
    use core::alloc::{GlobalAlloc, Layout};
    use core::panic::PanicInfo;

    unsafe extern "C" {
        fn heap_caps_aligned_alloc(alignment: usize, size: usize, caps: u32) -> *mut u8;
        fn free(pointer: *mut u8);
        fn abort() -> !;
    }

    struct EspHeap;

    unsafe impl GlobalAlloc for EspHeap {
        unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
            // PocketJS storage is accessed by the CPU. The panel uses its own DMA buffers.
            const PSRAM_BYTES: u32 = (1 << 10) | (1 << 2); // MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
            unsafe { heap_caps_aligned_alloc(layout.align().max(4), layout.size(), PSRAM_BYTES) }
        }

        unsafe fn dealloc(&self, pointer: *mut u8, _layout: Layout) {
            unsafe { free(pointer) };
        }
    }

    #[global_allocator]
    static HEAP: EspHeap = EspHeap;

    #[panic_handler]
    fn panic(_info: &PanicInfo<'_>) -> ! {
        unsafe { abort() }
    }
}

use pocket_drivers::{DamageRect, FontView, PixelFormat, Rect, RenderResources, Surface, TexView};
use pocket_raster::render_operation;
use pocket_render::Operation;
use pocket_spec::draw_op;

#[repr(C)]
pub struct Target {
    pixels: *mut u8,
    width: u16,
    height: u16,
    clip: [i16; 4],
    byte_swap: bool,
}

struct Resources<'a>(i32, i32, Option<TexView<'a>>);

impl RenderResources for Resources<'_> {
    fn viewport(&self) -> (f32, f32) {
        (self.0 as f32, self.1 as f32)
    }
    fn raster_revision(&self) -> u64 {
        0
    }
    fn texture(&self, handle: i32) -> Option<TexView<'_>> {
        (handle == 1).then_some(self.2).flatten()
    }
    fn font_atlas(&self, _slot: u8) -> Option<FontView<'_>> {
        None
    }
}

fn pair(x: i32, y: i32) -> u32 {
    u32::from(x as u16) | (u32::from(y as u16) << 16)
}

fn draw(target: &Target, bounds: DamageRect, words: &[u32], texture: Option<TexView<'_>>) -> bool {
    let width = i32::from(target.width);
    let height = i32::from(target.height);
    let [x0, y0, x1, y1] = target.clip.map(i32::from);
    let clip = bounds
        .intersect(DamageRect::new(0, 0, width, height))
        .intersect(DamageRect::new(x0, y0, x1, y1));
    if clip.is_empty() {
        return true;
    }
    let stride = width as usize * 2;
    // C supplies the exclusive RGB565 buffer for the duration of the callback.
    let bytes = unsafe { core::slice::from_raw_parts_mut(target.pixels, stride * height as usize) };
    let mut surface = Surface::new(
        bytes,
        Rect::new(0, 0, width as u32, height as u32),
        stride,
        PixelFormat::Rgb565,
    )
    .expect("validated RGB565 buffer");
    let swap = |bytes: &mut [u8]| {
        for y in clip.y0 as usize..clip.y1 as usize {
            let row = y * stride;
            for pixel in
                bytes[row + clip.x0 as usize * 2..row + clip.x1 as usize * 2].chunks_exact_mut(2)
            {
                pixel.swap(0, 1);
            }
        }
    };
    if target.byte_swap {
        swap(surface.pixels_mut());
    }
    let ok = render_operation(
        &Resources(width, height, texture),
        &Operation {
            opcode: words[0],
            words,
            clip,
        },
        &mut surface,
        1,
    )
    .is_ok();
    if target.byte_swap {
        swap(surface.pixels_mut());
    }
    ok
}

/// # Safety
/// The target and its complete RGB565 buffer must be valid and exclusively owned.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pocket_rgb565_rect(
    target: &Target,
    x: i16,
    y: i16,
    w: u16,
    h: u16,
    rgb: u32,
    alpha: u8,
) -> bool {
    // Solid backgrounds can be written directly in panel byte order.
    if alpha == 255 {
        let color = pocket_raster::pack_rgb565(rgb >> 16 & 255, rgb >> 8 & 255, rgb & 255);
        let pixel = if target.byte_swap { color.to_be_bytes() } else { color.to_le_bytes() };
        return clipped_layer(target, x, y, w, h, |surface| {
            let stride = surface.stride_bytes();
            let count = surface.region().width as usize * 2;
            for row in surface.pixels_mut().chunks_mut(stride) {
                // The panel accepts unaligned byte slices. Only use word
                // stores for the aligned middle of the row.
                let row = &mut row[..count];
                if row.as_ptr().align_offset(2) == 0 {
                    // Every bit pattern is valid for u32, with exclusive access.
                    let (head, words, tail) = unsafe { row.align_to_mut::<u32>() };
                    head.copy_from_slice(&pixel[..head.len()]);
                    words.fill(u32::from_ne_bytes([pixel[0], pixel[1], pixel[0], pixel[1]]));
                    tail.copy_from_slice(&pixel[..tail.len()]);
                } else {
                    for out in row.chunks_exact_mut(2) {
                        out.copy_from_slice(&pixel);
                    }
                }
            }
        });
    }
    let (x, y, w, h) = (i32::from(x), i32::from(y), i32::from(w), i32::from(h));
    draw(
        target,
        DamageRect::new(x, y, x + w, y + h),
        &[
            draw_op::RECT,
            pair(x, y),
            pair(w, h),
            rgb_to_abgr(rgb, alpha),
        ],
        None,
    )
}

/// # Safety
/// The target is exclusive and the coverage pointer has width times height bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pocket_rgb565_mask(
    target: &Target,
    coverage: *const u8,
    x: i16,
    y: i16,
    width: u16,
    height: u16,
    rgb: u32,
    alpha: u8,
) -> bool {
    if coverage.is_null() {
        return false;
    }
    // Arc captions are sparse. Leave transparent pixels in panel order.
    clipped_layer(target, x, y, width, height, |surface| {
        let r = surface.region();
        let stride = surface.stride_bytes();
        let mask = unsafe {
            core::slice::from_raw_parts(coverage, usize::from(width) * usize::from(height))
        };
        let (red, green, blue) = ((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
        let color = pocket_raster::pack_rgb565(red, green, blue);
        let solid = if target.byte_swap { color.to_be_bytes() } else { color.to_le_bytes() };
        for (row, dst) in surface.pixels_mut().chunks_mut(stride).enumerate() {
            let start = (r.y as usize + row) * usize::from(width) + r.x as usize;
            for (pixel, &amount) in dst
                .chunks_exact_mut(2)
                .zip(&mask[start..start + r.width as usize])
            {
                if amount == 0 {
                    continue;
                }
                if amount == 255 && alpha == 255 {
                    pixel.copy_from_slice(&solid);
                    continue;
                }
                let opacity = (u32::from(amount) * u32::from(alpha) + 127) / 255;
                let bytes = [pixel[0], pixel[1]];
                let mut color = if target.byte_swap {
                    u16::from_be_bytes(bytes)
                } else {
                    u16::from_le_bytes(bytes)
                };
                pocket_raster::blend_rgb565_pixel(&mut color, red, green, blue, opacity);
                let result = if target.byte_swap {
                    color.to_be_bytes()
                } else {
                    color.to_le_bytes()
                };
                pixel.copy_from_slice(&result);
            }
        }
    })
}

/// Render a layer into a clipped PocketJS surface with panel stride.
/// The source origin can be outside the current strip.
fn clipped_layer(
    target: &Target,
    x: i16,
    y: i16,
    width: u16,
    height: u16,
    paint: impl FnOnce(&mut Surface<'_>),
) -> bool {
    if target.pixels.is_null() || width == 0 || height == 0 {
        return false;
    }
    let (x, y) = (i32::from(x), i32::from(y));
    let [a, b, c, d] = target.clip.map(i32::from);
    let clip = DamageRect::new(a, b, c, d)
        .intersect(DamageRect::new(
            0,
            0,
            target.width.into(),
            target.height.into(),
        ))
        .intersect(DamageRect::new(
            x,
            y,
            x + i32::from(width),
            y + i32::from(height),
        ));
    if clip.is_empty() {
        return true;
    }
    let stride = usize::from(target.width) * 2;
    let start = clip.y0 as usize * stride + clip.x0 as usize * 2;
    let region = Rect::new(
        (clip.x0 - x) as u32,
        (clip.y0 - y) as u32,
        (clip.x1 - clip.x0) as u32,
        (clip.y1 - clip.y0) as u32,
    );
    let bytes = unsafe {
        core::slice::from_raw_parts_mut(target.pixels, stride * usize::from(target.height))
    };
    let Ok(mut surface) = Surface::new(&mut bytes[start..], region, stride, PixelFormat::Rgb565)
    else {
        return false;
    };
    paint(&mut surface);
    true
}

/// # Safety
/// The aligned, exclusive target holds the whole strip. The native painter
/// borrows the prepared layer and writes only the requested span on each row.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pocket_rgb565_layer(
    target: &Target,
    x: i16,
    y: i16,
    side: u16,
    context: *const core::ffi::c_void,
    fill: unsafe extern "C" fn(*const core::ffi::c_void, *mut u16, i32, i32, i32, i32, i32),
) -> bool {
    clipped_layer(target, x, y, side, side, |surface| {
        let r = surface.region();
        let stride = surface.stride_bytes() / 2;
        unsafe {
            fill(
                context,
                surface.pixels_mut().as_mut_ptr().cast(),
                r.x as i32,
                r.y as i32,
                (r.x + r.width) as i32,
                r.height as i32,
                stride as i32,
            );
        }
    })
}

/// # Safety
/// Source and destination are disjoint RGB565 images. The source contains
/// width times height pixels and the destination is exclusively borrowed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn pocket_rgb565_image(
    target: &Target,
    source: *const u16,
    x: i16,
    y: i16,
    width: u16,
    height: u16,
    panel_order: bool,
) -> bool {
    if source.is_null() {
        return false;
    }
    clipped_layer(target, x, y, width, height, |surface| {
        let r = surface.region();
        let stride = surface.stride_bytes();
        let count = r.width as usize * 2;
        let pixels = unsafe {
            core::slice::from_raw_parts(
                source.cast::<u8>(),
                usize::from(width) * usize::from(height) * 2,
            )
        };
        for (row, dst) in surface.pixels_mut().chunks_mut(stride).enumerate() {
            let offset = ((r.y as usize + row) * usize::from(width) + r.x as usize) * 2;
            let src = &pixels[offset..offset + count];
            if panel_order || !target.byte_swap {
                dst[..count].copy_from_slice(src);
            } else {
                for (out, pixel) in dst[..count].chunks_exact_mut(2).zip(src.chunks_exact(2)) {
                    out[0] = pixel[1];
                    out[1] = pixel[0];
                }
            }
        }
    })
}

fn rgb_to_abgr(rgb: u32, alpha: u8) -> u32 {
    (u32::from(alpha) << 24) | ((rgb & 0xff) << 16) | (rgb & 0xff00) | ((rgb >> 16) & 0xff)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn partial_orb_strip_preserves_stride_and_clip() {
        unsafe extern "C" fn fill(
            _: *const core::ffi::c_void,
            dst: *mut u16,
            left: i32,
            top: i32,
            right: i32,
            rows: i32,
            stride: i32,
        ) {
            for y in 0..rows {
                for x in left..right {
                    unsafe {
                        *dst.add((y * stride + x - left) as usize) = ((top + y) * 100 + x) as u16
                    };
                }
            }
        }
        let mut pixels = [0u16; 12];
        let target = Target {
            pixels: pixels.as_mut_ptr().cast(),
            width: 4,
            height: 3,
            clip: [1, 1, 3, 3],
            byte_swap: true,
        };
        assert!(unsafe { pocket_rgb565_layer(&target, -40, -20, 360, core::ptr::null(), fill) });
        assert_eq!(pixels, [0, 0, 0, 0, 0, 2141, 2142, 0, 0, 2241, 2242, 0]);
    }

    #[test]
    fn clipped_cover_and_native_mesh_use_their_own_byte_order() {
        let mut pixels = [0u16; 6];
        let target = Target {
            pixels: pixels.as_mut_ptr().cast(),
            width: 3,
            height: 2,
            clip: [0, 0, 2, 2],
            byte_swap: true,
        };
        let source = [0u16, 1, 2, 3, 4, 5, 6, 7, 8];
        for panel in [true, false] {
            assert!(unsafe { pocket_rgb565_image(&target, source.as_ptr(), -1, -1, 3, 3, panel) });
            let expected = [4u16, 5, 0, 7, 8, 0];
            assert_eq!(
                pixels,
                if panel {
                    expected
                } else {
                    expected.map(u16::swap_bytes)
                }
            );
        }
    }

    #[test]
    fn swapped_rect_preserves_pixels_outside_viewport() {
        let mut pixels = [0u8; 32];
        let target = Target {
            pixels: pixels.as_mut_ptr(),
            width: 4,
            height: 4,
            clip: [1, 1, 3, 3],
            byte_swap: true,
        };
        assert!(unsafe { pocket_rgb565_rect(&target, 0, 0, 4, 4, 0xff0000, 255) });
        for y in 0..4 {
            for x in 0..4 {
                let expected = if (1..3).contains(&x) && (1..3).contains(&y) {
                    [0xf8, 0]
                } else {
                    [0, 0]
                };
                let offset = (y * 4 + x) * 2;
                assert_eq!(pixels[offset..offset + 2], expected);
            }
        }
    }

    #[test]
    fn mask_composites_opaque_and_transparent_glyph_pixels() {
        let mut pixels = [0u8; 4];
        let target = Target {
            pixels: pixels.as_mut_ptr(),
            width: 2,
            height: 1,
            clip: [0, 0, 2, 1],
            byte_swap: true,
        };
        let mask = [255u8, 0];
        assert!(unsafe { pocket_rgb565_mask(&target, mask.as_ptr(), 0, 0, 2, 1, 0xff0000, 255) });
        assert_eq!(pixels, [0xf8, 0, 0, 0]);
    }
}
