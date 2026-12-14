// SPDX-License-Identifier: Apache-2.0
const sleeping = [
    "................", "...o.....o......", "..oao...oao.....", "..oaaaooaaao....",
    "..oaaaaaaaaao...", "..oaaaaaaaaao...", "..oaaoaaaoaao...", "..oaaaaaaaaao...",
    "...oaaaoaaao....", "..oaaaaaaaaaao..", ".oaaaaaaaaaaaao.", ".oaaaoooooaaao..",
    "..ooooooooooo...", "................"
];
const awake = [
    "...o.....o......", "..oao...oao.....", "..oaaaooaaao....", ".oaaaaaaaaaao...",
    ".oaaaoaaaoaao...", ".oaaaawaaawao...", ".oapaaooapao....", "..oaaaaaaaao....",
    "...oaaaaaao.....", "...oaaaaoao.o...", "...oaaaaoaooa...", "....oooooooo....",
    "................", "................"
];
const ink={o:0x573846,a:0xf1ae76,w:0xfff6d9,p:0xf28683};
let awakeUntil=0, quietSince=null, listening=false, cached, previous;
function wake(now) { awakeUntil=now+3400; }
function action(name, now) { if(name==="pet") wake(now); }
function frame(now, device) {
    const db=device.micDbfs;
    if (db === null) {
        quietSince = null;
        listening = false;
    } else if (db < -40) {
        quietSince ??= now;
        if (now - quietSince >= 500) listening = true;
    } else {
        quietSince = null;
        if (db > -31 && listening) {
            listening = false;
            wake(now);
        }
    }
    const active=now<awakeUntil, bob=active?0:Math.floor(now/600)%2*2;
    const key=active?1:bob;
    if(cached&&key===previous) return cached;
    previous=key;
    const rows=active?awake:sleeping;
    const draw=[["circle",180,168,103,0x29213e],["rect",98,246,164,13,6,0x352240]];
    for(let y=0;y<rows.length;y++) {
        const row=rows[y], first=row.search(/[^.]/);
        if(first<0) continue;
        const last=row.lastIndexOf("o"), py=87+y*11+bob;
        draw.push(["rect",103+first*10,py,(last-first+1)*10,11,0,ink.o]);
        if(last-first>1) draw.push(["rect",113+first*10,py,(last-first-1)*10,11,0,ink.a]);
        for(let x=first+1;x<last;x++) {
            if(row[x]==="w"||row[x]==="p"||(row[x]==="o"&&x>first+1&&x<last-1))
                draw.push(["rect",103+x*10,py,10,11,0,ink[row[x]]]);
        }
    }
    return cached = {theme:"pixel",draw,labels:[[180,302,active?"醒了":"睡觉中",0xf5c58e]],
            items:[],tapRegion:[69,67,222,200,"pet"],micLevel:true};
}
