const SCHEMES="<div class=\"diagrams\">\n<div class=\"connected\"><strong>Левая</strong><small>USB‑C справа</small>\n<div class=\"board left\"><div class=\"glass\">Экран</div><div class=\"keys\"><b aria-hidden=\"true\"></b><span>USB‑C</span><b aria-hidden=\"true\"></b></div></div>\n<div><b aria-hidden=\"true\"></b> Выбор</div><div><b aria-hidden=\"true\"></b> Питание</div>\n</div>\n<div id=\"rightGuide\"><strong>Правая</strong><small>USB‑C слева</small>\n<div class=\"board right\"><div class=\"keys\"><b aria-hidden=\"true\"></b><span>USB‑C</span><b aria-hidden=\"true\"></b></div><div class=\"glass\">Экран</div></div>\n<div><b aria-hidden=\"true\"></b> Выбор</div><div><b aria-hidden=\"true\"></b> Питание</div>\n</div>\n</div>\n";
const $=id=>document.getElementById(id)
const paths={trash:'M4 6h16M9 6V3h6v3M6 6l1 15h10l1-15M10 10v7M14 10v7',pin:'M8 3h8l-1 7 4 4H5l4-4zM12 14v7',clock:'M12 2a10 10 0 1 1-.01 0M12 6v6l4 2',pen:'M4 16L16 4l4 4-12 12-5 1zM13 7l4 4',grip:'M8 5h.1M16 5h.1M8 12h.1M16 12h.1M8 19h.1M16 19h.1',down:'M6 9l6 6 6-6',feed:'M3 5h18v14H3z M7 5v14m10-14v14M3 10h4m10 0h4M3 14h4m10 0h4',lib:'M3 3h7v7H3z M14 3h7v7h-7z M3 14h7v7H3z M14 14h7v7h-7z',dev:'M6 6h12a4 4 0 0 1 4 4v4a4 4 0 0 1-4 4H6a4 4 0 0 1-4-4v-4a4 4 0 0 1 4-4z M16 6v12m3-6h.1',settings:'M3 7h4m5 0h9M3 17h9m5 0h4M7 7a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0-5 0M12 17a2.5 2.5 0 1 0 5 0a2.5 2.5 0 1 0-5 0',add:'M12 5v14M5 12h14',check:'M4 12l5 5L20 6',next:'M9 5l7 7-7 7',x:'M6 6l12 12M6 18L18 6',left:'M19 12H5m6-6-6 6 6 6',play:'M6 4l13 8-13 8z',dots:'M5 12h.1m6.9 0h.1m6.9 0h.1',info:'M12 11v5m0-9v.1M12 2a10 10 0 1 0 .01 0',power:'M2 6h17v12H2zM22 10v4M6 10v4m4-4v4'}
const icon=k=>'<svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="'+(k==='dots'||k==='grip'?3.8:1.85)+'" stroke-linecap="round" stroke-linejoin="round"><path d="'+paths[k]+'"/></svg>'
const tabs=['Ленты','Библиотека','Заколка','Настройки'],icons=['feed','lib','dev','settings']
const notes=[
['В каком порядке показывать?','Выберите «Основная» или «Настроения». Плюс создаст свою ленту. Перемещайте карточки за точки слева. Изменения порядка сразу сохраняются на заколке.','Нажмите «По кнопке» и включите таймер. Начальный интервал — 60 секунд. Корзина рядом с таймером есть только у созданных вами лент.'],
['Одна библиотека на все ленты','Один файл можно использовать в нескольких лентах. Булавка отмечает стартовую карточку выбранной ленты. Для каждой ленты можно выбрать свою.','Нажмите «+ Видео / фото», выберите файл и сравните размер и качество четырёх вариантов.'],
['Что покажет заколка?','Здесь видны активная лента, текущая и стартовая карточки. Полоса памяти показывает занятое и свободное место.','Нажмите «Следующая» для переключения на заколке. «С начала» вернёт ленту к закреплённой карточке.'],
['Как управлять заколкой?','В инструкции есть схемы обеих заколок и отдельные подсказки для включения и выключения. Технические функции скрыты по умолчанию.','Откройте инструкцию со схемой, затем включите режим разработчика и сравните набор настроек.']]
const list=(name,ids,pin=null)=>({name,ids,pin,seconds:0,interval:60,selected:ids[0]})
const feedNow=()=>feeds[chosen],current=()=>feeds[active]
const first=f=>f.ids.includes(f.pin)?f.pin:f.ids[0]
const esc=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('"','&quot;').replaceAll("'",'&#39;')
const title=i=>esc(data[i][0])
const names=i=>feeds.filter(f=>f.ids.includes(i)).map(f=>esc(f.name))
const tag=(s,c='ok')=>'<span class="tag '+c+'">'+s+'</span>'
const img=i=>images[i]?'<img class=cover alt="" loading=lazy src="'+esc(images[i])+'">':!styles[i]?icon('play'):'<div class="coverText '+(styles[i].motion?'scrollText':'')+'" style="font-size:'+styles[i].size+'px"><span>'+title(i)+'</span></div>'
const bg=i=>styles[i]?'style="background:'+styles[i].bg+';color:'+styles[i].ink+'"':''
const preview=i=>'<div class=preview '+bg(i)+'>'+img(i)+'</div>'
const thumb=i=>'<span class=thumb '+bg(i)+'>'+img(i)+'</span>'
const btn=(f,txt,cl='',extra='')=>'<button type=button class="'+cl+'" onclick="'+f+'" '+extra+'>'+txt+'</button>'
function toast(s){clearTimeout(toastTimer);$('message').textContent=s;toastTimer=setTimeout(()=>$('message').textContent='',3100)}
function modal(title,body){stopPreview();$('pop').innerHTML='<div class="flex spread"><h2>'+title+'</h2>'+btn("closePop()",icon('x'),'close','aria-label="Закрыть"')+'</div><div class=stack>'+body+'</div>';if(!$('pop').open)$('pop').showModal();$('pop').scrollTop=0}
const closePop=()=>$('pop').close()
function go(i){if(busy||starting)return;tab=i;closePop();render();$('content').scrollTop=0}

