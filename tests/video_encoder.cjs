// Run with node tests/video_encoder.cjs. No browser, network or npm packages.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const context = vm.createContext({performance});
for (const name of ['mpeg-preview.js','mpeg-encoder.js']) {
  vm.runInContext(fs.readFileSync(path.join(__dirname,'../web',name),'utf8'),context);
}
vm.runInContext(`
  const pixels = new Uint8ClampedArray(320*170*4);
  const encoder = new HairClipMpeg();
  const previews = [];
  for (let i=0;i<125;i++) {
    pixels.fill(0);
    for (let y=0;y<170;y++) for (let x=0;x<320;x++) {
      const p=(y*320+x)*4;
      pixels[p]=x;
      pixels[p+1]=y;
      pixels[p+2]=Math.abs(x-(i<10?10:i*2))<20 ? 240 : 15;
      pixels[p+3]=255;
    }
    previews.push(encoder.frame(pixels,i,3));
  }
  const decoder = new JSMpeg.Decoder.MPEG1Video({decodeFirstFrame:false});
  for (const bytes of previews) decoder.write(0,bytes);
  decoder.write(0,new Uint8Array([0,0,1,183]));
  let count=0;
  while (decoder.decode()) {
    if (count>125) throw new Error('Extra frames');
    count++;
  }
  // Exercise the long skip run (> 33 macroblocks), the GOP boundary
  // and all quantizer scales used by the presets on a constant frame.
  for (const q of [1,2,3,4,5,6,7]) {
    const enc = new HairClipMpeg();
    pixels.fill(0);
    const initial = enc.frame(pixels,0,q);
    const still = enc.frame(pixels,1,q);
    if (still.length > 30 || enc.decoder.forwardY.some(y=>y!==16))
      throw new Error('Skipped macroblocks changed black level');
    if (enc.frame(pixels,120,q).length !== initial.length)
      throw new Error('Missing intra picture at GOP boundary');
  }
  const loop = new HairClipMpeg(900);
  const start = loop.frame(pixels,0,1);
  if (loop.frame(pixels,120,1).length >= start.length) throw Error('Unexpected periodic keyframe');
  const rgba = new Uint8ClampedArray(8);
  JSMpeg.Renderer.Canvas2D.prototype.YCbCrToRGBA.call(
    {enabled:true,width:2,height:1},[16,235],[128],[128],rgba);
  if (rgba.join(',') !== '0,0,0,255,255,255,255,255')
    throw new Error('Preview no longer matches display black and white');
  globalThis.result={count, width:decoder.width,height:decoder.height,rate:decoder.frameRate,
    first:previews[0].length,still:previews[5].length,frames:previews};
`,context,{timeout:30000});
const {count,width,height,rate,first,still,frames} = context.result;
assert.equal(count,125);
assert.equal(width,320);
assert.equal(height,170);
assert.equal(rate,30);
assert(still<first/2);
if (process.argv[2]) fs.writeFileSync(process.argv[2],Buffer.concat([...frames,Buffer.from([0,0,1,183])]));
console.log({count,width,height,rate,first,still});
