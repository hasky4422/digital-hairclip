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
  const image = {libraryKey:'img',media:'a'.repeat(32),statusText:'',studio:{kind:'image',name:'Фото'}};
  files.push({id:image.media,kind:'image',bytes:3210});
  const names = {}, incoming = 'b'.repeat(32);
  library.push(image,{libraryKey:'hi',revision:'v1',statusText:'Hello',studio:{kind:'text',motion:'none'}});
  const base = (name,keys=[])=>({name,keys,pin:null,seconds:0,interval:60});
  let book={revision:1,active:0,feeds:[base('Основная',['img','hi']),base('Настроения',['hi'])]};
  let displayKey='img', developerMode=false, brightness=16;
  let uploads = 0, puts = 0, releaseUpload, previews=0, draft=null;
  let holdUpload=new Promise(resolve=>{ releaseUpload=resolve });
  const disconnects = [];
  let stateReads = 0;
  page.on('pageerror',e => {console.error(e);errors.push(e.message)});
  await page.route('**/*',async route => {
    const request = route.request(), url = new URL(request.url());
    const reply = json => route.fulfill({json});
    if (url.origin !== 'http://clip.test') return route.abort();
    switch (url.pathname) {
      case '/api/state':
        stateReads++;
        return reply({clipId:'test',side:'left',build:63,externalPower:true,developerMode,brightness,
          displayKey,feedRevision:book.revision,storage:{totalBytes:12450000,usedBytes:5820000,uploadBytes:5000000}});
      case '/api/feeds':
        if (request.method()==='PUT') {
          const data=request.postDataJSON();
          if(data.revision!==book.revision)return route.fulfill({status:409,json:{error:'feeds_changed'}});
          book={feeds:data.feeds,active:data.active,revision:book.revision+1};
          const f=book.feeds[book.active];
          if(data.show)displayKey=data.show;
          else if(data.restart||!f.keys.includes(displayKey))displayKey=f.pin||f.keys[0];
        }
        return reply(book);
      case '/api/developer':
        developerMode=request.postDataJSON().enabled;
        return reply({developerMode});
      case '/api/brightness':
        brightness=request.postDataJSON().brightness;
        return reply({brightness});
      case '/api/session/end':
        disconnects.push(request.method());
        if (disconnects.length === 1) return route.fulfill({status:409});
        if (disconnects.length === 2) return route.abort();
        return route.fulfill({status:204});
      case '/api/device-cards': return reply({cards:[],files});
      case '/api/statuses': return reply(url.searchParams.get('mode')==='normal' ? [image] : []);
      case '/api/names':
        if (request.method()==='PUT') {
          const data = request.postDataJSON();
          names[data.key]=data.name;
        }
        return reply(names);
      case '/api/media/preview': return route.fulfill({body:photo.buffer,contentType:photo.mimeType});
      case '/api/show': {
        const data=request.postDataJSON();
        if(request.method()==='DELETE'){
          if(draft===data.token)draft=null;
          return reply({ok:true});
        }
        if(data.promote){
          if(data.promote!==draft)return route.fulfill({status:409,json:{error:'preview_expired'}});
          draft=null;
          files.push({id:incoming,kind:'image',bytes:5376});
          return reply({media:incoming});
        }
        assert(library.some(r=>r.libraryKey===data.key));
        displayKey=data.key;
        return reply({key:data.key});
      }
      case '/api/media':
        if(request.headers()['x-hairclip-media']==='preview'){
          previews++;
          await holdUpload;
          draft='preview-'+previews;
          return reply({token:draft,media:incoming});
        }
        uploads++;
        await holdUpload;
        if(puts>=3)return reply({media:'c'.repeat(32)});
        if (!files.some(f=>f.id===incoming)) files.push({id:incoming,kind:'image',bytes:5376});
        return reply({media:incoming});
      case '/api/library':
        if(request.method()==='DELETE'){
          const data=request.postDataJSON();
          const i=library.findIndex(r=>r.libraryKey===data.key);
          assert(i>=0);
          assert.equal(library[i].revision,data.revision);
          assert.equal(data.removeFromFeeds,true);
          if (data.feedRevision!==book.revision) return route.fulfill({status:409,json:{error:'feeds_changed'}});
          for(const lane of book.feeds){
            lane.keys=lane.keys.filter(key=>key!==data.key);
            if(lane.pin===data.key)lane.pin=null;
          }
          book.revision++;
          library.splice(i,1);
          if(displayKey===data.key)displayKey=book.feeds[book.active].keys[0];
        }
        if (request.method()==='PUT') {
          puts++;
          if (puts===1) return route.fulfill({status:507,json:{error:'storage_write_failed'}});
          if (puts===2) return reply([]); // HTTP success without persisted entry
          const data = request.postDataJSON();
          const i=library.findIndex(r=>r.libraryKey===data.key);
          if (i>=0) {
            assert.equal(library[i].revision,data.revision);
            library[i]={...data.card,libraryKey:data.key,revision:'v2'};
          } else if(!library.some(r=>r.media===data.card.media)) library.push({...data.card,libraryKey:data.key,revision:'v1'});
        }
        return reply(library);
      default:
        if (url.pathname.startsWith('/api/')) return reply({});
        return route.fulfill({path:web(url.pathname==='/'?'index.html':url.pathname.slice(1))});
    }
  });
  await page.goto('http://clip.test/');
  const ready=()=>page.waitForFunction(()=>listsReady&&!busy);
  const click=async s=>{await page.locator(s).first().click();await ready()};
  const tab=n=>click('#bottom button:nth-child('+n+')');
  await ready();
  assert.equal(await page.locator('#deleteLane').count(),0);
  await click('#timing');
  await click('[value=auto]');
  assert.equal(await page.inputValue('#seconds'),'60');
  await click('#pop .primary');
  assert.equal(book.feeds[0].seconds,60);
  await page.locator('.handle').first().press('ArrowDown');
  await ready();
  assert.deepEqual(book.feeds[0].keys,['hi','img']);
  await tab(2);
  if(process.argv.includes('--memory')&&width===390){
    releaseUpload();
    const cdp=await page.context().newCDPSession(page);
    for(let i=1;i<=200;i++){
      // Keep no Playwright handles to detached file pickers or canvases.
      await page.evaluate(svg=>{
        upload();
        const dt=new DataTransfer();
        dt.items.add(new File([svg],'sample.svg',{type:'image/svg+xml'}));
        const pick=document.getElementById('filePick');
        pick.files=dt.files;
        pick.dispatchEvent(new Event('change'));
      },photo.buffer.toString());
      await page.locator('#movieStage canvas').waitFor();
      await page.evaluate(()=>showDraft());
      assert(draft);
      await page.evaluate(()=>closePop());
      await page.waitForFunction(()=>!devicePreview&&!importCard);
      await page.evaluate(()=>closingPreview);
      assert.equal(draft,null);
      if(i%40===0){
        await cdp.send('HeapProfiler.collectGarbage');
        await cdp.send('HeapProfiler.collectGarbage');
        console.log(i,await cdp.send('Runtime.getHeapUsage'),await cdp.send('Memory.getDOMCounters'));
      }
    }
    assert.equal(files.length,1);
    assert.equal(library.length,2);
    previews=0;
    await cdp.detach();
    // Restore the upload barrier for the progress indicator test.
    holdUpload=new Promise(resolve=>{releaseUpload=resolve});
  }
  await click('#uploadBtn');
  await page.setInputFiles('#filePick',photo);
  assert.equal(await page.locator('.modes button').count(),4);
  assert.match(await page.innerText('.modes button:first-child'), /^Максимальное качество/);
  await page.click('.modes button:first-child');
  assert.match(await page.innerText('#profileHint'), /больше исходного/);
  await page.waitForSelector('#movieStage canvas');
  assert(['DHZ2','DHP1'].includes(await page.evaluate(()=>resultsByMode[0].slice(0,4).text())));
  assert(await page.evaluate(()=>byId('pop').scrollWidth<=byId('pop').clientWidth));
  await page.click('#showClip');
  await page.waitForSelector('#transfer[open] .spinner');
  assert(await page.isVisible('#transferBar'));
  releaseUpload();
  await ready();
  assert(!await page.isVisible('#transfer'));
  assert.equal(library.length,2);
  assert.equal(files.length,1);
  assert.equal(draft,'preview-1');
  await click('#showClip');
  assert.equal(draft,null);
  await click('#showClip');
  await click('#addVideo');
  assert.equal(draft,null);
  assert.match(await page.innerText('#videoInfo'),/не подтверждено/);
  await click('#addVideo');
  assert.match(await page.innerText('#videoInfo'),/не найдена/);
  await click('#addVideo');
  assert.match(await page.innerText('#pop h2'),/Сохранено/);
  assert.equal(uploads,0);
  assert.equal(previews,2);
  assert.equal(library.length,3);
  await click('#pop .close');
  const oldFeeds=JSON.stringify(book);
  await click('[data-card="2"] .pic');
  await click('#showClip');
  assert.equal(displayKey,library[2].libraryKey);
  assert.equal(JSON.stringify(book),oldFeeds);
  await click('#pop .close');
  await click('[data-card="0"] .pin');
  await click('#pop .primary');
  assert.equal(book.feeds[0].pin,'img');
  await page.fill('#search','Hello');
  await click('[data-card="1"] .body .clear');
  await page.fill('#words','Проба');
  await click('#showClip');
  assert(draft);
  await page.fill('#words','Привет');
  await page.evaluate(()=>closingPreview);
  assert.equal(draft,null);
  await click('#writeText');
  assert.equal(library[1].statusText,'Привет');
  assert.equal(await page.inputValue('#search'),'Hello');
  assert(await page.isVisible('[data-card="1"]'));
  assert.equal(await page.evaluate(()=>filter),'Все');
  await tab(1);
  await click('.tabs .square');
  await page.fill('#newName','Лето');
  await click('#pop .primary');
  await click('#feedBody .primary');
  await click('[data-card="0"] .body button');
  await tab(1);
  await click('#commit .primary');
  assert.equal(book.active,2);
  assert.deepEqual(book.feeds[2].keys,['img']);
  await page.reload();
  await ready();
  assert.equal(await page.evaluate(()=>feedNow().name),'Лето');
  await click('#deleteLane');
  await click('#confirmDelete');
  assert.equal(book.active,0);
  assert.equal(book.feeds.length,2);
  assert.equal(library.length,3);
  await tab(3);
  await click('#next');
  assert.equal(displayKey,'hi');
  // A thirteenth reference must not re-upload media or require a manual save.
  const newKeys = Array.from({length:11},(_,n)=>'extra-'+n);
  for(const libraryKey of newKeys)library.push({libraryKey,revision:'v1',media:libraryKey.padStart(32,'0'),
    statusText:libraryKey,studio:{kind:'text',textRender:2,motion:'none'}});
  book.feeds[0].keys.push(...newKeys.slice(0,10));
  book.revision++;
  await page.reload();
  await ready();
  await tab(2);
  await page.fill('#search','extra-10');
  const sent=uploads;
  await click('#grid .body button');
  assert.equal(book.feeds[0].keys.length,13);
  assert.equal(uploads,sent);
  await tab(1);
  assert.equal(await page.locator('#order li').count(),13);
  const handle=page.locator('#order .handle').first();
  const rect=await handle.boundingBox();
  const x=rect.x+rect.width/2, y=rect.y+rect.height/2;
  await page.mouse.move(x,y);
  await page.mouse.down();
  await page.mouse.move(x,y+rect.height+8,{steps:6});
  await page.mouse.up();
  await ready();
  assert.deepEqual(book.feeds[0].keys.slice(0,2),['img','hi']);
  book.feeds[1].pin='hi';
  book.revision++;
  await page.reload();
  await ready();
  await tab(2);
  await page.fill('#search','Привет');
  await click('[data-card="1"] .pic');
  await click('#deleteCard');
  assert.match(await page.innerText('#pop'),/Основная.*Настроения/);
  await click('#pop .row button');
  assert(library.some(r=>r.libraryKey==='hi'));
  await click('#deleteCard');
  book.revision++;
  await click('#confirmCardDelete');
  assert(library.some(r=>r.libraryKey==='hi'));
  await click('[data-card="1"] .pic');
  await click('#deleteCard');
  await click('#confirmCardDelete');
  assert(!library.some(r=>r.libraryKey==='hi'));
  assert(!book.feeds.some(f=>f.keys.includes('hi')));
  assert.equal(book.feeds[1].pin,null);
  assert.equal(await page.locator('[data-card="1"]').count(),0);
  assert(await page.evaluate(()=>!keyIds.has('hi') && !entries[1] && !cards[1]));
  await tab(4);
  assert(!await page.isVisible('#developerPanel'));
  await click('#developerMode');
  await page.waitForSelector('#developerPanel');
  await click('#guideBtn');
  assert.deepEqual(await page.locator('.diagrams .keys b').allTextContents(),['','','','']);
  await click('#pop .close');
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await click('#exitWifi');
  await click('#cancelEnd');
  assert.equal(disconnects.length,0);
  await click('#exitWifi');
  await page.click('#endSession');
  await page.waitForFunction(()=>byId('sessionNote').textContent.includes('Идёт обновление'));
  await page.click('#endSession');
  await page.waitForFunction(()=>byId('sessionNote').textContent.includes('Нет подтверждения'));
  await page.evaluate(()=>{ byId('endSession').click(); byId('endSession').click(); });
  await page.waitForFunction(()=>sessionEnded);
  assert.deepEqual(disconnects,['POST','POST','POST']);
  const reads=stateReads;
  await page.evaluate(()=>updateStorage());
  assert.equal(stateReads,reads);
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