function setFeed(n){chosen=n;filter='Все';query='';go(tab===1?1:0)}
function switcher(extra=false){
 return '<div class=tabs><div class=rail>'+feeds.map((f,i)=>btn('setFeed('+i+')','<span class=ell>'+esc(f.name)+'</span>',i===chosen?'on':'','aria-pressed="'+(chosen===i)+'"')).join('')+'</div>'+btn('newFeed()',icon('add'),'square','aria-label="Создать ленту" title="Создать ленту"')+'</div>'
}
function askDelete(){
 if(chosen<2)return
 const f=feedNow()
 modal('Удалить ленту?', '<h3>«'+esc(f.name)+'»</h3><p>Карточки останутся в общей библиотеке и в других лентах. Удалятся порядок, закрепление и таймер этой ленты.</p>'+(chosen===active?'<small>На заколке включится «Основная».</small>':'')+'<div class=row>'+btn('closePop()','Отмена')+btn('removeFeed('+chosen+')','Удалить ленту','danger','id=confirmDelete')+'</div>')
}
function newFeed(){
 modal('Создать ленту','<label>Название<input id=newName type=text placeholder="Например, Вечеринка" autocomplete=off></label><small>Добавляйте карточки из общей библиотеки. Один и тот же файл занимает место только один раз.</small><p id=err class=err role=alert></p>'+btn('createFeed()','Создать ленту','primary'))
 $('newName').focus();$('newName').onkeydown=e=>{if(e.key==='Enter')createFeed()}
}
function createFeed(){
 const name=$('newName').value.trim()
 if(new TextEncoder().encode(name).length>120){$('err').textContent='Сократите название до 120 байт.';return}
 if(!name||feeds.some(f=>f.name.toLowerCase()===name.toLowerCase())){$('err').textContent=name?'Это название уже есть.':'Введите название ленты.';return}
 feeds.push(list(name,[]));chosen=feeds.length-1;filter='Все';query='';commit('Лента создана',{tab:0})
}
function pick(i){feedNow().selected=i;renderFeed()}
function syncLive(){
 if(sessionEnded)return
 if($('liveRow'))$('liveRow').innerHTML=now()
 if(tab===0){
   document.querySelectorAll('[data-live]').forEach(el=>el.textContent=Number(el.dataset.live)===live&&chosen===active?'На экране':'')
   footer()
 }
}
function now(){
 let f=current()
 return '<div class="flex live">'+(live!=null?thumb(live):icon('dev'))+'<div class=fill><small class=ell>На заколке · '+esc(f.name)+'</small><b class=ell>'+(live!=null?title(live):'Нет карточек')+'</b></div>'+btn('openLive()','Открыть '+icon('next'),'clear')+'</div>'
}
function openLive(){chosen=active;current().selected=live;go(0);revealRow()}
function schedulePanel(){
 const f=feedNow()
 modal('Смена карточек','<b class=ell>Лента «'+esc(f.name)+'»</b><label class="block flex"><input type=radio name=timing value=manual '+(!f.seconds?'checked':'')+' onchange="syncTiming()"> Только верхней кнопкой</label><label class="block flex"><input type=radio name=timing value=auto '+(f.seconds?'checked':'')+' onchange="syncTiming()"> Верхней кнопкой и по таймеру</label><div id=interval><label>Общий интервал, секунды<input id=seconds type=number min=1 step=1 value="'+(f.interval)+'" inputmode=numeric></label><small>После последней карточки показ начнётся с первой. Ручное переключение запустит отсчёт заново.</small></div><p class=err id=err role=alert></p>'+btn('applyTiming()','Сохранить для ленты','primary'))
 syncTiming()
}
function syncTiming(){$('interval').hidden=document.querySelector('[name=timing]:checked').value!=='auto'}
function applyTiming(){
 let n=$('interval').hidden?0:Number($('seconds').value)
 if(!$('interval').hidden&&(!Number.isSafeInteger(n)||n<1||n*1000>2147483647)){$('err').textContent='Укажите целое число секунд от 1 до 2 147 483.';return}
 if(n)feedNow().interval=n;feedNow().seconds=n;commit(n?'Смена каждые '+n+' с':'Переключение верхней кнопкой')
}
function pinPrompt(i){
 const f=feedNow(),was=f.pin,contains=f.ids.includes(i)
 modal(was===i?'Снять закрепление?':'Стартовая карточка',preview(i)+'<b>'+title(i)+'</b><p>Лента «'+esc(f.name)+'»</p><p class=hint>'+(was===i?'При запуске ленты откроется первая карточка списка.':(contains?'':'Карточка будет добавлена в эту ленту. ')+(was==null?'При запуске ленты она откроется первой.':'Заменит «'+title(was)+'» при запуске. Предыдущая карточка останется в ленте.'))+'</p>'+btn('pinCard('+i+')',was===i?'Снять закрепление':contains?'Закрепить':'Добавить и закрепить','primary'))
}
function reorder(i,to){
 const f=feedNow(),from=f.ids.indexOf(i);if(to===from||to<0||from<0||to>=f.ids.length)return
 f.ids.splice(from,1);f.ids.splice(to,0,i);f.selected=i
 commit('Порядок сохранён · позиция '+(to+1))
}
function actions(i){
 const f=feedNow(),p=f.ids.indexOf(i)
 modal(title(i),preview(i)+'<small>'+data[i][1]+' · '+data[i][2]+'</small><div class=row>'+btn('reorder('+i+','+(p-1)+')','↑ Выше','',p?'':'disabled')+btn('reorder('+i+','+(p+1)+')','↓ Ниже','',p<f.ids.length-1?'':'disabled')+'</div>'+btn('pinPrompt('+i+')',icon('pin')+(f.pin===i?'Снять закрепление':'Закрепить при запуске'))+(styles[i]?btn('editText('+i+')',icon('pen')+'Редактировать текст'):'')+btn('removeFromFeed('+i+')','Убрать из этой ленты','clear')+'<small>Останется в общей библиотеке и других лентах.</small>')
}
function revealRow(){const c=$('content'),r=c.querySelector('.chosen');if(r){const d=r.getBoundingClientRect().bottom-c.getBoundingClientRect().bottom;if(d>0)c.scrollTop+=d+8}}
function footer(){
 const f=feedNow(),same=chosen===active&&live===f.selected
 $('commit').innerHTML=f.ids.length?'<div class=toolbar>'+btn('libraryFor()',icon('add')+'Из библиотеки')+btn(chosen===active?'show()':'activate()',same?icon('check')+'На экране':chosen===active?'Показать сейчас':'Включить ленту','primary',same?'disabled':'')+'</div>':''
}
function libraryFor(){filter='Все';query='';keepMatch=null;go(1)}
function feed(){
 $('view').innerHTML='<div class=stack>'+switcher()+'<div id=liveRow>'+now()+'</div><div id=feedBody class=stack></div></div>'
 const rail=$('content').querySelector('.rail'),on=rail.querySelector('.on');rail.scrollLeft=on.getBoundingClientRect().left-rail.getBoundingClientRect().left-(rail.clientWidth-on.clientWidth)/2
 renderFeed()
}
function renderFeed(){
 const f=feedNow()
 $('feedBody').innerHTML='<div class="flex spread"><div class=fill><h3 class=ell>'+esc(f.name)+'</h3><small>Карточек · '+f.ids.length+'</small></div>'+btn('schedulePanel()',icon('clock')+(f.seconds?'Каждые '+f.seconds+' с':'По кнопке')+icon('down'),'auto','id=timing')+(chosen>1?btn('askDelete()',icon('trash'),'deleteLane square','id=deleteLane title="Удалить ленту" aria-label="Удалить ленту"'):'')+'</div>'+
 (f.ids.length?'<ol class=list id=order>'+f.ids.map((i,n)=>'<li data-id="'+i+'" class="'+(f.selected===i?'chosen':'')+'">'+btn('',icon('grip'),'handle','aria-label="Переместить '+title(i)+'"')+btn('pick('+i+')','<span class=index>'+(n+1)+'</span>'+thumb(i)+'<span class=label><b class=ell>'+title(i)+'</b><small class=ell>'+data[i][1]+(f.pin===i?' · <span class=pinned title="Закреплена" aria-label="Закреплена">'+icon('pin')+'</span>':'')+' <span class=active data-live="'+i+'">'+(chosen===active&&i===live?'На экране':'')+'</span></small></span>','choose','aria-pressed="'+(f.selected===i)+'"')+btn('actions('+i+')',icon('dots'),'more','aria-label="Действия · '+title(i)+'"')+'</li>').join('')+'</ol><small class=flex>'+icon('grip')+'Перетащите за точки, чтобы изменить порядок.</small>'+btn('play('+f.ids.indexOf(f.selected)+')',icon('play')+' Просмотреть на телефоне','clear'):'<div class="block stack"><h3>Пока пусто</h3><p class=hint>Выберите карточки в общей библиотеке или создайте свой текст. Можно использовать одну карточку в разных лентах.</p>'+btn('libraryFor()','Открыть библиотеку','primary')+btn('editText(-1)','Создать текст')+'</div>')
 footer()
}

