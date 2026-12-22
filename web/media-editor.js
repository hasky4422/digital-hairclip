const palette = [
  ['Лаванда', '#ded2fa'], ['Мята', '#ceefd9'], ['Персик', '#ffdcc6'],
  ['Розовый', '#f9cde0'], ['Голубой', '#cce5fa'], ['Кремовый', '#fff0c9']
];
function makeCard(text, color = 0) {
  return { kind: 'text', text, color, second: 4, background: 'solid', duration: 4 };
}
const colorValue = value => typeof value === 'number' ? palette[value][1] : value;
function textColor(first, second) {
  const luminance = hex => {
    const rgb = [1, 3, 5].map(index => parseInt(hex.slice(index, index + 2), 16) / 255);
    const [r, g, b] = rgb.map(channel => channel <= .04045 ? channel / 12.92 : ((channel + .055) / 1.055) ** 2.4);
    return .2126 * r + .7152 * g + .0722 * b;
  };
  const edges = [luminance(first), luminance(second)];
  const black = (Math.min(...edges) + .05) / .05;
  const white = 1.05 / (Math.max(...edges) + .05);
  return { ink: black >= white ? '#000' : '#fff', outline: Math.max(black, white) < 4.5 };
}
const loops = {
  sleepy: 'Сонный кот', tea: 'Пар над чашкой'
};

function loopCanvas(loop, phase) {
  const canvas = sceneCanvas(loop);
  const ctx = canvas.getContext('2d');
  const rect = (color, x, y, w = 1, h = 1) => { ctx.fillStyle = color; ctx.fillRect(x, y, w, h); };
  if (loop === 'sleepy') {
    for (let dot = 0; dot <= phase; dot++) rect('#ffe1a2', 19 + dot * 2, 8 - dot * 2);
  } else if (loop === 'clouds') {
    rect('#ffd2d2', 7 + phase * 2, 3, 10);
    rect('#fbe0d3', 11 + phase * 2, 2, 4);
  } else {
    rect('#67445c', 0, 0, 32, 16);
    rect('#a96f76', 0, 12, 32, 4);
    rect('#f9b19b', 10, 8, 11, 5);
    rect('#e4917f', 21, 9, 3, 3);
    rect('#fff0cb', 9, 13, 14);
    rect('#ffe0d3', 14 + phase % 2, 5 - phase, 3);
    rect('#ffe0d3', 16 - phase % 2, 6 - phase, 2);
  }
  return canvas;
}

function loopPreview(loop) {
  const element = document.createElement('div');
  element.className = 'pixelLoop';
  element.setAttribute('role', 'img');
  element.setAttribute('aria-label', loops[loop]);
  for (let phase = 0; phase < 4; phase++) {
    const frame = loopCanvas(loop, phase);
    frame.setAttribute('aria-hidden', 'true');
    element.append(frame);
  }
  return element;
}

function sceneCanvas(loop) {
  const canvas = document.createElement('canvas');
  canvas.width = 32;
  canvas.height = 16;
  const ctx = canvas.getContext('2d');
  const rect = (color, x, y, w, h) => { ctx.fillStyle = color; ctx.fillRect(x, y, w, h); };
  if (loop === 'sleepy') {
    rect('#2a224b', 0, 0, 32, 16);
    rect('#4b3774', 0, 12, 32, 4);
    rect('#ffe1a2', 23, 2, 4, 5);
    rect('#2a224b', 25, 1, 3, 4);
    for (const [x, y] of [[4,3],[10,2],[16,4],[28,6],[2,8]]) rect('#c5a9ec', x, y, 1, 1);
    rect('#e0b9ec', 9, 8, 10, 5);
    rect('#e0b9ec', 9, 6, 2, 3);
    rect('#e0b9ec', 17, 6, 2, 3);
    rect('#e0b9ec', 18, 11, 5, 1);
    rect('#4b3774', 11, 10, 2, 1);
    rect('#4b3774', 15, 10, 2, 1);
  } else if (loop === 'clouds') {
    ['#544271','#825687','#be7197','#e897aa','#ffc5ae'].forEach((color, i) => rect(color, 0, i * 3, 32, 3));
    rect('#ffe8b5', 20, 5, 6, 6);
    rect('#f7b4c4', 2, 5, 9, 1);
    rect('#f7b4c4', 6, 7, 9, 1);
    [[0,11,4],[5,9,4],[10,12,5],[16,10,4],[24,12,3],[28,9,4]].forEach(([x,y,w]) => {
      rect('#453557', x, y, w, 16 - y);
      rect('#ffd199', x + 1, y + 2, 1, 1);
    });
  }
  return canvas;
}

let stopSavedPreview;
function put565(data,p,rgb) {
  data[p]=(rgb>>11)*255/31;
  data[p+1]=((rgb>>5)&63)*255/63;
  data[p+2]=(rgb&31)*255/31;
  data[p+3]=255;
}

function playSavedPreview(id, stage, localFile) {
  const image = document.createElement('img');
  image.alt = 'Предпросмотр сохранённой анимации';
  stage.replaceChildren(image);
  const controller = new AbortController();
  let url, timer;
  stopSavedPreview = () => {
    controller.abort();
    clearTimeout(timer);
    image.onload = null;
    if (url) URL.revokeObjectURL(url);
  };
  (async () => {
    let file = localFile;
    if (!file) {
      const response = await fetch('/api/media/file?id=' + encodeURIComponent(id), { signal: controller.signal });
      if (!response.ok) throw new Error();
      file = await response.blob();
    }
    const prefix = new DataView(await file.slice(0, 4).arrayBuffer());
    if (prefix.getUint32(0) === 0x44484631) {
      const bytes = new DataView(await file.arrayBuffer());
      const start = 8 + bytes.getUint32(4,true);
      const canvas = document.createElement('canvas');
      canvas.width=320; canvas.height=170;
      const ctx=canvas.getContext('2d'), screen=new Uint16Array(320*170);
      const rgba=ctx.createImageData(320,170);
      let at=start, deadline=performance.now();
      while (!controller.signal.aborted) {
        const size=bytes.getUint32(at,true);
        const [delay,delta,x,y,w,h]=[4,6,8,10,12,14].map(k=>bytes.getUint16(at+k,true));
        if (delay<20 || delta>1 || !w || !h || x+w>320 || y+h>170 ||
            (at===start && (delta || w!==320 || h!==170)) || size>w*h*2+256 || at+16+size>file.size) throw Error();
        at+=16;
        const block=file.slice(at,at+size).stream().pipeThrough(new DecompressionStream('deflate'));
        const words=new Uint16Array(await new Response(block).arrayBuffer());
        if (words.length!==w*h) throw Error();
        if (controller.signal.aborted) return;
        for (let row=0,i=0;row<h;row++) for (let col=0;col<w;col++,i++) {
          const p=(y+row)*320+x+col;
          const rgb=screen[p]=delta ? screen[p]^words[i] : words[i];
          put565(rgba.data,p*4,rgb);
        }
        ctx.putImageData(rgba,0,0,x,y,w,h);
        if (canvas.parentNode!==stage) stage.replaceChildren(canvas);
        at+=size;
        if (at===file.size) at=start;
        deadline=Math.max(deadline,performance.now()-delay)+delay;
        await new Promise(resolve=>{timer=setTimeout(resolve,Math.max(0,deadline-performance.now()))});
      }
      return;
    }
    if (prefix.getUint32(0) === 0x44484231) {
      const parts = ['DHC1'];
      for (let at = 4; at < file.size;) {
        const header = new DataView(await file.slice(at, at + 8).arrayBuffer());
        const packed = header.getUint32(0, true), raw = header.getUint32(4, true);
        const length = packed || raw;
        if (!raw || raw > 65536 || length > raw || at + 8 + length > file.size) throw new Error();
        const block = file.slice(at + 8, at + 8 + length);
        const decoded = packed ? await new Response(block.stream().pipeThrough(new DecompressionStream('deflate'))).blob() : block;
        if (decoded.size !== raw) throw new Error();
        parts.push(decoded);
        at += 8 + length;
      }
      file = new Blob(parts);
    }
    const bytes = new DataView(await file.arrayBuffer());
    if (bytes.getUint32(0) !== 0x44484331) throw new Error();
    let offset = 4, deadline = performance.now();
    function nextFrame() {
      if (controller.signal.aborted) return;
      if (url) URL.revokeObjectURL(url);
      const length = bytes.getUint16(offset, true), delay = bytes.getUint16(offset + 2, true);
      const start = offset + 4;
      if (!length || start + length > bytes.byteLength) return;
      url = URL.createObjectURL(file.slice(start, start + length, 'image/jpeg'));
      offset = start + length === bytes.byteLength ? 4 : start + length;
      image.onload = () => {
        if (length + 8 === bytes.byteLength) return;
        const now = performance.now();
        deadline = Math.max(deadline,now-delay) + delay;
        timer = setTimeout(nextFrame,Math.max(0,deadline-now));
      };
      image.src = url;
    }
    if (!controller.signal.aborted) nextFrame();
  })().catch(() => {
    if (!controller.signal.aborted) stage.textContent = 'Не удалось открыть анимацию';
  });
}

