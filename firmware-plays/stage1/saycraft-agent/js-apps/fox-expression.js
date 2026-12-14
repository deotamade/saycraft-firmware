// SPDX-License-Identifier: Apache-2.0
function frame(now) {
    const phase = now % 4200;
    const bob = Math.round(Math.sin(now / 440) * 5);
    const blink = phase > 2750 && phase < 2940;
    const wink = phase > 1050 && phase < 1550;
    const happy = phase > 650 && phase < 1950;
    const line = (x, y, xx, yy, width, ink) => ["line", x, y + bob, xx, yy + bob, width, ink];
    const dot = (x, y, r, ink, opacity = 255) => ["circle", x, y + bob, r, ink, opacity];
    const ear = (x, y, xx, yy, xxx, yyy, ink) => ["triangle", x, y + bob, xx, yy + bob, xxx, yyy + bob, ink];
    const smile = (r, start, end, ink) => ["arc", 180, 207 + bob, r, start, end, 5, ink];
    const cocoa = 0x412033;
    const draw = [
        dot(180, 184, 134, 0x3f2546),
        ["arc", 180, 182 + bob, 141, 208, 341, 2, 0xffc197, 105],
        dot(180, 197, 98, 0x231730),
        ear(96, 165, 95, 80, 164, 133, 0xc9564c),
        ear(264, 165, 265, 80, 196, 133, 0xc9564c),
        ear(105, 141, 106, 98, 150, 133, 0xf58c86),
        ear(255, 141, 254, 98, 210, 133, 0xf58c86),
        dot(180, 183, 91, 0xd45e48),
        dot(180, 171, 82, 0xf78e59),
        dot(151, 210, 46, 0xffcf9f),
        dot(209, 210, 46, 0xffcf9f),
        dot(180, 219, 42, 0xffdcb2),
        dot(130, 199, 13, 0xf78a88, 190),
        dot(230, 199, 13, 0xf78a88, 190),
        line(140, 152, 155, happy ? 147 : 150, 4, 0x9c4a48),
        line(205, happy ? 147 : 150, 220, 152, 4, 0x9c4a48),
        ear(169, 191, 191, 191, 180, 204, cocoa),
        smile(happy ? 24 : 17, 14, 166, cocoa),
    ];
    for (const x of [148, 212]) {
        if (blink || (wink && x === 212)) {
            draw.push(line(x - 9, 175, x, 170, 4, cocoa), line(x, 170, x + 9, 175, 4, cocoa));
        } else {
            draw.push(dot(x, 175, 10, cocoa), dot(x - 3, 172, 3, 0xfff3e9));
        }
    }
    if (happy) {
        const pulse = 5 + Math.round(3 * Math.sin(now / 110));
        draw.push(line(73 - pulse, 154, 73 + pulse, 154, 2, 0xffdf8c));
        draw.push(line(73, 154 - pulse, 73, 154 + pulse, 2, 0xffdf8c));
        draw.push(line(279 - pulse, 211, 279 + pulse, 211, 2, 0xffdf8c));
        draw.push(line(279, 211 - pulse, 279, 211 + pulse, 2, 0xffdf8c));
    }
    return {theme: "ember", draw, items: []};
}

function action() {}