const scroller=$('content')
let drag=null
function shiftRow(){
 if(!drag)return
 const {row,rows,offset,y}=drag
 const step=rows[0].offsetHeight+6
 const first=rows[0].getBoundingClientRect().top-(rows[0]===row?drag.delta:rows[0].move||0)
 const top=Math.max(first,Math.min(first+(rows.length-1)*step,y-offset))
 drag.to=Math.round((top-first)/step)
 drag.delta=top-first-drag.from*step
 rows.forEach((r,n)=>{
 const diff=r===row?drag.delta:n>drag.from&&n<=drag.to?-step:n<drag.from&&n>=drag.to?step:0
 r.move=diff;r.style.transform='translateY('+diff+'px)'
 })
}
function pan(){
 if(!drag)return
 const box=scroller.getBoundingClientRect()
 const scroll=drag.y<box.top+44?-9:drag.y>box.bottom-44?9:0
 if(scroll){scroller.scrollTop+=scroll;shiftRow()}
 drag.frame=requestAnimationFrame(pan)
}
scroller.addEventListener('pointerdown',e=>{
 const h=e.target.closest('.handle');if(!h||drag||e.button!==0||!e.isPrimary)return
 e.preventDefault()
 const row=h.closest('li'),rows=[...row.parentNode.children],from=rows.indexOf(row)
 drag={row,rows,from,to:from,offset:e.clientY-row.getBoundingClientRect().top,y:e.clientY,id:e.pointerId,delta:0}
 h.setPointerCapture(e.pointerId);row.classList.add('drag');pan()
})
scroller.addEventListener('pointermove',e=>{if(drag&&drag.id===e.pointerId){drag.y=e.clientY;shiftRow()}})
function finish(e){
 if(!drag||drag.id!==e.pointerId)return
 const d=drag;drag=null;cancelAnimationFrame(d.frame);d.row.classList.remove('drag')
 d.rows.forEach(el=>{el.style.transform='';el.move=0})
 if(e.type==='pointerup')reorder(+d.row.dataset.id,d.to)
}
for(const event of ['pointerup','pointercancel','lostpointercapture'])scroller.addEventListener(event,finish)
scroller.addEventListener('keydown',e=>{if(!e.target.closest('.handle'))return
 const i=+e.target.closest('li').dataset.id,delta=e.key==='ArrowDown'?1:e.key==='ArrowUp'?-1:0
 if(!delta)return
 e.preventDefault();reorder(i,feedNow().ids.indexOf(i)+delta);
})
function lib(){
 const f=feedNow()
 $('view').innerHTML='<div class=stack>'+memory()+'<div class=row>'+btn('upload()',icon('add')+' Видео / фото','primary','id=uploadBtn')+btn('editText(-1)',icon('pen')+'Новый текст')+'</div><div class="flex spread"><div class=fill><small>Лента для добавления и закрепления</small><b class=ell>'+esc(f.name)+'</b></div>'+btn('chooseTarget()','Сменить '+icon('down'),'clear')+'</div><div id=pinInfo></div><input type=search placeholder="Найти в общей библиотеке" aria-label="Поиск" id=search oninput="query=this.value;keepMatch=null;results()"><div id=chips class=chips></div><div id=grid class=grid></div></div>'
 $('search').value=query;results()
}
function chooseTarget(){
 modal('Выберите ленту',feeds.map((f,i)=>btn('setFeed('+i+')','<span class=ell>'+esc(f.name)+'</span>'+(i===chosen?icon('check'):f.ids.length),'choice '+(i===chosen?'on':''))).join('')+btn('newFeed()',icon('add')+' Создать ленту'))
}
function results(){
 const f=feedNow()
 $('pinInfo').innerHTML=f.pin==null?'<small>Нет закрепления. Первой откроется верхняя карточка.</small>':btn('details('+f.pin+')',icon('pin')+'<span class="ell fill">При запуске · '+title(f.pin)+'</span>'+icon('next'),'full pinned')
 $('chips').innerHTML=['Все','Видео','GIF','Фото','Текст','Вне ленты'].map(s=>btn("filter='"+s+"';keepMatch=null;results()",s,'','aria-pressed="'+(filter===s)+'"')).join('')
 const ids=library.filter(i=>(filter==='Все'||filter===data[i][1]||filter==='Вне ленты'&&!f.ids.includes(i))&&(i===keepMatch||data[i][0].toLowerCase().includes(query.trim().toLowerCase())))
 $('grid').innerHTML=ids.map(i=>{
 const p=f.ids.indexOf(i),isPin=i===f.pin
 return '<article class=tile data-card="'+i+'">'+btn('details('+i+')',img(i)+'<small>'+data[i][1]+'</small>','pic',bg(i)+' aria-label="Открыть '+title(i)+'"')+btn('pinPrompt('+i+')',icon('pin'),'pin','aria-pressed="'+isPin+'" aria-label="'+(isPin?'Снять закрепление':'Закрепить')+' · '+title(i)+'"')+'<div class=body><b class=ell>'+title(i)+'</b><small class="ell '+(isPin?'pinned':'')+'">'+(isPin?'Закреплена':data[i][2])+'</small>'+btn(p<0?'add('+i+')':'openFromLibrary('+i+')',p<0?'+ В ленту':'В ленте · № '+(p+1),p<0?'':'good')+(styles[i]?btn('editText('+i+')',icon('pen')+' Изменить','clear'):'')+'</div></article>'
 }).join('')||'<p style="grid-column:1/-1">Нет совпадений. Попробуйте другой фильтр или название.</p>'
}
function openFromLibrary(i){feedNow().selected=i;go(0);revealRow()}
let anchor=null,keepMatch=null
function rememberText(i){
 const el=scroller.querySelector('[data-card="'+i+'"],[data-id="'+i+'"]')
 anchor=el?{pos:el.getBoundingClientRect().top}:null
}
function focusText(i){
 const el=scroller.querySelector('[data-card="'+i+'"],[data-id="'+i+'"]')
 if(!el)return
 const area=scroller.getBoundingClientRect(),r=el.getBoundingClientRect()
 const y=Math.max(area.top+6,Math.min(anchor?.pos??r.top,area.bottom-r.height-8))
 scroller.scrollTop+=r.top-y
 el.classList.add('revised')
 setTimeout(()=>el.classList.remove('revised'),2600)
}
function guide(){
 const action=(a,b)=>'<div class=action><b>'+a+'</b><span>'+b+'</span></div>'
 modal('Инструкция','<div class=manual><h3>Кнопки заколки</h3><p class=hint>Смотрите на экран. USB-C находится между двумя кнопками. Кружки показывают расположение кнопок.</p>'+SCHEMES.replace('class="connected"','').replace(state.side==='right'?'id="rightGuide"':'<div ><strong>Левая',state.side==='right'?'class="connected"':'<div class="connected"><strong>Левая')+
 '<h4><i class="keyDot top"></i>Верхняя · выбор</h4>'+action('1 нажатие','Показать следующую карточку.')+action('3 быстрых','Сменить ленту. Ленты переключаются по кругу, включая созданные вами.')+action('Удержать 1 с','Отпустите кнопку. Карточка на экране станет стартовой для этой ленты.')+
 '<h4><i class="keyDot low"></i>Нижняя · питание и Wi-Fi</h4>'+action('3 быстрых','Включить или выключить Wi-Fi. При включении на экране появятся имя сети и пароль.')+action('Удержать 3 с','Выключить заколку.')+
 '<h4>Как включить и проверить заряд</h4>'+action('Левая','Для включения держите нижнюю кнопку три секунды.')+action('Правая','Для включения держите верхнюю кнопку три секунды.')+action('Обе сразу','Коротко нажмите обе кнопки для показа заряда.')+
 '<p class=hint>Боковая кнопка RST перезапускает заколку.</p><details><summary>Подключение и редактор</summary><p>Подключитесь к сети HairClip и откройте 192.168.4.1 в браузере телефона. Сеанс закроется через пять минут без действий.</p><p>«Отключиться» завершает сеанс и выключает Wi-Fi. «Показать сейчас» выводит одну карточку. «Просмотреть на телефоне» запускает локальный просмотр.</p><p>Видео можно проверить до сохранения. В библиотеке нажмите «+ Видео / фото», выберите файл и качество. Предпросмотр обновится автоматически.</p></details><details><summary>Ленты на заколке</summary><p>Плюс рядом с названиями создаёт ленту. Укажите в библиотеке нужную ленту, добавьте карточки. Чтобы изменить порядок, потяните за шесть точек слева или нажмите «…» и выберите «Выше» или «Ниже».</p><p>Булавка выбирает карточку при входе в ленту. Если закрепление снято, откроется первая. Настройка «По кнопке» позволяет задать общий таймер. Начальный интервал — 60 секунд. Корзина рядом с таймером удаляет созданную вами ленту. Файлы остаются в библиотеке. «Включить ленту» меняет показ на заколке.</p></details></div>')
 $('pop').scrollTop=0
}