function playPresetPreview(card, stage, localFile) {
  const canvas = document.createElement('canvas');
  canvas.className = 'presetMovie';
  canvas.setAttribute('aria-label', card.name || 'Анимация');
  const controller = new AbortController();
  let timer, paused = false, decoder;
  const toggle = document.createElement('button');
  toggle.type = 'button';
  toggle.textContent = 'Пауза';
  Object.assign(toggle.style, {position:'absolute', right:'4px', bottom:'4px', zIndex:1});
  stage.replaceChildren(canvas, toggle);
  function frame() {
    if (controller.signal.aborted || paused || !decoder) return;
    if (!decoder.decode()) {
      decoder.seek(0);
      if (!decoder.decode()) return;
    }
    timer = setTimeout(frame, 1000 / decoder.frameRate);
  }
  toggle.onclick = () => {
    paused = !paused;
    toggle.textContent = paused ? 'Продолжить' : 'Пауза';
    clearTimeout(timer);
    if (!paused) frame();
  };
  stopSavedPreview = () => { controller.abort(); clearTimeout(timer); decoder = null; };
  (async () => {
    const packed = localFile || (card.mediaType === 'mpeg1' && card.savedMedia);
    let response = localFile;
    if (!response) {
      const path = packed ? '/api/media/file?id=' + encodeURIComponent(card.savedMedia) : card.pinMedia.replace(/\.(mp4|gif)$/i, '.m1v');
      response = await fetch(path, {signal:controller.signal});
      if (!response.ok) throw new Error();
    }
    let bytes = new Uint8Array(await response.arrayBuffer());
    if (packed) bytes=await movieStream(bytes);
    if (controller.signal.aborted) return;
    decoder = new JSMpeg.Decoder.MPEG1Video({videoBufferSize:bytes.length, decodeFirstFrame:false});
    decoder.connect(new JSMpeg.Renderer.Canvas2D({canvas}));
    decoder.write(0, bytes);
    if (!decoder.hasSequenceHeader) throw new Error();
    frame();
  })().catch(() => { if (!controller.signal.aborted) stage.textContent = 'Не удалось открыть клип.'; });
}

function paint(card, stage) {
  if (stopSavedPreview) { stopSavedPreview(); stopSavedPreview = null; }
  const firstColor = colorValue(card.color);
  const secondColor = colorValue(card.second);
  stage.style.background = card.background === 'gradient'
    ? 'linear-gradient(135deg,' + firstColor + ',' + secondColor + ')' : firstColor;
  const contrast = textColor(firstColor, card.background === 'gradient' ? secondColor : firstColor);
  stage.style.color = card.ink || contrast.ink;
  stage.style.textShadow = card.kind === 'text' && !card.ink && contrast.outline
    ? (contrast.ink === '#000' ? '#fff' : '#000') + ' 0 0 3px' : '';
  stage.textContent = card.text || 'Пустая карточка';
  if (card.kind === 'text') {
    const text = document.createElement('span');
    text.className = 'stageText';
    text.textContent = card.text || 'Пустая карточка';
    text.dataset.motion = card.motion || 'right';
    text.style.setProperty('--text-size', (card.size || 52) + 'px');
    text.style.setProperty('--period', (card.speed || 16) + 's');
    if (['left','right'].includes(text.dataset.motion)) text.style.animationDelay = -(card.speed || 16)/2 + 's';
    stage.replaceChildren(text);
    return;
  }
  stage.style.background = '#29203c';
  stage.style.color = '#fff0e8';
  if (card.file && card.mediaType === 'mpeg1') return playPresetPreview(card,stage,card.file);
  if (card.kind === 'animation' && card.pinMedia && !card.url && /\.(mp4|gif)$/i.test(card.pinMedia) && location.protocol !== 'file:') {
    playPresetPreview(card, stage);
    return;
  }
  if (card.kind === 'animation' && card.savedMedia && !card.url && !card.pinMedia && !card.mediaData && !card.loop) {
    if (card.mediaType === 'mpeg1') playPresetPreview(card, stage);
    else playSavedPreview(card.savedMedia, stage);
    return;
  }
  if (card.url || card.pinMedia || card.mediaData || card.savedMedia || card.legacy?.jpeg) {
    const element = document.createElement(card.video ? 'video' : 'img');
    if (card.video) {
      element.playsInline = element.muted = element.loop = element.autoplay = true;
      element.controls = true;
      if (card.poster) element.poster = card.poster;
    } else element.alt = card.name;
    element.addEventListener('error', () => {
      if (stage.contains(element)) stage.textContent = 'Не удалось открыть файл';
    });
    element.src = card.url || card.pinMedia || card.mediaData ||
      (card.legacy?.jpeg ? 'data:image/jpeg;base64,' + card.legacy.jpeg : '') ||
      '/api/media/preview?id=' + encodeURIComponent(card.savedMedia);
    stage.replaceChildren(element);
  } else if (card.loop) {
    stage.replaceChildren(loopPreview(card.loop));
  } else stage.textContent = 'Файл не выбран';
}
let previewRun = 0;
// Accept only the single opaque VP8 image produced by our sRGB canvas.
// Some browsers include an ICC profile in a VP8X container. The TFT needs
// just the VP8 payload. Rebuild the RIFF length, preserving chunk padding.
function screenWebp(bytes) {
  const view=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength);
  const tag=at=>String.fromCharCode(...bytes.subarray(at,at+4));
  if(bytes.length<30 || tag(0)!=='RIFF' || tag(8)!=='WEBP' ||
      view.getUint32(4,true)!==bytes.length-8) return null;
  for(let at=12;at+8<=bytes.length;){
    const type=tag(at), length=view.getUint32(at+4,true);
    const end=at+8+length+(length&1);
    if(end>bytes.length)return null;
    if(type==='VP8 '){
      if(end!==bytes.length || length<10 || end-at+12>32000 ||
          (view.getUint16(at+14,true)&16383)!==320 || (view.getUint16(at+16,true)&16383)!==170)return null;
      const out=new Uint8Array(12+end-at);
      out.set(bytes.subarray(0,12));
      out.set(bytes.subarray(at,end),12);
      new DataView(out.buffer).setUint32(4,out.length-8,true);
      return out;
    }
    if(type!=='ICCP' && !(type==='VP8X' && length===10 && !(bytes[at+8]&~32)))return null;
    at=end;
  }
  return null;
}

