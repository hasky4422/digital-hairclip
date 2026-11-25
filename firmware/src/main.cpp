#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <TFT_eSPI.h>
#include <U8g2lib.h>
#include <WebServer.h>
#include <WiFi.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <bootloader_random.h>
#include <mbedtls/base64.h>

namespace {
constexpr int PowerButton = 14;
constexpr int SelectButton = 0;
constexpr uint32_t HoldMs = 900;
constexpr uint32_t TapMs = 320;
constexpr int Backlight = 38;
constexpr int MediaWidth = 32;
constexpr int MediaHeight = 16;
constexpr size_t FrameBytes = MediaWidth * MediaHeight * 2;
constexpr size_t DocumentBytes = 16000;
constexpr uint32_t EditMs = 300000;
constexpr uint32_t ShowMs = 15000;

TFT_eSPI display;
U8G2_SSD1306_128X64_NONAME_F_HW_I2C textCanvas(U8G2_R0);
WebServer server(80);
Preferences settings;
DynamicJsonDocument confirmed(DocumentBytes);
String wifiPassword;
String network;
bool radio = false;
bool filesystem = false;
bool screen = false;
bool moods = false;
uint32_t radioEnd, screenEnd, showAt, shownSince, nextDraw;

bool due(uint32_t time) {
    return static_cast<int32_t>(millis() - time) >= 0;
}

bool decode(const char* input, uint8_t* output) {
    if (!input) return false;
    size_t written = 0;
    return mbedtls_base64_decode(output, FrameBytes, &written,
        reinterpret_cast<const uint8_t*>(input), strlen(input)) == 0 &&
        written == FrameBytes;
}

bool validStatus(JsonVariantConst source) {
    auto text = source["statusText"];
    if (!text.is<const char*>() || strlen(text.as<const char*>()) > 120) return false;
    if (!source.containsKey("frames")) return true;
    auto frames = source["frames"].as<JsonArrayConst>();
    if (frames.isNull() || frames.size() < 1 || frames.size() > 8) return false;
    unsigned period = source["frameMs"] | 200;
    if (period < 100 || period > 2000) return false;
    uint8_t decoded[FrameBytes];
    for (auto frame : frames) {
        if (!decode(frame.as<const char*>(), decoded)) return false;
    }
    return true;
}

bool save(const DynamicJsonDocument& state, const char* path) {
    if (!filesystem) return false;
    File file = LittleFS.open("/write.tmp", "w");
    if (!file) return false;
    size_t bytes = serializeJson(state, file);
    file.close();
    return bytes == measureJson(state) && LittleFS.rename("/write.tmp", path);
}

bool readState(DynamicJsonDocument& state, const char* path) {
    if (!filesystem) return false;
    File file = LittleFS.open(path, "r");
    return file && !deserializeJson(state, file);
}

void wakeScreen(uint32_t duration = ShowMs) {
    screenEnd = millis() + duration;
    screen = true;
    nextDraw = millis();
    digitalWrite(Backlight, HIGH);
}

void draw() {
    if (!screen || !due(showAt) || !due(nextDraw)) return;
    auto frames = confirmed["frames"].as<JsonArrayConst>();
    if (!frames.isNull() && frames.size()) {
        unsigned period = confirmed["frameMs"] | 200;
        size_t index = (millis() - shownSince) / period % frames.size();
        uint8_t decoded[FrameBytes];
        if (decode(frames[index].as<const char*>(), decoded)) {
            display.startWrite();
            for (int y = 0; y < MediaHeight; ++y) {
                for (int x = 0; x < MediaWidth; ++x) {
                    int offset = (y * MediaWidth + x) * 2;
                    uint16_t color = (decoded[offset] << 8) | decoded[offset + 1];
                    display.fillRect(x * 10, y * 10 + 5, 10, 10, color);
                }
            }
            display.endWrite();
        }
        nextDraw = millis() + (frames.size() == 1 ? ShowMs : 35);
        return;
    }

    display.fillScreen(TFT_BLACK);
    if (strcmp(confirmed["statusText"] | "", "DigitalHairClip") == 0) {
        constexpr uint16_t Lavender = 0xB53F;
        constexpr uint16_t Midnight = 0x10A6;
        display.fillScreen(Midnight);
        display.drawRoundRect(18, 20, 284, 130, 20, Lavender);
        display.fillRoundRect(143, 38, 34, 5, 2, Lavender);
        display.setTextDatum(MC_DATUM);
        display.setTextColor(TFT_WHITE, Midnight);
        display.drawString("Digital HairClip", 160, 92, 4);
        nextDraw = millis() + ShowMs;
        return;
    }
    textCanvas.clearBuffer();
    textCanvas.setFont(u8g2_font_6x13_t_cyrillic);
    const char* input = confirmed["statusText"] | "";
    char line[81];
    size_t bytes = 0;
    int glyphs = 0;
    int y = 13;
    for (; *input && y <= 63; ++input) {
        unsigned char byte = *input;
        bool first = (byte & 0xc0) != 0x80;
        if (byte == '\n' || (first && glyphs == 20)) {
            line[bytes] = 0;
            textCanvas.drawUTF8(0, y, line);
            y += 13;
            glyphs = 0;
            bytes = 0;
            if (byte == '\n' || y > 63) continue;
        }
        if (first) ++glyphs;
        if (bytes < sizeof(line) - 1) line[bytes++] = byte;
    }
    if (y <= 63) {
        line[bytes] = 0;
        textCanvas.drawUTF8(0, y, line);
    }
    const uint8_t* pixels = textCanvas.getBufferPtr();
    display.startWrite();
    for (int row = 0; row < 64; ++row) {
        for (int column = 0; column < 128; ++column) {
            if (pixels[(row / 8) * 128 + column] & (1 << (row % 8))) {
                display.fillRect(32 + column * 2, 20 + row * 2, 2, 2, TFT_WHITE);
            }
        }
    }
    display.endWrite();
    nextDraw = millis() + ShowMs;
}

void reply(int code, const JsonDocument& doc) {
    String body;
    serializeJson(doc, body);
    server.sendHeader("Cache-Control", "no-store");
    server.send(code, "application/json; charset=utf-8", body);
}

void state(int code = 200) {
    StaticJsonDocument<512> response;
    response["statusText"] = confirmed["statusText"];
    response["mode"] = moods ? "moods" : "normal";
    reply(code, response);
}

void error(int code, const char* message) {
    StaticJsonDocument<128> response;
    response["error"] = message;
    reply(code, response);
}

bool editor() {
    if (radio && !due(radioEnd)) return true;
    error(403, "editor_closed");
    return false;
}

void stopRadio() {
    if (!radio) return;
    server.stop();
    WiFi.mode(WIFI_OFF);
    radio = false;
}

void startRadio() {
    WiFi.mode(WIFI_AP);
    if (!WiFi.softAP(network.c_str(), wifiPassword.c_str(), 1, false, 2)) {
        WiFi.mode(WIFI_OFF);
        return;
    }
    radio = true;
    radioEnd = millis() + EditMs;
    server.begin();
    Serial.println("Editor: http://192.168.4.1/");
    wakeScreen();
}

void showStatus(JsonVariantConst status) {
    confirmed.set(status);
    showAt = shownSince = millis();
    wakeScreen();
}

const char* catalogPath(bool moodMode) {
    return moodMode ? "/moods.json" : "/statuses.json";
}

const char* pinPath() {
    return moods ? "/pin-moods.json" : "/pin-normal.json";
}

const char* defaultPath() {
    return moods ? "/current-moods.json" : "/confirmed.json";
}

void saveStatus() {
    if (!editor()) return;
    String body = server.arg("plain");
    if (body.length() > 12500) return error(413, "payload_too_large");
    DynamicJsonDocument update(DocumentBytes);
    if (deserializeJson(update, body) || !validStatus(update.as<JsonVariantConst>())) {
        return error(400, "invalid_status");
    }
    if (!save(update, defaultPath())) return error(507, "storage_write_failed");
    showStatus(update.as<JsonVariantConst>());
    radioEnd = millis() + EditMs;
    state();
}

const char Fallback[] PROGMEM = R"HTML(<!doctype html><html lang="ru"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>DigitalHairClip</title><main><h1>DigitalHairClip</h1>
<form><label>Текст <input name="status" maxlength="120" required></label>
<button>Отправить</button></form><p role="status"></p></main>
<script>
const form=document.querySelector('form'), message=document.querySelector('[role=status]');
async function refresh(){
  const response=await fetch('/api/state');
  if(response.ok)form.status.value=(await response.json()).statusText;
}
let lastActivity=0;
form.addEventListener('input',()=>{
  if(Date.now()-lastActivity<15000)return;
  lastActivity=Date.now();
  fetch('/api/session/activity',{method:'POST'}).catch(()=>{});
});
form.onsubmit=async e=>{
  e.preventDefault();
  try {
    const r=await fetch('/api/status',{method:'PUT',headers:{'Content-Type':'application/json'},
      body:JSON.stringify({statusText:form.status.value})});
    message.textContent=r.ok?'Сохранено на заколке':'Ошибка сохранения: '+r.status;
  } catch { message.textContent='Нет связи с заколкой'; }
};
refresh().catch(()=>{});
</script></html>)HTML";

