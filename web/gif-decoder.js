'use strict';

// Yields composited RGBA frames, including transparency, interlacing and disposal.
function* decodeGif(bytes, countOnly = false) {
  let pos = 0;
  const word = () => {
    if (pos + 2 > bytes.length) throw new Error('GIF обрезан.');
    return bytes[pos++] | bytes[pos++] << 8;
  };
  const take = count => {
    if (pos + count > bytes.length) throw new Error('GIF обрезан.');
    const data = bytes.subarray(pos, pos + count);
    pos += count;
    return data;
  };
  const byte = () => take(1)[0];
  const table = mask => take(3 * (2 << (mask & 7)));
  function blocks() {
    const chunks = [];
    let length = 0;
    for (let n = byte(); n; n = byte()) {
      const chunk = take(n);
      if (!countOnly) chunks.push(chunk);
      length += n;
    }
    if (countOnly) return;
    const data = new Uint8Array(length);
    let offset = 0;
    for (const chunk of chunks) {
      data.set(chunk, offset);
      offset += chunk.length;
    }
    return data;
  }
  const version = String.fromCharCode(...take(6));
  if (version !== 'GIF87a' && version !== 'GIF89a') throw new Error('Файл не является GIF.');
  const width = word(), height = word();
  if (!width || !height || width * height > 2000000) throw new Error('GIF слишком большой по размеру кадра.');
  const screenFlags = byte(), background = byte();
  byte();
  const global = screenFlags & 128 ? table(screenFlags) : null;
  let canvas = countOnly ? null : new Uint8ClampedArray(width * height * 4);
  let delay = 100, transparent = -1, disposal = 0;
  let firstFrame = true;
  for (;;) {
    const type = byte();
    if (type === 0x3b) return;
    if (type === 0x21) {
      if (byte() === 0xf9) {
        if (byte() !== 4) throw new Error('Неверный блок GIF.');
        const flags = byte(), hundredths = word(), index = byte();
        if (byte() !== 0) throw new Error('Неверный блок GIF.');
        delay = hundredths < 2 ? 100 : hundredths * 10;
        transparent = flags & 1 ? index : -1;
        disposal = (flags >> 2) & 7;
      } else {
        blocks();
      }
      continue;
    }
    if (type !== 0x2c) throw new Error('Неизвестный блок GIF.');
    const left = word(), top = word(), frameWidth = word(), frameHeight = word();
    if (!frameWidth || !frameHeight || left + frameWidth > width || top + frameHeight > height) {
      throw new Error('Кадр GIF выходит за границы изображения.');
    }
    const flags = byte();
    const palette = flags & 128 ? table(flags) : global;
    if (!palette) throw new Error('У GIF отсутствует палитра.');
    const minimum = byte();
    const compressed = blocks();
    if (countOnly) { yield 1; continue; }
    const indices = decodeGifIndices(compressed, minimum, frameWidth * frameHeight);
    const interlaced = flags & 64;
    const previous = disposal === 3 ? canvas.slice() : null;
    const backgroundOffset = background * 3;
    const clear = (areaLeft, areaTop, areaWidth, areaHeight) => {
      const opaque = transparent < 0 && global && backgroundOffset + 2 < global.length;
      for (let y = areaTop; y < areaTop + areaHeight; y++) {
        for (let x = areaLeft; x < areaLeft + areaWidth; x++) {
          const i = (y * width + x) * 4;
          canvas[i] = opaque ? global[backgroundOffset] : 0;
          canvas[i + 1] = opaque ? global[backgroundOffset + 1] : 0;
          canvas[i + 2] = opaque ? global[backgroundOffset + 2] : 0;
          canvas[i + 3] = opaque ? 255 : 0;
        }
      }
    };
    if (firstFrame) clear(0, 0, width, height);
    firstFrame = false;
    let input = 0;
    for (const [start, step] of interlaced ? [[0, 8], [4, 8], [2, 4], [1, 2]] : [[0, 1]]) {
      for (let y = start; y < frameHeight; y += step) {
        for (let x = 0; x < frameWidth; x++) {
          const index = indices[input++];
          if (index === transparent) continue;
          const rgb = index * 3;
          if (rgb + 2 >= palette.length) throw new Error('Неверный цвет в GIF.');
          const out = ((top + y) * width + left + x) * 4;
          canvas[out] = palette[rgb];
          canvas[out + 1] = palette[rgb + 1];
          canvas[out + 2] = palette[rgb + 2];
          canvas[out + 3] = 255;
        }
      }
    }
    yield { pixels: canvas, width, height, delay };
    if (disposal === 2) clear(left, top, frameWidth, frameHeight);
    if (previous) canvas = previous;
    delay = 100;
    transparent = -1;
    disposal = 0;
  }
}

function decodeGifIndices(data, minimum, expected) {
  if (minimum < 2 || minimum > 8) throw new Error('Неверный словарь GIF.');
  const clear = 1 << minimum, end = clear + 1;
  const links = new Uint16Array(4096);
  const tails = new Uint8Array(4096), stack = new Uint8Array(4096);
  const output = new Uint8Array(expected);
  let bits = minimum + 1, available = end + 1, previous = -1;
  let bit = 0, written = 0, first = 0;
  while (bit + bits <= data.length * 8 && written < expected) {
    const offset = bit >> 3;
    let code = ((data[offset] | data[offset + 1] << 8 | data[offset + 2] << 16) >> (bit & 7)) & ((1 << bits) - 1);
    bit += bits;
    if (code === clear) {
      bits = minimum + 1;
      available = end + 1;
      previous = -1;
      continue;
    }
    if (code === end) break;
    if (code > available || (previous < 0 && code >= clear)) throw new Error('Повреждённый словарь GIF.');
    const original = code;
    let depth = 0;
    if (code === available) {
      stack[depth++] = first;
      code = previous;
    }
    while (code >= clear) {
      if (code <= end || code >= available || depth >= 4095) throw new Error('Повреждённая ссылка GIF.');
      stack[depth++] = tails[code];
      code = links[code];
    }
    first = code;
    stack[depth++] = first;
    if (written + depth > expected) throw new Error('Кадр GIF содержит лишние пиксели.');
    while (depth) output[written++] = stack[--depth];
    if (previous >= 0 && available < 4096) {
      links[available] = previous;
      tails[available++] = first;
      if (available === 1 << bits && bits < 12) bits++;
    }
    previous = original;
  }
  if (written !== expected) throw new Error('Кадр GIF неполный.');
  return output;
}