// Load the local WebAssembly encoder only if canvas cannot export WebP.
// Drop the instance after editing so the phone can reclaim its linear memory.
let webpCodec, webpExpiry;
async function encodeWebp(canvas,rgba,quality) {
  if(!webpCodec){
    const blob=await new Promise(resolve=>canvas.toBlob(resolve,'image/webp',quality/100));
    if(blob?.type==='image/webp') return screenWebp(new Uint8Array(await blob.arrayBuffer()));
  }
  if(typeof WebAssembly==='undefined')return null;
  const mod=await import('/webp_enc.js');
  if(!webpCodec)webpCodec=mod.default().catch(error=>{webpCodec=null;throw error});
  clearTimeout(webpExpiry);
  webpExpiry=setTimeout(()=>{webpCodec=null},30000);
  const encoder=await webpCodec;
  const bytes=encoder.encode(rgba,320,170,{...mod.defaultOptions,quality});
  return bytes && screenWebp(bytes);
}

async function paintEncoded(file, target, run) {
  const format = await file.slice(0,4).text();
  if (run !== previewRun) return;
  if (format==='RIFF') {
    const url=URL.createObjectURL(file.slice(0,file.size,'image/webp'));
    try {
      const img=new Image();
      await waitForMedia(img,'load',()=>{img.src=url});
      if(run!==previewRun)return;
      const canvas=document.createElement('canvas');
      canvas.width=320;canvas.height=170;
      // CPU decode avoids the GPU YUV conversion rounding colours differently from the TFT.
      canvas.getContext('2d',{willReadFrequently:true}).drawImage(img,0,0);
      target.replaceChildren(canvas);
    } finally { URL.revokeObjectURL(url); }
    return;
  }
  if (format === 'DHM1' || format === 'DHM2') return playPresetPreview({},target,file);
  if (format === 'DHC1' || format === 'DHB1' || format === 'DHF1') return playSavedPreview('',target,file);
  if (!['DHR1','DHZ1','DHZ2','DHP1'].includes(format)) throw new Error('Формат предпросмотра недоступен.');
  let pixels;
  if (format !== 'DHR1') {
    const length = new DataView(await file.slice(4,8).arrayBuffer()).getUint32(0,true);
    pixels = await new Response(file.slice(8,8+length).stream().pipeThrough(new DecompressionStream('deflate'))).arrayBuffer();
    if (format==='DHP1') pixels=predictPhoto(new Uint16Array(320*170),new Uint8Array(pixels)).buffer;
  } else pixels = await file.slice(4,4+320*170*2).arrayBuffer();
  if (run !== previewRun) return;
  const canvas = document.createElement('canvas');
  canvas.width = 320; canvas.height = 170;
  const ctx = canvas.getContext('2d'), rgba = ctx.createImageData(320,170);
  const words = new DataView(pixels);
  for (let i=0;i<320*170;i++) {
    const rgb = words.getUint16(i*2,true);
    put565(rgba.data,i*4,rgb);
  }
  ctx.putImageData(rgba,0,0);
  target.replaceChildren(canvas);
}
const pinterestTemplates = [
  {
    "source": "https://ru.pinterest.com/pin/769411917642711333/",
    "kind": "image",
    "video": false,
    "pinMedia": "media/pin-769411917642711333.jpg",
    "name": "Розовый бант"
  },
  {
    "source": "https://ru.pinterest.com/pin/1000713979717528664/",
    "kind": "image",
    "video": false,
    "pinMedia": "media/pin-1000713979717528664.jpg",
    "name": "Wallpaper for laptop pink"
  },
  {
    "source": "https://ru.pinterest.com/pin/489836896988530269/",
    "kind": "animation", "video": true,
    "poster": "media/pin-489836896988530269.jpg",
    "pinMedia": "media/pin-489836896988530269.mp4",
    "name": "Sailor Moon lo-fi"
  },
  {
    "source": "https://ru.pinterest.com/pin/852869248191729783/",
    "kind": "animation", "video": true,
    "poster": "media/pin-852869248191729783.jpg",
    "pinMedia": "media/pin-852869248191729783.mp4",
    "name": "Pink × butterfly"
  },
  {
    "source": "https://ru.pinterest.com/pin/1136173812271717257/",
    "kind": "animation",
    "video": false,
    "pinMedia": "media/pin-1136173812271717257.gif",
    "name": "Fly Me to the Moon",
    "poster": "media/pin-1136173812271717257.jpg"
  },
  {
    "source": "https://ru.pinterest.com/pin/1003739835729474024/",
    "kind": "animation",
    "mediaType": "gif",
    "video": true,
    "pinMedia": "media/pin-1003739835729474024.mp4",
    "name": "I Love You TV",
    "poster": "media/pin-1003739835729474024.jpg"
  },
  {
    "source": "https://ru.pinterest.com/pin/454511787391944150/",
    "kind": "animation",
    "video": false,
    "pinMedia": "media/pin-454511787391944150.gif",
    "name": "Кот на пиксельной кухне",
    "poster": "media/pin-454511787391944150.jpg"
  },
  {
    "source": "https://ru.pinterest.com/pin/859202435182616806/",
    "kind": "animation", "video": true,
    "poster": "media/pin-859202435182616806.jpg",
    "pinMedia": "media/pin-859202435182616806.mp4",
    "name": "Фиолетовый фон"
  },
  {
    "source": "https://ru.pinterest.com/pin/741264419941128900/",
    "kind": "image",
    "video": false,
    "pinMedia": "media/pin-741264419941128900.jpg",
    "name": "Розовые облака над городом"
  }
];
function paintCardText(context, card, phase, motion, strip = false, backgroundOnly = false) {
  context.save();
  const first = colorValue(card.color);
  const second = card.background === 'gradient' ? colorValue(card.second) : first;
  const contrast = textColor(first, second);
  if (first === second) {
    context.fillStyle = first;
  } else {
    const gradient = context.createLinearGradient(37.5, -37.5, 282.5, 207.5);
    gradient.addColorStop(0, first);
    gradient.addColorStop(1, second);
    context.fillStyle = gradient;
  }
  if (!strip) context.fillRect(0, 0, 320, 170);
  if (backgroundOnly) { context.restore(); return; }
  const text = card.text || 'Пустая карточка';
  let size = Math.max(12, Math.min(96, Number(card.size) || 52));
  let lines;
  do {
    context.font = '800 ' + size + 'px system-ui, sans-serif';
    lines = text.split('\n').flatMap(line => {
      const wrapped = [''];
      for (const character of line) {
        const last = wrapped.length - 1;
        if (wrapped[last] && context.measureText(wrapped[last] + character).width > 304) {
          wrapped.push(character);
        } else wrapped[last] += character;
      }
      return wrapped;
    });
    if (lines.length * size * 1.05 <= 154 || size <= 12) break;
    size -= 2;
  } while (true);
  context.fillStyle = card.ink || contrast.ink;
  if (!card.ink && contrast.outline) {
    context.shadowColor = contrast.ink === '#000' ? '#fff' : '#000';
    context.shadowBlur = 3;
  }
  context.textAlign = 'center';
  context.textBaseline = 'middle';
  const lineHeight = size * 1.05;
  if (motion === 'left' || motion === 'right') {
    const width = context.measureText(text).width;
    const step = motion === 'left' ? phase : 1 - phase;
    context.textAlign = 'left';
    context.fillText(text, strip ? 4 : 320 - (320 + width) * step, 85);
    if (strip) {
      context.restore();
      return Math.ceil(width) + 8;
    }
  } else {
    if (motion === 'pulse') {
      const scale = 0.95 - 0.05 * Math.cos(phase * 2 * Math.PI);
      context.translate(160, 85);
      context.scale(scale, scale);
      context.translate(-160, -85);
    }
    if (motion === 'fade') context.globalAlpha = 0.2 + 0.8 * Math.min(1, phase / 0.35, (1 - phase) / 0.3);
    lines.forEach((line, index) => context.fillText(line, 160, 85 + (index - (lines.length - 1) / 2) * lineHeight, 304));
  }
  context.restore();
}