let tab = 0, chosen = 0, active = 0, live, query = '', filter = 'Все', toastTimer, previewTimer
let state = {}, revision, busy = false, listsReady = false, syncing = false, until = 0
let feeds = [], library = []
const data = [], images = [], styles = [], entries = [], cards = [], keyIds = new Map()
const spareIds=[]
const idFor = key => {
 if (!keyIds.has(key)) keyIds.set(key, spareIds.pop()??entries.length)
 return keyIds.get(key)
}
const keyOf = i => entries[i]?.libraryKey
const size = n => n >= 1e6 ? (n/1e6).toFixed(2).replace('.',',')+' МБ' : (n/1000).toFixed(1).replace('.',',')+' КБ'
const mb = n => (n/1e6).toFixed(2).replace('.',',')
const put = (path,body,method='PUT') => request(path,{method,headers:{'Content-Type':'application/json'},body:JSON.stringify(body)},20000)
function colorHex(value, fallback='#f9cde0') {
 const hex = Number.isInteger(value) ? palette[value]?.[1] : value
 return /^#[0-9a-f]{6}$/i.test(hex) ? hex : fallback
}
function appearance(card) {
 const a = colorHex(card.color), b = colorHex(card.second)
 return {bg:card.background==='gradient'?'linear-gradient(135deg,'+a+','+b+')':a,
  ink:colorHex(card.ink,textColor(a,card.background==='gradient'?b:a).ink),
  motion:(card.motion||'right')!=='none',size:Math.min(72,Math.max(16,Number(card.size)||52))}
}
function defineCard(row,file) {
 const i=idFor(row.libraryKey), card=fromSavedCard(row)
 card.deviceEntry=row
 if (file) {
  card.encodedBytes=file.bytes
  if (!row.studio?.kind && !row.statusText) card.kind=file.kind||'image'
  if (!card.mediaType && file.mediaType) card.mediaType=file.mediaType
 }
 if (card.kind==='text' && card.savedMedia && row.studio?.textRender===2) card.savedSignature=textSignature(card)
 const text=card.kind==='text'
 const kind=text?'Текст':card.kind==='image'?'Фото':
  card.mediaType==='mpeg1'||card.video||/\.(mp4|mov|webm|m4v|dhc)$/i.test(card.name||'')?'Видео':'GIF'
 const name=text?card.text:savedName(card)||card.name||'Файл '+(row.media||row.libraryKey).slice(0,8)
 styles[i]=text?appearance(card):null
 entries[i]=row;cards[i]=card
 images[i]=text?'':row.media?'/api/media/preview?id='+encodeURIComponent(row.media):
  card.poster||card.pinMedia||(card.loop?loopCanvas(card.loop,0).toDataURL():(row.jpeg?'data:image/jpeg;base64,'+row.jpeg:''))
 data[i]=[String(name),kind,text?(styles[i].motion?'Бегущая строка':'Статичный текст'):card.encodedBytes?size(card.encodedBytes):kind]
 return i
}
async function loadLibrary() {
 const [rows,inventory,names]=await Promise.all([request('/api/library'),readInventory(),request('/api/names')])
 fileNames=names
 const files=new Map(inventory.files.filter(f=>f.id).map(f=>[f.id,f]))
 const seen=new Set()
 library=[]
 for(const row of rows){
  const i=defineCard(row,files.get(row.media))
  const file=row.media||row.preset
  if(!file||!seen.has(file))library.push(i)
  if(file)seen.add(file)
 }
 // Completed uploads may be present even after losing the response to a save.
 for(const [id,file] of files)if(!seen.has(id)){
  library.push(defineCard({libraryKey:'file-'+id,media:id,statusText:'',physicalOnly:true,
   studio:{kind:file.kind||'image',mediaType:file.mediaType}},file))
 }
 const known=new Set(rows.map(row=>row.libraryKey))
 for(const i of library)known.add(entries[i].libraryKey)
 for(const [key,i] of keyIds)if(!known.has(key)){
  keyIds.delete(key)
  for(const list of [cards,entries,images,data,styles])list[i]=null
  spareIds.push(i)
 }
 library.sort((i,j)=>Number(!!styles[i])-Number(!!styles[j]))
}
function readBook(book) {
 if(!book?.feeds?.length)throw Error('Не удалось прочитать ленты.')
 const previous=feeds
 feeds=book.feeds.map((f,n)=>{
  const ids=f.keys.map(k=>keyIds.get(k))
  if(ids.some(i=>i==null||!library.includes(i)))throw Error('Не все ссылки найдены в библиотеке. Обновите страницу.')
  const sel=previous[n]?.selected
  return {...f,ids,pin:f.pin?keyIds.get(f.pin):null,selected:ids.includes(sel)?sel:ids[0]}
 })
 revision=book.revision;active=book.active
 if(!listsReady||!feeds[chosen])chosen=active
}
function writeBook(show,restart) {
 return {revision,active,show:keyOf(show),restart,
  feeds:feeds.map(f=>({name:f.name,keys:f.ids.map(keyOf),pin:keyOf(f.pin)||null,seconds:f.seconds,interval:f.interval}))}
}
function lock(locked) {
 busy=locked
 $('phone').inert=locked
 $('pop').inert=locked
}
function problem(message) {
 if($('pop').open){
  let note=$('fail')
  if(!note){note=document.createElement('p');note.id='fail';note.className='err';note.role='alert';$('pop').append(note)}
  note.textContent=message;note.scrollIntoView({block:'nearest'})
 }else toast(message)
}
$('transfer').addEventListener('cancel',e=>e.preventDefault())
let devicePreview=null, closingPreview=Promise.resolve()
function showButton(action,disabled=false){
 return btn(action,icon('play')+' Показать на заколке','','id=showClip'+(disabled?' disabled':''))+
  '<small id=showResult role=status hidden></small>'
}
function displayResult(message){
 const note=$('showResult')
 if(note){note.hidden=!message;note.textContent=message}
}
function discardDraft(){
 if(!devicePreview)return closingPreview
 const {token}=devicePreview
 devicePreview=null
 if($('showClip'))$('showClip').innerHTML=icon('play')+' Показать на заколке'
 displayResult('')
 // A delayed request can only end its own preview. Wi-Fi shutdown also
 // cleans up if the browser closes before this request reaches the board.
 closingPreview=request('/api/show',{method:'DELETE',keepalive:true,headers:{'Content-Type':'application/json'},body:JSON.stringify({token})})
   .then(()=>true,()=>false)
 return closingPreview
}
window.addEventListener('pagehide',discardDraft)
async function showLibraryCard(i){
 if(busy)return
 lock(true)
 try{
  displayResult('Включаем карточку…')
  const row=entries[i]
  const result=await put('/api/show',{key:row.libraryKey,media:row.physicalOnly?row.media:undefined})
  if(result.key!==row.libraryKey)throw Error('Показ не подтверждён.')
  live=i;syncLive()
  displayResult('На экране заколки. Ленты и закрепления сохранены.')
 }catch(e){displayResult(e.message)}finally{lock(false)}
}
async function showDraft(){
 if(busy||$('showClip').disabled)return
 lock(true)
 try{
  if(devicePreview){
   const ok=await discardDraft()
   displayResult(ok?'Предпросмотр завершён.':'Не удалось подтвердить завершение показа.')
   return
  }
  const card=$('words')?textState():importCard
  await closingPreview
  const result=await withTransfer(progress=>uploadCard(card,progress,true))
  const {token,...row}=result
  if(!token)throw Error('Заколка не подтвердила предпросмотр.')
  devicePreview={token,row}
  $('showClip').textContent='Завершить показ'
  displayResult('На заколке временно. В библиотеку пока не сохранено.')
 }catch(e){displayResult(e.message)}finally{lock(false);updateStorage()}
}
async function saveRow(card,old,notify=()=>{}){
 return withTransfer(progress=>writeRow(card,old,progress),notify)
}
async function withTransfer(run,notify=()=>{}) {
 const dialog=$('transfer'),bar=$('transferBar'),value=$('transferPercent')
 const progress=(label,p)=>{
  $('transferStatus').textContent=label
  const known=Number.isFinite(p)
  value.hidden=!known
  value.textContent=known?p+'%':''
  if(known)bar.value=p
  else bar.removeAttribute('value')
  notify(label)
 }
 progress('Готовим карточку…')
 dialog.showModal()
 try{return await run(progress)}
 finally{dialog.close()}
}
async function writeRow(card,old,progress) {
 let result
 if(devicePreview){
  const draft=devicePreview
  const saved=await put('/api/show',{promote:draft.token}).catch(error=>{
   if(error.cause!=='preview_expired')throw error
   return null
  })
  devicePreview=null
  $('showClip').innerHTML=icon('play')+' Показать на заколке'
  displayResult('')
  if(saved?.media===draft.row.media)result=draft.row
 }
 if(!result)result=await uploadCard(card,progress)
 const key=old?.libraryKey||'user-'+Date.now().toString(36)+'-'+Math.random().toString(36).slice(2)
 if(result.media) {
  card.savedMedia=result.media
  if(result.studio.mediaType)card.mediaType=result.studio.mediaType
  card.encodedBytes=result.studio.encodedBytes
  card.savedSignature=textSignature(card)
 }
 progress('Сохраняем в библиотеку…')
 await put('/api/library',{key,revision:old?.revision||'',card:result})
 progress('Проверяем сохранение…')
 const rows=await request('/api/library')
 const row=rows.find(r=>r.libraryKey===key)||rows.find(r=>result.media&&r.media===result.media)
 if(!row || (old && row.statusText!==result.statusText) || (result.media && row.media!==result.media))throw Error('Карточка не найдена при проверке. Повторите сохранение.')
 const i=defineCard(row)
 if(!library.includes(i))library.unshift(i)
 return i
}
async function commit(message,options={}) {
 if(busy)return
 lock(true)
 const pos=scroller.scrollTop
 try{
  const prepare=options.prepare
  if(prepare!=null){
   const row=entries[prepare]
   if(row.physicalOnly||(!row.media&&!row.preset&&(cards[prepare].loop||styles[prepare]))) {
    const i=await saveRow(cards[prepare],row,toast)
    if(i!==prepare)throw Error('В библиотеке уже есть эта карточка. Обновите страницу.')
   }
  }
  const result=await put('/api/feeds',writeBook(options.show,options.restart))
  readBook(result)
  closePop()
  if(options.tab!=null)tab=options.tab
  if(options.show!=null)live=options.show
  else if(options.restart||!current().ids.includes(live))live=first(current())
  render()
  scroller.scrollTop=options.tab==null?pos:0
  if(tab===0&&options.reveal)revealRow()
  toast(message)
 }catch(e){
  closePop()
  await initialize()
  toast('Изменение не подтверждено. '+e.message)
 }finally{lock(false)}
}
function activate(){active=chosen;return commit('Активна лента «'+current().name+'»',{restart:true})}
function show(){active=chosen;return commit('Показ на заколке подтверждён',{show:current().selected})}
function next(){const a=current().ids;if(a.length)return commit('Следующая карточка',{show:a[(a.indexOf(live)+1)%a.length]})}
function restart(){return commit('Показ с начала ленты',{restart:true})}
function add(i,open=false) {
 const f=feedNow()
 if(f.ids.includes(i))return openFromLibrary(i)
 f.ids.push(i);f.selected=i
 return commit('Добавлено в «'+f.name+'»',{prepare:i,tab:open?0:undefined,reveal:open})
}
function pinCard(i) {
 const f=feedNow(),off=f.pin===i
 if(!f.ids.includes(i))f.ids.push(i)
 f.selected=i;f.pin=off?null:i
 return commit(off?'Закрепление снято':'При запуске «'+f.name+'» · '+data[i][0],{prepare:i})
}
function removeFromFeed(i) {
 const f=feedNow()
 f.ids=f.ids.filter(x=>x!==i)
 if(f.pin===i)f.pin=null
 if(f.selected===i)f.selected=first(f)
 return commit('Убрано из ленты. Карточка осталась в библиотеке.')
}
function removeFeed(n){
 if(n<2||chosen!==n||!feeds[n])return
 const name=feeds[n].name,wasActive=n===active
 feeds.splice(n,1)
 if(wasActive)active=0
 else if(n<active)active--
 chosen=active;filter='Все';query=''
 return commit('Лента «'+name+'» удалена',{tab:0,restart:wasActive})
}
function memory() {
 const {usedBytes:u,totalBytes:t}=state.storage||{}
 if(!t)return '<small>Нет данных о памяти</small>'
 const p=Math.round(u/t*100)
 return '<div class=usage><div class="flex spread"><b>Занято '+mb(u)+' из '+mb(t)+' МБ</b><b>'+p+'%</b></div><div class=bar><i style="width:'+p+'%"></i></div><small>Свободно '+mb(t-u)+' МБ · '+(100-p)+'%</small></div>'
}

