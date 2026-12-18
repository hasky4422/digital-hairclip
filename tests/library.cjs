// Run with playwright-core on NODE_PATH and Chrome installed.
// Use in-memory device replies. No physical clip or network is needed.
const {chromium} = require('playwright-core');
const assert = require('node:assert/strict');
const path = require('node:path');
const web = file => path.join(__dirname,'..','web',file);
const photo = {name:'sample.svg',mimeType:'image/svg+xml',
  buffer:Buffer.from('<svg xmlns="http://www.w3.org/2000/svg" width="320" height="170"><rect width="320" height="170" fill="pink"/></svg>')};
async function check(browser,width) {
  const page = await browser.newPage({viewport:{width,height:844}});
  page.setDefaultTimeout(9000);
  const errors = [], files = [], library = [];
  const image = {media:'a'.repeat(32),statusText:'',studio:{kind:'image',name:'Фото'}};
  files.push({id:image.media,kind:'image',bytes:3210});
  const names = {}, incoming = 'b'.repeat(32);
  let uploads = 0, puts = 0;
  page.on('pageerror',e => errors.push(e.message));
  await page.route('**/*',async route => {
    const request = route.request(), url = new URL(request.url());
    const reply = json => route.fulfill({json});
    if (url.origin !== 'http://clip.test') return route.abort();
    switch (url.pathname) {
      case '/api/state': return reply({clipId:'test',side:'left',externalPower:true,storage:{uploadBytes:5000000}});
      case '/api/device-cards': return reply({cards:[],files});
      case '/api/statuses': return reply(url.searchParams.get('mode')==='normal' ? [image] : []);
      case '/api/names':
        if (request.method()==='PUT') {
          const data = request.postDataJSON();
          names[data.key]=data.name;
        }
        return reply(names);
      case '/api/media/preview': return route.fulfill({body:photo.buffer,contentType:photo.mimeType});
      case '/api/media':
        uploads++;
        if (!files.some(f=>f.id===incoming)) files.push({id:incoming,kind:'image',bytes:5376});
        return reply({media:incoming});
      case '/api/library':
        if (request.method()==='PUT') {
          puts++;
          if (puts===1) return route.fulfill({status:507,json:{error:'storage_write_failed'}});
          if (puts===2) return reply([]); // HTTP success without persisted entry
          const data = request.postDataJSON();
          library.push({...data.card,libraryKey:data.key});
        }
        return reply(library);
      default:
        if (url.pathname.startsWith('/api/')) return reply({});
        return route.fulfill({path:web(url.pathname==='/'?'index.html':url.pathname.slice(1))});
    }
  });
  await page.goto('http://clip.test/');
  await page.waitForFunction(()=>listsReady);
  await page.click('#removeCard');
  page.once('dialog',dialog=>dialog.accept());
  await page.click('#resetLane');
  await page.waitForFunction(()=>byId('cards').children.length===1);
  assert.equal(await page.evaluate(()=>current().savedMedia),image.media);
  await page.click('#navLibrary');
  await page.setInputFiles('#importFile',photo);
  await page.evaluate(()=>{ byId('importSave').click(); byId('importSave').click(); });
  await page.waitForSelector('#importResult[data-error]');
  assert.equal(puts,1);
  await page.click('#importSave');
  await page.waitForFunction(()=>byId('importResult').textContent.includes('не найдена'));
  await page.click('#importSave');
  await page.waitForSelector('#importSave[data-done]');
  assert.equal(uploads,1);
  assert.equal(await page.evaluate(()=>lanes.screen.length),1);
  await page.click('#importSave');
  await page.waitForSelector('[data-saved]');
  await page.click('#backToLane');
  await page.click('#addCard');
  await page.setInputFiles('#mediaFile',photo);
  await page.click('#saveTemplate');
  await page.waitForSelector('#saveTemplate[data-done]');
  assert.equal(puts,3);
  assert.equal(library.length,1);
  assert.equal(await page.isVisible('#pending'),true);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  assert.deepEqual(errors,[]);
  await page.close();
  console.log(width,'ok');
}
(async()=>{
  const browser = await chromium.launch({channel:'chrome'});
  try {
    for (const width of [320,390,1024]) await check(browser,width);
  } finally { await browser.close(); }
})().catch(error=>{console.error(error);process.exitCode=1});