const MaxCardBytes = 3000000;
const MaxCardFrames = 900;
const videoLimit = card => card.kind === 'animation' && !card.video && !card.loop ? 5000000 : MaxCardBytes;
const encodedFiles = new WeakMap();
const videoStats = new WeakMap();

// DHM1 contains a full JPEG + MPEG. DHM2 has a 160x85 JPEG, then
// the decoded MPEG length (zero for raw) and one raw or zlib stream.
async function movieStream(bytes) {
  const invalid=()=>{throw new Error('Нужна карточка DHM1 или DHM2 с видео MPEG-1 320×170 до 3 МБ.')};
  if (bytes.length<24 || bytes.length>MaxCardBytes) invalid();
  const header=new DataView(bytes.buffer,bytes.byteOffset,bytes.length);
  const magic=header.getUint32(0),thumb=header.getUint32(4,true);
  let start=8+thumb;
  if (![0x44484d31,0x44484d32].includes(magic) || thumb<4 || thumb>32000 ||
      start+12>bytes.length || header.getUint16(8)!==0xffd8) invalid();
  let size=0;
  if (magic===0x44484d32) {
    size=header.getUint32(start,true);
    start+=4;
  }
  if (!size) return bytes.subarray(start);
  if (size>MaxCardBytes || size<=bytes.length-start) invalid();
  if (typeof DecompressionStream!=='function') throw Error('Браузер не поддерживает распаковку этого видео.');
  const reader=new Blob([bytes.subarray(start)]).stream().pipeThrough(new DecompressionStream('deflate')).getReader();
  const result=new Uint8Array(size);
  let offset=0;
  for (;;) {
    const {done,value}=await reader.read();
    if (done) break;
    if (offset+value.length>size) {await reader.cancel();invalid()}
    result.set(value,offset);
    offset+=value.length;
  }
  if (offset!==size) invalid();
  return result;
}

async function checkMovie(file) {
  const invalid = () => { throw new Error('Нужна карточка с видео MPEG-1 320×170 до 3 МБ.'); };
  if (file.size < 24 || file.size > MaxCardBytes) invalid();
  const bytes=await movieStream(new Uint8Array(await file.arrayBuffer()));
  const data=new DataView(bytes.buffer,bytes.byteOffset,bytes.length);
  if (bytes.length<12 || data.getUint32(0)!==0x1b3 ||
      (data.getUint32(4)>>>8)!==((320<<12)|170)) invalid();
  const fps = JSMpeg.Decoder.MPEG1Video.PICTURE_RATE[data.getUint8(7)&15];
  let frames=0;
  for (let i=0;i+8<=bytes.length;i++) {
    const code=data.getUint32(i);
    if (code===0x1b3 && (data.getUint32(i+4)>>>8)!==((320<<12)|170)) invalid();
    if (code!==0x100) continue;
    if (![1,2].includes((data.getUint8(i+5)>>3)&7)) invalid();
    frames++;
  }
  if (!frames || !fps || frames>MaxCardFrames || frames/fps>30.05) invalid();
  videoStats.set(file,{mpeg:true,frames,fps,ms:frames*1000/fps});
}

function mediaSource(card) {
  const source = card.url || card.pinMedia || card.mediaData;
  if (!source) throw new Error('Для карточки нужен файл.');
  return source;
}

function waitForMedia(element, event, start) {
  return new Promise((resolve, reject) => {
    const finish = error => {
      clearTimeout(timeout);
      element.removeEventListener(event, success);
      element.removeEventListener('error', failed);
      if (error) reject(error);
      else resolve();
    };
    const success = () => finish();
    const failed = () => finish(new Error('Не удалось прочитать ' + (event === 'seeked' ? 'кадр видео' : 'медиафайл') + '.', {cause:'media_read'}));
    const timeout = setTimeout(failed, 15000);
    element.addEventListener(event, success);
    element.addEventListener('error', failed);
    start();
  });
}

// Group complete frames so the ESP can inflate one bounded block at a time.
async function packAnimation(parts) {
  const blocks = ['DHB1'];
  let group = [], size = 0;
  async function flush(first = false) {
    const raw = new Blob(group);
    const packed = first ? raw : await new Response(raw.stream()
      .pipeThrough(new CompressionStream('deflate'))).blob();
    const header = new DataView(new ArrayBuffer(8));
    const smaller = packed.size < raw.size;
    header.setUint32(0, smaller ? packed.size : 0, true);
    header.setUint32(4, raw.size, true);
    blocks.push(header, smaller ? packed : raw);
    group = [];
    size = 0;
  }
  for (let i = 1; i < parts.length; i += 2) {
    const length = 4 + parts[i + 1].length;
    if (size + length > 65536) await flush();
    group.push(parts[i], parts[i + 1]);
    size += length;
    if (i === 1) await flush(true);
  }
  if (size) await flush();
  return new Blob(blocks, {type: 'application/octet-stream'});
}