void configureRoutes() {
    server.on("/api/state", HTTP_GET, [] { if (editor()) state(); });
    server.on("/api/status", HTTP_PUT, saveStatus);
    server.on("/api/session/end", HTTP_POST, [] {
        if (!editor()) return;
        server.send(204);
        stopRadio();
    });
    server.on("/api/session/activity", HTTP_POST, [] {
        if (!editor()) return;
        radioEnd = millis() + EditMs;
        server.send(204);
    });
    server.on("/api/statuses", HTTP_GET, [] {
        if (!editor()) return;
        DynamicJsonDocument catalog(DocumentBytes);
        if (!readState(catalog, catalogPath(server.arg("mode") == "moods"))) catalog.to<JsonArray>();
        reply(200, catalog);
    });
    server.on("/api/statuses", HTTP_PUT, [] {
        if (!editor()) return;
        String body = server.arg("plain");
        DynamicJsonDocument catalog(DocumentBytes);
        if (body.length() > 12500 || deserializeJson(catalog, body) ||
            !catalog.is<JsonArray>() || catalog.size() > 12) return error(400, "invalid_catalog");
        for (auto entry : catalog.as<JsonArrayConst>()) {
            if (!validStatus(entry)) return error(400, "invalid_status");
        }
        if (!save(catalog, catalogPath(server.arg("mode") == "moods"))) return error(507, "storage_write_failed");
        radioEnd = millis() + EditMs;
        reply(200, catalog);
    });
    server.on("/", HTTP_GET, [] {
        if (!editor()) return;
        File index = filesystem ? LittleFS.open("/www/index.html", "r") : File();
        if (index) server.streamFile(index, "text/html; charset=utf-8");
        else server.send_P(200, "text/html; charset=utf-8", Fallback);
    });
    server.onNotFound([] {
        if (!editor()) return;
        String path = server.uri();
        if (server.method() != HTTP_GET || path.indexOf("..") >= 0 || !filesystem) {
            return error(404, "not_found");
        }
        File asset = LittleFS.open(String("/www") + path, "r");
        if (!asset || asset.isDirectory()) return error(404, "not_found");
        const char* mime = "application/octet-stream";
        if (path.endsWith(".js")) mime = "application/javascript";
        if (path.endsWith(".css")) mime = "text/css";
        if (path.endsWith(".svg")) mime = "image/svg+xml";
        if (path.endsWith(".png")) mime = "image/png";
        if (path.endsWith(".woff2")) mime = "font/woff2";
        server.streamFile(asset, mime);
    });
}

