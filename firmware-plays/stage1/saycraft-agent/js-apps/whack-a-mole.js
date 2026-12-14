// SPDX-License-Identifier: Apache-2.0
const screens = saycraftArcade.screens;
const holes = [[100, 198], [180, 142], [260, 198]];
const roundLength = 12000;
const moleInterval = 900;
const hitRadius = 24;

let started;
let score = 0;
let best = 0;
let lastHit = -1;
let soundSequence = 0;

function action(name, now, x, y) {
    if (name === "start" || name === "restart") {
        started = now;
        score = 0;
        lastHit = -1;
        return;
    }
    if (name !== "play" || started === undefined || now >= started + roundLength) return;
    const slot = Math.floor((now - started) / moleInterval);
    const [cx, cy] = holes[slot % holes.length];
    if (slot === lastHit || (x - cx) ** 2 + (y - cy) ** 2 > hitRadius ** 2) return;
    lastHit = slot;
    score++;
    best = Math.max(score, best);
    return {name: "knock", seq: ++soundSequence};
}

function mole(x, y) {
    return [
        ["circle", x, y - 6, 22, 0xbd855d],
        ["circle", x - 8, y - 9, 3, 0x19282a],
        ["circle", x + 8, y - 9, 3, 0x19282a],
        ["circle", x, y + 1, 6, 0xffbd85],
    ];
}

function frame(now) {
    if (started === undefined) return screens.ready({title: "Whack-a-Mole", art: mole(180, 177)});
    if (now >= started + roundLength) return screens.result({score, best, art: mole(180, 205)});

    const slot = Math.floor((now - started) / moleInterval);
    const art = holes.map(([x, y]) => ["circle", x, y + 4, 27, 0x31524d]);
    const target = holes[slot % holes.length];
    if (slot !== lastHit) art.push(...mole(...target));
    const seconds = Math.ceil((started + roundLength - now) / 1000);
    return screens.play({score, art, hint: `${seconds}s`, previewTap: target});
}