function play(pos){
 clearTimeout(previewTimer)
 const f=feedNow(),i=f.ids[pos],n=(pos+1)%f.ids.length
 if(i==null)return
 modal('Просмотр на телефоне','<div id=playing class=preview></div><b>'+(pos+1)+' / '+f.ids.length+' · '+title(i)+'</b><small>'+(f.seconds?'Смена каждые '+f.seconds+' с':'Ручная смена')+'</small>'+btn('play('+n+')','Следующая карточка','primary'))
 if(styles[i])previewText($('playing'),cards[i]);else paint(cards[i],$('playing'))
 if(f.seconds)previewTimer=setTimeout(()=>{if($('playing'))play(n)},f.seconds*1000)
}
function details(i){
 const f=feedNow(),where=names(i)
 modal(title(i),'<div id=playing class=preview></div><small>'+data[i][1]+' · '+data[i][2]+'</small><p>Используется в лентах<br><b>'+(where.join(', ')||'Пока нигде')+'</b></p>'+
 showButton('showLibraryCard('+i+')')+
 btn('pinPrompt('+i+')',icon('pin')+(f.pin===i?'Снять закрепление':'Закрепить в «'+esc(f.name)+'»'))+
 (styles[i]?btn('editText('+i+')',icon('pen')+' Изменить текст'):btn('renameCard('+i+')','Переименовать'))+
 btn('add('+i+',true)',f.ids.includes(i)?'Открыть в «'+esc(f.name)+'»':'Добавить в «'+esc(f.name)+'»','primary')+
 btn('askDeleteCard('+i+')','Удалить из библиотеки','clear','id=deleteCard'))
 if(styles[i])previewText($('playing'),cards[i]);else paint(cards[i],$('playing'))
}
async function renameCard(i){
 const name=prompt('Название карточки',data[i][0])?.trim()
 if(!name||busy)return
 lock(true)
 try{
  fileNames=await put('/api/names',{key:nameKey(cards[i]),name:Array.from(name).slice(0,60).join('')})
  data[i][0]=savedName(cards[i])||name
  closePop();render();toast('Название сохранено')
 }catch(e){problem(e.message)}finally{lock(false)}
}
function askDeleteCard(i){
 const where=names(i)
 modal('Удалить карточку?',preview(i)+'<b>'+title(i)+'</b><p>Карточка будет удалена из библиотеки заколки.'+
  (where.length?' Она также исчезнет из всех указанных лент и их закреплений.</p><b>'+where.join(' · ')+'</b>':'</p>')+
  '<div class=row>'+btn('details('+i+')','Отмена')+btn('deleteCard('+i+')','Удалить','danger','id=confirmCardDelete')+'</div>')
}
async function deleteCard(i) {
 if(busy)return
 const row=entries[i]
 lock(true)
 try{
  if(row.physicalOnly)await put('/api/device-media',{media:row.media},'DELETE')
  else await put('/api/library',{key:row.libraryKey,revision:row.revision,
   removeFromFeeds:names(i).length>0,feedRevision:revision},'DELETE')
  closePop()
  await initialize()
  if(listsReady)toast('Карточка удалена из библиотеки и лент')
 }catch(e){
  closePop();await initialize();toast('Удаление не подтверждено. '+e.message)
 }finally{lock(false)}
}
function editText(i){
 rememberText(i)
 const fresh=i===-1,card=cards[i]||{color:'#ffb7db',second:'#96eedb',background:'gradient',size:40,motion:'none'}
 const where=names(i)
 modal(fresh?'Новый текст':'Изменить текст','<div class=preview id=textPreview></div><label>Текст карточки<textarea rows=2 id=words>'+(fresh?'':esc(card.text))+'</textarea></label>'+
 '<div class="flex spread"><small id=textSize></small><small id=bytes></small></div><input type=range min=16 max=72 id=scale aria-label="Размер текста" value="'+appearance(card).size+'">'+
 '<div class=row><label>Фон<select id=color><option value=gradient>Градиент</option><option value=solid>Сплошной</option></select></label><label>Движение<select id=motion><option value=none>Нет</option><option value=left>Влево</option><option value=right>Вправо</option><option value=pulse>Пульс</option><option value=fade>Затухание</option></select></label></div>'+
 '<label id=speedGroup>Секунд на цикл<input type=number id=speed min=1 max=30 step=0.5 value="'+(Number(card.speed)||16)+'"></label>'+
 '<div class=row><label>Фон<input type=color id=firstColor value="'+colorHex(card.color)+'"></label><label id=secondGroup>Градиент<input type=color id=secondColor value="'+colorHex(card.second)+'"></label><label>Текст<input type=color id=ink value="'+colorHex(card.ink,'#302332')+'"></label></div>'+
 '<label class=flex><input type=checkbox id=autoInk '+(!card.ink?'checked':'')+'>Автоцвет текста</label>'+
 '<small>'+(where.length?'Изменится во всех лентах со ссылкой на карточку · '+where.join(', '):'Сохранится в общей библиотеке.')+'</small><small class=progress id=progress role=status></small>'+
 showButton('showDraft()')+
 btn('writeText('+i+')',fresh?'Создать в библиотеке':'Сохранить изменения','primary','id=writeText'))
 $('color').value=card.background||'solid'
 $('motion').value=card.motion||'right'
 $('pop').querySelectorAll('input,select,textarea').forEach(el=>el.oninput=refreshText)
 refreshText()
}
function textState(){
 return {kind:'text',text:$('words').value.trim(),size:+$('scale').value,background:$('color').value,
  color:$('firstColor').value,second:$('secondColor').value,ink:$('autoInk').checked?undefined:$('ink').value,
  motion:$('motion').value,speed:+$('speed').value}
}
function refreshText(){
 discardDraft();displayResult('')
 const card=textState(),len=new TextEncoder().encode(card.text).length,st=appearance(card),box=$('textPreview')
 $('ink').disabled=$('autoInk').checked
 $('secondGroup').hidden=card.background!=='gradient'
 $('speedGroup').hidden=!st.motion
 previewText(box,card)
 $('bytes').textContent=len+' / 120 байт';$('textSize').textContent='Размер · '+st.size+' px'
 $('showClip').disabled=$('writeText').disabled=!card.text||len>120||(st.motion&&!($('speed').checkValidity()&&card.speed>0))
}
async function writeText(i){
 if(busy)return
 const fresh=i===-1
 lock(true)
 try{
  $('progress').textContent='Готовим текст…'
  const card={...cards[i],...textState()}
  const saved=await saveRow(card,entries[i],s=>$('progress').textContent=s)
  closePop()
  if(fresh){filter='Все';query='';keepMatch=null;tab=1;render();scroller.scrollTop=0}
  else if(tab===1){keepMatch=saved;results()}
  else renderFeed()
  focusText(saved)
  toast(fresh?'Текст сохранён в библиотеке':'Текст обновлён во всех лентах')
 }catch(e){problem(e.message)}finally{lock(false);updateStorage()}
}