bool ensurePassword() {
    if (wifiPassword.length() >= 12) return true;
    uint32_t randomWords[3];
    bootloader_random_enable();
    esp_fill_random(randomWords, sizeof(randomWords));
    bootloader_random_disable();
    char key[25];
    snprintf(key, sizeof(key), "%08lx%08lx%08lx",
        static_cast<unsigned long>(randomWords[0]), static_cast<unsigned long>(randomWords[1]),
        static_cast<unsigned long>(randomWords[2]));
    if (!settings.putString("wifi-key", key)) return false;
    wifiPassword = key;
    return true;
}

void provision() {
    static String line;
    while (Serial.available()) {
        char byte = Serial.read();
        if (byte == '\r') continue;
        if (byte != '\n') {
            if (line.length() < 40) line += byte;
            continue;
        }
        if (line == "KEY" && ensurePassword()) {
            Serial.printf("Wi-Fi password: %s\n", wifiPassword.c_str());
        } else if (line == "INFO") {
            Serial.printf("Network: %s, Wi-Fi: %s, mode: %s\n",
                network.c_str(), radio ? "on" : "off", moods ? "moods" : "normal");
        }
        line = "";
    }
}

void loadStart() {
    DynamicJsonDocument initial(DocumentBytes);
    if ((!readState(initial, pinPath()) || !validStatus(initial.as<JsonVariantConst>())) &&
        (!readState(initial, defaultPath()) || !validStatus(initial.as<JsonVariantConst>()))) {
        if (readState(initial, catalogPath(moods)) && initial.size()) {
            showStatus(initial[0].as<JsonVariantConst>());
            return;
        }
        initial.clear();
        initial["statusText"] = moods ? "Настроения" : "DigitalHairClip";
    }
    showStatus(initial.as<JsonVariantConst>());
}

