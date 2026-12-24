// Original network mark, multisize 32-bit Windows icon. Run only to regenerate the asset.
const sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128];
const data = Buffer.alloc(6 + sizes.length*16);
data.writeUInt16LE(1,2);
data.writeUInt16LE(sizes.length,4);
let offset=data.length;
const blocks=sizes.map((s,i)=>{
  const p=6+16*i;
  const b=Buffer.alloc(40+4*s*s+Math.ceil(s/32)*4*s);
  data[p]=data[p+1]=s;
  data.writeUInt16LE(1,p+4); data.writeUInt16LE(32,p+6);
  data.writeUInt32LE(b.length,p+8); data.writeUInt32LE(offset,p+12);
  offset+=b.length;
  b.writeUInt32LE(40);b.writeUInt32LE(s,4);b.writeUInt32LE(2*s,8);
  b.writeUInt16LE(1,12);b.writeUInt16LE(32,14);
  for(let j=0;j<s*s;j++){
    let rgb=[0,0,0], n=0;
    for(let a=0;a<16;a++){
      const x=(j%s+((a%4)+.5)/4)*40/s,y=(s-1-Math.floor(j/s)+(Math.floor(a/4)+.5)/4)*40/s;
      if(Math.hypot(Math.max(0,Math.abs(x-20)-8),Math.max(0,Math.abs(y-20)-8))>11.5)continue;
      let c=[99,71,184];
      if(x>=11&&x<=29&&Math.abs(Math.abs(y-20)-(x-11)*.54)<1.6)c=[255,255,255];
      for(const [u,v] of [[11,20],[28,11],[28,29]]){
        if(Math.hypot(x-u,y-v)<4.7)c=u==11?[174,245,220]:[255,255,255];
      }
      n++;for(let k=0;k<3;k++)rgb[k]+=c[k];
    }
    for(let k=0;k<3;k++)b[40+4*j+k]=Math.round(rgb[2-k]/n)||0;
    b[43+4*j]=Math.round(255*n/16);
  } return b;
});
require('fs').writeFileSync(__dirname+'/ICM.ico',Buffer.concat([data,...blocks]));
