// SPDX-License-Identifier: Apache-2.0
const names = typeof wheelChoices !== "undefined" ? wheelChoices :
    ["麻辣烫", "盖浇饭", "轻食", "麦当劳", "沙拉"];
const colors = [0xa1503a, 0x9f7440, 0x486457, 0x755264, 0x4d6c77, 0x82703e];
const step = 360 / names.length;
let cached, previous;
let start = -1600, from = 0, target = 0, winner = -1, seq = 0;
function angle(now) {
    const p = Math.min(1, Math.max(0, (now - start) / 1550));
    return from + (target - from) * (1 - (1 - p) ** 3);
}
function action(name, now) {
    if (name !== "spin" || now - start < 1550) return;
    from = angle(now) % 360;
    winner = Math.floor(Math.random() * names.length);
    const landing = (360 - (winner + 0.5) * step) % 360;
    target = from + 1080 + (landing - from + 360) % 360;
    start = now;
    cached = null;
    seq++;
}
function frame(now) {
    const spin = now - start < 1550;
    const key = spin ? Math.floor((now-start)/50) : -1;
    if(cached&&key===previous) return cached;
    previous=key;
    const rotation = angle(now) - 90;
    const draw = [["circle",180,170,110,0x392b28],["circle",180,170,106,0xf1bd80]];
    const labels = [[180,40,typeof wheelTitle === "undefined" ? "午餐转盘" : wheelTitle,0xffdec1]];
    const at = (a, r) => [Math.round(180+Math.cos(a*Math.PI/180)*r),
                          Math.round(170+Math.sin(a*Math.PI/180)*r)];
    for (let i=0;i<names.length;i++) {
        const a = rotation + i*step;
        for (let j=0;j<5;j++)
            draw.push(["triangle",180,170,...at(a+step*j/5,103),...at(a+step*(j+1)/5,103),colors[i]]);
        labels.push([...at(a+step/2,77),names[i],0xffeddb]);
    }
    draw.push(["circle",180,170,21,0x332523],["circle",180,170,11,0xe2a96b],
              ["triangle",171,63,189,63,180,78,0xffe3ab]);
    labels.push([180,301,spin?"抽签中":winner<0?"点一下抽签":names[winner],0xffd591]);
    return cached = {theme:"ember", draw, labels, tapRegion:[70,65,220,210,"spin"],items:[],
            sound:seq&&!spin?{name:"chime",seq}:undefined};
}
