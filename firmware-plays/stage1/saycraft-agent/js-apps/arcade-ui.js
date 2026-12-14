// SPDX-License-Identifier: Apache-2.0
(() => {
    const night = 0x0b2025;
    const field = 0x102b2e;
    const paper = 0xe9ead2;
    const quiet = 0x97b8a9;
    const gold = 0xf7b261;
    const ink = 0x152629;

    function sky() {
        return [
            ["rect", 0, 0, 360, 360, 0, night],
            ["circle", 180, 176, 151, field],
            ["arc", 180, 180, 165, 135, 225, 1, 0x274946],
            ["arc", 180, 180, 165, 315, 405, 1, 0x274946],
            ...[[76,130,2],[103,57,2],[191,62,2],[255,76,2],[295,128,2],
                [69,223,2],[280,217,2],[119,282,2],[257,263,2]]
                .map(([x,y,r]) => ["circle", x, y, r, 0xbfd9bf, 122]),
        ];
    }

    function label(x, y, text, color, size = 20) {
        return [x, y, text, color, 255, size];
    }

    function frame(art, chrome, labels, tapRegion) {
        const background = sky();
        // Keep the controls within the renderer's 48-command budget.
        const room = 48 - background.length - chrome.length;
        return {
            theme: "mint",
            items: [],
            draw: background.concat(art.slice(0, room), chrome),
            labels,
            tapRegion,
        };
    }

    const button = () => ["rect", 105, 250, 150, 46, 23, gold];
    const digits = value => String(Math.max(0, Math.floor(value))).padStart(2, "0");

    function ready({title, art = [], buttonText = "Start"}) {
        return frame(art, [button()], [
            label(180, 93, title, paper, 32),
            label(180, 273, buttonText, ink),
        ], [105, 250, 150, 46, "start"]);
    }

    function play({score, art = [], hint, previewTap}) {
        const chrome = score === undefined ? [] : [["rect", 144, 52, 72, 44, 21, 0x1c413d]];
        const labels = score === undefined ? [] : [label(180, 74, digits(score), paper, 32)];
        if (hint !== undefined) labels.push(label(180, 280, hint, quiet));
        const view = frame(art, chrome, labels, [0, 0, 360, 360, "play"]);
        if (previewTap !== undefined) view.previewTap = previewTap;
        return view;
    }

    function result({score, best, art = [], title = "Round complete", buttonText = "Play again"}) {
        const labels = [
            label(180, 82, title, quiet),
            label(180, 130, digits(score), paper, 32),
        ];
        if (best !== undefined) labels.push(label(180, 164, "BEST " + digits(best), gold));
        labels.push(label(180, 273, buttonText, ink));
        return frame(art, [button()], labels, [105, 250, 150, 46, "restart"]);
    }

    function bird(x, y, scale = 1, wingUp = false) {
        const dot = (dx, dy, radius, color) =>
            ["circle", x + dx * scale, y + dy * scale, radius * scale, color];
        const triangle = (ax, ay, bx, by, cx, cy, color) =>
            ["triangle", x + ax * scale, y + ay * scale, x + bx * scale,
                y + by * scale, x + cx * scale, y + cy * scale, color];
        return [
            triangle(-18,4,-50,-8,-36,12,0xbc634d),
            triangle(-17,10,-48,15,-28,22,0xed8c57),
            dot(-6,7,25,0xc87555), dot(-2,4,23,gold), dot(6,14,16,0xffce88),
            dot(17,-8,19,gold), triangle(29,-10,48,-3,29,4,0xffca65),
            dot(23,-10,6,0xfff0cc), dot(25,-10,3.4,ink), dot(26,-11.5,1.1,0xfbf6dc),
            dot(21,2,3.5,0xf58c68),
            triangle(-19,7,-37,wingUp ? -28 : 23,-2,13,0xe58c64),
            triangle(-18,8,-27,wingUp ? -16 : 21,1,11,0xffd297),
        ];
    }

    function perch() {
        return [
            ["circle", 180, 178, 57, 0x274843],
            ["arc", 180, 178, 62, 202, 325, 2, 0x69856a],
            ...bird(179, 173, 1.17, true),
        ];
    }

    function gate(x, center, halfGap = 53) {
        const top = Math.max(22, Math.min(340, center - halfGap));
        const bottom = Math.max(0, Math.min(338, center + halfGap));
        const trim = (left, y, width, height, radius, color) => {
            const from = Math.max(0, left), to = Math.min(360, left + width);
            return to - from >= 1 && height >= 1
                ? [["rect", from, y, to - from, height, Math.min(radius, (to - from) / 2), color]]
                : [];
        };
        const light = x + 18.5;
        return [
            ...trim(x,0,37,top,10,0x376e59), ...trim(x,bottom,37,360-bottom,10,0x376e59),
            ...trim(x-3,top-10,43,10,5,0x659476), ...trim(x-3,bottom,43,10,5,0x659476),
            ...(light >= 0 && light <= 359
                ? [["circle",light,top-19,4,gold],["circle",light,bottom+19,4,gold]] : []),
        ];
    }

    Object.defineProperty(globalThis, "saycraftArcade", {
        value: Object.freeze({
            screens: Object.freeze({ready, play, result}),
            ready: ({title, art = perch(), buttonText = "Tap to fly"}) => {
                const view = ready({title, art, buttonText});
                view.tapRegion = [0, 0, 360, 360, "start"];
                return view;
            },
            play,
            result: ({title = "Flight complete", buttonText = "Fly again", ...options}) =>
                result({...options, title, buttonText}),
            bird, perch, gate,
        }),
    });
})();