// DHP1 uses the median edge predictor in each RGB565 channel. Colours tend
// to change together, so encode only the red/blue deviation from green.
function predictPhoto(words,packed) {
  const n=320*170;
  function predict(l,u,d) {
    return Math.max(Math.min(l,u),Math.min(Math.max(l,u),l+u-d));
  }
  const decode=!!packed;
  if (!decode) packed=new Uint8Array(n*3);
  if (packed.length!==3*n) throw Error('Неверный размер фотографии.');
  for (let i=0;i<n;i++) {
    const l=i%320 ? words[i-1] : 0, u=i>=320 ? words[i-320] : 0;
    const d=i>=320 && i%320 ? words[i-321] : 0;
    const red=predict(l>>11,u>>11,d>>11);
    const green=predict((l>>5)&63,(u>>5)&63,(d>>5)&63);
    const blue=predict(l&31,u&31,d&31);
    const g=decode ? (packed[i]+green)&63 : (words[i]>>5)&63;
    const shift=Math.trunc((g-green)/2);
    if (decode) {
      words[i]=((red+shift+packed[n+i])&31)<<11 | g<<5 | ((blue+shift+packed[2*n+i])&31);
    } else {
      packed[i]=(g-green)&63;
      packed[n+i]=((words[i]>>11)-red-shift)&31;
      packed[2*n+i]=((words[i]&31)-blue-shift)&31;
    }
  }
  return decode ? words : packed;
}

function rgb565(rgba) {
  const words = new Uint16Array(320 * 170);
  for (let i=0,p=0;i<words.length;i++,p+=4)
    words[i] = (rgba[p]>>3)<<11 | (rgba[p+1]>>2)<<5 | rgba[p+2]>>3;
  return words;
}

const deflate = pixels => new Response(new Blob([pixels]).stream()
  .pipeThrough(new CompressionStream('deflate'))).blob();

// DHF1 encodes display pixels. Keep the cheaper of a literal and an XOR rectangle.
class GifRectangles {
  constructor(thumb) {
    this.parts = ['DHF1', new Uint32Array([thumb.length]), thumb];
    this.size = 8 + thumb.length;
  }
  async add(pixels, ms) {
    const prev = this.previous;
    let left=0, right=319, top=0, bottom=169;
    if (prev) {
      left=320; right=-1; top=170; bottom=-1;
      for (let i=0;i<pixels.length;i++) if (pixels[i]!==prev[i]) {
        const x=i%320, y=(i/320)|0;
        left=Math.min(left,x); right=Math.max(right,x);
        top=Math.min(top,y); bottom=y;
      }
      if (right<0) {
        if (this.last[2]+ms<=65535) { this.last[2]+=ms; return; }
        left=right=top=bottom=0;
      }
    }
    const w=right-left+1,h=bottom-top+1;
    let type=0, payload;
    if (prev) {
      const rect=new Uint16Array(w*h), diff=new Uint16Array(w*h);
      for (let y=top,i=0;y<=bottom;y++) for (let x=left;x<=right;x++,i++) {
        const offset=y*320+x;
        rect[i]=pixels[offset];
        diff[i]=pixels[offset]^prev[offset];
      }
      payload=await deflate(diff);
      const literal=await deflate(rect);
      if (literal.size<payload.size) payload=literal;
      else type=1;
    } else payload=await deflate(pixels);
    this.last=new Uint16Array([payload.size&65535,payload.size>>>16,ms,type,left,top,w,h]);
    this.parts.push(this.last,payload);
    this.size+=16+payload.size;
    this.previous=pixels;
  }
}

// Check a rotating grid of display pixels after the encoder has decoded
// the frame. Use the same integer YCbCr conversion and bit depth as the TFT.
function displayError(rgba,decoder,frame) {
  let error=0,n=0;
  for (let y=(frame>>2)&3;y<170;y+=4) {
    for (let x=frame&3;x<320;x+=4) {
      const i=y*320+x,c=(y>>1)*160+(x>>1);
      const cb=decoder.forwardCb[c]-128,cr=decoder.forwardCr[c]-128;
      const l=298*(decoder.forwardY[i]-16)+128;
      const r=(Math.min(255,Math.max(0,(l+409*cr)>>8))&248)-(rgba[4*i]&248);
      const g=(Math.min(255,Math.max(0,(l-100*cb-208*cr)>>8))&252)-(rgba[4*i+1]&252);
      const b=(Math.min(255,Math.max(0,(l+516*cb)>>8))&248)-(rgba[4*i+2]&248);
      error+=r*r+g*g+b*b;
      n++;
    }
  }
  return error/(3*n);
}

class VideoRate {
  constructor(mode,limit,frames) {
    this.mode=mode;
    this.q=this.base=({original:1,quality:1,balanced:3,compact:6})[mode]||3;
    this.limit=limit;
    this.frames=frames;
    this.error=0;
    this.pressure=0;
  }
  update(rgba,decoder,i,used) {
    if (this.mode==='original') return;
    this.error+=displayError(rgba,decoder,i);
    if ((i+1)%15) return;
    const rms=Math.sqrt(this.error/15);
    this.error=0;
    const pace=used/this.limit-(i+1)/this.frames;
    if (pace>.035) this.pressure=Math.min(16-this.base,this.pressure+1);
    else if (pace<-.025 && this.pressure) this.pressure--;
    // Half-second windows avoid changing quality on every single frame.
    // Increase detail for difficult scenes only when there's space to spare.
    let step=0;
    if (this.mode==='balanced') {
      if (rms<3.5) step=1;
      else if (rms>6.5 && pace<-.08) step=-1;
    } else if (this.mode==='compact') {
      if (rms<4.2) step=1;
      else if (rms>8 && pace<-.08) step=-1;
    }
    this.q=this.base+(this.pressure || step);
  }
}

async function videoCard(thumb,chunks,pack,limit) {
  const stream=new Blob(chunks);
  const compressed=pack ? await deflate(stream) : null;
  const payload=compressed && compressed.size<stream.size ? compressed : stream;
  const header=new DataView(new ArrayBuffer(4)), length=new DataView(new ArrayBuffer(4));
  header.setUint32(0,thumb.length,true);
  length.setUint32(0,payload===stream ? 0 : stream.size,true);
  const result=new Blob(['DHM2',header,thumb,length,payload],{type:'application/octet-stream'});
  if (result.size>limit) throw Error('Видео не помещается. Выберите более сильное сжатие или сократите ролик.');
  return result;
}