void nextItem() {
    DynamicJsonDocument catalog(DocumentBytes);
    if (!readState(catalog, catalogPath(moods)) || !catalog.size()) {
        wakeScreen();
        return;
    }
    size_t next = 0;
    const char* current = confirmed["statusText"] | "";
    for (size_t index = 0; index < catalog.size(); ++index) {
        if (strcmp(catalog[index]["statusText"] | "", current) == 0) {
            next = (index + 1) % catalog.size();
            break;
        }
    }
    showStatus(catalog[next].as<JsonVariantConst>());
}

void sleepNow() {
    stopRadio();
    digitalWrite(Backlight, LOW);
    display.writecommand(TFT_SLPIN);
    if (esp_sleep_enable_ext0_wakeup(GPIO_NUM_14, 0) == ESP_OK) {
        rtc_gpio_pullup_en(GPIO_NUM_14);
        rtc_gpio_pulldown_dis(GPIO_NUM_14);
        esp_deep_sleep_start();
    }
}

struct Button {
    explicit Button(int gpio) : pin(gpio) {}

    int pin;
    bool sampled = HIGH;
    bool stable = HIGH;
    bool held = false;
    uint32_t changed = 0;
    uint32_t pressed = 0;
    uint32_t released = 0;
    unsigned taps = 0;

    // 1 = single tap, 3 = triple tap, 4 = hold.
    int read() {
        bool level = digitalRead(pin);
        uint32_t now = millis();
        if (level != sampled) {
            sampled = level;
            changed = now;
        }
        if (sampled != stable && now - changed >= 25) {
            stable = sampled;
            if (stable == LOW) {
                pressed = now;
                held = false;
            } else if (held) {
                return 4;
            } else {
                released = now;
                if (++taps == 3) {
                    taps = 0;
                    return 3;
                }
            }
        }
        if (stable == LOW && !held && now - pressed >= HoldMs) {
            held = true;
            taps = 0;
        }
        if (stable == HIGH && sampled == HIGH && taps && now - released >= TapMs) {
            int result = taps == 1 ? 1 : 0;
            taps = 0;
            return result;
        }
        return 0;
    }

    bool idle() const { return stable == HIGH && sampled == HIGH && !taps; }
};

Button power{PowerButton};
Button selectButton{SelectButton};
}

void setup() {
    Serial.begin(115200);
    rtc_gpio_deinit(GPIO_NUM_14);
    pinMode(PowerButton, INPUT_PULLUP);
    pinMode(SelectButton, INPUT_PULLUP);
    bool fromSleep = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0;
    bool wakeHeld = true;
    if (fromSleep) {
        uint32_t wakeStart = millis();
        while (digitalRead(PowerButton) == LOW && millis() - wakeStart < HoldMs) delay(5);
        wakeHeld = millis() - wakeStart >= HoldMs;
        while (digitalRead(PowerButton) == LOW) delay(5);
    }
    settings.begin("hairclip", false);
    wifiPassword = settings.getString("wifi-key");
    moods = settings.getBool("moods");
    char name[22];
    snprintf(name, sizeof(name), "HairClip-%06lX",
        static_cast<unsigned long>((ESP.getEfuseMac() >> 24) & 0xffffff));
    network = name;
    WiFi.persistent(false);
    WiFi.mode(WIFI_OFF);
    filesystem = LittleFS.begin(false);
    if (!filesystem && LittleFS.format()) filesystem = LittleFS.begin(false);
    pinMode(15, OUTPUT);
    digitalWrite(15, HIGH);
    pinMode(Backlight, OUTPUT);
    display.init();
    // USB-C faces the rear on both clips.
    display.setRotation(1);
    configureRoutes();
    if (!wakeHeld) sleepNow();
    loadStart();
    Serial.println("DigitalHairClip. Commands: KEY, INFO");
}

void loop() {
    provision();
    int powerAction = power.read();
    if (powerAction == 4) sleepNow();
    if (powerAction == 3) {
        if (radio) stopRadio();
        else if (ensurePassword()) startRadio();
    }

    int selectAction = selectButton.read();
    if (selectAction == 1) nextItem();
    if (selectAction == 3) {
        moods = !moods;
        settings.putBool("moods", moods);
        loadStart();
    }
    if (selectAction == 4) {
        Serial.println(save(confirmed, pinPath()) ? "Startup item saved" : "Startup item not saved");
        wakeScreen();
    }

    if (radio && due(radioEnd)) stopRadio();
    if (radio) server.handleClient();
    if (screen && due(screenEnd)) {
        screen = false;
        digitalWrite(Backlight, LOW);
    }
    draw();
    if (!screen && !radio && power.idle() && selectButton.idle()) sleepNow();
    delay(5);
}
