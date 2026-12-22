const byId = id => document.getElementById(id);
let endingSession = false, sessionEnded = false;
async function request(path, options, timeoutMs = 6000) {
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), timeoutMs);
  try {
    const response = await fetch(path, { ...options, cache: 'no-store', signal: controller.signal });
    if (!response.ok) {
      const body = await response.json().catch(() => ({}));
      if (body.error === 'preview_failed') throw new Error('Не удалось открыть предпросмотр на заколке.');
      if (body.error === 'preview_expired') throw new Error('Предпросмотр завершён.',{cause:'preview_expired'});
      if (['feeds_changed','library_changed'].includes(body.error)) throw new Error('Данные изменились. Обновите страницу.');
      if (['card_in_use','media_in_use'].includes(body.error)) throw new Error('Карточка используется в лентах. Проверьте список и повторите удаление.');
      if (body.error === 'feeds_detached') throw new Error('Карточка осталась в библиотеке, но ссылки в лентах восстановить не удалось.');
      if (body.error === 'invalid_feeds') throw new Error('Проверьте названия лент и карточки. Обновите страницу.');
      if (body.error === 'library_full') throw new Error('Библиотека заполнена. Освободите место и повторите сохранение.');
      if (body.error === 'media_storage_full') throw new Error('В памяти заколки не хватает места для этого файла.');
      if (body.error === 'storage_write_failed') throw new Error('Заколка не смогла записать настройки в память.');
      if (body.error === 'battery_log_active') throw new Error('Для остановки записи — USER × 2.');
      if (body.error === 'charge_test_active') throw new Error('Идёт тест заряда.');
      throw new Error('Ошибка запроса (HTTP ' + response.status + ')');
    }
    return await response.json();
  } finally {
    clearTimeout(timeout);
  }
}

function showBatteryLogs(state) {
  byId('batteryLog').hidden = state.batteryLog === false;
  byId('chargeLog').hidden = !state.chargeLog;
  document.querySelector('[data-delete-log="charge"]').hidden = !state.chargeLog;
  byId('previousBatteryLog').hidden = !state.previousBatteryLog;
  byId('batteryLogV2').hidden = !state.batteryLogV2;
  byId('batteryLogV3').hidden = !state.batteryLogV3;
  byId('batteryLogV4').hidden = !state.batteryLogV4;
  const calibration = byId('batteryCalibration');
  calibration.hidden = !Number.isInteger(state.batteryTopMv);
  if (!calibration.hidden) {
    const reference = state.batteryTopMv ? 'Верхняя точка около ' + state.batteryTopMv + ' мВ.' : 'Верхняя точка пока не обучена.';
    const progress = ' Близких замеров: ' + (state.batteryTopSamples || 0) + ' из 3.';
    const stages = {idle:'Ожидание USB.', charging:'Идёт отсчёт 5 минут питания.', armed:'Сеанс учтён. Ожидаем отключения USB.', settling:'Ожидаем замера на аккумуляторе с выключенным Wi-Fi.', short_charge:'Питание было подключено слишком коротко.', outside_range:'Напряжение после отключения вне диапазона обучения.', sampled:'Замер после отключения обработан.', storage_error:'Ошибка сохранения сеанса.'};
    calibration.textContent = reference + progress + ' ' + (stages[state.batteryLearningStatus] || '');
  }
  byId('resetBatteryCalibration').hidden = !(state.batteryTopMv || state.batteryTopSamples);
}

const developerToggle = byId('developerMode');
const developerPanel = byId('developerPanel');
const buttonDebug = byId('buttonDebug');
let changingMode = false;
let debugButtonTimer;
let debugButtonRun = 0;

function setDebugText(id, value) {
  const element = byId(id);
  if (element.textContent !== value) element.textContent = value;
}

