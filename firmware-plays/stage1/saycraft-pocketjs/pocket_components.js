// SPDX-License-Identifier: Apache-2.0
(() => {
    "use strict";

    const themes = ["mint", "paper", "pixel", "ember"];
    function theme(value, fallback) {
        return themes.includes(value) ? value : fallback;
    }

    function text(value, fallback) {
        return typeof value === "string" && value ? value : fallback;
    }

    function number(value, fallback, min, max) {
        return typeof value === "number" && Number.isFinite(value)
            ? Math.max(min, Math.min(max, Math.round(value))) : fallback;
    }

    function button(label, action, secondary = false) {
        return {type: "button", text: label, action, secondary};
    }

    function timer(options = {}) {
        const duration = number(options.minutes, 25, 1, 120) * 60000;
        let remaining = duration;
        let deadline = null;
        let completed = 0;
        function update(now) {
            if (deadline !== null && now >= deadline) {
                remaining = 0;
                deadline = null;
                completed++;
            }
        }
        return {
            frame(now) {
                update(now);
                const left = deadline === null ? remaining : deadline - now;
                const seconds = Math.ceil(left / 1000);
                const clock = String(Math.floor(seconds / 60)).padStart(2, "0") + ":" +
                    String(seconds % 60).padStart(2, "0");
                const primary = deadline !== null ? "Pause" : left === 0 ? "Restart" :
                    left === duration ? "Start" : "Resume";
                return {theme: theme(options.theme, "ember"), ring: Math.round(1000 * left / duration),
                    sound: completed ? {name: "chime", seq: completed} : undefined,
                    items: [{type: "title", text: text(options.title, "Focus timer")},
                        {type: "metric", text: clock}, button(primary, "toggle"), button("Reset", "reset", true)]};
            },
            action(name, now) {
                update(now);
                if (name === "reset") {
                    remaining = duration;
                    deadline = null;
                } else if (name === "toggle" && deadline !== null) {
                    remaining = deadline - now;
                    deadline = null;
                } else if (name === "toggle") {
                    if (remaining === 0) remaining = duration;
                    deadline = now + remaining;
                }
            }
        };
    }

    function counter(options = {}) {
        const initial = number(options.value, 0, -99999, 99999);
        const step = number(options.step, 1, 1, 99999);
        let value = initial;
        return {
            frame() {
                return {theme: theme(options.theme, "mint"), items: [
                    {type: "title", text: text(options.title, "Counter")}, {type: "metric", text: String(value)},
                    button("+", "plus"), button("-", "minus", true), button("Reset", "reset", true),
                ]};
            },
            action(name) {
                if (name === "reset") value = initial;
                if (name === "plus") value = Math.min(99999, value + step);
                if (name === "minus") value = Math.max(-99999, value - step);
            }
        };
    }

    function checklist(options = {}) {
        const items = Array.isArray(options.items) ?
            options.items.slice(0, 30).filter(value => typeof value === "string" && value) : [];
        const checked = items.map(() => false);
        const pageSize = 3;
        let page = 0;
        return {
            frame() {
                const start = page * pageSize;
                const rows = items.slice(start, start + pageSize).map((label, row) => ({
                    type: "row", text: label, checked: checked[start + row], action: "item" + row,
                }));
                const content = rows.length ? rows : [{type: "text", text: "No items"}];
                if (items.length > pageSize) content.push(button("Next", "next", true));
                return {theme: theme(options.theme, "paper"), items: [
                    {type: "title", text: text(options.title, "Checklist")}, ...content,
                ]};
            },
            action(name) {
                if (name === "next") {
                    page = (page + 1) % Math.max(1, Math.ceil(items.length / pageSize));
                    return;
                }
                if (!/^item[0-2]$/.test(name)) return;
                const index = page * pageSize + Number(name[4]);
                if (index < checked.length) checked[index] = !checked[index];
            }
        };
    }

    // Cross sections are supplied once, in scene3d(). Winding is outward.
    function joinRings(rings) {
        const n = rings[0].length, top = n*(rings.length-1);
        const triangles = [];
        for (let i=1; i<n-1; i++) triangles.push([0,i,i+1], [top,top+i+1,top+i]);
        for (let j=0; j<top; j+=n) {
            for (let i=0; i<n; i++) {
                const a=j+i, b=j+(i+1)%n;
                triangles.push([a,a+n,b],[b,a+n,b+n]);
            }
        }
        return {vertices:rings.flat(), triangles, studio:true};
    }

    function loft(profile, sides=8) {
        if (!Array.isArray(profile) || profile.length<2 || !Number.isInteger(sides) ||
            sides<3 || sides>24 || sides*profile.length>130) throw new Error("Invalid loft size");
        let last = -Infinity;
        return joinRings(profile.map(([y,rx,rz=rx,x=0,z=0]) => {
            if (![x,y,z,rx,rz].every(Number.isFinite) || y<=last || rx<=0 || rz<=0)
                throw new Error("Use ascending loft heights and positive radii");
            last=y;
            return Array.from({length:sides},(_,i)=>{
                const a=2*Math.PI*i/sides;
                return [x+rx*Math.cos(a),y,z+rz*Math.sin(a)];
            });
        }));
    }

    function extrude(points, depth) {
        if (!Array.isArray(points) || points.length<3 || points.length>65 ||
            !Number.isFinite(depth) || depth<=0) throw new Error("Invalid extrusion size");
        const shape = points.map(([x,y]) => {
            if (!Number.isFinite(x) || !Number.isFinite(y)) throw new Error("Invalid outline");
            return [x,y];
        });
        const area = shape.reduce((sum,[x,y],i) => {
            const [u,v] = shape[(i+1)%shape.length];
            return sum+x*v-y*u;
        },0);
        if (area>0) shape.reverse();
        for (let i=0; i<shape.length; i++) {
            const [x,y]=shape[i], [u,v]=shape[(i+1)%shape.length];
            for (let j=0; j<shape.length; j++) {
                if (i===j || j===(i+1)%shape.length) continue;
                const [a,b]=shape[j];
                if ((u-x)*(b-y)>=(v-y)*(a-x)) throw new Error("Use a strictly convex outline");
            }
        }
        return joinRings([-depth/2,depth/2].map(z => shape.map(([x,y])=>[x,y,z])));
    }

    function play(kind) {
        if (!["maze", "pinball", "tennis", "spinner"].includes(kind)) throw new Error("Unknown Pocket play");
        return {
            frame() {
                return {theme: "pixel", motion: kind === "maze", diorama: kind, items: []};
            }
        };
    }

    Object.defineProperty(globalThis, "pocket", {
        value: Object.freeze({timer, counter, checklist, play, loft, extrude}), writable: false, configurable: false,
    });
})();
