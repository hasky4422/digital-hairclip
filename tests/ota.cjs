// node tests/ota.cjs [--live] with playwright-core and Chrome installed.
// Only --live contacts GitHub. Device requests always go to an in-memory mock.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const crypto = require('node:crypto');
const path = require('node:path');
const {chromium} = require('playwright-core');
const file = (...parts) => path.resolve(__dirname,'..',...parts);
const source = fs.readFileSync(file('firmware','src','maintenance.cpp'),'utf8');
const config = fs.readFileSync(file('firmware','platformio.ini'),'utf8');
const build = Number(config.match(/HAIRCLIP_BUILD=(\d+)/)[1]);
const url = source.match(/ReleaseManifest = "([^"]+)"/)[1];
const board = source.match(/Board = "([^"]+)"/)[1];
const key = Buffer.from(source.match(/PublicKey\[\] = \{([^}]+)/)[1].match(/0x[\da-f]{2}/gi).map(Number));
const manifest = JSON.parse(fs.readFileSync(file('ota','manifest.json'),'utf8'));
const binary = fs.readFileSync(file('ota',String(build),'firmware.bin'));
const live = process.argv.includes('--live');
const origin = 'http://192.168.4.1';
const cors = {'access-control-allow-origin':'*'};
const digest = b=>crypto.createHash('sha256').update(b).digest('hex');
const {size,sha256,signature} = manifest;
const meta = {board,build,size,sha256,signature};
assert.equal(manifest.board,board);
assert.equal(manifest.build,build);
assert.equal(manifest.url,new URL(build+'/firmware.bin',url).href);
assert.equal(binary.length,size);
assert(size>0 && size<=0x200000 && binary[0]===0xe9);
assert(binary.includes(Buffer.from(url)));
assert.equal(digest(binary),sha256);
assert(crypto.verify('sha256',Buffer.from([board,build,size,sha256].join(':')),
  {key,format:'der',type:'spki'},Buffer.from(signature,'hex')));
console.log('Verified signed release',build,size,sha256);

