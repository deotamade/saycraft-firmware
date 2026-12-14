// SPDX-License-Identifier: Apache-2.0
let cups = 0;
const goal = 8;

function frame() {
    return {theme: "mint", ring: Math.min(1000, cups * 1000 / goal), items: [
        {type: "title", text: "Water tracker"},
        {type: "metric", text: String(cups)},
        {type: "text", text: cups >= goal ? "Daily goal reached" : "Daily goal: 8 cups"},
        {type: "button", text: "Add a cup", action: "add"},
        {type: "button", text: "Undo", action: "undo", secondary: true},
    ]};
}

function action(name) {
    if (name === "add") cups = Math.min(999, cups + 1);
    else if (name === "undo") cups = Math.max(0, cups - 1);
}
