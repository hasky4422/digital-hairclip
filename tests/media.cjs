// Run with playwright-core on NODE_PATH. All input pixels are generated locally.
const assert = require('node:assert/strict');
const path = require('node:path');
const {inflateSync} = require('node:zlib');
const {chromium} = require('playwright-core');

(async()=>{
  const browser=await chromium.launch({channel:'chrome'});
  try {
    const page=await browser.newPage();
    await page.setContent('<div id="stage"></div>');
    for (const name of ['mpeg-preview','mpeg-encoder','gif-decoder','media-editor'])
      await page.addScriptTag({path:path.join(__dirname,'../web',name+'.js')});

    const output=await page.evaluate(async()=>{
      // 320x170 canvas. One red pixel at (12,15) turns black for two frames.
      const frame=(bit,delay)=>[33,249,4,4,delay,0,0,0,44,12,0,15,0,1,0,1,0,0,
        2,2,68+bit*8,1,0];
      const bytes=new Uint8Array([71,73,70,56,57,97,64,1,170,0,128,0,0,
        0,0,0,255,0,0,...frame(1,15),...frame(0,9),...frame(0,14),59]);
      const file=new File([bytes],'motion.gif',{type:'image/gif'});
      const card={kind:'animation',file,videoMode:'original'};
      const modes=['original','quality','balanced','compact'];
      const results=[];
      for(const videoMode of modes)results.push(await encodeScreenCard({...card,videoMode}));
      const encoded=results[0];
      let rejected=false;
      try {await encodeScreenCard(card,encoded.size-1)} catch(e){rejected=e.message.includes('не помещается')}
      const stage=document.getElementById('stage');
      await paintEncoded(encoded,stage,previewRun);
      const formats=await Promise.all(results.map(blob=>blob.slice(0,4).text()));
      return {formats,rejected,bytes:Array.from(new Uint8Array(await encoded.arrayBuffer()))};
    });
    assert(output.rejected);
    assert.equal(output.formats[0],'DHF1');
    assert(output.formats.every(f=>['DHF1','DHB1','DHC1'].includes(f)));
    const file=Buffer.from(output.bytes);
    let at=8+file.readUInt32LE(4);
    function readFrame(){
      const n=file.readUInt32LE(at);
      const head=Array.from({length:6},(_,i)=>file.readUInt16LE(at+4+2*i));
      at+=16;
      const pixels=inflateSync(file.subarray(at,at+n));
      at+=n;
      return {head,pixels};
    }
    const first=readFrame(), next=readFrame();
    assert.deepEqual(first.head,[150,0,0,0,320,170]);
    assert.equal(first.pixels.length,320*170*2);
    const red=first.pixels.readUInt16LE(2*(15*320+12));
    assert.equal(red,0xf800);
    assert.deepEqual(next.head.slice(2),[12,15,1,1]);
    assert.equal(next.head[0],230);
    assert.equal(next.pixels.readUInt16LE()^(next.head[1]?red:0),0);
    assert.equal(at,file.length);
    for(const r of [255,0,255]){
      await page.waitForFunction(r=>document.querySelector('#stage canvas')?.getContext('2d')
        .getImageData(12,15,1,1).data[0]===r,r,{timeout:4000});
    }
    await page.evaluate(()=>stopSavedPreview());
    console.log('GIF preview loop, RGB565 rectangles, timing, four profiles and budget ok');
  } finally { await browser.close() }
})().catch(error=>{console.error(error);process.exitCode=1});
