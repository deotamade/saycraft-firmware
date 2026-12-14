// SPDX-License-Identifier: Apache-2.0
const birdX = 105;
const gateSpeed = 58;
const gateHalfGap = 75;
const gateWidth = 37;
const gateSpacing = 190;

let mode = "ready";
let lastFrame = 0;
let velocity = 0;
let birdY = 180;
let score = 0;
let best = 0;
let soundSequence = 0;
let sound;
let gates = [];

function resetRound(now) {
    mode = "play";
    lastFrame = now;
    birdY = 180;
    score = 0;
    sound = null;
    gates = [
        {x: 300, center: 180, passed: false},
        {x: 490, center: 150, passed: false},
        {x: 680, center: 210, passed: false},
    ];
}

function action(name, now) {
    if (name === "start" || name === "restart") resetRound(now);
    else if (name !== "play" || mode !== "play") return;
    velocity = -285;
    sound = {name: "knock", seq: ++soundSequence};
}

function advance(now) {
    const elapsed = lastFrame ? Math.min(0.05, (now - lastFrame) / 1000) : 0;
    lastFrame = now;
    velocity = Math.min(430, velocity + 900 * elapsed);
    birdY += velocity * elapsed;
    for (const gate of gates) {
        gate.x -= gateSpeed * elapsed;
        if (!gate.passed && gate.x + gateWidth < birdX) {
            gate.passed = true;
            score++;
            sound = {name: "tick", seq: ++soundSequence};
            if (score > best) best = score;
        }
        if (gate.x < -gateWidth) {
            gate.x = Math.max(0, ...gates.map(other => other.x)) + gateSpacing;
            gate.center = 120 + Math.floor(Math.random() * 121);
            gate.passed = false;
        }
        if (birdX + 12 > gate.x && birdX - 12 < gate.x + gateWidth &&
            (birdY - 11 < gate.center - gateHalfGap || birdY + 11 > gate.center + gateHalfGap)) mode = "over";
    }
    if (birdY < 18 || birdY > 342) mode = "over";
    if (mode === "over") sound = {name: "error", seq: ++soundSequence};
}

function frame(now) {
    if (mode === "ready") return saycraftArcade.ready({title: "Lantern Flight", art: saycraftArcade.perch()});
    if (mode === "over") {
        return saycraftArcade.result({score, best, art: saycraftArcade.bird(181, 204, 0.63)});
    }
    advance(now);
    const art = gates.flatMap(gate => saycraftArcade.gate(gate.x, gate.center, gateHalfGap));
    art.push(...saycraftArcade.bird(birdX, birdY, 0.56, velocity < 0));
    const view = saycraftArcade.play({score, art});
    if (sound) {
        view.sound = sound;
        sound = null;
    }
    return view;
}