let previewFrame, importCard, mode=2, resultsByMode=[]
const modeNames=['Максимальное качество','Высокое качество','Баланс','Компактное']
const modeKeys=['original','quality','balanced','compact']
function stopPreview(){
 discardDraft()
 ++previewRun
 cancelAnimationFrame(previewFrame)
 clearTimeout(previewTimer)
 if(stopSavedPreview){stopSavedPreview();stopSavedPreview=null}
}
function previewText(box,card){
 cancelAnimationFrame(previewFrame)
 const canvas=document.createElement('canvas')
 canvas.width=320;canvas.height=170
 box.replaceChildren(canvas)
 const ctx=canvas.getContext('2d'),start=performance.now()
 const draw=()=>{
  const period=(card.speed||16)*1000
  paintCardText(ctx,card,(.5+(performance.now()-start)/period)%1,card.motion||'right')
  if(card.motion!=='none'&&box.isConnected)previewFrame=requestAnimationFrame(draw)
 }
 draw()
}
function releaseImport(){
 if(importCard?.url)URL.revokeObjectURL(importCard.url)
 importCard=null;resultsByMode=[]
}
$('pop').addEventListener('cancel',e=>{if(busy||endingSession)e.preventDefault()})
$('pop').addEventListener('close',()=>{if(!$('pop').open){stopPreview();releaseImport();$('pop').replaceChildren()}})
function upload(){
 releaseImport()
 modal('Добавить в библиотеку','<p>Выберите видео до 30 секунд, GIF, фото или готовую карточку .dhc.</p><small>Перед сохранением вы увидите результат и размер файла.</small>'+sourceButton())
 $('filePick').click()
}
function sourceButton(){
 return btn("$('filePick').click()","Выбрать файл","clear")+'<input type=file hidden id=filePick accept="image/*,video/*,.mov,.mp4,.webm,.gif,.dhc" onchange="changeSource(this)">'
}
function changeSource(input){
 const file=input.files[0]
 if(!file)return
 const video=file.type.startsWith('video/')||/\.(mov|mp4|webm|m4v)$/i.test(file.name)
 const gif=file.type==='image/gif'||/\.gif$/i.test(file.name)
 const packed=/\.dhc$/i.test(file.name)
 if(!video&&!gif&&!packed&&!file.type.startsWith('image/')&&!/\.(jpe?g|png|webp|heic|heif|bmp|avif)$/i.test(file.name))return problem('Не удалось распознать файл.')
 releaseImport()
 importCard={...makeCard(""),kind:video||gif||packed?'animation':'image',file,video,packed,url:URL.createObjectURL(file),name:file.name,mediaType:packed?'mpeg1':undefined}
 mode=2
 movieUI()
}
function movieUI(){
 const c=importCard
 modal('Добавить в библиотеку',
  '<div class="flex spread"><div class=fill><b class=ell>'+esc(c.name)+'</b><small>Исходный файл · '+size(c.file.size)+'</small></div>'+sourceButton()+'</div>'+
  '<div class=preview id=movieStage></div><div id=videoInfo class=hint role=status></div>'+
  (c.packed?'':'<div class=modes role=group aria-label="Качество">'+modeNames.map((name,i)=>btn('changeMode('+i+')',name+'<span>'+(resultsByMode[i]?size(resultsByMode[i].size):'—')+'</span>','choice '+(i===mode?'on':''),'aria-pressed="'+(i===mode)+'"')).join('')+'</div>'+
  '<small id=profileHint></small>')+
  btn('previewMovie()','Повторить предпросмотр','','id=checkVideo hidden')+
  showButton('showDraft()',true)+
  btn('saveMovie()','Сохранить в библиотеку','primary','id=addVideo disabled'))
 previewMovie()
}
function changeMode(n){
 if(mode===n||busy)return
 delete importCard.savedMedia
 delete importCard.mediaType
 delete importCard.encodedBytes
 mode=n
 document.querySelectorAll('.modes .choice').forEach((button,i)=>{
  button.classList.toggle('on',i===mode)
  button.setAttribute('aria-pressed',i===mode)
 })
 previewMovie()
}
async function previewMovie(){
 if(busy)return
 stopPreview()
 const run=previewRun,m=mode,c=importCard
 c.videoMode=modeKeys[m]
 if(!c.packed)$('profileHint').textContent=!c.video&&m!==0?'Сохранится одна версия для экрана 320×170.':[
  'Максимум деталей для экрана 320×170. Файл может быть больше исходного.',
  'Сохраняет мелкие детали, экономит место на почти неподвижных участках.',
  'Подбирает сжатие по деталям и цветам кадра. Подходит для большинства роликов.',
  'Сильнее сжимает видео. На сложных сценах возможна потеря мелких деталей.'
 ][m]+' Сохранится одна версия.'
 const job={...c,abort:()=>run!==previewRun}
 $('showClip').disabled=$('addVideo').disabled=true
 displayResult('')
 $('addVideo').textContent='Сохранить в библиотеку'
 $('checkVideo').hidden=true
 $('videoInfo').textContent='Готовим предпросмотр…'
 $('movieStage').innerHTML='<div class=working><span class=spinner aria-hidden=true></span><progress id=encoding max=100 aria-label="Подготовка файла"></progress><span id=pct></span></div>'
 try{
  await closingPreview
  if(run!==previewRun)return
  const blob=resultsByMode[m]||await encodeForClip(job,p=>{if(run===previewRun){$('encoding').value=p;$('pct').textContent=p+'%'}})
  if(run!==previewRun)return
  resultsByMode[m]=blob
  encodedFiles.set(c.file,{key:c.videoMode,blob})
  if(!c.packed)document.querySelector('.modes .on span').textContent=size(blob.size)
  await paintEncoded(blob,$('movieStage'),run)
  if(run!==previewRun)return
  const fps=videoStats.get(blob)?.fps
  $('videoInfo').textContent='Предпросмотр · '+size(blob.size)+' · 320×170'+(fps?' · '+Math.round(fps)+' кадр/с':'')
  $('showClip').disabled=$('addVideo').disabled=false
 }catch(e){
  if(run!==previewRun)return
  $('movieStage').textContent='Предпросмотр недоступен'
  $('videoInfo').textContent=e.message
  $('checkVideo').hidden=false
 }
}
async function saveMovie(){
 if(!importCard||busy||$('addVideo').disabled)return
 const c=importCard,known=new Set(library)
 lock(true)
 const progress=s=>{$('videoInfo').textContent=s;$('addVideo').textContent=s}
 try{
  progress('Подготовка файла…')
  const i=await saveRow(c,null,progress)
  releaseImport()
  filter='Все';query='';keepMatch=null
  lib();scroller.scrollTop=0
  modal(known.has(i)?'Уже в библиотеке':'Сохранено на заколке',preview(i)+'<b>'+title(i)+' · '+data[i][2]+'</b><p>'+(known.has(i)?'Повтор не создан.':'Сохранение проверено. Лента пока не изменилась.')+'</p>'+btn('add('+i+',true)',feedNow().ids.includes(i)?'Перейти к карточке':'+ В ленту','primary')+btn('closePop()','Остаться в библиотеке'))
 }catch(e){
  $('videoInfo').textContent='Сохранение не подтверждено. '+e.message
  $('addVideo').textContent='Повторить сохранение'
 }finally{lock(false);updateStorage()}
}

