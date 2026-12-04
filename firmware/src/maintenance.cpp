#include "maintenance.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_arduino_version.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#include <atomic>
#include <time.h>

#if MBEDTLS_VERSION_MAJOR >= 3
#define mbedtls_sha256_starts_ret mbedtls_sha256_starts
#define mbedtls_sha256_update_ret mbedtls_sha256_update
#define mbedtls_sha256_finish_ret mbedtls_sha256_finish
#endif

#ifndef HAIRCLIP_BUILD
#define HAIRCLIP_BUILD 1
#endif

namespace {
constexpr auto Board = "lilygo-t-display-s3-library-v1";
constexpr auto ConnectTimeout = 20000u;
enum class Phase { Idle, Checking, Downloading, Installing, Current, Restarting, Failed };

std::atomic<Phase> phase{Phase::Idle};
std::atomic<int> progress{0};
std::atomic<const char*> failure{""};
std::atomic<uint32_t> restartAt{0};
uint32_t connectAt;
bool connecting = false;
bool upstreamRequested = false;
bool internetSharing = false;
bool sharingChecked = false;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
bool sharingDnsReady = false;
#endif

void stopInternetSharing() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    if (internetSharing) WiFi.AP.enableNAPT(false);
#endif
    internetSharing = false;
    sharingChecked = false;
}

void startInternetSharing() {
    sharingChecked = true;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    const uint32_t mask = uint32_t(WiFi.subnetMask()) & uint32_t(IPAddress(255, 255, 255, 0));
    if (sharingDnsReady && mask && (uint32_t(WiFi.localIP()) & mask) != (uint32_t(WiFi.softAPIP()) & mask))
        internetSharing = WiFi.AP.enableNAPT(true);
#endif
}
bool connectFailed = false;
bool scanStarted = false;
bool hasNetworkList = false;

void json(WebServer& server, int code, const JsonDocument& doc) {
    String body;
    serializeJson(doc, body);
    server.sendHeader("Cache-Control", "no-store");
    server.send(code, "application/json; charset=utf-8", body);
}

void error(WebServer& server, int code, const char* reason) {
    StaticJsonDocument<128> doc;
    doc["error"] = reason;
    json(server, code, doc);
}

void fail(const char* reason) {
    failure = reason;
    phase = Phase::Failed;
}

String readConfig(const char* path, size_t limit) {
    File file = LittleFS.open(path, "r");
    if (!file || file.size() > limit) return {};
    String value = file.readString();
    value.trim();
    return value;
}

bool hexDigest(const char* value, uint8_t (&digest)[32]) {
    if (strlen(value) != 64) return false;
    for (size_t i = 0; i < sizeof(digest); ++i) {
        char pair[]{value[2 * i], value[2 * i + 1], 0};
        if (!isxdigit(pair[0]) || !isxdigit(pair[1])) return false;
        digest[i] = strtoul(pair, nullptr, 16);
    }
    return true;
}

bool openHttps(HTTPClient& request, WiFiClientSecure& tls, const String& url) {
    if (!url.startsWith("https://") || url.indexOf('@') >= 0) return false;
    request.setConnectTimeout(8000);
    request.setTimeout(8000);
    request.useHTTP10();
    return request.begin(tls, url) && request.GET() == HTTP_CODE_OK;
}

const char* writeFirmware(HTTPClient& request, size_t size, const uint8_t* expected) {
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    if (!slot || size == 0 || size > slot->size) return "invalid_size";
    if (request.getSize() != static_cast<int>(size)) return "size_mismatch";
    esp_ota_handle_t handle;
    if (esp_ota_begin(slot, size, &handle) != ESP_OK) return "flash_begin";

    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash);
    mbedtls_sha256_starts_ret(&hash, 0);
    auto& stream = request.getStream();
    const char* problem = nullptr;
    uint8_t buffer[2048];
    size_t written = 0;
    uint32_t lastData = millis(), started = lastData;
    while (written < size) {
        if (millis() - started > 180000 || millis() - lastData > 10000) {
            problem = "download_timeout";
            break;
        }
        size_t available = stream.available();
        if (available == 0) {
            if (!request.connected()) {
                problem = "download_interrupted";
                break;
            }
            delay(10);
            continue;
        }
        size_t length = std::min(std::min(available, sizeof(buffer)), size - written);
        int received = stream.read(buffer, length);
        if (received <= 0) {
            delay(10);
            continue;
        }
        if (esp_ota_write(handle, buffer, received) != ESP_OK) {
            problem = "flash_write";
            break;
        }
        mbedtls_sha256_update_ret(&hash, buffer, received);
        written += received;
        lastData = millis();
        progress = written >= size ? 99 : written * 99 / size;
        delay(1);
    }
    uint8_t actual[32];
    mbedtls_sha256_finish_ret(&hash, actual);
    mbedtls_sha256_free(&hash);
    if (!problem && memcmp(actual, expected, sizeof(actual))) problem = "checksum_mismatch";
    if (problem) {
        esp_ota_abort(handle);
        return problem;
    }

    phase = Phase::Installing;
    if (esp_ota_end(handle) != ESP_OK) return "invalid_image";
    if (esp_ota_set_boot_partition(slot) != ESP_OK) return "boot_partition";
    return nullptr;
}

