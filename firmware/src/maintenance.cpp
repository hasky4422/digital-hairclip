#include "maintenance.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WebServer.h>
#include <esp_ota_ops.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>

namespace {
constexpr auto Board = "lilygo-t-display-s3-library-v1";
constexpr auto ReleaseManifest = "https://raw.githubusercontent.com/hasky4422/digital-hairclip/main/ota/manifest.json";
// Public P-256 key. The private key stays in the release machine's user key store.
constexpr uint8_t PublicKey[] = {
    0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02,
    0x01, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07, 0x03,
    0x42, 0x00, 0x04, 0x2f, 0x78, 0x8d, 0x1e, 0x7a, 0x96, 0x8d, 0xb1, 0x9f,
    0xba, 0x9d, 0x53, 0x72, 0xaf, 0xc9, 0x98, 0xd3, 0xc3, 0x15, 0xf1, 0xad,
    0xd3, 0xcc, 0x35, 0x2b, 0x71, 0x66, 0x0a, 0x53, 0xcd, 0x87, 0xd1, 0x39,
    0x02, 0x2e, 0xbd, 0x10, 0xac, 0x7c, 0x13, 0x08, 0x95, 0x39, 0x93, 0x50,
    0xc4, 0x44, 0x8e, 0x4f, 0x37, 0x93, 0x9f, 0x3f, 0x55, 0x82, 0x43, 0x53,
    0x5a, 0xea, 0xae, 0x18, 0x73, 0x74, 0xb4
};
esp_ota_handle_t handle = 0;
const esp_partition_t* slot = nullptr;
mbedtls_sha256_context hash;
size_t expectedSize, written;
uint8_t expectedDigest[32];
const char* failure = "missing_image";
bool complete = false, restarting = false;
uint32_t restartAt;
int lastProgress;
void (*show)(int);

void fail(const char* reason) {
    if (handle) {
        esp_ota_abort(handle);
        handle = 0;
        mbedtls_sha256_free(&hash);
        show(-1);
    }
    complete = false;
    failure = reason;
}

bool decodeHex(const char* text, uint8_t* dest, size_t length) {
    if (strlen(text) != length * 2) return false;
    for (size_t i = 0; i < length; ++i) {
        char pair[]{text[2*i], text[2*i+1], 0};
        if (!isxdigit(pair[0]) || !isxdigit(pair[1])) return false;
        dest[i] = strtoul(pair, nullptr, 16);
    }
    return true;
}

bool verifySignature(const JsonDocument& meta) {
    const char* digest = meta["sha256"] | "";
    const char* signature = meta["signature"] | "";
    const size_t len = strlen(signature) / 2;
    uint8_t der[72], messageHash[32];
    if (len < 8 || len > sizeof(der) || !decodeHex(signature, der, len) ||
        !decodeHex(digest, expectedDigest, sizeof(expectedDigest))) return false;
    const String message = String(Board) + ":" + meta["build"].as<unsigned>() + ":" + expectedSize + ":" + digest;
    if (mbedtls_sha256(reinterpret_cast<const uint8_t*>(message.c_str()), message.length(), messageHash, 0)) return false;
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    bool valid = !mbedtls_pk_parse_public_key(&key, PublicKey, sizeof(PublicKey)) &&
        !mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, messageHash, sizeof(messageHash), der, len);
    mbedtls_pk_free(&key);
    return valid;
}

void beginImage(WebServer& server) {
    fail("invalid_manifest");
    const String header = server.header("X-HairClip-Update");
    StaticJsonDocument<640> meta;
    if (header.length() > 512 || deserializeJson(meta, header) ||
        strcmp(meta["board"] | "", Board) || !meta["build"].is<unsigned>() ||
        !meta["size"].is<unsigned>()) return;
    if (meta["build"].as<unsigned>() <= HAIRCLIP_BUILD) return fail("old_build");
    slot = esp_ota_get_next_update_partition(nullptr);
    expectedSize = meta["size"].as<unsigned>();
    if (!slot || !expectedSize || expectedSize > slot->size) return fail("invalid_size");
    if (!verifySignature(meta)) return fail("invalid_signature");
    esp_ota_handle_t pending;
    if (esp_ota_begin(slot, expectedSize, &pending) != ESP_OK) return fail("flash_begin");
    handle = pending;
    written = 0;
    failure = nullptr;
    mbedtls_sha256_init(&hash);
    if (mbedtls_sha256_starts(&hash, 0)) return fail("hash_error");
    show(lastProgress = 0);
}

