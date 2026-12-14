// SPDX-License-Identifier: Apache-2.0
let level = null;
let lastSample = 0;
const floor = -60;

function frame(now, device) {
    if (device.micDbfs === null) {
        level = null;
    } else if (level === null || now - lastSample >= 100) {
        level = level === null ? device.micDbfs : 0.45 * level + 0.55 * device.micDbfs;
        lastSample = now;
    }

    return {
        theme: "mint",
        micLevel: true,
        ring: level === null ? 0 : Math.round(1000 * (level - floor) / -floor),
        items: [
            {type: "title", text: "Sound Level"},
            {type: "metric", text: level === null ? "--" : level.toFixed(0)},
            {type: "text", text: level === null ? "Waiting for mic" : "dBFS"},
        ],
    };
}

function action() {}
