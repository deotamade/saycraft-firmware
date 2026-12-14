// SPDX-License-Identifier: Apache-2.0
const captions = {
    idle: "Tap Record", recording: "Recording", stopping: "Saving",
    ready: "Clip ready", playing: "Playing", error: "Audio unavailable",
};

function frame(now, device) {
    const state = device.recorder;
    const seconds = Math.floor(device.durationMs / 1000);
    const clock = String(Math.floor(seconds / 60)).padStart(2, "0") + ":" +
        String(seconds % 60).padStart(2, "0");
    const items = [
        {type: "title", text: "Voice memo"},
        {type: "metric", text: clock},
        {type: "text", text: captions[state] || captions.idle},
    ];
    if (state === "recording" || state === "playing") {
        items.push({type: "button", text: "Stop", action: "stop"});
    } else if (state !== "stopping") {
        items.push({type: "button", text: "Record", action: "record"});
        if (device.durationMs > 0) items.push({type: "button", text: "Play", action: "play", secondary: true});
    }
    return {theme: "ember", items};
}

function action(name) {
    return "recorder:" + name;
}