async function encodeScreenCard(card, budget = videoLimit(card), progress) {
  const canvas = document.createElement('canvas');
  canvas.width = 320;
  canvas.height = 170;
  // Read back every resized frame. Keep the same rasterizer from the first
  // frame so switching quality cannot change lossless pixels or their file ID.
  const context = canvas.getContext('2d', {willReadFrequently:true});
  if (card.file && card.packed) {
    await checkMovie(card.file);
    return card.file;
  }
  const parts = [new Uint8Array([68, 72, 67, 49])];
  let total = 4;
  let frames = 0;
  let previousFrame;
  let previousHeader;
  const pack = typeof CompressionStream === 'function' &&
    typeof DecompressionStream === 'function' && (card.kind === 'animation' || card.video ||
    card.loop || (card.kind === 'text' && card.motion !== 'none'));
  const frameBudget = pack ? Math.min(MaxCardBytes * 4, Math.max(budget * 4, MaxCardBytes)) : budget;

  function encodeJpeg(qualities, limit = 32000, source = canvas) {
    for (const quality of qualities) {
      const data = source.toDataURL('image/jpeg', quality);
      const jpeg = data.startsWith('data:image/jpeg;') ? data.split(',')[1] : '';
      if (!jpeg || jpeg.length > 4 * Math.ceil(limit / 3)) continue;
      const bytes = Uint8Array.from(atob(jpeg), char => char.charCodeAt(0));
      if (bytes.length <= limit) return bytes;
    }
    throw new Error('Кадр не помещается. Нужен более короткий клип.');
  }

  const mode = card.videoMode || 'balanced';
  const profile = {
    quality:  { levels:[.76,.85,.91,.95], rms:6, local:20 },
    balanced: { levels:[.54,.64,.73,.82], rms:9, local:28 },
    compact:  { levels:[.34,.45,.55,.65], rms:13, local:36 }
  }[mode];
  async function chooseJpeg(rgba, limit, allowFallback) {
    let best;
    for (const level of profile.levels) {
      const candidate = encodeJpeg([level], Infinity);
      if (candidate.length > limit) break;
      if (closeEnough(rgba, await decodedPixels(candidate), profile.rms, profile.local)) {
        if (card.kind!=='image') return candidate;
        // Refine stills between presets, with the same per-block error ceiling.
        let smallest=candidate;
        for (let q=level-.03;q>=level-.10;q-=.03) {
          const test=encodeJpeg([q],Infinity);
          if (!closeEnough(rgba,await decodedPixels(test),profile.rms,profile.local)) break;
          if (test.length<smallest.length) smallest=test;
        }
        return smallest;
      }
      best = candidate;
    }
    return allowFallback ? best : null;
  }

  // Compare the pixels Safari actually decodes, including JPEG chroma subsampling.
  const comparison = document.createElement('canvas');
  comparison.width = canvas.width;
  comparison.height = canvas.height;
  const reader = comparison.getContext('2d', { willReadFrequently: true });
  async function decodedPixels(bytes,type='image/jpeg') {
    const url = URL.createObjectURL(new Blob([bytes], {type}));
    try {
      const image = new Image();
      await waitForMedia(image, 'load', () => { image.src = url; });
      reader.drawImage(image, 0, 0);
      return reader.getImageData(0, 0, canvas.width, canvas.height).data;
    } finally { URL.revokeObjectURL(url); }
  }
  function closeEnough(first, second, rms, localRms) {
    let sum = 0;
    for (let y = 0; y < canvas.height; y += 8) {
      for (let x = 0; x < canvas.width; x += 8) {
        let block = 0;
        const bottom = Math.min(y + 8, canvas.height);
        for (let row = y; row < bottom; row++) {
          let i = (row * canvas.width + x) * 4;
          for (let col = 0; col < 8; col++, i += 4) {
            const r = first[i] - second[i], g = first[i+1] - second[i+1], b = first[i+2] - second[i+2];
            block += r*r + 2*g*g + b*b;
          }
        }
        if (block > (bottom-y) * 8 * 4 * localRms * localRms) return false;
        sum += block;
      }
    }
    return sum <= canvas.width * canvas.height * 4 * rms * rms;
  }
  async function addFrame(delay, expectedFrames, qualities = [0.95, 0.91, 0.86, 0.80, 0.72, 0.62, 0.52]) {
    if (++frames > MaxCardFrames) throw new Error('Анимация содержит больше 900 кадров.');
    const remaining = Math.max(1, (expectedFrames || frames) - frames + 1);
    const limit = Math.min(32000, Math.floor((frameBudget - total) / remaining) - 4);
    appendFrame(encodeJpeg(qualities, limit),delay);
  }
  function appendFrame(bytes, delay) {
    const duration = Math.max(20, Math.min(65535, Math.round(delay)));
    if (previousFrame?.length === bytes.length && bytes.every((value, i) => value === previousFrame[i])) {
      const combined = (previousHeader[2] | previousHeader[3] << 8) + duration;
      if (combined <= 65535) {
        previousHeader[2] = combined & 255;
        previousHeader[3] = combined >> 8;
        return;
      }
    }
    if (total + 4 + bytes.length > frameBudget) {
      throw new Error('Анимация не помещается в память заколки. Нужен более короткий файл.');
    }
    previousHeader = new Uint8Array([bytes.length & 255, bytes.length >> 8, duration & 255, duration >> 8]);
    previousFrame = bytes;
    parts.push(previousHeader, bytes);
    total += 4 + bytes.length;
  }

  async function chooseWebp(rgba) {
    const floor={quality:70,balanced:43,compact:20}[mode];
    let low=floor,high=97,best;
    // Use the same frame and 8x8 tile tolerances as JPEG. Search only
    // opaque photos. Exact RGB565, GIF and video never take this path.
    for(let i=0;i<7 && low<=high;i++){
      if(card.abort?.())throw Error("Отменено");
      const q=i===0 ? floor : Math.floor((low+high)/2);
      const bytes=await encodeWebp(canvas,rgba,q);
      if(!bytes)break;
      if(closeEnough(rgba,await decodedPixels(bytes,'image/webp'),profile.rms,profile.local)){
        if(!best || bytes.length<best.length)best=bytes;
        high=q-1;
      }else low=q+1;
    }
    return best;
  }

  async function stillCard() {
    const rgba = context.getImageData(0, 0, 320, 170).data;
    const pixels = rgb565(rgba);
    let result;
    const offer=blob=>{
      if (blob.size<=budget && (!result || blob.size<result.size)) result=blob;
    };
    if (card.kind==='image' && profile) {
      const jpeg=await chooseJpeg(rgba,Math.min(32000,budget-8),mode==='compact');
      if (jpeg) offer(new Blob(['DHC1',new Uint16Array([jpeg.length,100]),jpeg],{type:'application/octet-stream'}));
      try {
        const bytes=await chooseWebp(rgba);
        if(bytes)offer(new Blob([bytes],{type:'image/webp'}));
      } catch(error) {
        // The local codec is optional. JPEG and RGB565 also work offline.
        if(card.abort?.())throw error;
      }
    }
    if (typeof CompressionStream==='function' && typeof DecompressionStream==='function') {
      const small=document.createElement('canvas');
      small.width=160;small.height=85;
      small.getContext('2d').drawImage(canvas,0,0,160,85);
      const thumb=encodeJpeg([.55,.4,.25],32000,small);
      const raw=await deflate(pixels);
      const predicted=await deflate(predictPhoto(pixels));
      const compressed=predicted.size<raw.size ? predicted : raw;
      if (compressed.size<pixels.byteLength) {
        offer(new Blob([compressed===raw?'DHZ2':'DHP1',new Uint32Array([compressed.size]),compressed,thumb],
          {type:'application/octet-stream'}));
      }
    }
    if (!result && pixels.byteLength+4<budget) {
      const preview=encodeJpeg([.65,.45,.25,.13]);
      offer(new Blob(['DHR1',pixels,preview],{type:'application/octet-stream'}));
    }
    if (!result) throw Error('Для фото не хватает места. Выберите более сильное сжатие или освободите память.');
    return result;
  }

  function paintMedia(source, width, height, smoothing = true) {
    const scale = Math.max(320 / width, 170 / height);
    context.fillStyle = '#29203c';
    context.fillRect(0, 0, 320, 170);
    context.imageSmoothingEnabled = smoothing;
    context.imageSmoothingQuality = 'high';
    context.drawImage(source, (320 - width * scale) / 2, (170 - height * scale) / 2,
      width * scale, height * scale);
  }

  if (card.kind === 'text') {
    const motion = card.motion || 'right';
    if (motion === 'none') {
      paintCardText(context, card, 0, motion);
      return stillCard();
    }
    const period = Math.max(1, Math.min(30, Number(card.speed) || 16)) * 1000;
    if (pack && (motion === 'left' || motion === 'right')) {
      const strip = document.createElement('canvas');
      const sc = strip.getContext('2d');
      const width = paintCardText(sc, card, 0, motion, true);
      if (width <= 4096) {
        strip.width = width;
        strip.height = 170;
        paintCardText(sc, card, 0, motion, true);
        const rgba = sc.getImageData(0, 0, width, 170).data;
        const packed = await new Response(new Blob([rgba]).stream()
          .pipeThrough(new CompressionStream('deflate'))).blob();
        paintCardText(context, card, 0, motion, false, true);
        // Sample the diagonal background along the top and right edge.
        const bg = context.getImageData(0, 0, 320, 170).data;
        const colors = new Uint8Array(489 * 3);
        for (let i = 0; i < 489; i++) {
          const x = Math.min(i, 319), y = i - x, at = (320 * y + x) * 4;
          colors.set(bg.subarray(at, at + 3), i * 3);
        }
        paintCardText(context, card, 0.5, motion);
        const preview = encodeJpeg([0.65, 0.45, 0.25]);
        const header = new DataView(new ArrayBuffer(16));
        [width, Math.round(period), motion === 'left' ? 0 : 1, packed.size].forEach((v,i) => header.setUint32(i*4,v,true));
        const media = new Blob(['DHT1',header,colors,packed,preview], {type:'application/octet-stream'});
        if (media.size <= budget) return media;
      }
    }
    const count = Math.ceil(period / 40);
    for (let frame = 0; frame < count; frame++) {
      paintCardText(context, card, frame / count, motion);
      await addFrame(period / count, count);
    }
  } else if (card.loop) {
    for (let phase = 0; phase < 4; phase++) {
      const frame = loopCanvas(card.loop, phase);
      paintMedia(frame, frame.width, frame.height, false);
      await addFrame(400);
    }
  } else if (card.video) {
    const video = document.createElement('video');
    video.muted = true;
    video.playsInline = true;
    video.preload = 'auto';
    let localVideo;
    try {
      if (card.file) {
        localVideo = URL.createObjectURL(card.file);
      } else if (card.pinMedia) {
        const response = await fetch(card.pinMedia);
        if (!response.ok) throw new Error('Видео не загрузилось.');
        localVideo = URL.createObjectURL(await response.blob());
      }
      await waitForMedia(video, 'loadeddata', () => { video.src = localVideo || mediaSource(card); video.load(); });
      async function seek(time) {
        if (!video.seeking && video.readyState >= 2 && Math.abs(video.currentTime - time) < 0.0001) return;
        await waitForMedia(video, 'seeked', () => { video.currentTime = time; });
      }
      if (!Number.isFinite(video.duration) || video.duration <= 0 || video.duration > 30) {
        throw new Error('Максимальная длина видео — 30 секунд.');
      }
      // Playback always starts at frame zero. A loop needs just one keyframe.
      const target = Math.max(1,Math.min(MaxCardFrames, Math.round(video.duration*30)));
      const limit = Math.min(MaxCardBytes,budget);
      const encoder = new HairClipMpeg(MaxCardFrames,mode==='quality');
      const rate = new VideoRate(mode,limit,target);
      let used = 4, thumb;
      const chunks = [];
      for (let i=0;i<target;i++) {
        if (card.abort?.()) throw new Error('Отменено');
        await seek((i+.5)*video.duration/target);
        paintMedia(video,video.videoWidth,video.videoHeight);
        if (!i) {
          const small=document.createElement('canvas');
          small.width=160;small.height=85;
          small.getContext('2d').drawImage(canvas,0,0,160,85);
          thumb=encodeJpeg([.55,.4,.25],32000,small);
        }
        const rgba=context.getImageData(0,0,320,170).data;
        const bytes=encoder.frame(rgba,i,rate.q);
        used+=bytes.length;
        if (used>MaxCardBytes) throw new Error('Видео не помещается. Выберите более сильное сжатие или сократите ролик.');
        chunks.push(bytes);
        rate.update(rgba,encoder.decoder,i,used+12+thumb.length);
        if (progress && i%8===0) progress(Math.round(98*(i+1)/target));
      }
      chunks.push(new Uint8Array([0,0,1,183]));
      const movie=await videoCard(thumb,chunks,pack,limit);
      videoStats.set(movie,{mpeg:true,frames:target,ms:target*1000/30,fps:30});
      return movie;
    } finally {
      video.removeAttribute('src');
      video.load();
      if (localVideo) URL.revokeObjectURL(localVideo);
    }
  } else if (card.kind === 'animation') {
    const file = card.file || await fetch(mediaSource(card)).then(response => {
      if (!response.ok) throw new Error('GIF не загрузился.');
      return response.blob();
    });
    if (file.size > 12000000) throw new Error('GIF больше 12 МБ.');
    const pixels = document.createElement('canvas');
    const data = new Uint8Array(await file.arrayBuffer());
    let count = 0;
    for (const frame of decodeGif(data, true)) {
      if (++count > MaxCardFrames) throw new Error('Анимация содержит больше 900 кадров.');
    }
    if (!count) throw new Error('В файле нет кадров.');
    if (!pack && mode==='original') throw new Error('Для GIF без потерь нужен браузер с поддержкой сжатия Deflate.');
    let rectangles, jpeg = mode!=='original', index=0;
    for (const frame of decodeGif(data)) {
      if (card.abort?.()) throw new Error('Отменено');
      if (!index) {
        pixels.width = frame.width;
        pixels.height = frame.height;
      }
      pixels.getContext('2d',{willReadFrequently:true}).putImageData(new ImageData(frame.pixels, frame.width, frame.height), 0, 0);
      paintMedia(pixels, frame.width, frame.height);
      if (!index && pack) rectangles = new GifRectangles(encodeJpeg([.50,.35,.2]));
      const rgba=context.getImageData(0,0,320,170).data;
      const words=rectangles && rgb565(rgba);
      const bytes=jpeg && await chooseJpeg(rgba,32000,true);
      if (!bytes) jpeg=false;
      // GIF delays are in hundredths of a second and may exceed a uint16 in ms.
      let remaining=frame.delay;
      while (remaining>0) {
        const duration=remaining>65535 ? 65510 : remaining;
        if (++frames>MaxCardFrames) throw new Error('Анимация содержит больше 900 кадров.');
        if (rectangles) {
          await rectangles.add(words,duration);
          if (rectangles.size>budget) rectangles=null;
        }
        if (jpeg && total+4+bytes.length<=frameBudget) appendFrame(bytes,duration);
        else jpeg=false;
        if (!rectangles && !jpeg) throw new Error('GIF не помещается. Выберите более сильное сжатие или сократите анимацию.');
        remaining-=duration;
      }
      index++;
      progress?.(Math.round(index*100/count));
    }
    let result;
    if (jpeg) {
      result=new Blob(parts,{type:'application/octet-stream'});
      if (pack && parts.length>3) {
        const packed=await packAnimation(parts);
        if (packed.size<result.size) result=packed;
      }
    }
    if (rectangles && (!result || rectangles.size<=result.size))
      return new Blob(rectangles.parts,{type:'application/octet-stream'});
    if (result.size>budget) throw new Error('GIF не помещается. Выберите более сильное сжатие или сократите анимацию.');
    return result;
  } else {
    const image = new Image();
    await waitForMedia(image, 'load', () => { image.src = mediaSource(card); });
    paintMedia(image, image.naturalWidth, image.naturalHeight);
    return stillCard();
  }
  if (!frames) throw new Error('В файле нет кадров.');
  if (pack && parts.length > 3) {
    const packed = await packAnimation(parts);
    if (packed.size < total && packed.size <= budget) return packed;
  }
  return new Blob(parts, { type: 'application/octet-stream' });
}

