// saycraft-js
function scene3d(){
  var body=pocket.loft([[-1.72,.3],[-1.5,.3],[-1.38,.44],[-.8,.56],[.6,.56],[1,.5]],6);
  var nose=pocket.loft([[.98,.56],[1.5,.36],[2.05,.03]],6);
  var fin=pocket.extrude([[.4,-.45],[1.12,-1.5],[.92,-1.72],[.4,-1.3]],.08);
  var flame=pocket.loft([[-2.4,.02],[-1.74,.26]],6);
  return {background:0x0b1026,meshes:[body,nose,fin,flame,'sphere']};
}
function frame(now){
  var a=(now/1000)*24%360;
  var r=a*Math.PI/180;
  var s=Math.sin(r),c=Math.cos(r);
  var pulse=1+.12*Math.sin(now/140);
  var o=[
    [0,0,0,0,0,0,a,1,1,1,0xf4f1ea],
    [1,0,0,0,0,0,a,1,1,1,0xe8442e],
    [2,0,0,0,0,0,a,1,1,1,0xe8442e],
    [2,0,0,0,0,0,a+120,1,1,1,0xe8442e],
    [2,0,0,0,0,0,a+240,1,1,1,0xe8442e],
    [3,0,0,0,0,0,a,pulse,1,pulse,0xffa62b],
    [4,-.5*s,.3,-.5*c,0,0,0,.36,.36,.12,0x39465e],
    [4,-.57*s,.3,-.57*c,0,0,0,.25,.25,.14,0x7fd4ff]
  ];
  return {theme:'ember',items:[],scene3d:{camera:[-24,8,8.6],objects:o}};
}
