// SPDX-License-Identifier: Apache-2.0
let rain=true, cached, previous;
function action(name) { if(name==="rain") { rain=!rain; cached=null; } }
function frame(now) {
    const key=Math.floor(now/67);
    if(cached&&key===previous) return cached;
    previous=key;
    const flicker=(phase,speed)=>Math.round(Math.sin(now/speed+phase)*13);
    const draw=[
        ["circle",180,180,115,0x2f211e], ["circle",180,188,83,0x48291e],
        ["rect",71,256,218,10,5,0x6b4530], ["line",124,249,239,227,14,0x7f462c],
        ["line",125,232,236,252,14,0x523027], ["line",127,228,230,248,3,0xce8248],
        ["triangle",100,226,133,120+flicker(1,280),205,226,0x9f442a],
        ["triangle",152,232,185,70+flicker(0,210),245,232,0xb7512f],
        ["triangle",172,225,221,137+flicker(3,170),258,226,0xcf6135],
        ["triangle",125,228,170,118+flicker(3,320),220,230,0xe49148],
        ["triangle",153,230,193,135+flicker(2,260),237,230,0xf7b864],
        ["triangle",155,231,177,179+flicker(1,240),210,231,0xffda86]
    ];
    for(let i=0;i<7;i++){
        const p=(now+i*383)%1700, x=124+i*18+Math.round(Math.sin(p/190+i)*9);
        draw.push(["circle",x,224-Math.round(p/13),2,0xf1a763,230-Math.floor(p/8)]);
    }
    return cached = {theme:"ember",draw,labels:[[180,298,rain?"雨声开":"雨声关",0xe7bea2]],
            tapRegion:[81,267,198,61,"rain"],ambience:rain?"rain":undefined,items:[]};
}