async function encodeForClip(card, progress) {
  const cached = card.file && encodedFiles.get(card.file);
  const key = card.videoMode;
  const available = (await request('/api/state')).storage?.uploadBytes;
  const budget = Math.min(Number.isFinite(available) ? available : MaxCardBytes,videoLimit(card));
  if (cached && cached.key === key) {
    if (cached.blob.size > budget) throw new Error('Для просмотренного файла больше нет места на заколке.');
    return cached.blob;
  }
  if (budget < 1024) throw new Error('Память заколки заполнена.');
  let media;
  try {
    media = await encodeScreenCard(card, budget, progress);
  } catch (error) {
    if (!card.video || error.cause !== 'media_read') throw error;
    media = await encodeScreenCard(card, budget, progress);
  }
  if (media.size > budget) throw new Error('В памяти заколки не хватает места для этой карточки.');
  if (card.abort?.()) throw new Error("Отменено");
  if (card.file) encodedFiles.set(card.file,{key,blob:media});
  return media;
}

async function uploadCard(card, progress = toast, preview = false) {
  const statusText = card.kind === 'text' ? card.text.trim() : '';
  const studio = studioSettings(card);
  if (card.kind === 'animation' && studio.pin) return { statusText, preset: studio.pin, studio };
  if (card.legacy && card.savedSignature === textSignature(card)) {
    return { ...card.legacy, studio };
  }
  if (card.kind === 'text' && !statusText) throw new Error('Текст не заполнен.');
  if (new TextEncoder().encode(statusText).length > 120) throw new Error('Максимум 120 байт текста.');
  if (!preview && card.savedMedia && (card.kind !== 'text' || card.savedSignature === textSignature(card))) {
    return { statusText, media: card.savedMedia, studio };
  }
  const media = await encodeForClip(card, percent => {
    progress('Готовим файл…',percent);
  });
  const upload = new FormData();
  upload.append('media', media, 'card.dhc');
  const label='Отправляем на заколку · '+(media.size/1000000).toFixed(2).replace('.',',')+' МБ';
  progress(label,0);
  const result=await new Promise((resolve,reject)=>{
    const xhr=new XMLHttpRequest();
    xhr.open('POST','/api/media');
    xhr.setRequestHeader('X-HairClip-Media',preview?'preview':'DHC1');
    xhr.timeout=150000;
    xhr.responseType='json';
    xhr.upload.onprogress=e=>progress(label,e.lengthComputable ? Math.floor(e.loaded*100/e.total) : undefined);
    xhr.upload.onload=()=>progress('Заколка проверяет файл…');
    xhr.onerror=xhr.onabort=xhr.ontimeout=()=>reject(new Error('Проверьте подключение к Wi-Fi заколки.'));
    xhr.onload=()=>{
      if (xhr.status>=200 && xhr.status<300 && xhr.response?.media) return resolve(xhr.response);
      reject(new Error(xhr.status===507 ? 'В памяти заколки не хватает места для этого файла.' :
        xhr.status===413 ? 'Файл слишком большой.' : 'Заколка не приняла файл. HTTP '+xhr.status));
    };
    xhr.send(upload);
  });
  studio.encodedBytes = media.size;
  if (videoStats.get(media)?.mpeg) studio.mediaType='mpeg1';
  return { statusText, media: result.media, studio, ...(preview?{token:result.token}:{}) };
}