void receive(WebServer& server) {
    auto& part = server.upload();
    if (part.status == UPLOAD_FILE_ABORTED) return fail("interrupted");
    if (part.status == UPLOAD_FILE_START) {
        if (part.name != "firmware" || handle) return fail("invalid_upload");
        return beginImage(server);
    }
    if (failure || !handle) return;
    if (part.status == UPLOAD_FILE_WRITE) {
        if (!part.currentSize) return;
        if (part.currentSize > expectedSize - written) return fail("size_mismatch");
        if (esp_ota_write(handle, part.buf, part.currentSize) != ESP_OK) return fail("flash_write");
        if (mbedtls_sha256_update(&hash, part.buf, part.currentSize)) return fail("hash_error");
        written += part.currentSize;
        const int progress = written * 100 / expectedSize;
        if (progress >= lastProgress + 5) show(lastProgress = progress);
    } else if (part.status == UPLOAD_FILE_END) {
        uint8_t digest[32];
        if (written != expectedSize) return fail("size_mismatch");
        if (mbedtls_sha256_finish(&hash, digest) || memcmp(digest, expectedDigest, sizeof(digest)))
            return fail("checksum_mismatch");
        complete = true;
    }
}

void finish(WebServer& server) {
    if (handle && complete) {
        const auto result = esp_ota_end(handle);
        handle = 0;
        mbedtls_sha256_free(&hash);
        complete = false;
        if (result != ESP_OK) failure = "invalid_image";
        else if (esp_ota_set_boot_partition(slot) != ESP_OK) failure = "boot_partition";
        else {
            restarting = true;
            restartAt = millis() + 2500;
            show(101);
            server.send(200, "application/json", R"({"restarting":true})");
            return;
        }
        show(-1);
    }
    fail(failure ? failure : "invalid_upload");
    server.send(400, "application/json", String("{\"error\":\"") + failure + "\"}");
}
}

namespace maintenance {
// WebServer parses multipart synchronously inside handleClient(). A malformed
// request can return without either the completion or abort callback.
void handleClient(WebServer& server) {
    server.handleClient();
    if (handle) fail("interrupted");
}
bool busy() { return restarting || handle; }
bool rebootReady() { return restarting && static_cast<int32_t>(millis() - restartAt) >= 0; }
void reset() { fail("missing_image"); }

void routes(WebServer& server, void (*displayProgress)(int)) {
    show = displayProgress;
    const char* headers[] = {"Content-Type", "X-HairClip-Media", "Range", "X-HairClip-Update"};
    server.collectHeaders(headers, 4);
    server.on("/api/ota", HTTP_GET, [&server] {
        StaticJsonDocument<1152> doc;
        doc["build"] = HAIRCLIP_BUILD;
        doc["board"] = Board;
        const auto* target = esp_ota_get_next_update_partition(nullptr);
        doc["maxSize"] = target ? target->size : 0;
        doc["defaultUrl"] = ReleaseManifest;
        doc["url"] = ReleaseManifest;
        if (LittleFS.exists("/ota-url.txt")) {
            File file = LittleFS.open("/ota-url.txt", "r");
            if (file && file.size() <= 512) {
                String url = file.readString();
                url.trim();
                if (url.startsWith("https://")) doc["url"] = url;
            }
        }
        String body;
        serializeJson(doc, body);
        server.sendHeader("Cache-Control", "no-store");
        server.send(200, "application/json", body);
    });
    server.on("/api/ota", HTTP_POST, [&server] { finish(server); }, [&server] { receive(server); });
}
}
