// SPDX-License-Identifier: Apache-2.0
const presets = [15, 25, 50];
let selected = 1;
let duration = presets[selected] * 60 * 1000;
let remaining = duration;
let deadline = null;
let completed = 0;

function frame(now) {
    if (deadline !== null && now >= deadline) {
        remaining = 0;
        deadline = null;
        completed++;
    }
    const left = deadline === null ? remaining : deadline - now;
    const seconds = Math.ceil(left / 1000);
    const clock = String(Math.floor(seconds / 60)).padStart(2, "0") + ":" +
        String(seconds % 60).padStart(2, "0");
    const running = deadline !== null;
    const status = running ? "Stay with one task" :
        left === 0 ? "Session complete" : left === duration ? "Swipe left or right" : "Session paused";
    const primary = running ? "Pause" : left === 0 ? "Restart" : left === duration ? "Start" : "Resume";
    return {theme: "ember", ring: Math.round(left * 1000 / duration),
        sound: completed ? {name: "chime", seq: completed} : undefined, items: [
        {type: "title", text: "Focus timer"},
        {type: "metric", text: clock},
        {type: "text", text: status},
        {type: "button", text: primary, action: "toggle"},
        {type: "button", text: "Reset", action: "reset", secondary: true},
    ]};
}

function action(name, now) {
    if (name === "reset") {
        remaining = duration;
        deadline = null;
    } else if (name === "toggle" && deadline !== null) {
        remaining = Math.max(0, deadline - now);
        deadline = null;
    } else if (name === "toggle") {
        if (remaining === 0) remaining = duration;
        deadline = now + remaining;
    }
}

function gesture(kind) {
    if (deadline !== null) return;
    const shift = kind === "swipe_left" ? 1 : -1;
    selected = (selected + shift + presets.length) % presets.length;
    duration = presets[selected] * 60 * 1000;
    remaining = duration;
}
