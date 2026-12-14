// SPDX-License-Identifier: Apache-2.0
const rows = [
    "#########",
    "#S#.....#",
    "#.#.###.#",
    "#...#...#",
    "#####.###",
    "#.....#.#",
    "#.#####.#",
    "#......E#",
    "#########",
];

function frame(now, device) {
    const won = device.mazeWon;
    return {
        theme: "mint",
        maze: {rows, wall: 0x30586a, floor: 0x121e29, ball: 0xffbc65, goal: 0x83e9a8},
        sound: won ? {name: "chime", seq: 1} : undefined,
        items: [],
    };
}

function action() {}