function device(){
 const f=current(),start=first(f)
 $('view').innerHTML='<div class=stack><div id=liveRow>'+now()+'</div><div class=row>'+
 btn('next()','Следующая','','id=next '+(f.ids.length<2?'disabled':''))+btn('restart()','С начала','','id=restart')+
 '</div><small>'+(f.seconds?'Смена каждые '+f.seconds+' с и по кнопке.':'Смена только по кнопке.')+'</small>'+
 '<div class="block stack"><h3>При включении</h3>'+(start==null?'Нет карточек':'<div class=flex>'+thumb(start)+'<div class=fill><b class=ell>'+title(start)+'</b><small>'+(f.pin==null?'Первая карточка':'Закреплена')+' · '+esc(f.name)+'</small></div></div>')+btn('chosen=active;libraryFor()','Изменить в библиотеке')+'</div>'+
 '<div class="block stack">'+memory()+'<small>Видео до 3 МБ. GIF до 5 МБ после обработки.</small></div>'+
 '<div class="block stack"><div class="flex spread"><h3>Питание</h3>'+tag(battery())+'</div><small>'+powerText()+'</small>'+
 '<label class="flex spread" for=light>Яркость <b id=level></b></label><input type=range id=light min=1 max=16></div>'+btn('guide()','Схема кнопок '+icon('next'))+'</div>'
 const light=$('light')
 light.value=state.brightness
 light.oninput=()=>$('level').textContent=Math.round(light.value*100/16)+'%'
 light.oninput()
 light.onchange=async()=>{
  light.disabled=true
  try{applyState(await put('/api/brightness',{brightness:+light.value}))}
  catch(e){light.value=state.brightness;light.oninput();toast('Яркость не подтверждена. '+e.message)}
  finally{light.disabled=false}
 }
}
function settings(){
 $('view').innerHTML='<div class=stack>'+btn('guide()',icon('dev')+' Инструкция и схема кнопок '+icon('next'),'primary','id=guideBtn')+
 '<small>'+side()+' заколка · '+esc(state.clipId||'')+' · сборка '+Number(state.build)+'</small></div>'
 if(!starting)readUpdateStatus()
}
function side(){return state.side==='right'?'Правая':'Левая'}
function battery(){return state.externalPower?'USB':state.batteryPercent>=0?'≈ '+Number(state.batteryPercent)+'%':'Аккумулятор'}
function powerText(){return state.externalPower?(state.batteryPercent>=0?'До подключения USB ≈ '+Number(state.batteryPercent)+'%. ':'')+'Текущий заряд измеряется без кабеля.':'Заколка работает от аккумулятора.'}
function askDisconnect(){
 if(busy||starting||endingSession)return toast('Дождитесь завершения записи или обновления.')
 modal('Выключить Wi-Fi?', '<p id=sessionNote role=status>Редактор отключится. Заколка продолжит показ.</p><small>Чтобы снова подключиться, трижды быстро нажмите нижнюю кнопку и выберите сеть '+esc(state.clipId||'HairClip')+'.</small><div class=row>'+btn('closePop()','Отмена','','id=cancelEnd')+btn('disconnectClip()','Отключиться','primary','id=endSession')+'</div>')
}
async function disconnectClip(){
 if(endingSession||busy||starting||sessionEnded)return
 endingSession=true
 refreshButtonDiagnostics()
 $('endSession').disabled=$('cancelEnd').disabled=$('pop').querySelector('.close').disabled=true
 $('sessionNote').textContent='Выключаем Wi-Fi…'
 const controller=new AbortController(),timeout=setTimeout(()=>controller.abort(),6000)
 try{
  const res=await fetch('/api/session/end',{method:'POST',cache:'no-store',signal:controller.signal})
  if(res.status===409){$('sessionNote').textContent='Идёт обновление. Дождитесь завершения.';return}
  if(res.status!==204)throw Error()
  sessionEnded=true
  closePop();$('head').replaceChildren();$('message').textContent='';$('steps').inert=true
  $('tools').hidden=true
  $('view').innerHTML='<div class="stack block"><h2>Wi-Fi выключен</h2><p>Сеанс завершён. Показ на заколке продолжается.</p><p>Трижды нажмите нижнюю кнопку и подключитесь к сети '+esc(state.clipId||'HairClip')+'.</p>'+btn('location.reload()','Подключиться снова','primary')+'</div>'
  scroller.scrollTop=0
  $('bottom').replaceChildren();$('commit').replaceChildren()
 }catch{
  $('sessionNote').textContent='Нет подтверждения. Если сеть HairClip ещё видна, подключитесь и повторите попытку.'
 }finally{
  clearTimeout(timeout);endingSession=false
  if(!sessionEnded){$('endSession').disabled=$('cancelEnd').disabled=$('pop').querySelector('.close').disabled=false;refreshButtonDiagnostics()}
 }
}
function clockStatus(){
 const left=Math.max(0,Math.ceil((until-Date.now())/1000))
 if($('connection'))$('connection').textContent=left?'Wi-Fi · '+Math.floor(left/60)+':'+String(left%60).padStart(2,'0'):'Нет связи'
}
function render(){
 if(sessionEnded)return
 const n=notes[tab]
 $('review').innerHTML='<h1>'+n[0]+'</h1><p>'+n[1]+'</p><p class=tip>'+n[2]+'</p>'
 $('steps').innerHTML=tabs.map((t,i)=>btn('go('+i+')','<span>0'+(i+1)+'</span>'+t+icon('next'),'step','aria-current="'+(tab===i)+'"')).join('')
 $('head').innerHTML='<div class="topline flex spread"><span><i class=dot></i>'+side().toUpperCase()+' · '+battery()+'</span><span>HAIRCLIP</span></div><div class="flex spread"><h2>'+tabs[tab]+'</h2><div class="flex wifiRow">'+btn('updateStorage()','Wi-Fi','clear','title="Обновить состояние" id=connection')+btn('askDisconnect()','Отключиться','exit','id=exitWifi')+'</div></div>'
 clockStatus()
 $('bottom').innerHTML=tabs.map((t,i)=>btn('go('+i+')',icon(icons[i])+t,'','aria-current="'+(tab===i)+'"')).join('')
 $('commit').innerHTML='';$('message').textContent=''
 $('tools').hidden=$('settingsTools').hidden=tab!==3
 ;[feed,lib,device,settings][tab]()
 refreshButtonDiagnostics()
}
function applyState(s){
 if(!s?.clipId||sessionEnded)return
 if(state.clipId&&state.clipId!==s.clipId)return location.reload()
 state=s
 until=Date.now()+(s.remainingMs??300000)
 clockStatus()
 if(!changingMode)reflectMode(s)
 showBatteryLogs(s)
 if(listsReady&&s.feedRevision===revision){
  const id=keyIds.get(s.displayKey)
  if(id!==live){live=id;syncLive()}
 }
}
async function updateStorage(){
 if(sessionEnded||endingSession||busy||starting||syncing||!listsReady)return
 syncing=true
 try{
  const s=await request('/api/state')
  if(busy||sessionEnded||endingSession)return
  if(s.feedRevision!==revision&&!$('pop').open&&!drag){
   await initialize()
   return
  }
  const prev=state
  applyState(s)
  if(prev.externalPower!==s.externalPower||prev.batteryPercent!==s.batteryPercent)$('head').querySelector('.topline span').innerHTML='<i class=dot></i>'+side().toUpperCase()+' · '+battery()
  if(prev.storage?.usedBytes!==s.storage?.usedBytes&&scroller.querySelector('.usage'))scroller.querySelector('.usage').outerHTML=memory()
  if(tab===2&&document.activeElement!==$('light')&&(prev.externalPower!==s.externalPower||prev.batteryPercent!==s.batteryPercent||prev.brightness!==s.brightness))device()
 }catch{until=0;clockStatus()}finally{syncing=false}
}
let activitySentAt=0
function recordActivity(e){
 if(sessionEnded||endingSession||!listsReady||starting||!e.isTrusted||e.target.closest('#exitWifi,#endSession,#cancelEnd')||Date.now()-activitySentAt<15000)return
 const at=activitySentAt=Date.now()
 fetch('/api/session/activity',{method:'POST'}).then(r=>{if(r.ok)until=at+300000}).catch(()=>{})
}
document.addEventListener('click',recordActivity)
document.addEventListener('input',recordActivity)
document.addEventListener('visibilitychange',()=>{if(!document.hidden)updateStorage()})
setInterval(()=>{if(!document.hidden)updateStorage()},5000)
setInterval(clockStatus,1000)
async function initialize(){
 if(sessionEnded)return
 lock(true)
 try{
  const s=await request('/api/state')
  if(!s.clipId)throw Error('Не удалось определить заколку.')
  await loadLibrary()
  readBook(await request('/api/feeds'))
  live=keyIds.get(s.displayKey)
  if(!listsReady&&live!=null&&current().ids.includes(live))current().selected=live
  listsReady=true;applyState(s);render()
 }catch(e){
  listsReady=false
  $('bottom').replaceChildren();$('commit').replaceChildren();$('tools').hidden=true
  $('view').innerHTML='<div class="block stack"><h2>Ленты недоступны</h2><p>'+esc(e.message)+'</p>'+btn('initialize()','Повторить','primary')+'</div>'
 }finally{lock(false)}
}
$('tools').append($('settingsTools'))
tab=({'#library':1,'#device':2,'#wifi':3,'#settings':3,'#update':3})[location.hash]||0
$('view').innerHTML='<p class=block role=status>Загружаем библиотеку и ленты…</p>'
initialize()
