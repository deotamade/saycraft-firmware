// SPDX-License-Identifier: Apache-2.0
let fill = 550;

function frame() {
    return {
        theme: "mint",
        physics: {kind: "liquid", fill, color: 0x329cdb},
        items: [
            {type: "title", text: "Water"},
            {type: "button", text: "Less", action: "less", secondary: true},
            {type: "button", text: "More", action: "more"},
        ],
    };
}

function action(name) {
    if (name === "less") fill = Math.max(100, fill - 100);
    if (name === "more") fill = Math.min(900, fill + 100);
}