function refreshButtonDiagnostics() {
  clearTimeout(debugButtonTimer);
  const run = ++debugButtonRun;
  if (endingSession || sessionEnded || developerPanel.hidden || !buttonDebug.open || byId('settingsTools').hidden || document.hidden) return;
  const labels = ['—', '×1', '×2', '×3', 'удержание'];
  async function poll() {
    try {
      const data = await request('/api/debug/buttons', {}, 2000);
      if (run !== debugButtonRun) return;
      for (const [name, id] of [['user', 'debugUser'], ['boot', 'debugBoot']]) {
        const button = data[name];
        const role = data.power.toLowerCase() === name ? 'питание' : 'выбор';
        const level = button.down ? 'нажата' : 'отпущена';
        setDebugText(id, role + ' · ' + level + ' · ' + labels[button.action] + ' · событий ' + button.count);
      }
      setDebugText('debugBoth', 'Показ заряда · событий ' + data.bothCount);
      setDebugText('debugButtonsNote', 'Подключено');
    } catch {
      if (run !== debugButtonRun) return;
      for (const id of ['debugUser', 'debugBoot', 'debugBoth']) setDebugText(id, '—');
      setDebugText('debugButtonsNote', 'Нет данных. Нет связи с диагностикой кнопок.');
    }
    if (run === debugButtonRun) debugButtonTimer = setTimeout(poll, 750);
  }
  setDebugText('debugButtonsNote', 'Ожидаю данные…');
  poll();
}

function reflectMode(state) {
  const enabled = state.developerMode === true;
  developerToggle.disabled = typeof state.developerMode !== 'boolean';
  developerToggle.checked = enabled;
  if (developerPanel.hidden === enabled) {
    developerPanel.hidden = !enabled;
    refreshButtonDiagnostics();
  }
}
developerToggle.onchange = async () => {
  const enabled = developerToggle.checked;
  developerToggle.disabled = changingMode = true;
  const note = byId('devNote');
  note.textContent = 'Применяем…';
  try {
    const result = await request('/api/developer', {method:'PUT',headers:{'Content-Type':'application/json'},body:JSON.stringify({enabled})});
    if (result.developerMode !== enabled) throw new Error();
    reflectMode(result);
    note.textContent = enabled ? 'Двойные нажатия включены. Отключение завершит текущий тест.' : 'Двойные нажатия отключены. Записи сохранены.';
    showBatteryLogs(result);
  } catch {
    developerToggle.checked = !developerPanel.hidden;
    note.textContent = 'Нет подтверждения. Доступно обновление показаний.';
  } finally { changingMode = developerToggle.disabled = false; }
};
buttonDebug.addEventListener('toggle', refreshButtonDiagnostics);
document.addEventListener('visibilitychange', refreshButtonDiagnostics);
byId('batteryLogs').addEventListener('toggle', event => {
  if (event.currentTarget.open) updateStorage();
});
byId('resetBatteryCalibration').onclick = async event => {
  if (!confirm('Сбросить верхнюю точку и начать автообучение заново?')) return;
  const button = event.currentTarget;
  button.disabled = true;
  try {
    showBatteryLogs(await request('/api/battery-calibration', { method: 'DELETE' }));
    byId('batteryLogNote').textContent = 'Автообучение началось заново.';
  } catch (error) {
    byId('batteryLogNote').textContent = error.message;
  } finally {
    button.disabled = false;
  }
};
function latestChargeTest(csv) {
  const runs = new Map();
  const lines = csv.trim().split(/\r?\n/);
  const columns = lines.shift().split(',');
  const [runColumn, timeColumn, eventColumn, mvColumn, qualityColumn] =
    ['run', 'elapsed_s', 'event', 'millivolts', 'quality'].map(key => columns.indexOf(key));
  if ([runColumn, timeColumn, eventColumn, mvColumn, qualityColumn].includes(-1)) return;
  let result;
  for (const line of lines) {
    const parts = line.split(',');
    const id = parts[runColumn];
    const mv = Number(parts[mvColumn]);
    const time = Number(parts[timeColumn]);
    const valid = parts[qualityColumn] === 'in_range' && mv >= 3000 && mv <= 4300;
    switch (parts[eventColumn]) {
      case 'charge_start':
        if (valid) runs.set(id, { startMv: mv });
        break;
      case 'charge_end': {
        const run = runs.get(id);
        if (run && Number.isInteger(time) && time > 0) run.seconds = time;
        break;
      }
      case 'charge_after': {
        const run = runs.get(id);
        if (valid && run?.seconds && time >= run.seconds) result = { ...run, endMv: mv };
        runs.delete(id);
        break;
      }
      case 'charge_abort':
        runs.delete(id);
        break;
    }
  }
  return result;
}