void install() {
    String url = readConfig("/ota-url.txt", 512);
    String ca = readConfig("/ota-ca.pem", 8192);
    if (!url.startsWith("https://") || !ca.startsWith("-----BEGIN CERTIFICATE-----")) {
        return fail("source_unconfigured");
    }
    configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
    uint32_t start = millis();
    while (time(nullptr) < 1700000000 && millis() - start < 12000) delay(100);
    if (time(nullptr) < 1700000000) return fail("time_unavailable");

    WiFiClientSecure tls;
    tls.setCACert(ca.c_str());
    HTTPClient manifest;
    if (!openHttps(manifest, tls, url)) return fail("source_unreachable");
    int length = manifest.getSize();
    if (length <= 0 || length > 2048) return fail("invalid_manifest");
    StaticJsonDocument<1536> info;
    if (deserializeJson(info, manifest.getString()) ||
        strcmp(info["board"] | "", Board) || !info["build"].is<unsigned>()) {
        return fail("invalid_manifest");
    }
    manifest.end();
    if (info["build"].as<unsigned>() <= HAIRCLIP_BUILD) {
        phase = Phase::Current;
        return;
    }

    uint8_t checksum[32];
    if (!info["size"].is<unsigned>() || !hexDigest(info["sha256"] | "", checksum)) {
        return fail("invalid_manifest");
    }
    String image = info["url"] | "";
    HTTPClient request;
    phase = Phase::Downloading;
    if (!openHttps(request, tls, image)) return fail("download_unreachable");
    if (const char* problem = writeFirmware(request, info["size"].as<unsigned>(), checksum)) {
        return fail(problem);
    }
    request.end();
    progress = 100;
    restartAt = millis() + 2500;
    phase = Phase::Restarting;
}

void otaTask(void*) {
    install();
    vTaskDelete(nullptr);
}

const char* phaseName(Phase state) {
    switch (state) {
        case Phase::Checking: return "checking";
        case Phase::Downloading: return "downloading";
        case Phase::Installing: return "installing";
        case Phase::Current: return "current";
        case Phase::Restarting: return "restarting";
        case Phase::Failed: return "failed";
        default: return "idle";
    }
}

void scan(WebServer& server) {
    if (maintenance::busy() || connecting) return error(server, 409, "busy");
    if (server.method() == HTTP_POST) {
        if (server.arg("plain") != "{}") return error(server, 400, "invalid_request");
        if (!scanStarted || WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
            WiFi.scanDelete();
            hasNetworkList = false;
            scanStarted = WiFi.scanNetworks(true, false) != WIFI_SCAN_FAILED;
            if (!scanStarted) return error(server, 503, "scan_failed");
        }
        server.send(202);
        return;
    }
    DynamicJsonDocument doc(4096);
    int count = WiFi.scanComplete();
    if (scanStarted && count == WIFI_SCAN_RUNNING) {
        doc["scanning"] = true;
    } else if (scanStarted && count < 0) {
        scanStarted = false;
        return error(server, 503, "scan_failed");
    } else {
        doc["scanning"] = false;
        auto networks = doc.createNestedArray("networks");
        for (int index = 0; scanStarted && index < count && networks.size() < 24; ++index) {
            String name = WiFi.SSID(index);
            auto type = WiFi.encryptionType(index);
            if (name.isEmpty() || type == WIFI_AUTH_WPA2_ENTERPRISE || type == WIFI_AUTH_WEP) continue;
            auto item = networks.createNestedObject();
            item["name"] = name;
            item["signal"] = WiFi.RSSI(index);
            item["secured"] = type != WIFI_AUTH_OPEN;
            item["id"] = index;
        }
        hasNetworkList = scanStarted;
    }
    json(server, 200, doc);
}

void connect(WebServer& server) {
    if (maintenance::busy() || connecting) return error(server, 409, "busy");
    StaticJsonDocument<256> doc;
    if (server.arg("plain").length() > 220 || deserializeJson(doc, server.arg("plain")) ||
        !doc["id"].is<int>() || !doc["password"].is<const char*>()) {
        return error(server, 400, "invalid_network");
    }
    int id = doc["id"];
    const char* password = doc["password"];
    int count = WiFi.scanComplete();
    if (!hasNetworkList || id < 0 || id >= count) return error(server, 400, "scan_required");
    String name = WiFi.SSID(id);
    int channel = WiFi.channel(id);
    uint8_t bssid[6];
    memcpy(bssid, WiFi.BSSID(id), sizeof(bssid));
    bool secured = WiFi.encryptionType(id) != WIFI_AUTH_OPEN;
    size_t size = strlen(password);
    if (name.isEmpty() || (secured && (size < 8 || size > 63))) {
        return error(server, 400, "invalid_password");
    }
    server.send(202);
    stopInternetSharing();
    WiFi.disconnect(false, false);
    WiFi.setAutoReconnect(false);
    WiFi.begin(name.c_str(), secured ? password : nullptr, channel, bssid);
    connectAt = millis();
    upstreamRequested = true;
    connecting = true;
    connectFailed = false;
}

