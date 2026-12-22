// Run after the firmware build, with playwright-core on NODE_PATH.
// Exercise both native canvas and the offline encoder served by the ESP32.
const {chromium}=require('playwright-core');
const assert=require('node:assert/strict');
const path=require('node:path');

(async()=>{
  const browser=await chromium.launch({channel:'chrome'});
  try {
    for(const engine of ['native','wasm','unavailable']){
      const page=await browser.newPage();
      let wasm=0;
      await page.route('**/*',route=>{
        const file=new URL(route.request().url()).pathname.slice(1);
        if(!file)return route.fulfill({contentType:'text/html',body:'<div id="stage"></div>'});
        if(!['webp_enc.js','webp_enc.wasm'].includes(file)||engine==='unavailable')return route.abort();
        if(file.endsWith('.wasm'))wasm++;
        return route.fulfill({path:path.join(__dirname,'../firmware/.pio/generated',file),
          contentType:file.endsWith('.wasm')?'application/wasm':'application/javascript'});
      });
      await page.goto('http://clip.test/');
      await page.addScriptTag({path:path.join(__dirname,'../web/media-editor.js')});
      const result=await page.evaluate(async engine=>{
        if(engine!=='native'){
          const native=HTMLCanvasElement.prototype.toBlob;
          HTMLCanvasElement.prototype.toBlob=function(cb,type,q){
            return native.call(this,cb,type==='image/webp'?'image/png':type,q);
          };
        }
        const surface=document.createElement('canvas');
        surface.width=320;surface.height=170;
        const ctx=surface.getContext('2d');
        const gradient=ctx.createLinearGradient(0,0,320,170);
        gradient.addColorStop(0,'#5b3099');gradient.addColorStop(1,'#f7c58f');
        ctx.fillStyle=gradient;ctx.fillRect(0,0,320,170);
        for(let i=0;i<12;i++){
          ctx.fillStyle=i%2?'#efddcd':'#29203c';
          ctx.beginPath();ctx.arc(27*i,85+24*Math.sin(i),14,0,Math.PI*2);ctx.fill();
        }
        const blob=await new Promise(resolve=>surface.toBlob(resolve));
        const file=new File([blob],'fixture.png',{type:'image/png'}),url=URL.createObjectURL(file);
        try{
          const encode=videoMode=>encodeScreenCard({kind:'image',file,url,videoMode});
          const exact=await encode('original');
          const card=await encode('balanced');
          const magic=await card.slice(0,4).text();
          if(magic==='RIFF'){
            const bytes=new Uint8Array(await card.arrayBuffer());
            if(screenWebp(bytes.subarray(0,bytes.length-1)))throw Error('Truncated image accepted');
            if(!screenWebp(bytes)||await card.slice(8,16).text()!=='WEBPVP8 ')throw Error('Unexpected WebP');
            await paintEncoded(card,document.querySelector('#stage'),previewRun);
            const canvas=document.querySelector('#stage canvas');
            if(canvas?.width!==320||canvas.height!==170)throw Error('Missing preview');
          }
          return [await exact.slice(0,4).text(),magic,card.size];
        }finally{URL.revokeObjectURL(url)}
      },engine);
      assert(['DHZ2','DHP1','DHR1'].includes(result[0]));
      if(engine!=='unavailable')assert.equal(result[1],'RIFF');
      else assert(['DHC1','DHZ2','DHP1','DHR1'].includes(result[1]));
      assert.equal(wasm,engine==='wasm'?1:0);
      console.log(engine,result);
      await page.close();
    }
  }finally{await browser.close()}
})().catch(error=>{console.error(error);process.exitCode=1});
