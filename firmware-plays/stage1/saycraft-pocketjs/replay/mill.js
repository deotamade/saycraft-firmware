// saycraft-js
function scene3d(){
  var tower=pocket.loft([[-1.5,.62],[-.2,.5],[1.02,.38]],8);
  var roof=pocket.loft([[.98,.6],[1.3,.43],[1.86,.05]],8);
  var blade=pocket.extrude([[.1,.05],[.34,.2],[1.5,.15],[1.58,0],[.22,-.08]],.06);
  return {background:0x8fc7ee,meshes:[tower,roof,blade,'sphere','box','cylinder']};
}
function frame(now){
  var a=(now/1000)*70%360;
  var o=[
    [5,0,-1.56,0,0,0,0,2.3,.12,2.3,0x5fa85b],
    [0,0,0,0,0,0,0,1,1,1,0xf2e6c8],
    [1,0,0,0,0,0,0,1,1,1,0xc9281e],
    [4,0,-1.2,-.57,0,0,0,.36,.72,.12,0x6b4423],
    [4,0,.28,-.43,0,0,0,.22,.26,.1,0x35506b],
    [2,0,1.12,-.6,0,0,a,1,1,1,0xfff7e8],
    [2,0,1.12,-.6,0,0,a+90,1,1,1,0xfff7e8],
    [2,0,1.12,-.6,0,0,a+180,1,1,1,0xfff7e8],
    [2,0,1.12,-.6,0,0,a+270,1,1,1,0xfff7e8],
    [3,0,1.12,-.66,0,0,0,.2,.2,.2,0xc9281e]
  ];
  return {theme:'mint',items:[],scene3d:{camera:[18+4*Math.sin(now/2600),10,7.2],objects:o}};
}