function studioSettings(card) {
  const { kind, color, second, background, ink, size, motion, speed, duration, name } = card;
  const pin = pinterestTemplates.find(template => template.pinMedia === card.pinMedia);
  let mediaType;
  if (kind === 'animation') {
    mediaType = card.mediaType || pin?.mediaType;
    if (!mediaType && card.loop) mediaType = 'pixel_animation';
    if (!mediaType && (card.file || card.pinMedia || card.mediaData)) mediaType = card.video ? 'video' : 'gif';
  }
  return { kind, color, second, background, ink, size, motion, speed, duration, name: name?.slice(0, 100),
    sourceBytes: card.file?.size ?? card.sourceBytes, encodedBytes: card.encodedBytes,
    libraryKey: card.deviceEntry?.libraryKey || card.libraryKey,
    pin: pin?.source.split('/').at(-2), mediaType, textRender: kind === 'text' ? 2 : undefined };
}

function textSignature(card) {
  const { duration, name, encodedBytes, libraryKey, ...appearance } = studioSettings(card);
  return JSON.stringify([card.text, appearance]);
}

function fromSavedCard(entry) {
    const settings = entry.studio || {};
    const card = { ...makeCard(entry.statusText || ''), ...settings };
    const pin = pinterestTemplates.find(template => template.source.split('/').at(-2) === (settings.pin || entry.preset));
    if (pin) Object.assign(card, { kind: pin.kind, name: settings.name || pin.name, pinMedia: pin.pinMedia, video: pin.video, poster: pin.poster });
    if (entry.media) {
      card.savedMedia = entry.media;
      if (card.kind === 'image') { delete card.pinMedia; delete card.poster; }
      if (!settings.kind && !entry.statusText) card.kind = 'image';
      if (card.kind !== 'text' || settings.textRender === 2 || !entry.studio)
        card.savedSignature = textSignature(card);
    } else if (entry.jpeg || entry.frames) {
      card.legacy = { statusText: entry.statusText, jpeg: entry.jpeg, frames: entry.frames, frameMs: entry.frameMs };
      if (entry.jpeg && !settings.kind) card.kind = 'image';
      card.savedSignature = textSignature(card);
    }
    return card;
}