byId('readChargeTest').onclick = async event => {
  const button = event.currentTarget;
  const note = byId('batteryLogNote');
  button.disabled = true;
  try {
    let charge;
    for (const path of ['/api/charge-log.csv', '/api/battery-log.csv']) {
      const response = await fetch(path, { cache: 'no-store' });
      if (!response.ok && response.status !== 404) throw new Error();
      if (response.ok) charge = latestChargeTest(await response.text());
      if (charge) break;
    }
    if (!charge) {
      note.textContent = 'В журнале пока нет завершённого теста заряда.';
      return;
    }
    const minutes = Math.floor(charge.seconds / 60);
    const seconds = charge.seconds % 60;
    const rate = Math.round((charge.endMv - charge.startMv) * 3600 / charge.seconds);
    note.textContent = `${minutes} мин ${seconds} с · ${charge.startMv} → ${charge.endMv} мВ · ${rate} мВ/ч.`;
  } catch {
    note.textContent = 'Журнал недоступен. Нет связи с заколкой.';
  } finally {
    button.disabled = false;
  }
};

byId('downloadBatteryLog').onclick = async event => {
  const button = event.currentTarget;
  const note = byId('batteryLogNote');
  button.disabled = true;
  try {
    const response = await fetch('/api/battery-log.csv', { cache: 'no-store' });
    if (response.status === 404) {
      note.textContent = 'Записей пока нет. Начало записи — USER × 2.';
      return;
    }
    if (!response.ok) throw new Error();
    const url = URL.createObjectURL(await response.blob());
    const link = document.createElement('a');
    link.href = url;
    link.download = 'hairclip-battery.csv';
    document.body.append(link);
    link.click();
    link.remove();
    setTimeout(() => URL.revokeObjectURL(url), 30000);
    note.textContent = '';
  } catch {
    note.textContent = 'Журнал недоступен. Нет связи с заколкой.';
  } finally {
    button.disabled = false;
  }
};
for (const button of byId('batteryLogs').querySelectorAll('[data-delete-log]')) {
  button.onclick = async () => {
    if (!confirm(button.getAttribute('aria-label') + ' с заколки?')) return;
    const note = byId('batteryLogNote');
    const version = button.dataset.deleteLog;
    button.disabled = true;
    try {
      const path = version === 'charge' ? '/api/charge-log.csv'
        : '/api/battery-log.csv' + (version ? '?previous=' + version : '');
      const state = await request(path, { method: 'DELETE' });
      applyState(state);
      showBatteryLogs(state);
      note.textContent = 'Журнал удалён с заколки.';
    } catch (error) {
      note.textContent = error.message;
    } finally {
      button.disabled = false;
    }
  };
}
let fileNames = {};
function nameKey(card) {
  const media = card?.media || card?.savedMedia;
  return media ? 'file-' + media : card?.libraryKey || card?.deviceEntry?.libraryKey || card?.studio?.libraryKey ||
    card?.preset || card?.studio?.pin || '';
}
function savedName(card) {
  const key = nameKey(card);
  return Object.prototype.hasOwnProperty.call(fileNames, key) ? fileNames[key] : '';
}
async function readInventory() {
  const result = await request('/api/device-cards');
  let offset = 0;
  while (Number.isInteger(result.nextOffset) && result.nextOffset > offset) {
    offset = result.nextOffset;
    const page = await request('/api/device-cards?offset=' + offset);
    result.files.push(...page.files);
    result.nextOffset = page.nextOffset;
  }
  return result;
}
const otaSpace = byId('otaSpace');
function firmwareSize(bytes) {
  return (bytes/1048576).toFixed(2).replace('.', ',') + ' МиБ';
}
const sourceField = byId('manifestUrl');
const action = byId('wifiUpdate');
const otaNote = byId('wifiStatus');
const meter = byId('otaProgress');
const sourceKey = 'digital-hairclip-update-url';
let starting = false, installed, availableUpdate;
function httpsUrl(value) {
  const url = new URL(value);
  if (url.protocol !== 'https:' || url.username || url.password || url.hash) throw new Error('Требуется HTTPS-адрес без логина и пароля.');
  return url.href;
}
function clearRelease() {
  availableUpdate = undefined;
  otaSpace.hidden = true;
  meter.hidden = true;
  action.textContent = 'Проверить обновления';
  action.disabled = starting || !installed || !sourceField.value.trim();
  otaNote.textContent = sourceField.value.trim() ? '' : 'Источник обновлений пока не настроен.';
}
const defaultSource = byId('defaultUpdateSource');
defaultSource.onclick = () => {
  if (starting || !installed?.defaultUrl) return;
  sourceField.value = installed.defaultUrl;
  try { localStorage.removeItem(sourceKey); } catch {}
  clearRelease();
};
sourceField.oninput = clearRelease;
async function readUpdateStatus() {
  installed = undefined;
  clearRelease();
  const status = byId('otaStatus');
  try {
    installed = await request('/api/ota');
    if (!installed.board || !Number.isInteger(installed.build)) throw new Error();
    if (!Number.isSafeInteger(installed.maxSize) || installed.maxSize <= 0) {
      installed = undefined;
      status.textContent = 'Нет доступного раздела для прошивки. Удалять файлы из библиотеки не нужно.';
      otaNote.textContent = '';
      return;
    }
    status.textContent = 'Установлена сборка ' + installed.build;
    if (!sourceField.value) {
      try { sourceField.value = localStorage.getItem(sourceKey) || ''; } catch {}
      sourceField.value ||= installed.url || installed.defaultUrl || '';
    }
    defaultSource.hidden = !installed.defaultUrl;
    clearRelease();
  } catch {
    installed = undefined;
    status.textContent = 'Нет ответа от заколки. Для повторной проверки — «Лента» → «Настройки».';
  }
}
async function download(url, limit, timeout) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(),timeout);
  try {
    const response = await fetch(httpsUrl(url),{mode:'cors',credentials:'omit',referrerPolicy:'no-referrer',
      cache:'no-store',signal:controller.signal});
    if (!response.ok || !response.url.startsWith('https:')) throw new Error();
    if (Number(response.headers.get('content-length')) > limit) throw new Error();
    const data = await response.blob();
    if (!data.size || data.size > limit) throw new Error();
    return data;
  } catch {
    throw new Error('Источник недоступен. Для загрузки нужны мобильный интернет и доступ к файлам с этой страницы.');
  } finally { clearTimeout(timer); }
}
function sendImage(image, metadata) {
  return new Promise((resolve,reject) => {
    const form = new FormData();
    form.append('firmware', image, 'firmware.bin');
    const xhr = new XMLHttpRequest();
    xhr.open('POST','/api/ota');
    xhr.timeout = 180000;
    xhr.setRequestHeader('X-HairClip-Update',JSON.stringify(metadata));
    xhr.upload.onprogress = event => {
      if (event.lengthComputable) meter.value = Math.floor(99*event.loaded/event.total);
    };
    xhr.onerror = xhr.onabort = xhr.ontimeout = () => reject(new Error('Нет подтверждения установки. Версию можно проверить после подключения к заколке.'));
    xhr.onload = () => {
      let result;
      try { result = JSON.parse(xhr.responseText); } catch {}
      if (xhr.status === 200 && result?.restarting) return resolve();
      const reasons = {invalid_size:'Файл не помещается в раздел прошивки. Удаление карточек не поможет.',
        flash_begin:'Не удалось начать запись в раздел прошивки.',invalid_signature:'Подпись прошивки не подтверждена.',old_build:'Уже установлена эта или более новая версия.',
        checksum_mismatch:'Файл повреждён.',size_mismatch:'Передана только часть файла.'};
      reject(new Error(reasons[result?.error] || 'Заколка отклонила обновление.'));
    };
    xhr.send(form);
  });
}
action.onclick = async () => {
  if (starting || !installed) return;
  starting = true;
  defaultSource.disabled = sourceField.disabled = action.disabled = true;
  let restart = false;
  try {
    if (!availableUpdate) {
      const url = httpsUrl(sourceField.value.trim());
      // Refresh the mutable pointer independently of immutable versioned images.
      const manifest = new URL(url);
      if (url === installed.defaultUrl) manifest.searchParams.set('check',Math.floor(Date.now()/60000));
      otaNote.textContent = 'Проверка версии через интернет…';
      const info = JSON.parse(await (await download(manifest.href,4096,20000)).text());
      if (info.board !== installed.board || !Number.isSafeInteger(info.build) || info.build < 1)
        throw new Error('Источник не подходит для этой заколки.');
      if (info.build <= installed.build) {
        otaNote.textContent = info.build === installed.build ? 'Установлена актуальная версия.' :
          'На заколке установлена более новая сборка. На источнике доступна сборка ' + info.build + '.';
      } else {
        const {board,build,size,sha256,signature} = info;
        if (Number.isSafeInteger(size) && size > installed.maxSize)
          throw new Error('Недостаточно места для прошивки. Файл — ' + size.toLocaleString('ru-RU') +
            ' Б, раздел — ' + installed.maxSize.toLocaleString('ru-RU') + ' Б. Библиотека хранится отдельно.');
        if (!Number.isSafeInteger(size) || size < 1 ||
            !/^[a-f0-9]{64}$/.test(sha256) || !/^[a-f0-9]{16,144}$/i.test(signature))
          throw new Error('Некорректные данные сборки или отсутствует подпись.');
        availableUpdate = {url:httpsUrl(info.url),meta:{board,build,size,sha256,signature}};
        byId('otaSizes').textContent = 'Загрузка — ' + firmwareSize(size) + '.\nРаздел прошивки — ' + firmwareSize(installed.maxSize) + '.';
        otaSpace.hidden = false;
        otaNote.textContent = '';
        action.textContent = 'Установить сборку ' + build;
      }
      try { if (!new URL(url).search) localStorage.setItem(sourceKey,url); } catch {}
      return;
    }
    if (!listsReady || busy) throw new Error('Перед установкой требуется загрузить ленты и сохранить изменения.');
    otaNote.textContent = 'Загрузка на телефон…';
    meter.hidden = false;
    meter.removeAttribute('value');
    const image = await download(availableUpdate.url,availableUpdate.meta.size,90000);
    if (image.size !== availableUpdate.meta.size) throw new Error('Получена только часть прошивки.');
    if (document.hidden || tab !== 3 || busy)
      throw new Error('Установка приостановлена. Страница обновления должна оставаться открытой.');
    byId('bottom').inert = true;
    otaNote.textContent = 'Передача на заколку и проверка подписи…';
    meter.value = 0;
    await sendImage(image,availableUpdate.meta);
    restart = true;
    sessionEnded = true;
    meter.hidden = true;
    byId('otaBuild').textContent = 'Сборка ' + availableUpdate.meta.build + ' прошла проверку.';
    byId('wrap').querySelector('aside').hidden = true;
    for (const element of byId('phone').children) element.hidden = element.id !== 'otaDone';
  } catch (error) {
    meter.hidden = true;
    otaNote.textContent = error instanceof SyntaxError || error instanceof TypeError ? 'Некорректный адрес или формат обновления.' : error.message;
  } finally {
    if (!restart) {
      starting = defaultSource.disabled = sourceField.disabled = action.disabled = false;
      byId('bottom').inert = !listsReady;
    }
  }
};
