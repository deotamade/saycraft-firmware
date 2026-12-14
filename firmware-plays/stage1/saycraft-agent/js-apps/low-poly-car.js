// SPDX-License-Identifier: Apache-2.0
function scene3d() {
    return {
        background: 0x102023,
        meshes: ["box", "cylinder", {
            vertices: [
                [-.65, 0, -.9], [.65, 0, -.9], [.65, 0, .9], [-.65, 0, .9],
                [-.46, .52, -.48], [.46, .52, -.48], [.46, .52, .44], [-.46, .52, .44],
            ],
            triangles: [[0,4,5],[0,5,1],[1,5,6],[1,6,2],[2,6,7],[2,7,3],
                        [3,7,4],[3,4,0],[4,7,6],[4,6,5]],
        }],
    };
}

const objects = [
    [0, 0, -.07, 0, 0, 0, 0, 1.78, .45, 3.32, 0x52d8a3],
    [0, 0, .16, .96, 0, 0, 0, 1.70, .15, 1.32, 0x77edb5],
    [2, 0, .15, -.32, 0, 0, 0, 1, 1, 1, 0x75b0c8],
    [0, 0, .69, -.33, 0, 0, 0, .93, .07, .93, 0x7bebba],
    [0, -.55, .02, 1.67, 0, 0, 0, .31, .12, .045, 0xffeaa3],
    [0, .55, .02, 1.67, 0, 0, 0, .31, .12, .045, 0xffeaa3],
    [0, 0, -.13, -1.67, 0, 0, 0, 1.25, .12, .07, 0xe8806c],
];
for (const x of [-.94, .94]) {
    for (const z of [-.99, .99]) {
        objects.push([1, x, -.22, z, 0, 0, 90, .69, .28, .69, 0x38445e]);
    }
}

let fromYaw = 35, targetYaw = 35, fromPitch = 28, targetPitch = 28, began = 0;
function easing(now) {
    const t = Math.min(1, Math.max(0, (now - began) / 420));
    return 1 - (1 - t) ** 3;
}
function gesture(kind, x, y, now) {
    const progress = easing(now);
    fromYaw = ((fromYaw + (targetYaw - fromYaw) * progress) % 360 + 360) % 360;
    fromPitch += (targetPitch - fromPitch) * progress;
    targetYaw = fromYaw;
    targetPitch = fromPitch;
    if (kind === "swipe_left") targetYaw += 45;
    if (kind === "swipe_right") targetYaw -= 45;
    if (kind === "swipe_up") targetPitch = Math.min(65, fromPitch + 15);
    if (kind === "swipe_down") targetPitch = Math.max(10, fromPitch - 15);
    began = now;
}

function frame(now) {
    const progress = easing(now);
    return {
        theme: "mint",
        scene3d: {
            camera: [fromYaw + (targetYaw - fromYaw) * progress + (now / 160) % 360,
                     fromPitch + (targetPitch - fromPitch) * progress, 4.7],
            objects,
        },
        items: [],
    };
}
function action() {}