async function check(browser) {
  const p = await browser.newPage({viewport:{width:390,height:844}});
  p.setDefaultTimeout(live?45000:10000);
  const errors = [], posts = [];
  let installed = build, downloads = 0, override, maxSize = 2097152, rejected = false;
  p.on('pageerror',e=>errors.push(e.message));
  p.on('requestfailed',r=>console.log('Failed request',r.url(),r.failure()?.errorText));
  await p.route('**/*',async route=>{
    const request=route.request(), u=new URL(request.url());
    const reply=json=>route.fulfill({json});
    if (u.origin+u.pathname===url) {
      if (override) return route.fulfill({headers:cors,json:{...manifest,...override}});
      return live ? route.continue() : route.fulfill({headers:cors,json:manifest});
    }
    if (u.href===manifest.url) {
      downloads++;
      return live ? route.continue() : route.fulfill({headers:cors,body:binary});
    }
    if (u.origin!==origin) return route.abort();
    if (u.pathname==='/api/ota') {
      if (request.method()==='GET') return reply({board,build:installed,maxSize,url,defaultUrl:url});
      if (rejected) return route.fulfill({status:400,json:{error:'invalid_size'}});
      posts.push({metadata:request.headers()['x-hairclip-update'],body:request.postDataBuffer()});
      return reply({restarting:true});
    }
    if (u.pathname==='/api/state') return reply({clipId:'test',feedRevision:1,side:'left',remainingMs:290000});
    if (u.pathname==='/api/feeds') return reply({revision:1,active:0,feeds:[{keys:[],name:'Основная'},{keys:[],name:'Настроения'}]});
    if (u.pathname==='/api/statuses'||u.pathname==='/api/library') return reply([]);
    if (u.pathname==='/api/device-cards') return reply({cards:[],files:[]});
    if (u.pathname.startsWith('/api/')) return reply({});
    return route.fulfill({path:file('web',u.pathname==='/'?'index.html':u.pathname.slice(1))});
  });
  const button=p.locator('#wifiUpdate'), status=p.locator('#wifiStatus');
  async function step() {
    await button.click();
    await p.waitForFunction(()=>!byId('wifiUpdate').disabled || !byId('otaDone').hidden);
    console.log(await status.textContent());
  }
  await p.goto(origin+'/#settings');
  await p.waitForFunction(()=>listsReady && !byId('wifiUpdate').disabled);
  assert.equal(await p.locator('#manifestUrl').inputValue(),url);
  await step();
  assert.match(await status.textContent(),/актуальная/);
  assert.equal(downloads,0);
  installed=build-1;
  await p.reload();
  await p.waitForFunction(()=>listsReady && !byId('wifiUpdate').disabled);
  override={size:maxSize+1};
  await step();
  const message=(await status.textContent()).replace(/\s/g,'');
  assert.match(message,/Недостаточно/);
  assert(message.includes('2097153') && message.includes('2097152'));
  assert.equal(await button.textContent(),'Проверить обновления');
  assert(await p.locator('#otaSpace').isHidden());
  assert.equal(downloads,0);
  override={board:'wrong-board'};
  await step();
  assert.match(await status.textContent(),/не подходит/);
  override={size:maxSize};
  await step();
  assert(await p.locator('#otaSpace').isVisible());
  assert.match(await p.locator('#otaSizes').textContent(),/2,00 МиБ.*2,00 МиБ/s);
  await p.locator('#updateSource summary').click();
  await p.locator('#manifestUrl').fill(url+'?alternative=1');
  assert(await p.locator('#otaSpace').isHidden());
  await p.locator('#defaultUpdateSource').click();
  maxSize=0;
  await p.reload();
  await p.waitForFunction(()=>byId('otaStatus').textContent.includes('Нет доступного раздела'));
  assert(await button.isDisabled());
  maxSize=2097152;
  override=undefined;
  await p.reload();
  await p.waitForFunction(()=>listsReady && !byId('wifiUpdate').disabled);
  await step();
  assert.equal(await button.textContent(),'Установить сборку '+build);
  assert.equal(downloads,0);
  assert.equal(posts.length,0);
  assert.match(await p.locator('#otaSpace').innerText(),/Памяти достаточно/);
  assert((await p.locator('#otaSizes').textContent()).includes((size/1048576).toFixed(2).replace('.',',')));
  if (!live) {
    rejected=true;
    await step();
    assert.match(await status.textContent(),/не помещается/);
    assert(await p.locator('#otaDone').isHidden());
    assert(await button.isEnabled());
    rejected=false;
    downloads=0;
  }
  await step();
  assert.equal(downloads,1);
  assert.equal(posts.length,1);
  assert.deepEqual(JSON.parse(posts[0].metadata),meta);
  const start=posts[0].body.indexOf(Buffer.from('\r\n\r\n'))+4;
  assert(start>3);
  assert.equal(digest(posts[0].body.subarray(start,start+size)),sha256);
  const done=p.locator('#otaDone');
  assert(await done.isVisible());
  assert.match(await done.innerText(),/Обновление записано/);
  assert((await done.innerText()).includes('Сборка '+build));
  assert.equal(await p.locator('button:visible,progress:visible,#connection:visible').count(),0);
  await p.setViewportSize({width:320,height:480});
  assert(await done.evaluate(el=>el.scrollHeight<=innerHeight && el.scrollWidth<=innerWidth));
  await p.evaluate(()=>{location.hash='library'});
  assert(await done.isVisible());
  assert.deepEqual(errors,[]);
  console.log(live?'GitHub to browser to mock device OK':'Offline OTA flow OK');
}
(async()=>{
  const browser=await chromium.launch({channel:'chrome'});
  try { await check(browser); } finally { await browser.close(); }
})().catch(e=>{ console.error(e); process.exitCode=1; });
