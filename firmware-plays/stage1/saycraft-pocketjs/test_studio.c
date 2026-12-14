/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "js_runtime.h"
#include "js_view.h"

static uint16_t pixels[180*180], depth[180*180], previous[180*180];
static js_3d_vec_t scratch[JS_3D_VERTICES];

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *sample = fopen(argv[1], "rb");
    char script[6001] = {0};
    assert(sample && fread(script,1,6000,sample) && feof(sample));
    fclose(sample);
    js_view_t initial;
    saycraft_js_guest_t *mill = js_view_open_checked(script,&initial,NULL);
    assert(mill);
    for (int t=0; t<=2000; t+=40) {
        js_view_t frame;
        assert(js_view_read(mill,t,"idle",0,NULL,NULL,false,&frame));
        assert(frame.pose.count == 11);
        const js_3d_geometry_t *g = js_view_geometry(mill);
        assert(g && !g->model[0] && g->studio[0] && g->studio[2]);
        float fit = js_3d_fit_distance(g,&frame.pose);
        assert(fit >= 2 && fit < 12);
        js_3d_pose_t orbit = frame.pose;
        orbit.distance = fit;
        orbit.yaw = t * .18f;
        orbit.pitch = t * .085f - 85;
        assert(js_3d_render(g,&orbit,180,false,pixels,depth,scratch));
        for (unsigned i = 0; i < 180; i++) {
            assert(!depth[i] && !depth[179*180+i]);
            assert(!depth[i*180] && !depth[i*180+179]);
        }
        assert(js_3d_render(g,&frame.pose,180,false,pixels,depth,scratch));
        if (!t) memcpy(previous,pixels,sizeof(pixels));
        if (t==600) {
            assert(memcmp(previous,pixels,sizeof(pixels)));
            FILE *image=fopen("windmill","wb");
            assert(image && fwrite(pixels,sizeof(pixels),1,image)==1);
            fclose(image);
        }
    }
    saycraft_js_guest_close(mill);
    puts("procedural windmill passed");
    assert(!saycraft_js_guest_open("function scene3d(){return {meshes:[pocket.loft([[1,1],[0,1]])]}} function frame(){}"));
    assert(!saycraft_js_guest_open("function scene3d(){return {meshes:[pocket.extrude([[0,0],[1,1],[2,2]],1)]}} function frame(){}"));
    const char *names[] = {"roadster","tulip","kitten","cottage","gift"};
    unsigned colors[] = {0xff3821,0xff3266,0xff9522,0xeb4236,0x248aff};
    for (unsigned i=0; i<5; i++) {
        char source[640];
        snprintf(source,sizeof(source),
            "function scene3d(){return {background:0x142038,meshes:['%s']}}"
            "function frame(t){return {theme:'mint',items:[],scene3d:{camera:[%d+t,16,4],"
            "objects:[[0,0,0,0,0,0,0,%.2f,%u]]}}}",names[i],i ? -26 : -48,i >= 3 ? 2.35 : i ? 3.15 : 3.55,colors[i]);
        saycraft_js_guest_t *guest = js_view_open_checked(source,&initial,NULL);
        assert(guest);
        const js_3d_geometry_t *geometry = js_view_geometry(guest);
        assert(geometry && geometry->meshes[0].vertices <= JS_3D_VERTICES);
        for (int t=0; t<360; t+=5) {
            js_view_t view;
            assert(js_view_read(guest,t,"idle",0,NULL,NULL,false,&view));
            assert(js_3d_render(geometry,&view.pose,180,false,pixels,depth,scratch));
            unsigned filled=0;
            for (unsigned j=0; j<180*180; j++) filled += depth[j] != 0;
            assert(filled > 500);
            if (t == 0) {
                FILE *image=fopen(names[i],"wb");
                assert(image && fwrite(pixels,sizeof(pixels),1,image)==1);
                fclose(image);
                memcpy(previous,pixels,sizeof(pixels));
                view.pose.objects[0].color ^= 0xffffff;
                assert(js_3d_render(geometry,&view.pose,180,false,pixels,depth,scratch));
                assert(memcmp(previous,pixels,sizeof(pixels)));
            }
            assert(js_3d_render(geometry,&view.pose,120,false,pixels,depth,scratch));
        }
        saycraft_js_guest_close(guest);
        printf("%s passed\n",names[i]);
    }
    assert(!saycraft_js_guest_open("function scene3d(){return {meshes:['unknown']}} function frame(){}"));
    saycraft_js_guest_t *guest = saycraft_js_guest_open(
        "function scene3d(){return {meshes:['kitten']}} function frame(){return {theme:'mint',items:[],"
        "scene3d:{objects:Array(2).fill([0,0,0,0,0,0,0,1,255])}}}");
    js_view_t view;
    assert(guest && !js_view_read(guest,0,"idle",0,NULL,NULL,false,&view));
    saycraft_js_guest_close(guest);
    return 0;
}
