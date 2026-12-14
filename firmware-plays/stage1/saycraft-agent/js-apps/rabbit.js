// SPDX-License-Identifier: Apache-2.0
let hoppedAt = null;
let hops = 0;

function action(name, now) {
    if (name !== "hop") return;
    hoppedAt = now;
    hops++;
}

function frame(now) {
    const age = hoppedAt === null ? 500 : now - hoppedAt;
    const lift = age < 500 ? 40 * Math.sin(Math.PI * age / 500) : 0;
    const y = 190 - lift;
    return {
        theme: "mint",
        draw: [
            ["circle", 180, 258, 62, 0x336654, 80],
            ["circle", 180, y + 39, 52, 0xeee3d4],
            ["rect", 126, y - 102, 37, 88, 18, 0xfff1df],
            ["rect", 197, y - 102, 37, 88, 18, 0xfff1df],
            ["rect", 136, y - 90, 17, 57, 8, 0xe999a4],
            ["rect", 207, y - 90, 17, 57, 8, 0xe999a4],
            ["circle", 180, y, 66, 0xfff1df],
            ["circle", 155, y - 7, 6, 0x372d34],
            ["circle", 205, y - 7, 6, 0x372d34],
            ["circle", 142, y + 13, 9, 0xf5b8b3],
            ["circle", 218, y + 13, 9, 0xf5b8b3],
            ["triangle", 173, y + 7, 187, y + 7, 180, y + 16, 0xc67786],
            ["line", 180, y + 15, 180, y + 23, 2, 0x78525e],
        ],
        labels: [[180, 305, "Tap to hop", 0xffffff]],
        tapRegion: [88, 72, 184, 214, "hop"],
        sound: hops ? {name: "accent", seq: hops} : undefined,
    };
}
