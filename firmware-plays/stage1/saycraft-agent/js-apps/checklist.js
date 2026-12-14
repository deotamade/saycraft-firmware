// SPDX-License-Identifier: Apache-2.0
const tasks = ["Review notes", "Send the draft", "Pack the badge"];
const done = [false, false, false];

function frame() {
    return {theme: "paper", ring: Math.round(done.filter(Boolean).length * 1000 / tasks.length), items: [
        {type: "title", text: "Today"},
        ...tasks.map((text, index) => ({type: "row", text, checked: done[index], action: "task-" + index})),
        {type: "button", text: "Clear checks", action: "clear", secondary: true},
    ]};
}

function action(name) {
    if (name === "clear") done.fill(false);
    else {
        const index = Number(name.slice(5));
        if (index >= 0 && index < tasks.length) done[index] = !done[index];
    }
}