void connection(WebServer& server) {
    StaticJsonDocument<256> doc;
    bool connected = upstreamRequested && WiFi.status() == WL_CONNECTED;
    if (connectFailed) doc["error"] = "connection_failed";
    doc["connected"] = connected;
    doc["connecting"] = connecting;
    doc["internetSharing"] = internetSharing && connected;
    if (connected) doc["name"] = WiFi.SSID();
    json(server, 200, doc);
}
}

namespace maintenance {
bool isInternetSharing() {
    return internetSharing;
}

void prepareInternetSharing() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    const IPAddress address(192, 168, 4, 1);
    sharingDnsReady = WiFi.softAPConfig(address, address, IPAddress(255, 255, 255, 0),
        IPAddress(192, 168, 4, 2), IPAddress(8, 8, 4, 4));
#endif
}

bool busy() {
    auto state = phase.load();
    return state == Phase::Checking || state == Phase::Downloading ||
        state == Phase::Installing || state == Phase::Restarting;
}

bool rebootReady() {
    return phase == Phase::Restarting && static_cast<int32_t>(millis() - restartAt.load()) >= 0;
}

void tick() {
    if (!upstreamRequested) return;
    if (WiFi.status() == WL_CONNECTED) {
        connecting = false;
        if (!sharingChecked) startInternetSharing();
        return;
    }
    if (sharingChecked) stopInternetSharing();
    if (!connecting) return;
    if (millis() - connectAt > ConnectTimeout) {
        connecting = false;
        upstreamRequested = false;
        connectFailed = true;
        WiFi.disconnect(false, false);
    }
}

void reset() {
    stopInternetSharing();
    phase = Phase::Idle;
    progress = 0;
    failure = "";
    connecting = false;
    upstreamRequested = false;
    connectFailed = false;
    scanStarted = false;
    hasNetworkList = false;
    WiFi.scanDelete();
}

void routes(WebServer& server) {
    const char* headers[] = {"Content-Type", "X-HairClip-Media", "Range"};
    server.collectHeaders(headers, 3);
    server.on("/api/wifi/scan", HTTP_ANY, [&server] {
        if (server.method() == HTTP_POST && server.header("Content-Type") != "application/json") {
            return error(server, 415, "json_required");
        }
        if (server.method() == HTTP_GET || server.method() == HTTP_POST) scan(server);
        else error(server, 405, "method");
    });
    server.on("/api/wifi/connect", HTTP_POST, [&server] {
        if (server.header("Content-Type") != "application/json") return error(server, 415, "json_required");
        connect(server);
    });
    server.on("/api/wifi/status", HTTP_GET, [&server] { connection(server); });
    server.on("/api/wifi/disconnect", HTTP_POST, [&server] {
        if (server.header("Content-Type") != "application/json") return error(server, 415, "json_required");
        if (server.arg("plain") != "{}") return error(server, 400, "invalid_request");
        if (busy()) return error(server, 409, "busy");
        if (!WiFi.enableSTA(false)) return error(server, 503, "disconnect_failed");
        upstreamRequested = false;
        connecting = false;
        connectFailed = false;
        stopInternetSharing();
        connection(server);
    });
    server.on("/api/ota", HTTP_GET, [&server] {
        StaticJsonDocument<256> doc;
        doc["phase"] = phaseName(phase.load());
        doc["progress"] = progress.load();
        doc["build"] = HAIRCLIP_BUILD;
        doc["error"] = failure.load();
        json(server, 200, doc);
    });
    server.on("/api/ota", HTTP_POST, [&server] {
        if (server.header("Content-Type") != "application/json") return error(server, 415, "json_required");
        if (server.arg("plain") != "{}") return error(server, 400, "invalid_request");
        if (busy()) return error(server, 409, "busy");
        if (!upstreamRequested || WiFi.status() != WL_CONNECTED) return error(server, 409, "wifi_required");
        progress = 0;
        failure = "";
        phase = Phase::Checking;
        if (xTaskCreate(otaTask, "hairclip-ota", 16384, nullptr, 1, nullptr) != pdPASS) {
            fail("task_failed");
            return error(server, 503, "task_failed");
        }
        server.send(202);
    });
}
}
