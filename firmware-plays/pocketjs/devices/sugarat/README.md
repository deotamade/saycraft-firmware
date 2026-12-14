# PocketJS for Sugarat ESP32-S3

This device adapter targets the PocketJS engine layout at 614a4c26368a41df9e8a87500863a75baba841a6. The target is a 360 × 360 display with swapped RGB565 pixels. The ESP-IDF component owns the display task callbacks, panel damage, input capture, timer queue, bitmap font lookup, icon masks and overlay composition. It uses PocketJS core for clipped hit regions and active state, and PocketJS raster for drawing.

Compile input.rs, surface.rs and wide_stack.rs as modules of the firmware Rust static library with alloc and the PocketJS core, drivers, spec, raster and render crates. The surface module provides the ESP heap allocator and panic handler. Stage the component with stage_board.prepare(stage, badge, launcher) in a fresh build tree with the Sugarat board and launcher component sources. The script ports the shared board callbacks, control center and Wi-Fi views to the pui functions in pocket_ui.h. It reads Montserrat bitmap tables and the independent Nayuki QR encoder from the vendor tree. Keep their license notices. The launcher uses stage_board.stage_display with its own source tree and adds page transitions, disc images and curved labels. New controls and layouts require explicit integration.

The display task owns the object tree, hit targets, text cache and scratch surface. Only the panel completion callback releases the transfer buffer. An alpha icon uses the board's four bytes per pixel storage for a grayscale RGB565 image and a scaled coverage mask. Frame callbacks can paint clipped regions. Deferred callbacks must own their arguments until execution. Run verify.py on the IDF build directory before deploying the application image.

Pointer polling starts at 10 ms and returns to the same interval after interaction. Rendering and panel transfers share the display task, so a busy frame can delay a read. A captured control cancels its click when travel exceeds the driver limit, even if the finger returns. A full-screen gesture owner can call `pui_press_feedback` on a row or icon and clear it with `NULL` when a drag begins. Release, screen replacement and target deletion clear the highlight.

The launcher uses 14 pixels of tap tolerance for list and market gestures. A tap selects the item at the initial contact. Home tiles accept four extra pixels around their edges and retain their separate travel limit.

Animation time includes the previous frame’s rendering and transfer. An animation update paints its pending damage in the same display pass. Opaque, square-cornered launcher pages hide earlier siblings up to the moving edge. A draw callback can run for several disjoint clips or skip a covered region, so keep state changes in input and timer callbacks.

For a device comparison, enable the launcher serial test input. Use the same catalog, network and gestures on both builds. The board’s `swipe prof` reports UI loop gaps and transfer counts. A transfer can cover a fraction of the display. The launcher’s `frames, worst gap` line measures animation callbacks. Neither count measures panel refresh rate.

This directory is a source overlay. A host may supply this adapter via POCKETJS_SUGARAT_DIR while building against a separate pinned engine checkout. The newer desktop engine layout has not been validated with this firmware.
