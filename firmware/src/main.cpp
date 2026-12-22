#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <MD5Builder.h>
#include <Preferences.h>
#include <TFT_eSPI.h>
#include <U8g2lib.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_timer.h>
#include "playback_power.h"
#include <driver/rtc_io.h>
#include <driver/gpio.h>
#include <soc/usb_serial_jtag_reg.h>
#include <soc/gpio_reg.h>
#include <esp_sleep.h>
#include <esp_ota_ops.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <src/webp/decode.h>
#include <esp_lcd_io_i80.h>
#include <esp_lcd_panel_io.h>
#include <esp32-hal-cpu.h>
#include <esp_partition.h>
#include <esp32s3/rom/tjpgd.h>
#if __has_include(<miniz.h>)
#include <miniz.h>
#else
#include <esp32s3/rom/miniz.h>
#endif
#include <bootloader_random.h>
#include <mbedtls/base64.h>
#include <memory>
#include <vector>
#include "maintenance.h"
#include "text_motion.h"
#include "embedded_editor.h"
#define PLM_NO_STDIO
#include "pl_mpeg.h"

#include <esp_netif.h>
#include "webp_encoder.h"
namespace {
constexpr int UserButton = 14;
constexpr int BootButton = 0;
constexpr uint32_t HoldMs = 900;
constexpr uint32_t PowerHoldMs = 3000;
constexpr uint32_t TapMs = 420;
constexpr int Backlight = 38;
uint8_t brightness = 16;
constexpr int BatteryAdc = 4;
constexpr uint32_t BatteryShowMs = 2000;
constexpr uint32_t BatteryLogInterval = 120000;
constexpr size_t BatteryLogLimit = 65536;
constexpr auto BatteryLogPath = "/battery-log-v5.csv";
constexpr auto BatteryLogV4Path = "/battery-log-v4.csv";
constexpr auto BatteryLogV3Path = "/battery-log-v3.csv";
constexpr auto ChargeLogPath = "/charge-log.csv";
constexpr auto BatteryLogV2Path = "/battery-log-v2.csv";
constexpr auto PreviousBatteryLogPath = "/battery-log.csv";
constexpr uint32_t BatteryReleaseDebounceMs = 40;
constexpr uint32_t PowerAnimationMs = 1300;
constexpr uint32_t WifiDetailsMs = 30000;
constexpr int MediaWidth = 32;
constexpr int MediaHeight = 16;
constexpr size_t FrameBytes = MediaWidth * MediaHeight * 2;
constexpr size_t DocumentBytes = 16000;
constexpr uint32_t EditMs = 300000;
constexpr unsigned DisplayWidth = 320;
constexpr unsigned DisplayHeight = 170;
constexpr size_t RawCardBytes = DisplayWidth * DisplayHeight * sizeof(uint16_t);
constexpr size_t FrameDmaAlignment = 64;
static_assert(RawCardBytes % FrameDmaAlignment == 0);
constexpr size_t CardMagicBytes = 4;
constexpr size_t MaxJpegBytes = 32000;
constexpr size_t MaxMediaBytes = 3000000;
// DHC1, DHF1 and DHB1 are read one frame or 64 KiB block at a time.
constexpr size_t MaxStreamBytes = 5000000;
constexpr size_t CatalogReserve = 32768;
constexpr unsigned MaxMediaFrames = 900;

TFT_eSPI display;
U8G2_SSD1306_128X64_NONAME_F_HW_I2C textCanvas(U8G2_R0);
WebServer server(IPAddress(192, 168, 4, 1), 80);
Preferences settings;
DynamicJsonDocument confirmed(DocumentBytes);
String wifiPassword;
String network;
bool radio = false;
bool filesystem = false;
bool shuttingDown = false;
bool wakeButtonLatched = false;
bool developerMode = false;
bool batteryLogging = false;
enum class ChargeTest { Idle, Timing, FinalReading };
ChargeTest chargeTest = ChargeTest::Idle;
unsigned chargeStartMv = 0;
uint32_t chargeSeconds = 0;
bool usbHostActive = false;
bool externalPower = false;
int batteryLevel = -1;
int beforeUsb = -1;
bool learningArmed = false;
const char* learningStatus = "idle";
constexpr auto BatteryArmedKey = "bat-armed";
constexpr auto BatteryCalibrationKey = "bat-learn1";
constexpr unsigned DefaultFullMv = 4200;
constexpr unsigned MinimumFullSampleMv = 4050;
constexpr unsigned MaximumFullSampleMv = 4250;
constexpr uint8_t BatteryLearningVotes = 3;
struct BatteryCalibration {
    uint16_t fullMv = 0;
    uint16_t candidateMv = 0;
    uint8_t votes = 0;
    uint8_t brightnessStep = 0;
};
BatteryCalibration batteryCalibration;
uint32_t idleSleepCount = 0, idleSleepMs = 0;
constexpr uint32_t MinimumNapMs = 5;
unsigned presetCpuMHz = 0; // 0 selects automatic playback speed
uint32_t batteryRun, batteryRunStart, nextBatterySample;
bool moods = false;
bool rightSide = false;
uint32_t radioEnd, shownSince, nextDraw;
bool paintPending = true;
uint32_t batteryUntil;
uint32_t wifiDetailsUntil;
bool batteryVisible = false;
bool wifiDetailsVisible = false;
File playingMedia;
bool playingRaw = false;
uint8_t jpegBytes[MaxJpegBytes];
uint16_t* decodedFrame = nullptr;
bool decodedFrameDmaCompatible = false;
plm_video_t* presetVideo = nullptr;
void presentMotionFrame();
void releaseDisplayDma();

const EditorAsset* findPreset(const char* id) {
    if (!id || !*id || strlen(id) > 20 || strspn(id, "0123456789") != strlen(id)) return nullptr;
    String path = String("/media/pin-") + id + ".m1v";
    for (const auto& asset : EditorAssets) if (path == asset.path && LittleFS.exists(asset.path)) return &asset;
    return nullptr;
}

bool inflateBytes(File& file, uint32_t size, uint8_t* pixels, size_t capacity);

bool packedMovie(File& file, uint32_t& rawSize) {
    char magic[4];
    if (file.read(reinterpret_cast<uint8_t*>(magic), 4) == 4 && !memcmp(magic, "DHZV", 4)) {
        rawSize = 0;
        if (file.read(reinterpret_cast<uint8_t*>(&rawSize), 4) != 4) rawSize = 0;
        return true;
    }
    file.seek(0);
    return false;
}

uint8_t* readMovie(File& file, uint32_t& size) {
    if (!file || file.size() > MaxMediaBytes) return nullptr;
    size = file.size();
    bool packed = packedMovie(file, size);
    if (!size || size > MaxMediaBytes) return nullptr;
    auto* bytes = static_cast<uint8_t*>(ps_malloc(size));
    if (!bytes) return nullptr;
    bool ok = packed ? inflateBytes(file, file.size() - file.position(), bytes, size)
                     : file.read(bytes, size) == size;
    if (ok) return bytes;
    free(bytes);
    return nullptr;
}

struct VideoTiming {
    uint32_t frames = 0, overBudget = 0, shortGap = 0;
    uint32_t windows=0, pixels=0, skipped=0, cached=0;
    uint64_t decodeUs = 0, colorUs = 0, transferUs = 0;
};
VideoTiming liveVideoTiming;
struct PlaybackInterval {
    uint32_t startMs, sleepMs, sleepCount, draws;
    uint64_t drawUs;
    VideoTiming movie;
};
PlaybackInterval playbackInterval{};

void resetPanelInterval();
void resetPlaybackInterval() {
    resetPanelInterval();
    playbackInterval = {};
    playbackInterval.startMs = millis();
    playbackInterval.sleepMs = idleSleepMs;
    playbackInterval.sleepCount = idleSleepCount;
}
bool videoProfiling = false;
uint32_t videoProfileStarted, videoProfileSleepMs;

// Quantize before clipping. All possible 8-bit Y/Cb/Cr inputs fit these
// biased table indices, including out-of-studio-range MPEG samples.
struct QuantizedColors {
    uint16_t red[128], green[256], blue[128];
    QuantizedColors() {
        for (int i = 0; i < 128; ++i) {
            red[i] = std::clamp(i - 40, 0, 31) << 11;
            blue[i] = std::clamp(i - 40, 0, 31);
        }
        for (int i = 0; i < 256; ++i)
            green[i] = std::clamp(i - 80, 0, 63) << 5;
    }
};
QuantizedColors videoColors;

static inline __attribute__((always_inline)) uint16_t videoPixel(uint8_t y, int red, int green, int blue) {
    const int luma = 298 * (y - 16) + 128;
    return videoColors.red[40 + ((luma + red) >> 11)] |
           videoColors.green[80 + ((luma + green) >> 10)] |
           videoColors.blue[40 + ((luma + blue) >> 11)];
}

__attribute__((optimize("O3"))) void convertVideoFrame(const plm_frame_t& frame, const uint32_t* dirty, unsigned first, unsigned end) {
    static_assert(DisplayWidth % 2 == 0 && DisplayHeight % 2 == 0);
    for (unsigned row = first; row < end; row += 2) {
        uint32_t mask = dirty[row/16];
        const uint8_t* top = frame.y.data + row * frame.y.width;
        const uint8_t* bottom = top + frame.y.width;
        const uint8_t* cbRow = frame.cb.data + (row / 2) * frame.cb.width;
        const uint8_t* crRow = frame.cr.data + (row / 2) * frame.cr.width;
        auto* topPixels = decodedFrame + row * DisplayWidth;
        auto* bottomPixels = topPixels + DisplayWidth;
        while (mask) {
            const unsigned left = __builtin_ctz(mask)*16;
            mask &= mask-1;
            for (unsigned x = left; x < left+16; x += 2) {
                const int cb = cbRow[x / 2] - 128;
                const int cr = crRow[x / 2] - 128;
                const int red = 409 * cr;
                const int green = -100 * cb - 208 * cr;
                const int blue = 516 * cb;
                topPixels[x] = videoPixel(top[x], red, green, blue);
                topPixels[x + 1] = videoPixel(top[x + 1], red, green, blue);
                bottomPixels[x] = videoPixel(bottom[x], red, green, blue);
                bottomPixels[x + 1] = videoPixel(bottom[x + 1], red, green, blue);
            }
        }
    }
}

bool verifyVideoColors(const plm_frame_t& frame) {
    for (unsigned row = 0; row < DisplayHeight; ++row) {
        const auto* y = frame.y.data + row * frame.y.width;
        const unsigned chroma = (row / 2) * frame.cb.width;
        for (unsigned x = 0; x < DisplayWidth; ++x) {
            const int cb = frame.cb.data[chroma + x / 2] - 128;
            const int cr = frame.cr.data[chroma + x / 2] - 128;
            const int luma = 298 * (y[x] - 16) + 128;
            const unsigned r = constrain((luma + 409 * cr) >> 8, 0, 255);
            const unsigned g = constrain((luma - 100 * cb - 208 * cr) >> 8, 0, 255);
            const unsigned b = constrain((luma + 516 * cb) >> 8, 0, 255);
            const unsigned expected = ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
            if (decodedFrame[row * DisplayWidth + x] != expected) return false;
        }
    }
    return true;
}

#include "motion.h"
void resetPanelInterval() { intervalPanel={}; }

static bool openMovie(uint8_t* bytes, size_t size) {
    if (!bytes) return false;
    auto* buffer = plm_buffer_create_with_memory(bytes, size, true);
    if (!buffer) { free(bytes); return false; }
    presetVideo = plm_video_create_with_buffer(buffer, true);
    if (!presetVideo) return false;
    plm_video_set_no_delay(presetVideo, true);
    forceRedraw=true;
    costAverage=0;
    movieMHz=160;
    replayTiming = {};
    loopCache.begin(size);
    return true;
}

static bool drawMovieFrame(VideoTiming* timing, bool verify = false) {
    uint32_t started = millis();
    const uint32_t decodeStart = micros();
    Damage damage;
    if (verify) loopCache.clear();
    auto* frame = loopCache.ready ? nullptr : plm_video_decode(presetVideo);
    if (!frame && !loopCache.ready) {
        loopCache.finish();
        if (!loopCache.ready) {
            replayTiming.rewind();
            plm_video_rewind(presetVideo);
            frame = plm_video_decode(presetVideo);
            forceRedraw=true;
        }
    }
    const double rate=plm_video_get_framerate(presetVideo);
    if (!(rate>=1 && rate<=60)) return false;
    uint16_t framePeriodMs=lround(1000/rate);
    if (loopCache.ready) loopCache.exchange(damage,framePeriodMs);
    else {
        if (!frame || frame->width!=DisplayWidth || frame->height!=DisplayHeight) return false;
        auto* same=plm_video_unchanged(presetVideo);
        for (unsigned i=0;i<11;i++) damage.rows[i]=AllColumns & ~same[i];
        if (forceRedraw) damage.full();
    }
    const uint32_t colorStart = micros();
    uint32_t convertUs=0;
    displayChanges(damage,frame,convertUs);
    if (loopCache.ready) lastPanel.cached=1;
    else loopCache.exchange(damage,framePeriodMs);
    trackPanel();
    const uint32_t finished = micros();
    const uint32_t frameUs = finished - decodeStart;
    lastPanel.videoUs = frameUs;
    lastPanel.deadlineUs = framePeriodMs * 1000u;
    if (!loopCache.ready)
        replayTiming.record(!radio && !presetCpuMHz && !lastPanel.fast && frameUs >= lastPanel.deadlineUs);
    adaptSpeed(frameUs,framePeriodMs);
    if (timing) {
        auto addFrame = [&](VideoTiming& sample) {
            ++sample.frames;
            sample.decodeUs += uint32_t(colorStart - decodeStart);
            sample.colorUs += convertUs;
            sample.transferUs += uint32_t(finished - colorStart) - convertUs;
            sample.windows += lastPanel.windows;
            sample.pixels += lastPanel.pixels;
            sample.cached += lastPanel.cached;
            sample.skipped += lastPanel.skipped;
            if (frameUs >= framePeriodMs * 1000) ++sample.overBudget;
            else if (frameUs + MinimumNapMs * 1000 > framePeriodMs * 1000) ++sample.shortGap;
        };
        addFrame(*timing);
        if (timing == &playbackInterval.movie && videoProfiling && !usbHostActive && !radio)
            addFrame(liveVideoTiming);
    }
    if (verify && !verifyVideoColors(*frame)) {
        Serial.println("VIDTEST pixel mismatch");
        return false;
    }
    paintPending = true;
    nextDraw = started + framePeriodMs;
    return true;
}
bool drawPreset(const char* id, VideoTiming* timing = nullptr, bool verify = false) {
    if (!decodedFrame) return false;
    if (!presetVideo) {
        const auto* asset = findPreset(id);
        if (!asset) return false;
        File file = LittleFS.open(asset->path, FILE_READ);
        uint32_t size = 0;
        auto* bytes = readMovie(file, size);
        if (!openMovie(bytes, size)) return false;
    }
    return drawMovieFrame(timing, verify);
}

File incomingMedia;
MD5Builder mediaHash;
String uploadedMedia;
constexpr auto MediaTemporary = "/media-upload.tmp";
static String draftId, draftToken;
static bool draftUpload=false, draftTemporary=false;
static void endDraft(bool keepFile);
int uploadError = 0;
size_t uploadedBytes = 0;

bool due(uint32_t time) {
    return static_cast<int32_t>(millis() - time) >= 0;
}

void setDisplayCpuSpeed(uint32_t megahertz) {
    static uint32_t requested = 0;
    if (requested == megahertz) return;
    requested = megahertz;
    if (!setCpuFrequencyMhz(megahertz)) Serial.println("CPU frequency change unavailable.");
}

bool decode(const char* input, uint8_t* output) {
    if (!input) return false;
    size_t written = 0;
    return mbedtls_base64_decode(output, FrameBytes, &written,
        reinterpret_cast<const uint8_t*>(input), strlen(input)) == 0 &&
        written == FrameBytes;
}

struct JpegInput {
    const uint8_t* bytes;
    size_t size;
    size_t offset;
};

unsigned readJpeg(JDEC* decoder, uint8_t* target, unsigned count) {
    auto& input = *static_cast<JpegInput*>(decoder->device);
    count = std::min<size_t>(count, input.size - input.offset);
    if (target) memcpy(target, input.bytes + input.offset, count);
    input.offset += count;
    return count;
}

bool compareJpeg=false;
unsigned drawJpegBlock(JDEC*, void* bitmap, JRECT* rect) {
    const uint8_t* pixel = static_cast<const uint8_t*>(bitmap);
    uint16_t colors[16 * 16];
    const unsigned width = rect->right - rect->left + 1;
    const unsigned height = rect->bottom - rect->top + 1;
    const unsigned count = width * height;
    if (count > sizeof(colors) / sizeof(colors[0]) ||
        rect->right >= DisplayWidth || rect->bottom >= DisplayHeight) return 0;
    for (unsigned i = 0; i < count; ++i) {
        colors[i] = display.color565(pixel[0], pixel[1], pixel[2]);
        pixel += 3;
    }
    if (decodedFrame) {
        for (unsigned row = 0; row < height; ++row) {
            auto* out=decodedFrame+(rect->top+row)*DisplayWidth+rect->left;
            auto* in=colors+row*width;
            if (compareJpeg) {
                if (!memcmp(out,in,width*2)) continue;
                jpegDamage.rows[(rect->top+row)/16] |= (1u<<(rect->left/16)) | (1u<<(rect->right/16));
            }
            memcpy(out,in,width*2);
        }
    } else display.pushImage(rect->left, rect->top, width, height, colors);
    return 1;
}

unsigned validateJpegBlock(JDEC*, void*, JRECT*) { return 1; }

bool decodeCardJpeg(const uint8_t* bytes, size_t size, bool paint, bool motion = false, bool thumbnail = false) {
    JpegInput input{bytes, size, 0};
    alignas(4) static uint8_t workspace[4096];
    JDEC decoder;
    if (jd_prepare(&decoder, readJpeg, workspace, sizeof(workspace), &input) != JDR_OK ||
        decoder.width != (thumbnail ? DisplayWidth/2 : DisplayWidth) ||
        decoder.height != (thumbnail ? DisplayHeight/2 : DisplayHeight) || (thumbnail && paint)) return false;
    jpegDamage = {};
    compareJpeg=motion && partialVideo && !forceRedraw;
    if (!compareJpeg) jpegDamage.full();
    bool success = jd_decomp(&decoder, paint ? drawJpegBlock : validateJpegBlock, 0) == JDR_OK;
    if (success && paint && decodedFrame) {
        if (!motion) display.pushImage(0, 0, DisplayWidth, DisplayHeight, decodedFrame);
    }
    return success;
}

bool readCardImage(const char* encoded, bool paint) {
    if (!encoded || strlen(encoded) > 12000) return false;
    constexpr size_t legacyLimit = 9000;
    std::unique_ptr<uint8_t[]> bytes(new (std::nothrow) uint8_t[legacyLimit]);
    if (!bytes) return false;
    size_t size = 0;
    if (mbedtls_base64_decode(bytes.get(), legacyLimit, &size,
        reinterpret_cast<const uint8_t*>(encoded), strlen(encoded)) != 0) return false;
    return decodeCardJpeg(bytes.get(), size, paint);
}

String mediaPath(const char* id) {
    if (!id || strlen(id) != 32 || strspn(id, "0123456789abcdef") != 32) return {};
    return String("/card-") + id + ".dhc";
}

bool mediaFrame(File& file, uint16_t& length, uint16_t& duration) {
    uint8_t header[4];
    if (file.read(header, sizeof(header)) != sizeof(header)) return false;
    length = header[0] | (header[1] << 8);
    duration = header[2] | (header[3] << 8);
    return length > 0 && length <= MaxJpegBytes && duration >= 20 &&
        length <= file.size() - file.position();
}

// DHZ1 stores a zlib-compressed RGB565 image, followed by the JPEG thumbnail.
uint32_t compressedImageSize(File& file) {
    uint8_t header[4];
    if (file.read(header, sizeof(header)) != sizeof(header)) return 0;
    const uint32_t size = header[0] | (uint32_t(header[1]) << 8) |
        (uint32_t(header[2]) << 16) | (uint32_t(header[3]) << 24);
    return size && size < RawCardBytes && size < file.size() - file.position() ? size : 0;
}

bool inflateBytes(File& file, uint32_t size, uint8_t* pixels, size_t capacity) {
    if (!pixels || !size) return false;
    std::unique_ptr<uint8_t, decltype(&free)> bytes(static_cast<uint8_t*>(ps_malloc(size)), free);
    std::unique_ptr<tinfl_decompressor, decltype(&free)> inflater(
        static_cast<tinfl_decompressor*>(ps_malloc(sizeof(tinfl_decompressor))), free);
    if (!bytes || !inflater || file.read(bytes.get(), size) != size) return false;
    size_t consumed = size, produced = capacity;
    tinfl_init(inflater.get());
    return tinfl_decompress(inflater.get(), bytes.get(), &consumed, pixels, pixels, &produced,
        TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF) == TINFL_STATUS_DONE &&
        produced == capacity && consumed == size;
}

bool inflateCard(File& file, uint32_t size) {
    return inflateBytes(file, size, reinterpret_cast<uint8_t*>(decodedFrame), RawCardBytes);
}

// A single opaque VP8 picture, with no separate thumbnail or metadata.
// Decode directly into the native little-endian TFT buffer.
static bool decodeWebp(const uint8_t* bytes, size_t size) {
    if (!decodedFrame || size < 30 || size > MaxJpegBytes ||
        memcmp(bytes,"RIFF",4) || memcmp(bytes+8,"WEBPVP8 ",8)) return false;
    const auto le32=[](const uint8_t* p) {
        return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
    };
    const uint32_t length=le32(bytes+16);
    if (le32(bytes+4)!=size-8 || length>size-20 || length+(length&1)!=size-20) return false;
    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config) ||
        WebPGetFeatures(bytes,size,&config.input)!=VP8_STATUS_OK ||
        config.input.width!=DisplayWidth || config.input.height!=DisplayHeight ||
        config.input.format!=1 || config.input.has_alpha || config.input.has_animation) return false;
    config.output.colorspace=MODE_RGB_565;
    config.output.is_external_memory=1;
    config.output.u.RGBA.rgba=reinterpret_cast<uint8_t*>(decodedFrame);
    config.output.u.RGBA.stride=DisplayWidth*2;
    config.output.u.RGBA.size=RawCardBytes;
    const bool ok=WebPDecode(bytes,size,&config)==VP8_STATUS_OK;
    WebPFreeDecBuffer(&config.output);
    return ok;
}

static bool readWebp(File& file) {
    size_t size=file.size();
    return size<=sizeof(jpegBytes) && file.seek(0) &&
        file.read(jpegBytes,size)==size && decodeWebp(jpegBytes,size);
}

static bool compressedPhoto(const char* magic) {
    return !memcmp(magic,"DHZ1",4) || !memcmp(magic,"DHZ2",4) || !memcmp(magic,"DHP1",4);
}

static bool inflatePhoto(File& file, const char* magic) {
    const uint32_t size = compressedImageSize(file);
    if (magic[2] == 'Z') return inflateCard(file,size);
    // DHP1 uses one byte per channel before deflation. Only keep the
    // residuals while reconstructing the RGB565 framebuffer.
    constexpr size_t n = DisplayWidth * DisplayHeight;
    std::unique_ptr<uint8_t,decltype(&free)> data(static_cast<uint8_t*>(ps_malloc(n*3)),free);
    if (!decodedFrame || !data || !inflateBytes(file,size,data.get(),n*3)) return false;
    const auto predict=[](int l,int u,int d) {
        return std::max(std::min(l,u),std::min(std::max(l,u),l+u-d));
    };
    for (size_t i=0;i<n;++i) {
        const int l=i%DisplayWidth ? decodedFrame[i-1] : 0;
        const int u=i>=DisplayWidth ? decodedFrame[i-DisplayWidth] : 0;
        const int d=i>=DisplayWidth && i%DisplayWidth ? decodedFrame[i-DisplayWidth-1] : 0;
        const int green=predict((l>>5)&63,(u>>5)&63,(d>>5)&63);
        const int g=(data.get()[i]+green)&63;
        const int shift=(g-green)/2;
        const int r=(predict(l>>11,u>>11,d>>11)+shift+data.get()[n+i])&31;
        const int b=(predict(l&31,u&31,d&31)+shift+data.get()[2*n+i])&31;
        decodedFrame[i]=(r<<11)|(g<<5)|b;
    }
    return true;
}

bool matchesMovie(File& file, const char* expected) {
    uint32_t size = 0;
    std::unique_ptr<uint8_t, decltype(&free)> data(readMovie(file, size), free);
    if (!data) return false;
    MD5Builder hash;
    hash.begin();
    hash.add(data.get(), size);
    hash.calculate();
    return hash.toString() == expected;
}

// Run once during USB servicing of an existing library. Publish only after
// reopening the temporary file and verifying every decompressed byte.
bool packPreset(const PresetPair& pair) {
    File input = LittleFS.open(pair.movie, FILE_READ);
    if (!input) return true; // The owner may have deleted this preset.
    uint32_t rawSize = input.size();
    if (!packedMovie(input, rawSize)) {
        if (!rawSize || rawSize > MaxMediaBytes ||
            LittleFS.totalBytes() - LittleFS.usedBytes() < rawSize + CatalogReserve) return false;
        std::unique_ptr<tdefl_compressor, decltype(&free)> compressor(
            static_cast<tdefl_compressor*>(ps_malloc(sizeof(tdefl_compressor))), free);
        if (!compressor) return false;
        const char* temp = "/pack-movie.tmp";
        File output = LittleFS.open(temp, "w");
        auto writeBlock = [](const void* buf, int n, void* user) -> mz_bool {
            return static_cast<File*>(user)->write(static_cast<const uint8_t*>(buf), n) == size_t(n);
        };
        bool ok = output && output.write(reinterpret_cast<const uint8_t*>("DHZV"), 4) == 4 &&
            output.write(reinterpret_cast<const uint8_t*>(&rawSize), 4) == 4 &&
            tdefl_init(compressor.get(), writeBlock, &output, TDEFL_WRITE_ZLIB_HEADER | 512) == TDEFL_STATUS_OKAY;
        uint8_t chunk[1024];
        while (ok && input.position() < rawSize) {
            size_t n = input.read(chunk, sizeof(chunk));
            ok = n && tdefl_compress_buffer(compressor.get(), chunk, n, TDEFL_NO_FLUSH) == TDEFL_STATUS_OKAY;
            delay(1);
        }
        ok = ok && tdefl_compress_buffer(compressor.get(), nullptr, 0, TDEFL_FINISH) == TDEFL_STATUS_DONE;
        output.close();
        compressor.reset();
        File check = LittleFS.open(temp, FILE_READ);
        ok = ok && check && matchesMovie(check, pair.movieMd5);
        bool smaller = ok && check.size() < rawSize;
        check.close();
        input.close();
        if (smaller && !LittleFS.rename(temp, pair.movie)) ok = false;
        LittleFS.remove(temp);
        if (!ok) return false;
    } else {
        input.seek(0);
        if (!matchesMovie(input, pair.movieMd5)) return false;
        input.close();
    }
    File preview = LittleFS.open(pair.preview, FILE_READ);
    if (!preview) return true;
    MD5Builder hash;
    hash.begin();
    if (!hash.addStream(preview, preview.size())) return false;
    hash.calculate();
    preview.close();
    return hash.toString() == pair.previewMd5 && LittleFS.remove(pair.preview);
}

struct FrameBlock {
    std::unique_ptr<uint8_t, decltype(&free)> bytes{nullptr, free};
    size_t at = 0, end = 0;

    bool load(File& file) {
        uint32_t lengths[2]; // little-endian on ESP32
        if (file.read(reinterpret_cast<uint8_t*>(lengths), sizeof(lengths)) != sizeof(lengths)) return false;
        const size_t packed = lengths[0], raw = lengths[1];
        if (raw < 5 || raw > 65536 || packed >= raw || (packed ? packed : raw) > file.size() - file.position())
            return false;
        if (!bytes) bytes.reset(static_cast<uint8_t*>(ps_malloc(65536)));
        if (!bytes) return false;
        at = 0;
        end = raw;
        return packed ? inflateBytes(file, packed, bytes.get(), raw) : file.read(bytes.get(), raw) == raw;
    }

    bool frame(bool paint, uint16_t& duration) {
        if (end - at < 4) return false;
        const auto* p = bytes.get() + at;
        const size_t len = p[0] | (p[1] << 8);
        duration = p[2] | (p[3] << 8);
        if (!len || len > MaxJpegBytes || len > end - at - 4 || duration < 20 ||
            !decodeCardJpeg(p + 4, len, paint, true)) return false;
        at += 4 + len;
        return true;
    }
};

FrameBlock playbackBlock;
bool playingBlocks = false;

struct TextStrip {
    uint32_t width, period, right, packed;
    uint8_t bg[(DisplayWidth + DisplayHeight - 1) * 3];
    std::unique_ptr<uint8_t, decltype(&free)> rgba{nullptr, free};
    int glyphLeft, glyphRight, glyphTop, glyphBottom;
    int previousOffset;
    bool solidBackground = false;
    uint16_t background565[DisplayWidth + DisplayHeight - 1];
    bool needsBackground = true;

    bool load(File& file) {
        uint32_t header[4];
        if (file.read(reinterpret_cast<uint8_t*>(header), sizeof(header)) != sizeof(header)) return false;
        width = header[0]; period = header[1]; right = header[2]; packed = header[3];
        if (width < 8 || width > 4096 || right > 1 || period < 1000 || period > 30000 ||
            !packed || file.read(bg, sizeof(bg)) != sizeof(bg) || packed >= file.size() - file.position())
            return false;
        const size_t size = width * DisplayHeight * 4;
        rgba.reset(static_cast<uint8_t*>(ps_malloc(size)));
        if (!rgba || !inflateBytes(file, packed, rgba.get(), size)) return false;
        glyphLeft = width;
        glyphRight = 0;
        glyphTop = DisplayHeight;
        glyphBottom = 0;
        for (unsigned y = 0; y < DisplayHeight; ++y) {
            const auto* alpha = rgba.get() + width * y * 4 + 3;
            for (unsigned x = 0; x < width; ++x) {
                if (!alpha[x * 4]) continue;
                glyphLeft = std::min(glyphLeft, int(x));
                glyphRight = std::max(glyphRight, int(x) + 1);
                glyphTop = std::min(glyphTop, int(y));
                glyphBottom = std::max(glyphBottom, int(y) + 1);
            }
        }
        solidBackground = true;
        for (size_t i = 0; i < sizeof(bg) / 3; ++i) {
            const auto* b = bg + i * 3;
            background565[i] = display.color565(b[0], b[1], b[2]);
            if (memcmp(bg, b, 3)) solidBackground = false;
        }
        if (solidBackground) {
            // Compact in place: each destination pixel precedes the next RGBA source.
            for (size_t i = 0; i < size / 4; ++i) {
                const auto* fg = rgba.get() + 4 * i;
                const unsigned alpha = fg[3];
                auto blend = [&](int c) { return (fg[c]*alpha + bg[c]*(255-alpha) + 127)/255; };
                const uint16_t color = display.color565(blend(0), blend(1), blend(2));
                memcpy(rgba.get() + 2 * i, &color, sizeof(color));
            }
        } else {
            for (unsigned y = 0; y < DisplayHeight; ++y)
                text_motion::prepareRow(rgba.get() + 4*width*y, width);
        }
        needsBackground = true;
        return true;
    }

    void drawRegion(int left, int top, int endX, int endY, int offset) {
        if (left >= endX || top >= endY) return;
        auto* pixel = decodedFrame;
        for (int y = top; y < endY; ++y) {
            if (solidBackground) {
                const int start = std::clamp(offset, left, endX);
                const int end = std::clamp(offset + int(width), left, endX);
                std::fill_n(pixel, start - left, background565[0]);
                if (end > start)
                    memcpy(pixel + start - left, rgba.get() + 2 * (width * y + start - offset),
                           (end - start) * sizeof(uint16_t));
                std::fill_n(pixel + end - left, endX - end, background565[0]);
                pixel += endX - left;
                continue;
            }
            text_motion::gradientRow(pixel, rgba.get() + width*y*4, width, left-offset,
                                     endX-left, bg+(left+y)*3, background565+left+y);
            pixel += endX-left;
        }
        display.pushImage(left, top, endX - left, endY - top, decodedFrame);
    }

    bool draw() {
        if (!decodedFrame) return false;
        const uint32_t now = millis();
        const auto frame = text_motion::frame(DisplayWidth, width, period, right, now - shownSince);
        const int offset = frame.offset;
        if (needsBackground) {
            drawRegion(0, 0, DisplayWidth, DisplayHeight, offset);
            needsBackground = false;
        } else if (offset != previousOffset && glyphLeft < glyphRight) {
            const int oldLeft = constrain(previousOffset + glyphLeft, 0, int(DisplayWidth));
            const int oldRight = constrain(previousOffset + glyphRight, 0, int(DisplayWidth));
            const int newLeft = constrain(offset + glyphLeft, 0, int(DisplayWidth));
            const int newRight = constrain(offset + glyphRight, 0, int(DisplayWidth));
            if (oldRight <= newLeft || newRight <= oldLeft) {
                drawRegion(oldLeft, glyphTop, oldRight, glyphBottom, offset);
                drawRegion(newLeft, glyphTop, newRight, glyphBottom, offset);
            } else {
                drawRegion(std::min(oldLeft, newLeft), glyphTop, std::max(oldRight, newRight), glyphBottom, offset);
            }
        }
        previousOffset = offset;
        if (glyphLeft < glyphRight) {
            paintPending = true;
            nextDraw = now + frame.waitMs;
        }
        return true;
    }
};
TextStrip scrollText;

bool validBlocks(File& file) {
    FrameBlock block;
    unsigned count = 0;
    while (file.position() < file.size()) {
        if (!block.load(file)) return false;
        while (block.at < block.end) {
            uint16_t duration;
            if (++count > MaxMediaFrames || !block.frame(false, duration)) return false;
            delay(1);
        }
    }
    return count > 0;
}

// DHM1 stores a little-endian thumbnail length, its JPEG, then a 320x170 MPEG-1 stream.
static uint32_t movieThumbnailSize(File& file, size_t limit = MaxMediaBytes) {
    uint32_t size = 0;
    if (file.size() > limit || file.read(reinterpret_cast<uint8_t*>(&size), 4) != 4 ||
        !size || size > MaxJpegBytes || file.size() < 8 + size + 8) return 0;
    return size;
}

// DHM2 keeps a half-size JPEG and a uint32 raw length (0 = uncompressed)
// before the MPEG stream. Read zlib input incrementally so a 3 MB stream
// only needs one large allocation, even while another card is displayed.
static bool movieCard(const char* magic) {
    return !memcmp(magic,"DHM1",4) || !memcmp(magic,"DHM2",4);
}

static bool movieHeader(const uint8_t* header) {
    return !memcmp(header, "\x00\x00\x01\xb3", 4) &&
        ((header[4] << 4) | (header[5] >> 4)) == DisplayWidth &&
        (((header[5] & 15) << 8) | header[6]) == DisplayHeight;
}

static bool inflateMovie(File& file, uint8_t* out, size_t size) {
    std::unique_ptr<tinfl_decompressor, decltype(&free)> inflater(
        static_cast<tinfl_decompressor*>(ps_malloc(sizeof(tinfl_decompressor))), free);
    if (!inflater) return false;
    tinfl_init(inflater.get());
    size_t written = 0;
    // JPEG decoding has finished before this scratch buffer is reused.
    while (file.position() < file.size()) {
        const size_t n = std::min<size_t>(sizeof(jpegBytes),file.size() - file.position());
        if (file.read(jpegBytes,n) != n) return false;
        const bool more = file.position() < file.size();
        size_t consumed = n, produced = size - written;
        auto result = tinfl_decompress(inflater.get(),jpegBytes,&consumed,out,out+written,&produced,
            TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF |
            (more ? TINFL_FLAG_HAS_MORE_INPUT : 0));
        written += produced;
        if (consumed != n) return false;
        if (result == TINFL_STATUS_DONE) return !more && written == size;
        if (result != TINFL_STATUS_NEEDS_MORE_INPUT || !more) return false;
        yield();
    }
    return false;
}

// Call with the cursor immediately after the JPEG.
static bool cardMovieData(File& file, bool v2, uint8_t** output = nullptr, size_t* length = nullptr) {
    uint32_t raw = 0;
    if (v2 && file.read(reinterpret_cast<uint8_t*>(&raw),4) != 4) return false;
    const size_t stored = file.size() - file.position();
    const size_t size = raw ? raw : stored;
    if (size < 12 || size > MaxMediaBytes || !stored || (raw && stored >= raw)) return false;
    if (!output && !raw) {
        uint8_t header[8];
        return file.read(header,8) == 8 && movieHeader(header);
    }
    std::unique_ptr<uint8_t, decltype(&free)> bytes(static_cast<uint8_t*>(ps_malloc(size)),free);
    if (!bytes) return false;
    if (raw ? !inflateMovie(file,bytes.get(),size) : file.read(bytes.get(),size) != size) return false;
    if (!movieHeader(bytes.get())) return false;
    if (output) {
        *output = bytes.release();
        *length = size;
    }
    return true;
}

// DHF1 starts with a JPEG thumbnail, followed by zlib RGB565 rectangles.
// The first frame replaces the canvas. Subsequent rectangles may XOR against it.
struct GifFrame {
    uint32_t bytes;
    uint16_t duration, delta, x, y, w, h;

    bool read(File& file, bool first) {
        if (file.read(reinterpret_cast<uint8_t*>(this), sizeof(*this)) != sizeof(*this) ||
            duration < 20 || delta > 1 || !w || !h || x + w > DisplayWidth || y + h > DisplayHeight ||
            (first && (delta || w != DisplayWidth || h != DisplayHeight))) return false;
        const size_t raw = w * h * 2;
        return bytes <= raw + 256 && bytes <= file.size() - file.position() &&
            inflateBytes(file, bytes, reinterpret_cast<uint8_t*>(decodedFrame), raw);
    }
};
static_assert(sizeof(GifFrame) == 16);

static bool validGif(File& file) {
    const uint32_t size = movieThumbnailSize(file, MaxStreamBytes);
    if (!size || file.read(jpegBytes, size) != size || !decodeCardJpeg(jpegBytes, size, false)) return false;
    unsigned count = 0;
    while (file.position() < file.size()) {
        GifFrame frame;
        if (count >= MaxMediaFrames || !frame.read(file, count == 0)) return false;
        ++count;
        delay(1);
    }
    return count > 0;
}

static std::unique_ptr<uint16_t, decltype(&free)> gifScreen(nullptr, free);
static uint32_t gifStart;

static bool drawGifFrame() {
    const uint32_t start = millis();
    GifFrame f;
    const bool replay = loopCache.ready;
    if (!replay && playingMedia.position()==gifStart && !loopCache.bytes && !radio)
        loopCache.beginAnimation();
    if (!replay && !f.read(playingMedia, playingMedia.position() == gifStart)) return false;
    if (!loopCache.rectangle(f,start)) return false;
    for (unsigned row = 0; row < f.h; ++row) {
        uint16_t* dest = gifScreen.get() + (row + f.y) * DisplayWidth + f.x;
        uint16_t* rect = decodedFrame + row * f.w;
        if (f.delta) for (unsigned i = 0; i < f.w; ++i) rect[i] ^= dest[i];
        memcpy(dest, rect, f.w * 2);
    }
    lastPanel = {};
    lastPanel.windows = 1;
    lastPanel.fast = getCpuFrequencyMhz() == 240;
    lastPanel.pixels = forceRedraw ? DisplayWidth*DisplayHeight : f.w*f.h;
    lastPanel.cached = replay;
    trackPanel();
    if (forceRedraw) {
        display.pushImage(0, 0, DisplayWidth, DisplayHeight, gifScreen.get());
        forceRedraw = false;
    } else display.pushImage(f.x, f.y, f.w, f.h, decodedFrame);
    paintPending = true;
    nextDraw = start + f.duration;
    return loopCache.advanceAnimation(playingMedia, gifStart, replay, true);
}

bool validMedia(File& file) {
    char magic[CardMagicBytes];
    if (!file || file.read(reinterpret_cast<uint8_t*>(magic), sizeof(magic)) != sizeof(magic)) return false;
    if (!memcmp(magic, "RIFF", 4)) return readWebp(file);
    if (!memcmp(magic, "DHF1", 4)) return validGif(file);
    if (file.size() > MaxMediaBytes && memcmp(magic, "DHC1", 4) && memcmp(magic, "DHB1", 4)) return false;
    if (movieCard(magic)) {
        const uint32_t size = movieThumbnailSize(file);
        const bool v2 = magic[3] == '2';
        return size && file.read(jpegBytes, size) == size &&
            decodeCardJpeg(jpegBytes, size, false, false, v2) && cardMovieData(file, v2);
    }
    if (!memcmp(magic, "DHR1", sizeof(magic))) {
        if (file.size() <= CardMagicBytes + RawCardBytes ||
            file.size() > CardMagicBytes + RawCardBytes + MaxJpegBytes ||
            !file.seek(CardMagicBytes + RawCardBytes)) return false;
        size_t length = file.size() - file.position();
        return file.read(jpegBytes, length) == length && decodeCardJpeg(jpegBytes, length, false);
    }
    if (compressedPhoto(magic)) {
        if (!inflatePhoto(file,magic)) return false;
        const size_t length = file.size() - file.position();
        return length <= MaxJpegBytes && file.read(jpegBytes, length) == length &&
            decodeCardJpeg(jpegBytes,length,false,false,memcmp(magic,"DHZ1",4)!=0);
    }
    if (!memcmp(magic, "DHB1", sizeof(magic))) return validBlocks(file);
    if (!memcmp(magic, "DHT1", sizeof(magic))) {
        TextStrip strip;
        if (!strip.load(file)) return false;
        const size_t size = file.size() - file.position();
        return size <= MaxJpegBytes && file.read(jpegBytes,size) == size && decodeCardJpeg(jpegBytes,size,false);
    }
    if (memcmp(magic, "DHC1", sizeof(magic))) return false;
    unsigned frames = 0;
    while (file.position() < file.size()) {
        uint16_t length, duration;
        if (++frames > MaxMediaFrames || !mediaFrame(file, length, duration) ||
            file.read(jpegBytes, length) != length || !decodeCardJpeg(jpegBytes, length, false)) return false;
        delay(1);
    }
    return frames > 0;
}

bool paintRawCard() {
    // ESP32-S3 stores uint16_t in little-endian order, as does the media file.
    constexpr unsigned RowsPerBlock = 4;
    static uint16_t colors[DisplayWidth * RowsPerBlock];
    display.startWrite();
    for (unsigned y = 0; y < DisplayHeight; y += RowsPerBlock) {
        const unsigned rows = std::min(RowsPerBlock, DisplayHeight - y);
        const size_t bytes = rows * DisplayWidth * sizeof(uint16_t);
        if (playingMedia.read(reinterpret_cast<uint8_t*>(colors), bytes) != bytes) {
            display.endWrite();
            return false;
        }
        display.pushImage(0, y, DisplayWidth, rows, colors);
    }
    display.endWrite();
    return true;
}

// The first pass through JPEG/GIF frames builds the same bounded
// RGB cache as MPEG. For longer files playback remains block-streamed.
bool drawJpegMotion() {
    const uint32_t start=micros(), started=millis();
    uint16_t duration=0;
    bool animated=true;
    uint32_t readDone=start;
    if (loopCache.ready) {
        loopCache.exchange(jpegDamage,duration);
    } else if (playingBlocks) {
        if (playbackBlock.at==playbackBlock.end) {
            if (!loopCache.bytes && !radio && playingMedia.position()==CardMagicBytes) {
                loopCache.beginAnimation();
                if (loopCache.bytes) forceRedraw=true;
            }
            if (!playbackBlock.load(playingMedia)) return false;
        }
        readDone=micros();
        if (!playbackBlock.frame(true,duration)) return false;
    } else {
        uint16_t length;
        if (!mediaFrame(playingMedia,length,duration)) return false;
        animated=playingMedia.size()>8u+length;
        if (animated && !radio && !loopCache.bytes && playingMedia.position()==CardMagicBytes+4) {
            loopCache.beginAnimation();
            if (loopCache.bytes) forceRedraw=true;
        }
        if (playingMedia.read(jpegBytes,length)!=length) return false;
        readDone=micros();
        if (!decodeCardJpeg(jpegBytes,length,true,animated)) return false;
        if (!animated) { loopCache.clear(); return true; }
    }
    const uint32_t decoded=micros();
    uint32_t dummy=0;
    displayChanges(jpegDamage,nullptr,dummy);
    const bool replay = loopCache.ready;
    if (replay) lastPanel.cached=1;
    else loopCache.exchange(jpegDamage,duration,started);
    if (!loopCache.advanceAnimation(playingMedia, CardMagicBytes, replay,
                                    !playingBlocks || playbackBlock.at==playbackBlock.end)) return false;
    trackPanel();
    const uint32_t done=micros();
    if (batteryLogging) {
        intervalPanel.jpegFrames++;
        intervalPanel.jpegRead+=uint32_t(readDone-start);
        intervalPanel.jpegDecode+=uint32_t(decoded-readDone);
        intervalPanel.jpegSend+=uint32_t(done-decoded);
    }
    adaptSpeed(uint32_t(done-start),duration);
    paintPending=true;
    nextDraw=started+duration;
    return true;
}

bool paintMediaFrame(const char* id) {
    auto* profile = videoProfiling && !usbHostActive && !radio ? &liveVideoTiming : nullptr;
    if (presetVideo) return drawMovieFrame(batteryLogging ? &playbackInterval.movie : profile);
    if (!playingMedia) {
        String path = draftTemporary && draftId==id ? String(MediaTemporary) : mediaPath(id);
        if (path.isEmpty()) return false;
        playingMedia = LittleFS.open(path, "r");
        char magic[CardMagicBytes];
        if (!playingMedia || playingMedia.read(reinterpret_cast<uint8_t*>(magic), sizeof(magic)) != sizeof(magic)) return false;
        if (!memcmp(magic, "DHF1", 4)) {
            const uint32_t thumb = movieThumbnailSize(playingMedia, MaxStreamBytes);
            gifStart = 8 + thumb;
            if (!thumb || !playingMedia.seek(gifStart)) return false;
            gifScreen.reset(static_cast<uint16_t*>(ps_malloc(RawCardBytes)));
            return gifScreen && drawGifFrame();
        }
        if (movieCard(magic)) {
            const uint32_t thumb = movieThumbnailSize(playingMedia);
            if (!thumb || !playingMedia.seek(8 + thumb) || !decodedFrame) return false;
            size_t size = 0;
            uint8_t* bytes = nullptr;
            if (!cardMovieData(playingMedia,magic[3] == '2',&bytes,&size)) return false;
            playingMedia.close();
            if (!openMovie(bytes, size)) return false;
            return drawMovieFrame(batteryLogging ? &playbackInterval.movie : profile);
        }
        if (!memcmp(magic, "DHT1", sizeof(magic))) {
            if (!scrollText.load(playingMedia)) { scrollText.rgba.reset(); return false; }
            return scrollText.draw();
        }
        if (!memcmp(magic,"RIFF",4)) {
            const bool ok=readWebp(playingMedia);
            playingMedia.close();
            if (ok) display.pushImage(0,0,DisplayWidth,DisplayHeight,decodedFrame);
            return ok;
        }
        if (compressedPhoto(magic)) {
            const bool ok = inflatePhoto(playingMedia,magic);
            playingMedia.close();
            if (ok) display.pushImage(0, 0, DisplayWidth, DisplayHeight, decodedFrame);
            return ok;
        }
        playingRaw = !memcmp(magic, "DHR1", sizeof(magic));
        playingBlocks = !memcmp(magic, "DHB1", sizeof(magic));
        playbackBlock.at = playbackBlock.end = 0;
        if (!playingRaw && !playingBlocks && memcmp(magic, "DHC1", sizeof(magic))) return false;
    }
    if (gifScreen) return drawGifFrame();
    if (scrollText.rgba) return scrollText.draw();
    if (playingRaw) {
        bool success = paintRawCard();
        playingMedia.close();
        return success;
    }
    if (decodedFrame) return drawJpegMotion();
    // Without a framebuffer the ROM decoder draws its blocks directly.
    uint16_t length=0, duration=0;
    const uint32_t started=millis();
    if (playingBlocks) {
        if (playbackBlock.at==playbackBlock.end && !playbackBlock.load(playingMedia)) return false;
        if (!playbackBlock.frame(true,duration)) return false;
    } else if (!mediaFrame(playingMedia,length,duration) || playingMedia.read(jpegBytes,length)!=length ||
               !decodeCardJpeg(jpegBytes,length,true)) return false;
    paintPending=playingBlocks || playingMedia.size()>8u+length;
    nextDraw=started+duration;
    return playingMedia.position()!=playingMedia.size() || playingMedia.seek(CardMagicBytes);
}

bool validStatus(JsonVariantConst source) {
    auto text = source["statusText"];
    if (!text.is<const char*>() || strlen(text.as<const char*>()) > 120) return false;
    if (source.containsKey("preset"))
        return !source.containsKey("media") && !source.containsKey("frames") && !source.containsKey("jpeg") &&
               findPreset(source["preset"].as<const char*>());
    if (source.containsKey("media")) {
        const String path = mediaPath(source["media"].as<const char*>());
        return !source.containsKey("frames") && !source.containsKey("jpeg") &&
            !path.isEmpty() && filesystem && LittleFS.exists(path);
    }
    if (source.containsKey("jpeg")) {
        return !source.containsKey("frames") && readCardImage(source["jpeg"].as<const char*>(), false);
    }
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

bool save(const JsonDocument& state, const char* path) {
    if (!filesystem || state.overflowed()) return false;
    File file = LittleFS.open("/write.tmp", "w");
    if (!file) return false;
    const size_t expected = measureJson(state);
    const size_t bytes = serializeJson(state, file);
    file.close();
    bool complete = false;
    if (bytes == expected) {
        File check = LittleFS.open("/write.tmp", "r");
        complete = check && check.size() == expected;
    }
    if (complete && LittleFS.rename("/write.tmp", path)) return true;
    LittleFS.remove("/write.tmp");
    Serial.printf("Save failed: %s (%u/%u bytes, %u/%u storage)\n",
        path, unsigned(bytes), unsigned(expected), unsigned(LittleFS.usedBytes()), unsigned(LittleFS.totalBytes()));
    return false;
}

size_t mediaBudget() {
    if (!filesystem) return 0;
    const size_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
    return total > used + CatalogReserve ? std::min<size_t>(MaxStreamBytes, total - used - CatalogReserve) : 0;
}

bool readState(JsonDocument& state, const char* path) {
    if (!filesystem) return false;
    File file = LittleFS.open(path, "r");
    return file && !deserializeJson(state, file);
}

void wakeScreen() {
    forceRedraw = true;
    scrollText.needsBackground = true;
    paintPending = true;
    nextDraw = millis();
}

void applyBrightness() {
    // Reset the 16-step backlight driver to a known level, then step down.
    digitalWrite(Backlight, LOW);
    delay(3);
    digitalWrite(Backlight, HIGH);
    delayMicroseconds(30);
    for (int level = 16; level > brightness; --level) {
        digitalWrite(Backlight, LOW);
        digitalWrite(Backlight, HIGH);
    }
}

unsigned readBatteryMillivolts() {
    uint32_t sum = 0;
    constexpr unsigned Samples = 16;
    unsigned lowest = UINT32_MAX, highest = 0;
    for (unsigned sample = 0; sample < Samples; ++sample) {
        const unsigned reading = analogReadMilliVolts(BatteryAdc);
        sum += reading;
        lowest = std::min(lowest, reading);
        highest = std::max(highest, reading);
    }
    return (sum - lowest - highest) * 2 / (Samples - 2);
}

bool batteryInRange(unsigned millivolts) {
    return millivolts >= 3000 && millivolts <= 4300;
}

unsigned batteryPercent(unsigned millivolts) {
    struct Level { unsigned millivolts, percent; };
    const unsigned fullMv = batteryCalibration.fullMv ? batteryCalibration.fullMv : DefaultFullMv;
    // Low-end anchors approximate remaining display time in the recorded
    // 500 mAh static-image discharge (runs 3cd41bd2 and 753969cd).
    const Level levels[] = {{3000, 2}, {3280, 5}, {3390, 10}, {3480, 20},
                            {3570, 30}, {3670, 40}, {3800, 55},
                            {3900, 75}, {(3900 + fullMv) / 2, 90}, {fullMv, 100}};
    if (millivolts <= levels[0].millivolts) return levels[0].percent;
    for (unsigned i = 1; i < sizeof(levels) / sizeof(levels[0]); ++i) {
        const auto low = levels[i - 1], high = levels[i];
        if (millivolts < high.millivolts)
            return low.percent + (millivolts - low.millivolts) *
                (high.percent - low.percent) / (high.millivolts - low.millivolts);
    }
    return 100;
}

float filteredBatteryMv = 0;
uint32_t lastBatterySample = 0;

bool validFullSample(unsigned mv) {
    return mv >= MinimumFullSampleMv && mv <= MaximumFullSampleMv;
}

void learnBatteryTop(unsigned mv) {
    constexpr unsigned MatchMv = 25;
    constexpr unsigned UpdateMarginMv = 10;
    if (!validFullSample(mv) || (batteryCalibration.fullMv && mv <= batteryCalibration.fullMv + UpdateMarginMv))
        return;
    auto next = batteryCalibration;
    if (next.votes && mv + MatchMv < next.candidateMv) return;
    if (!next.votes || mv > next.candidateMv + MatchMv || next.brightnessStep != brightness) {
        next.candidateMv = mv;
        next.votes = 1;
        next.brightnessStep = brightness;
    } else {
        ++next.votes;
        next.candidateMv = (next.candidateMv * (next.votes - 1) + mv + next.votes / 2) / next.votes;
    }
    if (next.votes >= BatteryLearningVotes) {
        next.fullMv = next.candidateMv;
        next.candidateMv = 0;
        next.votes = 0;
        next.brightnessStep = 0;
    }
    if (settings.putBytes(BatteryCalibrationKey, &next, sizeof(next)) == sizeof(next)) {
        if (next.fullMv != batteryCalibration.fullMv) filteredBatteryMv = 0;
        batteryCalibration = next;
    }
}

int estimatedBatteryPercent(unsigned millivolts, bool fresh = false) {
    constexpr uint32_t FilterMs = 120000;
    const uint32_t now = millis();
    const uint32_t elapsed = now - lastBatterySample;
    lastBatterySample = now;
    if (usbHostActive || !batteryInRange(millivolts)) {
        filteredBatteryMv = 0;
        return -1;
    }
    if (fresh || filteredBatteryMv == 0 || elapsed >= 5 * FilterMs || millivolts <= 3300) {
        filteredBatteryMv = millivolts;
    } else {
        filteredBatteryMv += (millivolts - filteredBatteryMv) * elapsed / (FilterMs + elapsed);
    }
    return batteryPercent(static_cast<unsigned>(filteredBatteryMv + 0.5f));
}

const char* batteryCardType() {
    const char* kind = confirmed["studio"]["kind"] | "";
    const char* type = confirmed["studio"]["mediaType"] | "";
    if (!strcmp(type, "gif")) return "gif";
    if (!strcmp(type, "video") || !strcmp(type, "mpeg1")) return "video";
    if (!strcmp(type, "pixel_animation")) return "pixel_animation";
    if (const char* preset = confirmed["preset"].as<const char*>()) {
        return !strcmp(preset, "1003739835729474024") || !strcmp(preset, "1136173812271717257") ||
            !strcmp(preset, "454511787391944150") ? "gif" : "video";
    }
    if (const char* media = confirmed["media"].as<const char*>()) {
        File card = LittleFS.open(mediaPath(media), FILE_READ);
        char magic[CardMagicBytes];
        if (card && card.read(reinterpret_cast<uint8_t*>(magic), sizeof(magic)) == sizeof(magic)) {
            if (!memcmp(magic, "DHR1", sizeof(magic)) || compressedPhoto(magic) || !memcmp(magic,"RIFF",4))
                return !strcmp(kind, "text") ? "text" : "image";
            if (!memcmp(magic, "DHC1", sizeof(magic))) {
                uint16_t length, duration;
                if (mediaFrame(card, length, duration) && card.position() + length == card.size())
                    return !strcmp(kind, "text") ? "text" : "image";
                return !strcmp(kind, "text") ? "moving_text" : "animation_unknown";
            }
            if (!memcmp(magic, "DHF1", 4)) return "gif";
            if (!memcmp(magic, "DHB1", sizeof(magic)))
                return !strcmp(kind, "text") ? "moving_text" : "animation_unknown";
            if (!memcmp(magic, "DHT1", sizeof(magic))) return "moving_text";
        }
        return "unknown";
    }
    if (confirmed.containsKey("frames")) return "pixel_animation";
    if (confirmed.containsKey("jpeg")) return "image";
    return "text";
}

struct BatteryReading {
    unsigned millivolts;
    int percent;
    const char* quality;
};

bool recordBattery(const char* event, const BatteryReading& reading, bool charge = false, unsigned reservedRows = 0) {
    if (!filesystem) return false;
    const size_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
    if (total <= used + CatalogReserve) return false;
    const char* path = charge ? ChargeLogPath : BatteryLogPath;
    File log = LittleFS.open(path, FILE_APPEND);
    if (!log) return false;
    const size_t before = log.size();
    constexpr auto Header = "run,elapsed_s,event,millivolts,estimated_percent,quality,brightness_step,wifi,side,card,card_type,chip_temp_c";
    constexpr auto ChargeColumns = ",charge_duration_s,delta_mv,mv_per_hour";
    const char* card = confirmed["preset"] | (confirmed["media"] | (confirmed.containsKey("frames") ? "frames" : "text_or_image"));
    const float temperature = temperatureRead();
    char temp[16] = {};
    if (isfinite(temperature) && temperature >= -40 && temperature <= 125)
        snprintf(temp, sizeof(temp), "%.1f", temperature);
    constexpr auto PlaybackColumns = ",window_ms,sleep_ms,wakeups,draws,draw_us,mpeg_frames,mpeg_decode_us,mpeg_color_us,mpeg_transfer_us,mpeg_over_budget,mpeg_short_gap,build,partial,tx_pixels,tx_windows,skipped,cached,fast_frames,jpeg_frames,jpeg_read_us,jpeg_decode_us,jpeg_send_us";
    char row[416];
    const uint32_t elapsed = charge && !strcmp(event, "charge_end") ? chargeSeconds : (millis() - batteryRunStart) / 1000;
    int length = snprintf(row, sizeof(row), "%08lx,%lu,%s,%u,%d,%s,%u,%d,%s,%s,%s,%s",
        static_cast<unsigned long>(batteryRun), static_cast<unsigned long>(elapsed),
        event, reading.millivolts, reading.percent, reading.quality,
        unsigned(brightness), radio, rightSide ? "right" : "left", card, batteryCardType(), temp);
    if (length <= 0 || length >= sizeof(row)) return false;
    if (charge && !strcmp(event, "charge_after") && chargeSeconds) {
        const int delta = int(reading.millivolts) - int(chargeStartMv);
        const int rate = lround(double(delta) * 3600 / chargeSeconds);
        length += snprintf(row + length, sizeof(row) - length, ",%lu,%d,%d",
            static_cast<unsigned long>(chargeSeconds), delta, rate);
    } else if (charge) {
        length += snprintf(row + length, sizeof(row) - length, ",,,");
    } else {
        const auto& p = playbackInterval;
        const auto& m = p.movie;
        length += snprintf(row + length, sizeof(row) - length, ",%u,%u,%u,%u,%llu,%u,%llu,%llu,%llu,%u,%u",
            unsigned(millis() - p.startMs), unsigned(idleSleepMs - p.sleepMs),
            unsigned(idleSleepCount - p.sleepCount), unsigned(p.draws), p.drawUs, unsigned(m.frames),
            m.decodeUs, m.colorUs, m.transferUs, unsigned(m.overBudget), unsigned(m.shortGap));
        if (length<0 || length>=sizeof(row)) return false;
        const auto& s=intervalPanel;
        length+=snprintf(row+length,sizeof(row)-length,",%u,%u,%u,%u,%u,%u,%u,%u,%llu,%llu,%llu",
            unsigned(HAIRCLIP_BUILD),unsigned(partialVideo),unsigned(s.pixels),unsigned(s.windows),unsigned(s.skipped),unsigned(s.cached),unsigned(s.fast),
            unsigned(s.jpegFrames),s.jpegRead,s.jpegDecode,s.jpegSend);
    }
    const char* columns = charge ? ChargeColumns : PlaybackColumns;
    const size_t headerBytes = before ? 0 : strlen(Header) + strlen(columns) + 1;
    if (length >= sizeof(row) ||
        before + headerBytes + length + 1 + reservedRows * sizeof(row) > BatteryLogLimit) return false;
    row[length++] = '\n';
    if (headerBytes &&
        (log.print(Header) != strlen(Header) || log.print(columns) != strlen(columns) ||
         log.write('\n') != 1)) return false;
    if (log.write(reinterpret_cast<const uint8_t*>(row), length) != size_t(length)) return false;
    log.close();
    File check = LittleFS.open(path, FILE_READ);
    const bool ok = check && check.size() == before + headerBytes + length;
    if (ok && !charge) resetPlaybackInterval();
    return ok;
}

bool recordBattery(const char* event) {
    const unsigned mv = readBatteryMillivolts();
    const char* quality = usbHostActive ? "usb_host" : batteryInRange(mv) ? "in_range" : "out_of_range";
    return recordBattery(event, {mv, estimatedBatteryPercent(mv), quality});
}

void drawStatusBadge(const char* label, uint16_t color, int top) {
    const int left = display.width() - 44;
    display.fillRoundRect(left, top, 40, 18, 4, TFT_BLACK);
    display.fillCircle(left + 7, top + 9, 3, color);
    display.setTextDatum(ML_DATUM);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString(label, left + 13, top + 9, 2);
}

void drawStatusBadges() {
    if (externalPower) {
        const uint16_t surface = display.color565(34, 42, 46);
        const uint16_t mint = display.color565(168, 238, 201);
        display.fillRoundRect(5, 5, 21, 21, 8, surface);
        display.fillTriangle(19, 8, 11, 16, 17, 16, mint);
        display.fillTriangle(15, 14, 21, 14, 13, 23, mint);

    }
    if (batteryLogging) drawStatusBadge("REC", TFT_RED, display.height() - 22);
    if (chargeTest != ChargeTest::Idle) drawStatusBadge("TST", TFT_GREEN, display.height() - 22);
}

void showBatteryMessage(const char* message) {
    batteryVisible = true;
    batteryUntil = millis() + BatteryShowMs;
    display.fillScreen(TFT_BLACK);
    display.setTextDatum(MC_DATUM);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString(message, 160, 85, 4);
    drawStatusBadges();
}

void toggleBatteryLog() {
    if (chargeTest != ChargeTest::Idle) return showBatteryMessage("Finish charge test first");
    bool ok;
    if (batteryLogging) {
        ok = recordBattery("stop");
        batteryLogging = false;
    } else {
        batteryRun = esp_random();
        batteryRunStart = millis();
        nextBatterySample = batteryRunStart + BatteryLogInterval;
        resetPlaybackInterval();
        ok = recordBattery("start");
        batteryLogging = ok;
    }
    showBatteryMessage(ok ? (batteryLogging ? "Battery log started" : "Battery log saved")
                          : "Battery log unavailable");
}

void advanceChargeTest() {
    if (batteryLogging) return showBatteryMessage("Stop REC first");
    if (chargeTest == ChargeTest::Timing) {
        chargeSeconds = (millis() - batteryRunStart) / 1000;
        if (!recordBattery("charge_end", {0, -1, "marker_only"}, true))
            return showBatteryMessage("Battery log unavailable");
        chargeTest = ChargeTest::FinalReading;
        return showBatteryMessage("Unplug USB, then 2 taps");
    }
    const unsigned mv = readBatteryMillivolts();
    if (usbHostActive || !batteryInRange(mv))
        return showBatteryMessage("Unplug USB, then retry");
    const BatteryReading reading{mv, static_cast<int>(batteryPercent(mv)), "in_range"};
    if (chargeTest == ChargeTest::FinalReading) {
        if (!recordBattery("charge_after", reading, true))
            return showBatteryMessage("Battery log unavailable");
        estimatedBatteryPercent(mv, true);
        chargeTest = ChargeTest::Idle;
        return showBatteryMessage("Charge test saved");
    }
    batteryRun = esp_random();
    batteryRunStart = millis();
    chargeStartMv = mv;
    chargeSeconds = 0;
    if (!recordBattery("charge_start", reading, true, 2))
        return showBatteryMessage("Battery log unavailable");
    chargeTest = ChargeTest::Timing;
    showBatteryMessage("Connect the charger");
}

unsigned showBattery() {
    const unsigned millivolts = readBatteryMillivolts();
    const bool powered = externalPower || usbHostActive || (millivolts >= 4400 && millivolts <= 5500);
    const int percent = powered ? beforeUsb : estimatedBatteryPercent(millivolts);
    if (!powered && percent >= 0) batteryLevel = percent;
    const bool usable = percent >= 0;
    const bool lowVoltage = !powered && millivolts > 0 && millivolts < 3000;
    const uint16_t accent = display.color565(180, 164, 255);

    batteryUntil = millis() + BatteryShowMs;
    batteryVisible = true;
    display.fillScreen(TFT_BLACK);
    display.drawRoundRect(86, 36, 142, 64, 9, accent);
    display.fillRoundRect(230, 53, 7, 30, 3, accent);
    for (unsigned bar = 0; bar < 5; ++bar) {
        const uint16_t color = usable && percent > int(20 * bar) ? accent : TFT_DARKGREY;
        display.fillRoundRect(94 + 26 * bar, 44, 22, 48, 3, color);
    }
    display.setTextDatum(MC_DATUM);
    display.setTextColor(accent, TFT_BLACK);
    if (lowVoltage) {
        display.drawString("Charge battery", 160, 127, 2);
    } else if (powered) {
        display.drawString("USB power", 160, 125, 2);
        display.drawString("Red LED on = charging", 160, 148, 2);
    } else if (usable) {
        char voltage[16];
        snprintf(voltage, sizeof(voltage), "%u.%02u V", millivolts / 1000, millivolts % 1000 / 10);
        display.drawString(voltage, 160, 127, 4);
    } else {
        display.drawString("No reading", 160, 127, 2);
    }
    drawStatusBadges();
    return millivolts;
}

struct EditorPower {
    static constexpr int8_t Close=52; // 13 dBm in quarter-dBm units.
    EditorSignal signal;
    int8_t normal=0;
    bool reduced=false;
    uint32_t next=0;
    void begin() {
        *this={};
        if (esp_wifi_get_max_tx_power(&normal)!=ESP_OK) normal=0;
        next=millis()+1000;
    }
    bool set(bool low) {
        if (normal<=Close || low==reduced) return true;
        if (esp_wifi_set_max_tx_power(low ? Close : normal)!=ESP_OK) return false;
        reduced=low;
        return true;
    }
    void restore() {
        signal={};
        set(false);
    }
    void poll() {
        if (normal<=Close || !due(next)) return;
        next=millis()+1000;
        wifi_sta_list_t stations{};
        const int rssi=esp_wifi_ap_get_sta_list(&stations)==ESP_OK && stations.num==1 ?
            stations.sta[0].rssi : 0;
        set(signal.reduce(rssi,reduced));
    }
    bool test() {
        int8_t low=0, restored=0;
        const bool ok=normal>0 && set(true) && esp_wifi_get_max_tx_power(&low)==ESP_OK &&
            low==std::min(normal,Close);
        restore();
        const bool back=esp_wifi_get_max_tx_power(&restored)==ESP_OK && restored==normal;
        Serial.printf("TXTEST normal=%d low=%d restored=%d\n",normal,low,restored);
        return ok && back;
    }
};
EditorPower editorPower;

void displayUpdate(int percent) {
    if (percent==0) editorPower.restore();
    if (percent < 0) {
        wakeScreen();
        return;
    }
    releaseDisplayDma();
    display.fillScreen(TFT_BLACK);
    display.setTextDatum(MC_DATUM);
    display.setTextColor(TFT_CYAN, TFT_BLACK);
    display.drawString("Digital HairClip", 160, 47, 4);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString(percent > 100 ? String("Restarting") : String("Update  ") + percent + "%", 160, 103, 4);
}

void drawScreenContents() {
    if (wifiDetailsVisible) {
        display.fillScreen(TFT_BLACK);
        display.setTextDatum(MC_DATUM);
        display.setTextColor(TFT_WHITE, TFT_BLACK);
        display.drawString(network, display.width() / 2, 41, 4);
        display.drawString("Wi-Fi password", display.width() / 2, 82, 2);
        display.drawString(wifiPassword, display.width() / 2, 115, 2);
        display.drawString("192.168.4.1", display.width() / 2, 147, 2);
        return;
    }
    if (const char* preset = confirmed["preset"].as<const char*>()) {
        auto* timing = videoProfiling && !usbHostActive && !radio ? &liveVideoTiming : nullptr;
        if (drawPreset(preset, batteryLogging ? &playbackInterval.movie : timing)) return;
        releaseDisplayDma();
    }
    if (const char* media = confirmed["media"].as<const char*>()) {
        if (paintMediaFrame(media)) return;
        playingMedia.close();
        gifScreen.reset();
        releaseDisplayDma();
    }
    if (confirmed.containsKey("jpeg") && readCardImage(confirmed["jpeg"].as<const char*>(), true)) return;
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
        if (frames.size() > 1) {
            paintPending = true;
            nextDraw = millis() + period - (millis() - shownSince) % period;
        }
        return;
    }

    display.fillScreen(TFT_BLACK);
    if (strcmp(confirmed["statusText"] | "", "DigitalHairClip") == 0) {
        constexpr auto Title = "Digital HairClip";
        display.setTextDatum(MC_DATUM);
        display.setTextColor(TFT_WHITE, TFT_BLACK);
        if (display.textWidth(Title, 4) * 2 <= display.width() - 24) {
            display.setTextSize(2);
        }
        display.drawString(Title, display.width() / 2, display.height() / 2, 4);
        display.setTextSize(1);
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
}

void draw() {
    if (batteryVisible) {
        if (!due(batteryUntil)) return;
        batteryVisible = false;
        wakeScreen();
    }
    if (wifiDetailsVisible && due(wifiDetailsUntil)) {
        wifiDetailsVisible = false;
        wakeScreen();
    }
    if (!paintPending || !due(nextDraw)) return;
    paintPending = false;
    const uint32_t started = batteryLogging ? micros() : 0;
    drawScreenContents();
    drawStatusBadges();
    if (batteryLogging) {
        ++playbackInterval.draws;
        playbackInterval.drawUs += uint32_t(micros() - started);
    }
}

void reply(int code, const JsonDocument& doc) {
    String body;
    serializeJson(doc, body);
    server.sendHeader("Cache-Control", "no-store");
    server.send(code, "application/json; charset=utf-8", body);
}

void feedState(JsonDocument& response);

void state(int code = 200) {
    StaticJsonDocument<2048> response;
    response["clipId"] = network;
    response["remainingMs"] = radio && !due(radioEnd) ? radioEnd - millis() : 0;
    response["displayKey"] = confirmed["studio"]["libraryKey"] | "";
    response["externalPower"] = externalPower;
    response["batteryPercent"] = externalPower ? beforeUsb : batteryLevel;
    response["displayName"] = confirmed["studio"]["name"] | "";
    response["displayPreset"] = confirmed["preset"] | "";
    response["displayMedia"] = confirmed["media"] | "";
    response["statusText"] = confirmed["statusText"];
    response["mode"] = moods ? "moods" : "normal";
    feedState(response);
    response["side"] = rightSide ? "right" : "left";
    response["brightness"] = brightness;
    response["developerMode"] = developerMode;
    response["batteryLogging"] = batteryLogging;
    response["batteryTopMv"] = batteryCalibration.fullMv;
    response["batteryLearningStatus"] = learningStatus;
    response["batteryTopSamples"] = batteryCalibration.votes;
    response["chargeTest"] = chargeTest != ChargeTest::Idle;
    if (filesystem) {
        response["batteryLog"] = LittleFS.exists(BatteryLogPath);
        response["chargeLog"] = LittleFS.exists(ChargeLogPath);
        response["previousBatteryLog"] = LittleFS.exists(PreviousBatteryLogPath);
        response["batteryLogV2"] = LittleFS.exists(BatteryLogV2Path);
        response["batteryLogV3"] = LittleFS.exists(BatteryLogV3Path);
        response["batteryLogV4"] = LittleFS.exists(BatteryLogV4Path);
        JsonObject storage = response.createNestedObject("storage");
        storage["usedBytes"] = LittleFS.usedBytes();
        storage["totalBytes"] = LittleFS.totalBytes();
        storage["uploadBytes"] = mediaBudget();
    }
    multi_heap_info_t heap{};
    heap_caps_get_info(&heap, MALLOC_CAP_INTERNAL);
    JsonObject ram = response.createNestedObject("ram");
    ram["totalBytes"] = heap.total_allocated_bytes + heap.total_free_bytes;
    ram["usedBytes"] = heap.total_allocated_bytes;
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

static void shutdownAccessPoint() {
    // Stop DHCP while the AP netif is still valid. The synchronous call also
    // lets the TCP/IP task process queued work before tearing down Wi-Fi.
    if (auto* netif=WiFi.AP.netif()) esp_netif_dhcps_stop(netif);
    WiFi.mode(WIFI_OFF);
}

void stopRadio() {
    if (!radio) return;
    endDraft(false);
    incomingMedia.close();
    if (filesystem && LittleFS.exists(MediaTemporary)) LittleFS.remove(MediaTemporary);
    editorPower.restore();
    server.client().stop();
    server.stop();
    maintenance::reset();
    shutdownAccessPoint();
    radio = false;
    wifiDetailsVisible = false;
    wakeScreen();
}

void collectUnusedMedia();

void startRadio() {
    setDisplayCpuSpeed(240);
    // The Wi-Fi details screen interrupts playback. Release the GIF arena
    // before opening the editor, including any partially replayed block.
    if (playingMedia && loopCache.bytes && !presetVideo) {
        playingMedia.close();
        gifScreen.reset();
        playbackBlock.bytes.reset();
        loopCache.clear();
    }
    collectUnusedMedia();
    WiFi.mode(WIFI_AP);
    // Local editor only. With a zero gateway ESP-IDF omits DHCP option 3,
    // so the phone can keep using cellular data for the GitHub download.
    if (!WiFi.softAPConfig(IPAddress(192,168,4,1), IPAddress(0,0,0,0), IPAddress(255,255,255,0)) ||
        !WiFi.softAP(network.c_str(), wifiPassword.c_str(), 1, false, 2)) {
        shutdownAccessPoint();
        return;
    }
    editorPower.begin();
    radio = true;
    radioEnd = millis() + EditMs;
    server.begin();
    Serial.println("Editor: http://192.168.4.1/");
    wakeScreen();
    wifiDetailsUntil = millis() + WifiDetailsMs;
    wifiDetailsVisible = true;
}

void showStatus(JsonVariantConst status) {
    loopCache.clear();
    replayTiming = {};
    movieMHz=160;
    costAverage=0;
    releaseDisplayDma();
    if (presetVideo) {
        plm_video_destroy(presetVideo);
        presetVideo = nullptr;
    }
    playingMedia.close();
    if (draftId.length()) {
        draftId="";
        draftToken="";
        draftTemporary=false;
        LittleFS.remove(MediaTemporary);
    }
    gifScreen.reset();
    playbackBlock.bytes.reset();
    scrollText.rgba.reset();
    confirmed.set(status);
    shownSince = millis();
    wifiDetailsVisible = false;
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

struct CardSlot {
    const char* name;
    const char* path;
    bool moodMode;
};

constexpr CardSlot CardSlots[] = {
    {"normal", "/confirmed.json", false},
    {"moods", "/current-moods.json", true},
    {"pin-normal", "/pin-normal.json", false},
    {"pin-moods", "/pin-moods.json", true}
};

String cardRevision(JsonVariantConst card) {
    String json;
    serializeJson(card, json);
    MD5Builder hash;
    hash.begin();
    hash.add(json);
    hash.calculate();
    return hash.toString();
}

// A saved slot is a starting position in the lane, not an extra slide.
int laneIndex(JsonArrayConst list, JsonVariantConst card) {
    const char* media = card["media"] | "";
    const char* preset = card["preset"] | "";
    int index = 0;
    for (JsonVariantConst entry : list) {
        if (*media ? !strcmp(entry["media"] | "", media)
            : *preset ? !strcmp(entry["preset"] | "", preset)
            : !entry.containsKey("preset") && !entry.containsKey("media") &&
              !strcmp(entry["statusText"] | "", card["statusText"] | "") &&
              entry["jpeg"] == card["jpeg"] && entry["frames"] == card["frames"]) return index;
        ++index;
    }
    return -1;
}

#include "feeds.inc"

void feedState(JsonDocument& response) {
    response["build"] = HAIRCLIP_BUILD;
    if (!book) return;
    response["feedRevision"] = (*book)["revision"];
    response["activeFeed"] = (*book)["active"];
    if ((*book)["active"].as<unsigned>() > 1) response["mode"] = "custom";
    response["displayKey"] = draftId.length() ? String("") : visibleKey;
    response["previewActive"] = draftId.length()!=0;
}

void deviceCards() {
    if (!editor()) return;
    if (!filesystem) return error(503, "storage_unavailable");
    DynamicJsonDocument doc(8192);
    auto rows = doc.createNestedArray("cards");
    auto add = [&](const char* slot, JsonVariantConst card, bool removable) {
        auto row = rows.createNestedObject();
        row["slot"] = slot;
        row["text"] = card["statusText"] | "";
        row["name"] = card["studio"]["name"] | "";
        if (removable) row["revision"] = cardRevision(card);
        if (const char* preset = card["preset"].as<const char*>()) row["preset"] = preset;
        const char* media = card["media"] | "";
        String path = mediaPath(media);
        if (!path.isEmpty()) {
            row["media"] = media;
            File file = LittleFS.open(path, "r");
            if (file) row["bytes"] = file.size();
        } else if (const char* jpeg = card["jpeg"].as<const char*>()) {
            row["bytes"] = strlen(jpeg);
        }
    };
    add("active", confirmed.as<JsonVariantConst>(), false);
    DynamicJsonDocument saved(DocumentBytes);
    if (book) {
        for (auto feed : (*book)["feeds"].as<JsonArrayConst>()) {
            auto pin = definition(definitions->as<JsonArrayConst>(),feed["pin"]);
            if (!pin.isNull() && doc.memoryUsage()<2048) add(feed["name"],pin,false);
        }
    } else for (const auto& slot : CardSlots) {
        if (LittleFS.exists(slot.path) && readState(saved, slot.path) && saved.is<JsonObject>()) {
            add(slot.name, saved.as<JsonVariantConst>(), true);
            DynamicJsonDocument lane(DocumentBytes);
            if (readState(lane, catalogPath(slot.moodMode)) && lane.is<JsonArray>())
                rows[rows.size()-1]["outsideLane"] = laneIndex(lane.as<JsonArrayConst>(), saved.as<JsonVariantConst>()) < 0;
        }
    }
    auto files = doc.createNestedArray("files");
    const unsigned offset = std::max(0L, server.arg("offset").toInt());
    unsigned index = 0;
    for (const char* directory : {"/", "/media"}) {
        File root = LittleFS.open(directory);
        if (!root || !root.isDirectory()) continue;
        for (File file = root.openNextFile(); file; file = root.openNextFile()) {
            if (file.isDirectory()) continue;
            String path = file.path();
            bool preset = path.startsWith("/media/");
            if (!preset && !(path.length() == 42 && path.startsWith("/card-") && path.endsWith(".dhc"))) continue;
            if (index++ < offset) continue;
            if (files.size() == 32) {
                doc["nextOffset"] = offset + 32;
                break;
            }
            auto item = files.createNestedObject();
            if (preset) item["path"] = path;
            else {
                item["id"] = path.substring(6, 38);
                char magic[4];
                if (file.read(reinterpret_cast<uint8_t*>(magic), 4) == 4) {
                    bool animation = !memcmp(magic, "DHF1", 4) || !memcmp(magic, "DHB1", 4) || movieCard(magic);
                    if (!memcmp(magic, "DHC1", 4)) {
                        uint16_t length, duration;
                        animation = mediaFrame(file, length, duration) && file.size() > 8u + length;
                    }
                    item["kind"] = animation ? "animation" : "image";
                    if (movieCard(magic)) item["mediaType"] = "mpeg1";
                    if (!memcmp(magic, "DHF1", 4)) item["mediaType"] = "gif";
                }
            }
            item["bytes"] = file.size();
        }
        if (doc.containsKey("nextOffset")) break;
    }
    if (doc.overflowed()) return error(503, "inventory_too_large");
    reply(200, doc);
}

bool referencedMedia(std::vector<String>& retained) {
    auto keep = [&retained](JsonVariantConst status) {
        String path = mediaPath(status["media"].as<const char*>());
        if (!path.isEmpty()) retained.push_back(path);
        const char* pin = status["preset"] | "";
        if (!*pin) pin = status["studio"]["pin"] | "";
        if (*pin) retained.push_back(String("/media/pin-") + pin + ".");
    };
    keep(confirmed.as<JsonVariantConst>());
    FeedDoc doc(LibraryBytes);
    const char* saved[] = {"/confirmed.json", "/current-moods.json", "/pin-normal.json",
        "/pin-moods.json", "/statuses.json", "/moods.json", "/library.json"};
    for (const char* path : saved) {
        // The pre-migration files are snapshots. Only live definitions own media now.
        if (book && strcmp(path,"/library.json")) continue;
        if (!LittleFS.exists(path)) continue;
        if (!readState(doc, path)) return false;
        if (doc.is<JsonArray>()) {
            for (auto entry : doc.as<JsonArrayConst>()) keep(entry);
        } else keep(doc.as<JsonVariantConst>());
    }
    return true;
}

void releaseLibraryFiles(const std::vector<String>& retained) {
    for (const auto& asset : EditorAssets) {
        String path = asset.path;
        String group = path.substring(0, path.lastIndexOf('.') + 1);
        if (std::find(retained.begin(), retained.end(), group) == retained.end() && LittleFS.exists(path))
            LittleFS.remove(path);
    }
}

void collectUnusedMedia() {
    if (!filesystem) return;
    std::vector<String> retained;
    if (!referencedMedia(retained)) return;
    // Completed uploads belong to the library even when no playlist references them.
    if (LittleFS.exists("/library.json")) releaseLibraryFiles(retained);
    LittleFS.remove("/media-upload.tmp");
}

void loadStart();

// An unsaved preview never appears in the device inventory. Its random
// token prevents a late close from cancelling a newer preview in another tab.
static void endDraft(bool keepFile) {
    if (!draftId.length()) return;
    draftId = "";
    draftToken = "";
    draftTemporary=false;
    if (book) {
        auto card = definition(definitions->as<JsonArrayConst>(),visibleKey.c_str());
        if (!card.isNull()) { showStatus(card); resetFeedTimer(); }
        else showFeedCard();
    } else loadStart();
    if (!keepFile) LittleFS.remove(MediaTemporary);
}

static bool startDraft(const String& id) {
    StaticJsonDocument<128> sample;
    sample["media"]=id;
    showStatus(sample.as<JsonVariantConst>());
    draftId=id;
    draftTemporary=!LittleFS.exists(mediaPath(id.c_str()));
    if (!draftTemporary && LittleFS.exists(MediaTemporary)) LittleFS.remove(MediaTemporary);
    draftToken=String(esp_random(),HEX)+String(esp_random(),HEX);
    feedTimer=false;
    batteryVisible=false;
    paintPending=false;
    if (!paintMediaFrame(id.c_str())) {
        endDraft(false);
        return false;
    }
    drawStatusBadges();
    return true;
}

static void showCardApi() {
    if (!editor()) return;
    if (maintenance::busy()) return error(409,"update_in_progress");
    if (!book || !definitions) return error(503,"feeds_unavailable");
    StaticJsonDocument<512> input;
    if (deserializeJson(input,server.arg("plain"))) return error(400,"invalid_request");
    radioEnd=millis()+EditMs;
    StaticJsonDocument<192> result;
    if (server.method()==HTTP_DELETE) {
        if (draftToken.length() && draftToken==(input["token"] | "")) endDraft(false);
        result["ok"]=true;
    } else if (input.containsKey("promote")) {
        if (!draftToken.length() || draftToken!=(input["promote"] | "")) return error(409,"preview_expired");
        const String id=draftId, path=mediaPath(id.c_str());
        endDraft(true);
        if (!LittleFS.exists(path) && !LittleFS.rename(MediaTemporary,path)) {
            LittleFS.remove(MediaTemporary);
            return error(507,"storage_write_failed");
        }
        LittleFS.remove(MediaTemporary);
        result["media"]=id;
    } else {
        const String key=input["key"] | "";
        auto card=definition(definitions->as<JsonArrayConst>(),key.c_str());
        StaticJsonDocument<128> physical;
        const String id=input["media"] | "";
        if (card.isNull() && id.length() && key==String("file-")+id) {
            const String path=mediaPath(id.c_str());
            if (!path.length() || !LittleFS.exists(path)) return error(404,"not_found");
            physical["media"]=id;
            card=physical.as<JsonObjectConst>();
        }
        if (card.isNull()) return error(404,"not_found");
        batteryVisible=false;
        showStatus(card);
        visibleKey=key;
        resetFeedTimer();
        result["key"]=key;
    }
    reply(200,result);
}


void deleteDeviceCard() {
    if (!editor()) return;
    if (book) return error(409,"use_feeds");
    if (!filesystem) return error(503, "storage_unavailable");
    if (maintenance::busy()) return error(409, "update_in_progress");
    if (server.header("Content-Type") != "application/json") return error(415, "json_required");
    StaticJsonDocument<192> input;
    if (deserializeJson(input, server.arg("plain"))) return error(400, "invalid_request");
    const char* name = input["slot"] | "";
    const char* revision = input["revision"] | "";
    for (const auto& slot : CardSlots) {
        if (strcmp(name, slot.name)) continue;
        DynamicJsonDocument saved(DocumentBytes);
        if (!LittleFS.exists(slot.path) || !readState(saved, slot.path) ||
            cardRevision(saved.as<JsonVariantConst>()) != revision)
            return error(409, "card_changed");
        const bool isActive = moods == slot.moodMode && cardRevision(confirmed.as<JsonVariantConst>()) == revision;
        if (!LittleFS.remove(slot.path)) return error(507, "storage_write_failed");
        if (isActive) loadStart();
        radioEnd = millis() + EditMs;
        return state();
    }
    error(400, "invalid_slot");
}

void deleteDeviceMedia() {
    if (!editor()) return;
    if (!filesystem) return error(503, "storage_unavailable");
    if (maintenance::busy()) return error(409, "update_in_progress");
    if (server.header("Content-Type") != "application/json") return error(415, "json_required");
    StaticJsonDocument<128> input;
    if (deserializeJson(input, server.arg("plain"))) return error(400, "invalid_request");
    const char* id = input["media"] | "";
    const String path = mediaPath(id);
    if (path.isEmpty() || !LittleFS.exists(path)) return error(404, "not_found");
    const auto matches = [id](JsonVariantConst card) { return !strcmp(card["media"] | "", id); };
    // Read all persisted references before changing any of them.
    std::vector<String> retained;
    if (!referencedMedia(retained)) return error(500, "catalog_unreadable");
    if (book) for (auto row : definitions->as<JsonArrayConst>())
        if (matches(row) && feedUses(row["libraryKey"] | "")) return error(409,"media_in_use");
    FeedDoc doc(LibraryBytes);
    for (const char* catalog : {catalogPath(false), catalogPath(true), "/library.json"}) {
        if (!LittleFS.exists(catalog)) continue;
        if (!readState(doc, catalog) || !doc.is<JsonArray>()) return error(500, "catalog_unreadable");
        auto cards = doc.as<JsonArray>();
        const size_t count = cards.size();
        for (size_t i = count; i > 0; --i) if (matches(cards[i - 1])) cards.remove(i - 1);
        if (cards.size() != count && !save(doc, catalog)) return error(507, "storage_write_failed");
        if (book && !strcmp(catalog,"/library.json")) definitions->set(doc.as<JsonVariantConst>());
    }
    for (const auto& slot : CardSlots) {
        if (LittleFS.exists(slot.path) && readState(doc, slot.path) && matches(doc.as<JsonVariantConst>()) &&
            !LittleFS.remove(slot.path)) return error(507, "storage_write_failed");
    }
    if (matches(confirmed.as<JsonVariantConst>())) loadStart();
    retained.clear();
    if (!referencedMedia(retained) || std::find(retained.begin(), retained.end(), path) != retained.end())
        return error(409, "media_in_use");
    if (LittleFS.exists("/names.json")) {
        if (!readState(doc, "/names.json")) return error(500, "names_unreadable");
        const String key = String("file-") + id;
        if (doc.containsKey(key)) {
            doc.remove(key);
            if (!save(doc, "/names.json")) return error(507, "storage_write_failed");
        }
    }
    if (!LittleFS.remove(path)) return error(507, "storage_write_failed");
    radioEnd = millis() + EditMs;
    state();
}

void saveStatus() {
    if (!editor()) return;
    if (book) return error(409,"use_feeds");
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


size_t uploadBudget = 0;

static void uploadIndicator(bool start) {
    static uint32_t lastDraw;
    const uint32_t now = millis();
    if (!start && now - lastDraw < 130) return;
    lastDraw = now;
    if (start) {
        releaseDisplayDma();
        display.fillScreen(TFT_BLACK);
        display.setTextDatum(MC_DATUM);
        display.setTextColor(TFT_WHITE, TFT_BLACK);
        display.drawString("Receiving", 160, 65, 4);
    }
    for (unsigned i = 0; i < 5; ++i)
        display.fillCircle(116 + 22 * i, 110, 6, i == now / 130 % 5 ? TFT_CYAN : TFT_DARKGREY);
}

void receiveMedia() {
    auto& upload = server.upload();
    if (upload.status == UPLOAD_FILE_START) {
        editorPower.restore();
        incomingMedia.close();
        uploadedMedia = "";
        uploadedBytes = 0;
        uploadError = !radio ? 403 : !filesystem ? 503 : 0;
        const String kind=server.header("X-HairClip-Media");
        draftUpload=kind=="preview";
        if (upload.name!="media" || (!draftUpload && kind!="DHC1")) uploadError=400;
        if (!uploadError) {
            endDraft(false);
            LittleFS.remove(MediaTemporary);
            uploadBudget = mediaBudget();
            if (!uploadBudget) {
                uploadError = 507;
                return;
            }
            incomingMedia = LittleFS.open(MediaTemporary, "w");
            if (!incomingMedia) uploadError = 507;
            else { mediaHash.begin(); uploadIndicator(true); }
        }
    } else if (upload.status == UPLOAD_FILE_WRITE && !uploadError) {
        uploadedBytes += upload.currentSize;
        if (uploadedBytes > MaxStreamBytes) uploadError = 413;
        else if (uploadedBytes > uploadBudget) uploadError = 507;
        else if (incomingMedia.write(upload.buf, upload.currentSize) != upload.currentSize) uploadError = 507;
        else { mediaHash.add(upload.buf, upload.currentSize); uploadIndicator(false); }
    } else if (upload.status == UPLOAD_FILE_END) {
        wakeScreen();
        incomingMedia.close();
        if (!uploadError) {
            File check = LittleFS.open(MediaTemporary, "r");
            if (!check || check.size() != uploadedBytes) uploadError = 507;
            else if (!validMedia(check)) uploadError = 400;
            check.close();
        }
        if (!uploadError) {
            mediaHash.calculate();
            String id = mediaHash.toString();
            String path = mediaPath(id.c_str());
            if (draftUpload || LittleFS.exists(path) || LittleFS.rename(MediaTemporary, path)) uploadedMedia = id;
            else uploadError = 507;
        }
        if (!draftUpload || uploadError) LittleFS.remove(MediaTemporary);
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        wakeScreen();
        incomingMedia.close();
        LittleFS.remove(MediaTemporary);
        uploadError = 400;
    }
}

void finishMediaUpload() {
    if (!editor()) return;
    if (uploadError || uploadedMedia.isEmpty()) {
        int code = uploadError ? uploadError : 400;
        return error(code, code == 507 ? "media_storage_full" :
            code == 413 ? "media_too_large" : "invalid_media");
    }
    StaticJsonDocument<192> response;
    if (draftUpload) {
        if (!startDraft(uploadedMedia)) {
            uploadedMedia="";
            return error(503,"preview_failed");
        }
        response["token"]=draftToken;
    }
    response["media"] = uploadedMedia;
    uploadedMedia = "";
    radioEnd = millis() + EditMs;
    reply(201, response);
}

void previewMedia() {
    if (!editor()) return;
    const String path = mediaPath(server.arg("id").c_str());
    if (path.isEmpty() || !filesystem) return error(404, "not_found");
    File file = LittleFS.open(path, "r");
    char magic[CardMagicBytes];
    if (!file || file.read(reinterpret_cast<uint8_t*>(magic), sizeof(magic)) != sizeof(magic)) return error(404, "not_found");
    size_t size;
    if (!memcmp(magic,"RIFF",4)) {
        if (file.size()>MaxJpegBytes || !file.seek(0)) return error(503,"read_failed");
        server.streamFile(file,"image/webp");
        return;
    }
    if (movieCard(magic) || !memcmp(magic, "DHF1", 4)) {
        size = movieThumbnailSize(file, MaxStreamBytes);
        if (!size) return error(404, "not_found");
    } else if (!memcmp(magic, "DHR1", sizeof(magic))) {
        if (file.size() <= CardMagicBytes + RawCardBytes ||
            !file.seek(CardMagicBytes + RawCardBytes)) return error(404, "not_found");
        size = file.size() - file.position();
    } else if (compressedPhoto(magic)) {
        const uint32_t compressed = compressedImageSize(file);
        if (!compressed || !file.seek(file.position() + compressed)) return error(404, "not_found");
        size = file.size() - file.position();
    } else if (!memcmp(magic, "DHT1", sizeof(magic))) {
        uint32_t packed;
        if (!file.seek(16) || file.read(reinterpret_cast<uint8_t*>(&packed), 4) != 4 ||
            file.size() <= 20 + sizeof(scrollText.bg) || packed >= file.size() - 20 - sizeof(scrollText.bg) ||
            !file.seek(20 + sizeof(scrollText.bg) + packed)) return error(404, "not_found");
        size = file.size() - file.position();
    } else if (!memcmp(magic, "DHB1", sizeof(magic))) {
        FrameBlock block;
        uint16_t duration;
        if (!block.load(file) || !block.frame(false, duration)) return error(404, "not_found");
        size = block.at - 4;
        memcpy(jpegBytes, block.bytes.get() + 4, size);
        server.send_P(200, "image/jpeg", reinterpret_cast<const char*>(jpegBytes), size);
        return;
    } else {
        uint16_t length, duration;
        if (memcmp(magic, "DHC1", sizeof(magic)) || !mediaFrame(file, length, duration)) return error(404, "not_found");
        size = length;
    }
    if (size > MaxJpegBytes || file.read(jpegBytes, size) != size) return error(503, "read_failed");
    server.send_P(200, "image/jpeg", reinterpret_cast<const char*>(jpegBytes), size);
}


void libraryApi() {
    if (!editor()) return;
    if (!filesystem) return error(503,"storage_unavailable");
    FeedDoc library(LibraryBytes);
    if (!readState(library,"/library.json") || !library.is<JsonArray>())
        return error(503,"library_unavailable");
    if (server.method() == HTTP_GET) {
        for (auto entry : library.as<JsonArray>()) {
            String revision = cardRevision(entry);
            entry["revision"] = revision;
        }
        if (library.overflowed()) return error(503,"library_full");
        return reply(200,library);
    }
    if (maintenance::busy()) return error(409,"update_in_progress");
    if (server.arg("plain").length() > 12500) return error(413,"payload_too_large");
    DynamicJsonDocument input(DocumentBytes);
    if (deserializeJson(input,server.arg("plain"))) return error(400,"invalid_request");
    String key = input["key"] | "";
    if (key.isEmpty() || key.length() > 64) return error(400,"invalid_key");
    auto entries = library.as<JsonArray>();
    size_t index = 0;
    while (index < entries.size() && key != (entries[index]["libraryKey"] | "")) ++index;
    String previous = index < entries.size() ? cardRevision(entries[index]) : "";
    if (previous != (input["revision"] | "")) return error(409,"library_changed");
    String oldMedia = index < entries.size() ? mediaPath(entries[index]["media"].as<const char*>()) : "";
    std::unique_ptr<FeedDoc> detached;
    if (server.method() == HTTP_DELETE) {
        if (index == entries.size()) return error(404,"not_found");
        if (!book) return error(503,"feeds_unavailable");
        if (feedUses(key)) {
            if (input["removeFromFeeds"] != true) return error(409,"card_in_use");
            if (input["feedRevision"] != (*book)["revision"]) return error(409,"feeds_changed");
            detached.reset(new FeedDoc(FeedBytes));
            if (!detached->set(book->as<JsonVariantConst>())) return error(503,"feeds_unavailable");
            for (auto lane : (*detached)["feeds"].as<JsonArray>()) {
                auto keys = lane["keys"].as<JsonArray>();
                const int position = keyIndex(keys,key.c_str());
                if (position >= 0) keys.remove(position);
                if (lane["pin"] == key) lane["pin"] = nullptr;
            }
        }
        entries.remove(index);
    } else {
        auto card = input["card"].as<JsonObject>();
        if (!card || !validStatus(card)) return error(400,"invalid_status");
        card["libraryKey"] = key;
        card.remove("revision");
        if (index == entries.size()) {
            // A repeated upload or a retry from another tab can have a new key.
            const char* media = card["media"] | "";
            const char* preset = card["preset"] | "";
            for (JsonVariantConst other : entries) {
                if ((*media && !strcmp(other["media"] | "", media)) ||
                    (*preset && !strcmp(other["preset"] | "", preset))) {
                    radioEnd = millis() + EditMs;
                    return reply(200, library);
                }
            }
            if (!entries.add(card)) return error(507,"library_full");
        } else entries[index].set(card);
    }
    // Reserve enough room for the revision returned with each row on GET.
    if (library.overflowed() || library.memoryUsage()+library.size()*64 > LibraryBytes)
        return error(507,"library_full");
    // Unlink before deleting. Even a power cut cannot leave dangling feed keys.
    // commitFeeds swaps the old index into detached for rollback on write error.
    const String previousDisplay = visibleKey;
    if (detached && !commitFeeds(detached)) return error(507,"storage_write_failed");
    if (!save(library,"/library.json")) {
        if (detached && !commitFeeds(detached,previousDisplay)) return error(507,"feeds_detached");
        return error(507,"storage_write_failed");
    }
    if (book) {
        definitions->set(library.as<JsonVariantConst>());
        if (visibleKey == key) showFeedCard(key.c_str());
    }
    std::vector<String> retained;
    if (referencedMedia(retained)) {
        releaseLibraryFiles(retained);
        if (!oldMedia.isEmpty() && std::find(retained.begin(),retained.end(),oldMedia)==retained.end())
            LittleFS.remove(oldMedia);
    }
    radioEnd = millis() + EditMs;
    reply(200,library);
}

void buttonDiagnostics();

void fileNamesApi() {
    if (!editor()) return;
    if (!filesystem) return error(503, "storage_unavailable");
    constexpr auto path = "/names.json";
    DynamicJsonDocument names(DocumentBytes);
    if (LittleFS.exists(path)) {
        if (!readState(names, path) || !names.is<JsonObject>()) return error(500, "names_unreadable");
    } else names.to<JsonObject>();
    if (server.method() == HTTP_GET) return reply(200, names);
    if (maintenance::busy()) return error(409, "update_in_progress");
    StaticJsonDocument<640> input;
    if (deserializeJson(input, server.arg("plain"))) return error(400, "invalid_request");
    const String key = input["key"] | "";
    const String name = input["name"] | "";
    if (!key.length() || key.length() > 80 || !name.length() || name.length() > 240)
        return error(400, "invalid_name");
    names[key] = name;
    if (names.overflowed() || !save(names, path)) return error(507, "storage_write_failed");
    radioEnd = millis() + EditMs;
    reply(200, names);
}

void configureRoutes() {
    server.on("/api/feeds",HTTP_GET,feedsApi);
    server.on("/api/feeds",HTTP_PUT,feedsApi);
    server.on("/api/names", HTTP_GET, fileNamesApi);
    server.on("/api/names", HTTP_PUT, fileNamesApi);
    server.on("/webp_enc.js",HTTP_GET,[] {
        if (!editor()) return;
        server.sendHeader("Content-Encoding","gzip");
        server.send_P(200,"application/javascript",reinterpret_cast<const char*>(WebpScript),sizeof(WebpScript));
    });
    server.on("/webp_enc.wasm",HTTP_GET,[] {
        if (!editor()) return;
        server.sendHeader("Content-Encoding","gzip");
        server.send_P(200,"application/wasm",reinterpret_cast<const char*>(WebpWasm),sizeof(WebpWasm));
    });
    server.on("/mpeg-preview.js", HTTP_GET, [] {
        if (!editor()) return;
        server.sendHeader("Cache-Control", "no-store");
        server.send_P(200, "application/javascript; charset=utf-8", MpegPreview);
    });
    server.on("/mpeg-encoder.js", HTTP_GET, [] {
        if (!editor()) return;
        server.sendHeader("Cache-Control", "no-store");
        server.send_P(200, "application/javascript; charset=utf-8", MpegEncoder);
    });
    maintenance::routes(server, displayUpdate);
    server.on("/api/library",HTTP_GET,libraryApi);
    server.on("/api/library",HTTP_PUT,libraryApi);
    server.on("/api/library",HTTP_DELETE,libraryApi);
    server.on("/gif-decoder.js", HTTP_GET, [] {
        if (editor()) server.send_P(200, "application/javascript; charset=utf-8", GifDecoder);
    });
    server.on("/api/state", HTTP_GET, [] { if (editor()) state(); });
    server.on("/api/developer", HTTP_PUT, [] {
        if (!editor()) return;
        if (maintenance::busy()) return error(409, "update_in_progress");
        StaticJsonDocument<96> input;
        if (deserializeJson(input, server.arg("plain")) || !input["enabled"].is<bool>())
            return error(400, "invalid_developer_mode");
        const bool enabled = input["enabled"];
        if (enabled != developerMode) {
            if (!settings.putBool("developer", enabled)) return error(507, "storage_write_failed");
            developerMode = enabled;
            if (!enabled) {
                if (batteryLogging) {
                    recordBattery("stop");
                    batteryLogging = false;
                }
                if (chargeTest != ChargeTest::Idle) {
                    recordBattery("charge_abort", {0, -1, "marker_only"}, true);
                    chargeTest = ChargeTest::Idle;
                }
                wakeScreen();
            }
        }
        radioEnd = millis() + EditMs;
        state();
    });
    server.on("/api/debug/buttons", HTTP_GET, buttonDiagnostics);
    server.on("/api/device-cards", HTTP_GET, deviceCards);
    server.on("/api/device-cards", HTTP_DELETE, deleteDeviceCard);
    server.on("/api/device-media", HTTP_DELETE, deleteDeviceMedia);
    server.on("/api/battery-log.csv", HTTP_GET, [] {
        if (!editor()) return;
        const String version = server.arg("previous");
        const char* path = version == "1" ? PreviousBatteryLogPath : version == "2" ? BatteryLogV2Path : version == "3" ? BatteryLogV3Path : version == "4" ? BatteryLogV4Path : BatteryLogPath;
        File log = filesystem && LittleFS.exists(path) ? LittleFS.open(path, FILE_READ) : File();
        if (!log || !log.size()) return error(404, "battery_log_empty");
        server.sendHeader("Content-Disposition", version.length() ? "attachment; filename=\"hairclip-battery-previous.csv\""
                                                          : "attachment; filename=\"hairclip-battery.csv\"");
        server.sendHeader("Cache-Control", "no-store");
        server.streamFile(log, "text/csv; charset=utf-8");
    });
    server.on("/api/battery-log.csv", HTTP_DELETE, [] {
        if (!editor()) return;
        if (maintenance::busy()) return error(409, "update_in_progress");
        const String version = server.arg("previous");
        if (version.length() && version != "1" && version != "2" && version != "3" && version != "4")
            return error(400, "invalid_log_version");
        if (version.isEmpty() && batteryLogging) return error(409, "battery_log_active");
        if (!filesystem) return error(503, "storage_unavailable");
        const char* path = version == "1" ? PreviousBatteryLogPath : version == "2" ? BatteryLogV2Path : version == "3" ? BatteryLogV3Path : version == "4" ? BatteryLogV4Path : BatteryLogPath;
        if (LittleFS.exists(path) && !LittleFS.remove(path)) return error(503, "battery_log_delete_failed");
        state();
    });
    server.on("/api/charge-log.csv", HTTP_GET, [] {
        if (!editor()) return;
        File log = filesystem ? LittleFS.open(ChargeLogPath, FILE_READ) : File();
        if (!log || !log.size()) return error(404, "battery_log_empty");
        server.sendHeader("Content-Disposition", "attachment; filename=\"hairclip-charge.csv\"");
        server.sendHeader("Cache-Control", "no-store");
        server.streamFile(log, "text/csv; charset=utf-8");
    });
    server.on("/api/charge-log.csv", HTTP_DELETE, [] {
        if (!editor()) return;
        if (maintenance::busy()) return error(409, "update_in_progress");
        if (chargeTest != ChargeTest::Idle) return error(409, "charge_test_active");
        if (!filesystem) return error(503, "storage_unavailable");
        if (LittleFS.exists(ChargeLogPath) && !LittleFS.remove(ChargeLogPath))
            return error(503, "battery_log_delete_failed");
        state();
    });
    server.on("/api/battery-calibration", HTTP_DELETE, [] {
        if (!editor()) return;
        if (maintenance::busy()) return error(409, "update_in_progress");
        const BatteryCalibration empty{};
        if (settings.putBytes(BatteryCalibrationKey, &empty, sizeof(empty)) != sizeof(empty))
            return error(507, "storage_write_failed");
        if (learningArmed && settings.putBool(BatteryArmedKey, false) != 1)
            return error(507, "storage_write_failed");
        learningArmed = false;
        learningStatus = "idle";
        batteryCalibration = empty;
        filteredBatteryMv = 0;
        state();
    });
    server.on("/api/brightness", HTTP_PUT, [] {
        if (!editor()) return;
        StaticJsonDocument<96> input;
        if (deserializeJson(input, server.arg("plain")) || !input["brightness"].is<int>())
            return error(400, "invalid_brightness");
        int value = input["brightness"];
        if (value < 1 || value > 16) return error(400, "invalid_brightness");
        if (value != brightness) {
            if (!settings.putUChar("brightness", value)) return error(507, "storage_write_failed");
            brightness = value;
            applyBrightness();
        }
        radioEnd = millis() + EditMs;
        state();
    });
    server.on("/api/show", HTTP_PUT, showCardApi);
    server.on("/api/show", HTTP_DELETE, showCardApi);
    server.on("/api/status", HTTP_PUT, saveStatus);
    server.on("/api/media", HTTP_POST, finishMediaUpload, receiveMedia);
    server.on("/api/media/preview", HTTP_GET, previewMedia);
    server.on("/api/media/file", HTTP_GET, [] {
        if (!editor()) return;
        String path = mediaPath(server.arg("id").c_str());
        if (path.isEmpty() || !filesystem) return error(404, "not_found");
        File file = LittleFS.open(path, "r");
        if (!file) return error(404, "not_found");
        server.streamFile(file, "application/octet-stream");
    });
    server.on("/api/session/end", HTTP_POST, [] {
        if (!editor()) return;
        if (maintenance::busy()) return error(409, "update_in_progress");
        server.send(204);
        // Let the station receive the acknowledgement before tearing down the AP.
        delay(150);
        stopRadio();
    });
    server.on("/api/session/activity", HTTP_POST, [] {
        if (!editor()) return;
        radioEnd = millis() + EditMs;
        server.send(204);
    });
    server.on("/api/statuses", HTTP_GET, [] {
        if (!editor()) return;
        if (book) {
            FeedDoc result(LibraryBytes);
            auto cards = result.to<JsonArray>();
            auto lane = (*book)["feeds"][server.arg("mode") == "moods" ? 1 : 0];
            for (auto key : lane["keys"].as<JsonArrayConst>())
                cards.add(definition(definitions->as<JsonArrayConst>(),key));
            if (result.overflowed()) return error(503,"catalog_unreadable");
            return reply(200,result);
        }
        DynamicJsonDocument catalog(DocumentBytes);
        const char* path = catalogPath(server.arg("mode") == "moods");
        if (!filesystem) return error(503, "storage_unavailable");
        if (!LittleFS.exists(path)) catalog.to<JsonArray>();
        else if (!readState(catalog, path) || !catalog.is<JsonArray>())
            return error(500, "catalog_unreadable");
        reply(200, catalog);
    });
    server.on("/api/statuses", HTTP_PUT, [] {
        if (!editor()) return;
        if (book) return error(409,"use_feeds");
        String body = server.arg("plain");
        DynamicJsonDocument catalog(DocumentBytes);
        if (body.length() > 12500 || deserializeJson(catalog, body) ||
            !catalog.is<JsonArray>()) return error(400, "invalid_catalog");
        for (auto entry : catalog.as<JsonArrayConst>()) {
            if (!validStatus(entry)) return error(400, "invalid_status");
        }
        const bool moodMode = server.arg("mode") == "moods";
        if (!save(catalog, catalogPath(moodMode))) return error(507, "storage_write_failed");
        if (moods == moodMode && laneIndex(catalog.as<JsonArrayConst>(), confirmed.as<JsonVariantConst>()) < 0)
            loadStart();
        radioEnd = millis() + EditMs;
        reply(200, catalog);
    });
    server.on("/", HTTP_GET, [] {
        if (!editor()) return;
        server.sendHeader("Cache-Control", "no-store");
        server.send_P(200, "text/html; charset=utf-8", EmbeddedEditor);
    });
    server.onNotFound([] {
        if (!editor()) return;
        String path = server.uri();
        if (server.method() != HTTP_GET || path.indexOf("..") >= 0) {
            return error(404, "not_found");
        }
        for (const auto& asset : EditorAssets) {
            if (path == asset.path) {
                File file = LittleFS.open(asset.path, FILE_READ);
                if (!file) return error(404, "not_found");
                const size_t size = file.size();
                if (path.endsWith(".m1v")) {
                    uint32_t rawSize;
                    if (packedMovie(file, rawSize)) {
                        if (!rawSize || rawSize > MaxMediaBytes || size <= 8) return error(500, "invalid_movie");
                        server.sendHeader("Content-Encoding", "deflate");
                        server.setContentLength(size - 8);
                        server.send(200, asset.mime, "");
                        static uint8_t chunk[4096];
                        while (file.available() && server.client().connected()) {
                            size_t n = file.read(chunk, sizeof(chunk));
                            if (!n) break;
                            server.sendContent(reinterpret_cast<const char*>(chunk), n);
                        }
                        return;
                    }
                }
                if (path.endsWith(".mp4")) {
                    server.sendHeader("Accept-Ranges", "bytes");
                    String range = server.header("Range");
                    if (range.startsWith("bytes=")) {
                        char* end;
                        const char* start = range.c_str() + 6;
                        const unsigned long first = strtoul(start, &end, 10);
                        if (end != start && *end == '-' && first < size) {
                            const char* tail = end + 1;
                            const unsigned long last = *tail ? std::min<unsigned long>(strtoul(tail,&end,10),size-1) : size-1;
                            if ((!*tail || !*end) && last >= first && file.seek(first)) {
                                server.sendHeader("Content-Range", String("bytes ") + first + "-" + last + "/" + size);
                                size_t left = last - first + 1;
                                server.setContentLength(left);
                                server.send(206, asset.mime, "");
                                char buf[1024];
                                while (left && server.client().connected()) {
                                    size_t n = file.read(reinterpret_cast<uint8_t*>(buf), std::min(left,sizeof(buf)));
                                    if (!n) break;
                                    server.sendContent(buf,n);
                                    left -= n;
                                }
                                return;
                            }
                        }
                        server.sendHeader("Content-Range", String("bytes */") + size);
                        return error(416,"invalid_range");
                    }
                }
                server.streamFile(file, asset.mime);
                return;
            }
        }
        if (!filesystem) return error(404, "not_found");
        File asset = LittleFS.open(String("/www") + path, "r");
        if (!asset || asset.isDirectory()) return error(404, "not_found");
        const char* mime = "application/octet-stream";
        if (path.endsWith(".js")) mime = "application/javascript";
        if (path.endsWith(".css")) mime = "text/css";
        if (path.endsWith(".svg")) mime = "image/svg+xml";
        if (path.endsWith(".png")) mime = "image/png";
        if (path.endsWith(".jpg") || path.endsWith(".jpeg")) mime = "image/jpeg";
        if (path.endsWith(".gif")) mime = "image/gif";
        if (path.endsWith(".webp")) mime = "image/webp";
        if (path.endsWith(".mp4")) mime = "video/mp4";
        if (path.endsWith(".woff2")) mime = "font/woff2";
        server.streamFile(asset, mime);
    });
}

bool ensurePassword() {
    if (wifiPassword.length() == 8 &&
        strspn(wifiPassword.c_str(), "0123456789") == 8) return true;
    constexpr uint32_t PasswordSpace = 100000000;
    constexpr uint32_t Limit = UINT32_MAX - UINT32_MAX % PasswordSpace;
    uint32_t randomWord;
    bootloader_random_enable();
    do {
        randomWord = esp_random();
    } while (randomWord >= Limit);
    bootloader_random_disable();
    char key[9];
    snprintf(key, sizeof(key), "%08lu", static_cast<unsigned long>(randomWord % PasswordSpace));
    if (!settings.putString("wifi-key", key)) return false;
    wifiPassword = key;
    return true;
}

// USB test without flash writes. Measure decode separately from TFT transfer.
static void photoRam(size_t size) {
    if (!decodedFrame || size<30 || size>sizeof(jpegBytes) || radio || batteryLogging ||
        chargeTest!=ChargeTest::Idle || maintenance::busy()) {
        Serial.println("PHOTORAM busy or invalid size");
        return;
    }
    setDisplayCpuSpeed(240);
    Serial.println("PHOTORAM ready");
    if (Serial.readBytes(jpegBytes,size)!=size) { Serial.println("PHOTORAM timeout"); wakeScreen(); return; }
    const bool webp=!memcmp(jpegBytes,"RIFF",4);
    const uint32_t ps=MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT, ram=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
    const size_t freePS=heap_caps_get_free_size(ps), freeRAM=heap_caps_get_free_size(ram);
    const bool monitor=heap_caps_monitor_local_minimum_free_size_start()==ESP_OK;
    const uint32_t t=micros();
    int count=0;
    for (;count<5;++count) {
        if (!(webp ? decodeWebp(jpegBytes,size) : decodeCardJpeg(jpegBytes,size,false))) break;
    }
    const uint32_t elapsed=micros()-t;
    const size_t peakPS=freePS-std::min(freePS,heap_caps_get_minimum_free_size(ps));
    const size_t peakRAM=freeRAM-std::min(freeRAM,heap_caps_get_minimum_free_size(ram));
    if (monitor) heap_caps_monitor_local_minimum_free_size_stop();
    const int deltaPS=int(freePS)-int(heap_caps_get_free_size(ps));
    if (webp && count==5) display.pushImage(0,0,DisplayWidth,DisplayHeight,decodedFrame);
    const unsigned crc=webp && count==5 ? esp_rom_crc32_le(0,reinterpret_cast<uint8_t*>(decodedFrame),RawCardBytes) : 0;
    Serial.printf("PHOTORAM frames=%d us=%u psPeak=%u ramPeak=%u psDelta=%d monitor=%d crc=%08x\n",
        count,unsigned(elapsed),unsigned(peakPS),unsigned(peakRAM),deltaPS,monitor,crc);
    wakeScreen();
}

void checkMemory(const String& mode) {
    const bool all=mode=="MEMTEST", wifi=mode=="MEMTEST WIFI", editorOnly=mode=="MEMTEST EDITOR";
    const bool storage=all || mode=="MEMTEST FS", mediaTest=all || mode=="MEMTEST MEDIA";
    if (!wifi && !editorOnly && !storage && !mediaTest) return;
    if (radio || !filesystem || batteryLogging || chargeTest!=ChargeTest::Idle || maintenance::busy()) {
        Serial.println("MEMTEST requires Wi-Fi off and mounted storage");
        return;
    }
    // Exercise storage without changing a saved card, either list, or the pin.
    constexpr auto scratch = "/memtest.json";
    if (!ensurePassword()) return;
    String samplePath;
    {
        File root = LittleFS.open("/");
        for (File file = root.openNextFile(); file; file = root.openNextFile()) {
            String path = file.path();
            if (path.startsWith("/card-") && path.endsWith(".dhc")) {
                samplePath = path;
                break;
            }
        }
    }
    Serial.printf("MEMTEST media=%s\n", samplePath.isEmpty() ? "none" : "present");
    for (unsigned cycle = 1; cycle <= 10; ++cycle) {
        bool ok=true;
        if (all || editorOnly) {
            startRadio();
            ok=radio && editorPower.test();
        } else if (wifi) {
            ok=WiFi.mode(WIFI_AP);
            delay(100);
            ok=WiFi.mode(WIFI_OFF) && ok;
        }
        if (storage && ok) {
            DynamicJsonDocument copy(DocumentBytes);
            ok=save(confirmed,scratch) && readState(copy,scratch);
            if (LittleFS.exists(scratch)) ok=LittleFS.remove(scratch) && ok;
        }
        if (mediaTest && ok && !samplePath.isEmpty()) {
            File media=LittleFS.open(samplePath,"r");
            ok=media && validMedia(media);
            media.close();
            if (ok && book) ok=startDraft(samplePath.substring(6,38));
        }
        if (radio) stopRadio();
        else endDraft(false);
        ok = ok && !draftId.length() && !LittleFS.exists(MediaTemporary);
        delay(300);
        const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
        const uint32_t ps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
        multi_heap_info_t mem{};
        heap_caps_get_info(&mem,ps);
        Serial.printf("PSBLOCKS used=%u free=%u allocated=%u\n",unsigned(mem.allocated_blocks),
            unsigned(mem.free_blocks),unsigned(mem.total_allocated_bytes));
        Serial.printf("MEMTEST cycle=%u ok=%d free=%u largest=%u intact=%d psram=%u psLargest=%u psIntact=%d\n",
            cycle, ok, unsigned(heap_caps_get_free_size(caps)),
            unsigned(heap_caps_get_largest_free_block(caps)), heap_caps_check_integrity(caps, false),
            unsigned(heap_caps_get_free_size(ps)),unsigned(heap_caps_get_largest_free_block(ps)),
            heap_caps_check_integrity(ps,false));
        if (!ok) break;
    }
    Serial.println("MEMTEST done");
}

bool dmaFrameReady(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t*, void* context) {
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR(static_cast<SemaphoreHandle_t>(context), &wake);
    return wake == pdTRUE;
}

constexpr int DmaPins[] = {TFT_D0, TFT_D1, TFT_D2, TFT_D3, TFT_D4, TFT_D5, TFT_D6, TFT_D7,
                           TFT_WR, TFT_DC, TFT_CS};
constexpr size_t DmaPinCount = sizeof(DmaPins) / sizeof(DmaPins[0]);
struct DisplayDma {
    esp_lcd_i80_bus_handle_t bus = nullptr;
    esp_lcd_panel_io_handle_t io = nullptr;
    SemaphoreHandle_t ready = nullptr;
    uint16_t* pixels = nullptr;
    uint16_t* stripes = nullptr;
    bool pending=false, active=false;
    uint32_t gpio[DmaPinCount]{}, lcd[DmaPinCount]{};
    bool routedOnce = false;
    bool disabled = false;
    bool copyRequested = false;
    unsigned frames = 0;
    unsigned directFrames = 0;
};
DisplayDma displayDma;

void lcdPinRouting(uint32_t* route, bool read) {
    for (size_t i = 0; i < DmaPinCount; ++i) {
        const uint32_t reg = GPIO_FUNC0_OUT_SEL_CFG_REG + DmaPins[i] * 4;
        if (read) route[i] = REG_READ(reg);
        else REG_WRITE(reg, route[i]);
    }
}

void releaseDisplayDma() {
    auto& dma = displayDma;
    if (!dma.ready) return;
    if (dma.io) esp_lcd_panel_io_del(dma.io);
    if (dma.bus) esp_lcd_del_i80_bus(dma.bus);
    free(dma.pixels);
    free(dma.stripes);
    dma.stripes=nullptr;
    dma.active=dma.pending=false;
    vSemaphoreDelete(dma.ready);
    // Deleting the panel disables the GPIO output driver on CS.
    gpio_set_direction(gpio_num_t(TFT_CS), GPIO_MODE_OUTPUT);
    gpio_set_level(gpio_num_t(TFT_CS), 1);
    lcdPinRouting(dma.gpio, false);
    dma.io = nullptr;
    dma.bus = nullptr;
    dma.ready = nullptr;
    dma.pixels = nullptr;
    dma.routedOnce = false;
}

esp_err_t startDisplayDma() {
    auto& dma = displayDma;
    dma.ready = xSemaphoreCreateBinary();
    if (!dma.ready) return ESP_ERR_NO_MEM;
    lcdPinRouting(dma.gpio, true);
    esp_lcd_i80_bus_config_t busConfig{};
    busConfig.dc_gpio_num = TFT_DC;
    busConfig.wr_gpio_num = TFT_WR;
    busConfig.clk_src = LCD_CLK_SRC_DEFAULT;
    std::copy_n(DmaPins, 8, busConfig.data_gpio_nums);
    busConfig.bus_width = 8;
    busConfig.max_transfer_bytes = RawCardBytes;
    busConfig.dma_burst_size = 32;
    esp_lcd_panel_io_i80_config_t ioConfig{};
    ioConfig.cs_gpio_num = TFT_CS;
    ioConfig.pclk_hz = 10000000;
    ioConfig.trans_queue_depth = 1;
    ioConfig.on_color_trans_done = dmaFrameReady;
    ioConfig.user_ctx = dma.ready;
    ioConfig.lcd_cmd_bits = 8;
    ioConfig.lcd_param_bits = 8;
    ioConfig.dc_levels.dc_data_level = 1;
    ioConfig.flags.swap_color_bytes = true;

    const esp_err_t result = esp_lcd_new_i80_bus(&busConfig, &dma.bus);
    if (result != ESP_OK) return result;
    return esp_lcd_new_panel_io_i80(dma.bus, &ioConfig, &dma.io);
}

// Two non-overlapping buffers, each holds a 320 x 32 stripe. Do not
// repurpose the pins or free a buffer while the LCD peripheral owns it.
static bool waitBand() {
    auto& dma = displayDma;
    if (!dma.pending) return true;
    if (xSemaphoreTake(dma.ready,pdMS_TO_TICKS(500)) != pdTRUE) return false;
    dma.pending=false;
    if (!dma.routedOnce) {
        lcdPinRouting(dma.lcd,true);
        dma.routedOnce=true;
    }
    return true;
}

bool finishBand() {
    auto& dma = displayDma;
    if (!dma.active) return true;
    bool ok = waitBand();
    if (ok) lcdPinRouting(dma.gpio,false);
    dma.active=false;
    if (!ok) {
        releaseDisplayDma();
        dma.disabled=true;
    }
    return ok;
}

bool queueBand(const Band& r, unsigned slot) {
    auto& dma = displayDma;
    if (dma.disabled || dma.copyRequested) return false;
    if (!dma.io && startDisplayDma()!=ESP_OK) {
        releaseDisplayDma();
        dma.disabled=true;
        return false;
    }
    constexpr unsigned Stripe=DisplayWidth*32;
    if (!dma.stripes) dma.stripes=static_cast<uint16_t*>(heap_caps_aligned_alloc(
        FrameDmaAlignment,2*Stripe*sizeof(uint16_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_DMA|MALLOC_CAP_8BIT));
    if (!dma.stripes) return false;
    auto* dst=dma.stripes+slot*Stripe;
    for (unsigned j=0;j<r.h;j++)
        memcpy(dst+j*r.w,decodedFrame+(r.y+j)*DisplayWidth+r.x,r.w*2);
    if (!waitBand()) return false;
    if (!dma.active && dma.routedOnce) lcdPinRouting(dma.lcd,false);
    dma.active=true;
    const uint16_t xEnd=r.x+r.w-1, y=r.y+35, yEnd=y+r.h-1;
    const uint8_t cols[]={uint8_t(r.x>>8),uint8_t(r.x),uint8_t(xEnd>>8),uint8_t(xEnd)};
    const uint8_t rows[]={uint8_t(y>>8),uint8_t(y),uint8_t(yEnd>>8),uint8_t(yEnd)};
    if (esp_lcd_panel_io_tx_param(dma.io,TFT_CASET,cols,4)!=ESP_OK ||
        esp_lcd_panel_io_tx_param(dma.io,TFT_PASET,rows,4)!=ESP_OK ||
        esp_lcd_panel_io_tx_color(dma.io,TFT_RAMWR,dst,r.size()*2)!=ESP_OK) return false;
    dma.pending=true;
    return true;
}

esp_err_t sendDisplayDma(bool copyFrame) {
    if (!copyFrame && !decodedFrameDmaCompatible) return ESP_ERR_NOT_SUPPORTED;
    auto& dma = displayDma;
    if (!dma.io) {
        const esp_err_t result = startDisplayDma();
        if (result != ESP_OK) return result;
    }
    const uint16_t* pixels = decodedFrame;
    if (copyFrame) {
        if (!dma.pixels) {
            dma.pixels = static_cast<uint16_t*>(esp_lcd_i80_alloc_draw_buffer(
                dma.io, RawCardBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (!dma.pixels) return ESP_ERR_NO_MEM;
        }
        memcpy(dma.pixels, decodedFrame, RawCardBytes);
        pixels = dma.pixels;
    }
    // TFT_eSPI and I80 share the same wires. Once a transfer is complete,
    // return control to TFT_eSPI for overlays and ordinary drawing.
    if (dma.routedOnce) lcdPinRouting(dma.lcd, false);
    // Both landscape rotations use the same panel RAM row offset.
    const uint8_t columns[] = {0, 0, 1, 63};
    const uint8_t rows[] = {0, 35, 0, 204};
    esp_err_t result = esp_lcd_panel_io_tx_param(dma.io, TFT_CASET, columns, sizeof(columns));
    if (result == ESP_OK) result = esp_lcd_panel_io_tx_param(dma.io, TFT_PASET, rows, sizeof(rows));
    if (result == ESP_OK) result = esp_lcd_panel_io_tx_color(dma.io, TFT_RAMWR, pixels, RawCardBytes);
    // The next decode may overwrite the framebuffer only after DMA finishes.
    if (result == ESP_OK && xSemaphoreTake(dma.ready, pdMS_TO_TICKS(500)) != pdTRUE) result = ESP_ERR_TIMEOUT;
    if (result == ESP_OK) {
        if (!dma.routedOnce) {
            lcdPinRouting(dma.lcd, true);
            dma.routedOnce = true;
        }
        ++dma.frames;
        if (!copyFrame) ++dma.directFrames;
        lcdPinRouting(dma.gpio, false);
    }
    return result;
}

void presentMotionFrame() {
    if (!displayDma.disabled) {
        const esp_err_t result = sendDisplayDma(displayDma.copyRequested || !decodedFrameDmaCompatible);
        if (result == ESP_OK) return;
        releaseDisplayDma();
        displayDma.disabled = true;
        Serial.printf("Display DMA unavailable: %s\n", esp_err_to_name(result));
    }
    display.pushImage(0, 0, DisplayWidth, DisplayHeight, decodedFrame);
}

void testDisplayDma() {
    if (!decodedFrame || radio) {
        Serial.println("DMATEST requires PSRAM and Wi-Fi off");
        return;
    }
    releaseDisplayDma();
    constexpr unsigned SampleFrames = 8;
    for (unsigned y = 0; y < DisplayHeight; ++y) {
        auto* row = decodedFrame + y * DisplayWidth;
        std::fill_n(row, DisplayWidth / 2, TFT_MAGENTA);
        std::fill_n(row + DisplayWidth / 2, DisplayWidth / 2, TFT_CYAN);
    }
    setDisplayCpuSpeed(160);
    const uint32_t normalStart = micros();
    for (unsigned i = 0; i < SampleFrames; ++i)
        display.pushImage(0, 0, DisplayWidth, DisplayHeight, decodedFrame);
    const uint32_t normalTime = micros() - normalStart;
    esp_err_t result = sendDisplayDma(true);
    const uint32_t dmaStart = micros();
    unsigned frames = 0;
    while (result == ESP_OK && frames < SampleFrames) {
        result = sendDisplayDma(true);
        if (result == ESP_OK) ++frames;
    }
    const uint32_t dmaTime = micros() - dmaStart;
    if (result != ESP_OK) releaseDisplayDma();
    esp_err_t directResult = sendDisplayDma(false);
    const uint32_t directStart = micros();
    unsigned directFrames = 0;
    while (directResult == ESP_OK && directFrames < SampleFrames) {
        directResult = sendDisplayDma(false);
        if (directResult == ESP_OK) ++directFrames;
    }
    const uint32_t directTime = micros() - directStart;
    releaseDisplayDma();
    wakeScreen();
    Serial.printf("DMATEST software_frames=%u software_us=%lu dma_frames=%u dma_us=%lu result=%s direct_frames=%u direct_us=%lu direct_result=%s\n",
        SampleFrames, (unsigned long)normalTime, frames, (unsigned long)dmaTime, esp_err_to_name(result),
        directFrames, (unsigned long)directTime, esp_err_to_name(directResult));
}

void printVideoTiming(const VideoTiming& timing) {
    Serial.printf("pixels=%u windows=%u skipped=%u cached=%u ",unsigned(timing.pixels),unsigned(timing.windows),unsigned(timing.skipped),unsigned(timing.cached));
    Serial.printf("frames=%lu decode_us=%llu color_us=%llu transfer_us=%llu over_budget=%lu short_gap=%lu\n",
        static_cast<unsigned long>(timing.frames),
        static_cast<unsigned long long>(timing.decodeUs), static_cast<unsigned long long>(timing.colorUs),
        static_cast<unsigned long long>(timing.transferUs), static_cast<unsigned long>(timing.overBudget),
        static_cast<unsigned long>(timing.shortGap));
}

// USB-only playback benchmark. No file, playlist or setting is written.
// Read a bounded MPEG elementary stream, followed by its MD5 as ASCII hex.
void benchmarkRam(size_t size) {
    if (!decodedFrame || size < 12 || size > MaxMediaBytes || radio || batteryLogging ||
        chargeTest != ChargeTest::Idle || maintenance::busy()) {
        Serial.println("VIDRAM busy or invalid size");
        return;
    }
    DynamicJsonDocument saved(DocumentBytes);
    if (!saved.set(confirmed.as<JsonVariantConst>())) return;
    std::unique_ptr<uint8_t, decltype(&free)> bytes(static_cast<uint8_t*>(ps_malloc(size)),free);
    if (!bytes) { Serial.println("VIDRAM no memory"); return; }
    setDisplayCpuSpeed(240);
    Serial.println("VIDRAM ready");
    MD5Builder hash;
    hash.begin();
    const uint32_t deadline=millis()+90000;
    for (size_t i=0; i<size;) {
        const size_t block=std::min<size_t>(4096,size-i);
        if (due(deadline) || Serial.readBytes(bytes.get()+i,block)!=block) {
            Serial.println("VIDRAM timeout");
            return;
        }
        hash.add(bytes.get()+i,block);
        i+=block;
        Serial.write('+');
        delay(1);
    }
    hash.calculate();
    char digest[33]={};
    if (Serial.readBytes(digest,32)!=32 || hash.toString()!=digest ||
        memcmp(bytes.get(),"\x00\x00\x01\xb3\x14\x00\xaa",7)) {
        Serial.println("VIDRAM invalid");
        return;
    }
    unsigned pictures=0;
    for (size_t i=0;i+8<=size;i++) {
        const auto* b=bytes.get()+i;
        if (b[0] || b[1] || b[2]!=1) continue;
        if (b[3]==0xb3 && memcmp(b+4,bytes.get()+4,4)) {
            Serial.println("VIDRAM inconsistent header");
            return;
        }
        if (!b[3]) {
            const unsigned type=(b[5]>>3)&7;
            if ((type!=1 && type!=2) || (!pictures && type!=1)) {
                Serial.println("VIDRAM unsupported picture");
                return;
            }
            ++pictures;
        }
    }
    if (!pictures || pictures>MaxMediaFrames) { Serial.println("VIDRAM bad frames"); return; }
    showStatus(JsonVariantConst());
    VideoTiming timing;
    const uint32_t start=millis();
    if (openMovie(bytes.release(),size)) {
        for (unsigned i=0; i<pictures; ++i) {
            setDisplayCpuSpeed(presetCpuMHz ? presetCpuMHz : movieMHz);
            if (!drawMovieFrame(&timing)) break;
            while (!due(nextDraw)) delay(1);
            delay(1);
        }
    }
    Serial.printf("VIDRAM ms=%u ",unsigned(millis()-start));
    printVideoTiming(timing);
    showStatus(saved.as<JsonVariantConst>());
}

// USB maintenance only. Remove a specific redundant row, never media files.
bool removeDuplicate(const String& key) {
    if (key.isEmpty() || radio || batteryLogging || maintenance::busy() || feedUses(key)) return false;
    DynamicJsonDocument library(DocumentBytes), doc(DocumentBytes);
    if (!readState(library, "/library.json")) return false;
    for (const char* path : {catalogPath(false), catalogPath(true)}) {
        if (!LittleFS.exists(path)) continue;
        if (!readState(doc, path) || !doc.is<JsonArray>()) return false;
        for (auto card : doc.as<JsonArrayConst>())
            if (key == (card["studio"]["libraryKey"] | "")) return false;
    }
    auto rows = library.as<JsonArray>();
    for (size_t i = 0; i < rows.size(); ++i) {
        auto row = rows[i].as<JsonObject>();
        if (key != (row["libraryKey"] | "") || !row["media"].is<const char*>()) continue;
        row.remove("libraryKey");
        for (size_t j = 0; j < i; ++j) {
            if (!doc.set(rows[j])) return false;
            doc.remove("libraryKey");
            if (doc.as<JsonObjectConst>() != JsonObjectConst(row)) continue;
            rows.remove(i);
            if (!save(library, "/library.json")) return false;
            return !book || definitions->set(library.as<JsonVariantConst>());
        }
        break;
    }
    return false;
}

void reportSlots() {
    DynamicJsonDocument doc(DocumentBytes), catalog(DocumentBytes);
    Serial.print("ACTIVE ");
    serializeJson(confirmed, Serial);
    Serial.println();
    if (book) return reportFeeds();
    for (const auto& slot : CardSlots) {
        if (!readState(doc, slot.path)) continue;
        const int index = readState(catalog, catalogPath(slot.moodMode))
            ? laneIndex(catalog.as<JsonArrayConst>(), doc.as<JsonVariantConst>()) : -1;
        Serial.printf("%s index=%d ", slot.name, index);
        serializeJson(doc, Serial);
        Serial.println();
    }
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
            Serial.printf("Network: %s, Wi-Fi: %s, mode: %s, side: %s, CPU: %lu MHz, build: %u\n",
                network.c_str(), radio ? "on" : "off", book && (*book)["active"].as<unsigned>() > 1 ? "custom" : moods ? "moods" : "normal",
                rightSide ? "right" : "left", static_cast<unsigned long>(getCpuFrequencyMhz()), unsigned(HAIRCLIP_BUILD));
        } else if (line.startsWith("VIDRAM ")) {
            benchmarkRam(line.substring(7).toInt());
        } else if (line == "VIDMODE FULL" || line == "VIDMODE AUTO") {
            partialVideo=line.endsWith("AUTO");
            loopCache.clear();
            wakeScreen();
            Serial.println(line);
        } else if (line == "VIDCPU" || line == "VIDCPU AUTO" || line == "VIDCPU 80" || line == "VIDCPU 160" || line == "VIDCPU 240") {
            if (line.length() > 6) presetCpuMHz = line.substring(7).toInt();
            if (presetCpuMHz) Serial.printf("VIDCPU %u MHz\n", presetCpuMHz);
            else Serial.println("VIDCPU AUTO");
        } else if (line == "VIDSTATS START") {
            liveVideoTiming = {};
            videoProfileStarted = millis();
            videoProfileSleepMs = idleSleepMs;
            videoProfiling = true;
            Serial.println("VIDSTATS recording");
        } else if (line == "VIDSTATS STOP" && videoProfiling) {
            videoProfiling = false;
            Serial.printf("VIDSTATS elapsed_ms=%lu sleep_ms=%lu ",
                static_cast<unsigned long>(millis() - videoProfileStarted),
                static_cast<unsigned long>(idleSleepMs - videoProfileSleepMs));
            printVideoTiming(liveVideoTiming);
        } else if (line == "DMA" || line == "DMA COPY" || line == "DMA DIRECT") {
            if (line != "DMA") {
                const bool copy = line == "DMA COPY";
                if (displayDma.copyRequested != copy || displayDma.disabled) {
                    releaseDisplayDma();
                    displayDma.copyRequested = copy;
                    displayDma.disabled = false;
                    wakeScreen();
                }
            }
            const char* mode = displayDma.disabled ? "software"
                : displayDma.copyRequested || !decodedFrameDmaCompatible ? "copy" : "direct";
            Serial.printf("DMA mode=%s direct_frames=%u copy_frames=%u\n", mode,
                displayDma.directFrames, displayDma.frames - displayDma.directFrames);
        } else if (line == "PACKLIB" && !radio && filesystem) {
            setDisplayCpuSpeed(240);
            // The ROM compressor needs more stack than Arduino's loop task.
            // The service task owns the filesystem while the caller waits.
            auto worker = [](void* caller) {
                for (const auto& pair : PresetPairs) {
                    Serial.printf("PACKLIB %s %s\n", pair.movie, packPreset(pair) ? "ok" : "kept");
                }
                xTaskNotifyGive(static_cast<TaskHandle_t>(caller));
                vTaskDelete(nullptr);
            };
            if (xTaskCreate(worker, "pack-library", 32768, xTaskGetCurrentTaskHandle(), 1, nullptr) == pdPASS) {
                ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
                Serial.println("PACKLIB done");
            } else {
                Serial.println("PACKLIB unavailable: stack allocation failed");
            }
            wakeScreen();
        } else if ((line == "VIDTEST" || line == "VIDTEST VERIFY" || line == "VIDTEST CACHE") && !radio && !batteryLogging) {
            setDisplayCpuSpeed(presetCpuMHz ? presetCpuMHz : 160);
            Serial.printf("VIDTEST framebuffer=%d\n", decodedFrame != nullptr);
            for (const auto& asset : EditorAssets) {
                String path = asset.path;
                if (!path.endsWith(".m1v")) continue;
                if (presetVideo) plm_video_destroy(presetVideo);
                presetVideo = nullptr;
                String id = path.substring(11, path.length() - 4);
                if (line == "VIDTEST CACHE" && id!="454511787391944150") continue;
                unsigned frames = 0;
                VideoTiming timing;
                const unsigned dmaBefore = displayDma.frames;
                const unsigned directBefore = displayDma.directFrames;
                uint32_t started = millis();
                while (frames < (line=="VIDTEST CACHE" ? 376 : 30) &&
                       drawPreset(id.c_str(), &timing, line == "VIDTEST VERIFY")) {
                    ++frames;
                    if (!(frames%8)) delay(1);
                }
                Serial.printf("VIDTEST %s frames=%u dma=%u ms=%lu direct=%u\n", id.c_str(), frames,
                    displayDma.frames - dmaBefore, static_cast<unsigned long>(millis() - started),
                    displayDma.directFrames - directBefore);
                Serial.printf("VIDTIME %s mhz=%lu ", id.c_str(), static_cast<unsigned long>(getCpuFrequencyMhz()));
                printVideoTiming(timing);
            }
            if (presetVideo) plm_video_destroy(presetVideo);
            presetVideo = nullptr;
            loopCache.clear();
            releaseDisplayDma();
            wakeScreen();
        } else if ((line.startsWith("VIDCARD ") || line.startsWith("VIDPAIR ")) && !radio && !batteryLogging) {
            const bool paired = line.startsWith("VIDPAIR ");
            String id = line.substring(8);
            File testFile = LittleFS.open(mediaPath(id.c_str()), FILE_READ);
            char magic[4];
            if (testFile && testFile.read(reinterpret_cast<uint8_t*>(magic), 4) == 4 &&
                (!memcmp(magic,"DHF1",4) || movieCard(magic) || !memcmp(magic,"DHB1",4) ||
                 !memcmp(magic,"DHC1",4) || !memcmp(magic,"DHT1",4))) {
                testFile.close();
                DynamicJsonDocument original(DocumentBytes);
                if (original.set(confirmed.as<JsonVariantConst>())) {
                    StaticJsonDocument<192> test;
                    test["media"] = id;
                    showStatus(test.as<JsonVariantConst>());
                    unsigned frames=0, pixels=0, skipped=0, cached=0;
                    uint32_t cachedUs=0, normalUs=0;
                    unsigned fast=0, late=0, repeats=0, repeatLate=0, repeatFast=0;
                    // Compare one full, warmed-up pass without anticipation to
                    // the immediately following pass with it on the same stream.
                    const bool compare = paired && movieCard(magic);
                    const unsigned limitMs = compare ? 100000 : 24000;
                    unsigned passLate=0, passFast=0, passUs=0, passPixels=0;
                    const uint32_t started=millis();
                    while (millis()-started<limitMs) {
                        const bool anticipate = !compare || (replayTiming.length && frames>=2*replayTiming.length);
                        setDisplayCpuSpeed(playbackClock(anticipate));
                        paintPending=false;
                        lastPanel = {};
                        const uint32_t before = micros();
                        if (!paintMediaFrame(id.c_str()) || !paintPending) break;
                        (lastPanel.cached ? cachedUs : normalUs) += micros()-before;
                        cached += lastPanel.cached;
                        fast += lastPanel.fast;
                        if (lastPanel.deadlineUs) {
                            const bool missed = lastPanel.videoUs >= lastPanel.deadlineUs;
                            late += missed;
                            if (replayTiming.length) {
                                ++repeats;
                                repeatLate += missed;
                                repeatFast += lastPanel.fast;
                                if (compare) {
                                    passLate += missed;
                                    passFast += lastPanel.fast;
                                    passUs += lastPanel.videoUs;
                                    passPixels += lastPanel.pixels;
                                }
                            }
                        }
                        ++frames;
                        pixels+=lastPanel.pixels;
                        skipped+=lastPanel.skipped;
                        if (compare) {
                            if (loopCache.ready) break;
                            if (replayTiming.length && repeats && repeats%replayTiming.length==0) {
                                Serial.printf("VIDPAIR anticipate=%u frames=%u late=%u fast=%u us=%u pixels=%u\n",
                                    unsigned(anticipate),replayTiming.length,passLate,passFast,passUs,passPixels);
                                passLate=passFast=passUs=passPixels=0;
                                if (anticipate) break;
                            }
                        }
                        while (!due(nextDraw) && millis()-started<limitMs) delay(1);
                        delay(1);
                    }
                    Serial.printf("VIDCARD frames=%u ms=%lu pixels=%u skipped=%u cached=%u "
                                  "normal_us=%u cached_us=%u cache_bytes=%u capacity=%u "
                                  "fast=%u late=%u repeats=%u repeat_late=%u repeat_fast=%u\n", frames,
                        static_cast<unsigned long>(millis()-started),pixels,skipped,cached,
                        unsigned(normalUs),unsigned(cachedUs),unsigned(loopCache.used),
                        unsigned(loopCache.capacity),fast,late,repeats,repeatLate,repeatFast);
                    showStatus(original.as<JsonVariantConst>());
                }
            }
        } else if (line == "DMATEST") {
            testDisplayDma();
        } else if (line == "REC START" || line == "REC STOP") {
            if ((line == "REC START") != batteryLogging) toggleBatteryLog();
            Serial.println(batteryLogging ? "REC ON" : "REC OFF");
        } else if (line == "LOGEXPORT" || line == "LOGCLEAR") {
            if (!filesystem || batteryLogging || chargeTest != ChargeTest::Idle || maintenance::busy()) {
                Serial.println("LOG BUSY");
                continue;
            }
            bool ok = true;
            for (const char* path : {PreviousBatteryLogPath, BatteryLogV2Path, BatteryLogV3Path, BatteryLogV4Path, BatteryLogPath, ChargeLogPath}) {
                if (!LittleFS.exists(path)) continue;
                if (line == "LOGCLEAR") {
                    if (!LittleFS.remove(path)) ok = false;
                } else {
                    File f = LittleFS.open(path, FILE_READ);
                    if (!f) { ok = false; break; }
                    Serial.printf("LOGFILE %s %u\n", path, unsigned(f.size()));
                    uint8_t chunk[256];
                    while (f.available()) {
                        const size_t n = f.read(chunk, sizeof(chunk));
                        if (!n || Serial.write(chunk, n) != n) { ok = false; break; }
                    }
                    if (!ok) break;
                }
            }
            Serial.println(ok ? "LOG OK" : "LOG ERROR");
        } else if (line == "CALINFO") {
            Serial.printf("CAL top=%u candidate=%u votes=%u armed=%d status=%s\n",
                unsigned(batteryCalibration.fullMv), unsigned(batteryCalibration.candidateMv),
                unsigned(batteryCalibration.votes), learningArmed, learningStatus);
        } else if (line == "NAPSTAT") {
            Serial.printf("NAPSTAT calls=%lu elapsed_ms=%lu uptime_ms=%lu\n",
                (unsigned long)idleSleepCount, (unsigned long)idleSleepMs, (unsigned long)millis());
        } else if (line.startsWith("PHOTORAM ")) {
            photoRam(line.substring(9).toInt());
        } else if (line.startsWith("MEMTEST")) {
            checkMemory(line);
        } else if (line == "BAT") {
            const unsigned millivolts = showBattery();
            Serial.printf("Battery ADC: %u mV, USER=%d BOOT=%d\n",
                millivolts, digitalRead(UserButton) == LOW, digitalRead(BootButton) == LOW);
        } else if (line.startsWith("CARDOK ") && !radio && !batteryLogging) {
            const String id = line.substring(7), path = mediaPath(id.c_str());
            File file = path.isEmpty() ? File() : LittleFS.open(path, "r");
            MD5Builder digest;
            digest.begin();
            bool ok = file && digest.addStream(file, file.size());
            digest.calculate();
            releaseDisplayDma();
            ok = ok && digest.toString() == id && file.seek(0) && validMedia(file);
            Serial.printf("CARDOK %s valid=%d\n", id.c_str(), ok);
            wakeScreen();
        } else if (line == "SLOTS") {
            reportSlots();
        } else if (line.startsWith("LIBDEDUP ")) {
            Serial.println(removeDuplicate(line.substring(9)) ? "LIBDEDUP removed" : "LIBDEDUP unchanged");
        } else if (line == "FEEDS") {
            reportFeeds();
        } else if (line == "INVENTORY") {
            Serial.printf("USB=%d\n", externalPower);
            FeedDoc catalog(LibraryBytes);
            for (const char* path : {catalogPath(false), catalogPath(true), "/library.json"}) {
                Serial.print(path);
                Serial.print(' ');
                if (readState(catalog, path)) serializeJson(catalog, Serial);
                else Serial.print("null");
                Serial.println();
            }
            for (const char* dir : {"/", "/media"}) {
                File root = LittleFS.open(dir);
                if (!root || !root.isDirectory()) continue;
                for (File file = root.openNextFile(); file; file = root.openNextFile()) {
                    if (!file.isDirectory()) Serial.printf("FILE %s %u\n", file.path(), unsigned(file.size()));
                }
            }
            Serial.println("END INVENTORY");
        } else if (line == "FS") {
            Serial.printf("FS mounted=%d used=%u total=%u upload=%u\n", filesystem,
                unsigned(LittleFS.usedBytes()), unsigned(LittleFS.totalBytes()), unsigned(mediaBudget()));
        } else if (line == "SIDE LEFT" || line == "SIDE RIGHT") {
            if (maintenance::busy()) {
                Serial.println("Side unchanged: firmware update in progress");
            } else if (digitalRead(BootButton) == LOW) {
                Serial.println("Release BOOT before changing side.");
            } else if (settings.putBool("right", line == "SIDE RIGHT")) {
                Serial.println("Side saved. Restarting.");
                Serial.flush();
                ESP.restart();
            } else {
                Serial.println("Side could not be saved.");
            }
        }
        line = "";
    }
}

void loadStart() {
    if (book) return showFeedCard();
    DynamicJsonDocument catalog(DocumentBytes), initial(DocumentBytes);
    const bool hasLane = readState(catalog, catalogPath(moods)) && catalog.is<JsonArray>();
    const auto list = catalog.as<JsonArrayConst>();
    for (const char* path : {pinPath(), defaultPath()}) {
        if (!readState(initial, path) || !validStatus(initial.as<JsonVariantConst>())) continue;
        if (!hasLane) return showStatus(initial.as<JsonVariantConst>());
        const int index = laneIndex(list, initial.as<JsonVariantConst>());
        if (index >= 0) return showStatus(list[index]);
    }
    if (list.size()) return showStatus(list[0]);
    initial.clear();
    initial["statusText"] = moods ? "Настроения" : "DigitalHairClip";
    showStatus(initial.as<JsonVariantConst>());
}

void nextItem() {
    if (book) return stepFeed();
    DynamicJsonDocument catalog(DocumentBytes);
    if (!readState(catalog, catalogPath(moods)) || !catalog.size()) {
        wakeScreen();
        return;
    }
    const int index = laneIndex(catalog.as<JsonArrayConst>(), confirmed.as<JsonVariantConst>());
    showStatus(catalog[(index + 1) % catalog.size()].as<JsonVariantConst>());
}

bool heldToWake(int pin) {
    uint32_t started = millis();
    while (digitalRead(pin) == LOW && millis() - started < PowerHoldMs) delay(5);
    return millis() - started >= PowerHoldMs;
}

void sleepNow() {
    releaseDisplayDma();
    stopRadio();
    batteryVisible = false;
    digitalWrite(Backlight, LOW);
    display.writecommand(TFT_SLPIN);
    if (esp_sleep_enable_ext0_wakeup(GPIO_NUM_14, 0) == ESP_OK) {
        rtc_gpio_pullup_en(GPIO_NUM_14);
        rtc_gpio_pulldown_dis(GPIO_NUM_14);
        esp_deep_sleep_start();
    }
}

void powerAnimation(bool waking) {
    display.fillScreen(TFT_BLACK);
    display.setTextDatum(MC_DATUM);
    display.setTextColor(TFT_WHITE, TFT_BLACK);
    display.drawString(waking ? "Digital HairClip" : "Good night", 160, 70, 4);
    const uint16_t accent = display.color565(180, 164, 255);
    display.drawRoundRect(104, 105, 112, 10, 5, accent);
    constexpr unsigned Steps = 10;
    if (!waking) display.fillRect(108, 108, 100, 4, accent);
    for (unsigned step = 1; step <= Steps; ++step) {
        display.fillRect(waking ? 108 + (step - 1) * 10 : 208 - step * 10, 108, 10, 4,
            waking ? accent : TFT_BLACK);
        delay(PowerAnimationMs / Steps);
    }
}

void confirmShutdown() {
    if (batteryLogging) {
        recordBattery("shutdown");
        batteryLogging = false;
    }
    if (chargeTest != ChargeTest::Idle) {
        recordBattery("charge_abort", {0, -1, "marker_only"}, true);
        chargeTest = ChargeTest::Idle;
    }
    stopRadio();
    powerAnimation(false);
    digitalWrite(Backlight, LOW);
    shuttingDown = true;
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

    // 1/2/3 = tap count, 4 = hold.
    int read(uint32_t holdMs = HoldMs, bool whileHeld = false) {
        bool level = digitalRead(pin);
        uint32_t now = millis();
        if (level != sampled) {
            sampled = level;
            changed = now;
        }
        if (sampled != stable && now - changed >= 25) {
            stable = sampled;
            if (stable == LOW) {
                pressed = changed;
                held = false;
            } else if (held) {
                return whileHeld ? 0 : 4;
            } else {
                released = now;
                if (++taps == 3) {
                    int result = taps;
                    taps = 0;
                    return result;
                }
            }
        }
        if (stable == LOW && !held && now - pressed >= holdMs) {
            held = true;
            taps = 0;
            if (whileHeld && sampled == LOW) return 4;
        }
        if (stable == HIGH && sampled == HIGH && taps && now - released >= TapMs) {
            int result = taps;
            taps = 0;
            return result;
        }
        return 0;
    }

};

Button power{UserButton};
Button selectButton{BootButton};

struct ButtonEvent {
    uint32_t count = 0;
    int action = 0;
};
ButtonEvent userEvent, bootEvent;
uint32_t bothButtonCount = 0;

void recordButtonEvent(int pin, int action) {
    if (!action) return;
    auto& event = pin == UserButton ? userEvent : bootEvent;
    ++event.count;
    event.action = action;
}

void buttonDiagnostics() {
    if (!editor()) return;
    if (!developerMode) return error(403, "developer_disabled");
    StaticJsonDocument<320> response;
    response["power"] = power.pin == UserButton ? "USER" : "BOOT";
    response["bothCount"] = bothButtonCount;
    auto writeButton = [&](const char* name, int pin, const ButtonEvent& event) {
        auto button = response.createNestedObject(name);
        button["down"] = digitalRead(pin) == LOW;
        button["count"] = event.count;
        button["action"] = event.action;
    };
    writeButton("user", UserButton, userEvent);
    writeButton("boot", BootButton, bootEvent);
    reply(200, response);
}

bool batteryGesture() {
    static bool captured = false;
    static bool releasing = false;
    static uint32_t releaseSince = 0;
    const uint32_t now = millis();
    bool userDown = digitalRead(UserButton) == LOW;
    bool bootDown = digitalRead(BootButton) == LOW;
    if (userDown && bootDown) {
        if (!captured) {
            captured = true;
            ++bothButtonCount;
            showBattery();
        }
        releasing = false;
    } else if (captured) {
        if (!releasing) {
            releasing = true;
            releaseSince = now;
        }
        if (now - releaseSince < BatteryReleaseDebounceMs) return true;
        if (!userDown && !bootDown) {
            power = Button(power.pin);
            selectButton = Button(selectButton.pin);
            captured = false;
            releasing = false;
            return true;
        }
    }
    return captured;
}

bool blankFilesystemPartition() {
    const esp_partition_t* partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
    if (!partition) return false;
    uint8_t block[512];
    for (size_t offset = 0; offset < partition->size; offset += sizeof(block)) {
        const size_t length = std::min<size_t>(sizeof(block), partition->size - offset);
        if (esp_partition_read(partition, offset, block, length) != ESP_OK ||
            std::any_of(block, block + length, [](uint8_t value) { return value != 0xff; })) return false;
        if (!(offset % 32768)) delay(1);
    }
    return true;
}
}

void setup() {
    Serial.begin(115200);
    decodedFrame = static_cast<uint16_t*>(heap_caps_aligned_alloc(
        FrameDmaAlignment, RawCardBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT));
    decodedFrameDmaCompatible = decodedFrame != nullptr;
    if (!decodedFrame) decodedFrame = static_cast<uint16_t*>(ps_malloc(RawCardBytes));
    rtc_gpio_deinit(GPIO_NUM_14);
    pinMode(UserButton, INPUT_PULLUP);
    pinMode(BootButton, INPUT_PULLUP);
    analogSetPinAttenuation(BatteryAdc, ADC_11db);
    bool fromSleep = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0;
    if (fromSleep && !heldToWake(UserButton)) {
        esp_sleep_enable_ext0_wakeup(GPIO_NUM_14, 0);
        rtc_gpio_pullup_en(GPIO_NUM_14);
        rtc_gpio_pulldown_dis(GPIO_NUM_14);
        esp_deep_sleep_start();
    }
    wakeButtonLatched = fromSleep;
    settings.begin("hairclip", false);
    learningArmed = settings.getBool(BatteryArmedKey, false);
    beforeUsb = settings.getChar("pre-usb", -1);
    if (beforeUsb < 0 || beforeUsb > 100) beforeUsb = -1;
    BatteryCalibration stored;
    if (settings.getBytesLength(BatteryCalibrationKey) == sizeof(stored) &&
        settings.getBytes(BatteryCalibrationKey, &stored, sizeof(stored)) == sizeof(stored) &&
        (!stored.fullMv || validFullSample(stored.fullMv)) &&
        (!stored.votes || (stored.votes < BatteryLearningVotes && validFullSample(stored.candidateMv) &&
                           stored.brightnessStep >= 1 && stored.brightnessStep <= 16))) {
        batteryCalibration = stored;
    }
    developerMode = settings.getBool("developer", false);
    rightSide = settings.getBool("right", false);
    if (rightSide) {
        power.pin = BootButton;
        selectButton.pin = UserButton;
    }
    pinMode(15, OUTPUT);
    digitalWrite(15, HIGH);
    pinMode(Backlight, OUTPUT);
    display.init();
    brightness = constrain(settings.getUChar("brightness", 16), 1, 16);
    display.setSwapBytes(true);
    display.setRotation(rightSide ? 3 : 1);
    display.fillScreen(TFT_BLACK);
    applyBrightness();
    powerAnimation(true);
    wifiPassword = settings.getString("wifi-key");
    moods = settings.getBool("moods");
    char name[22];
    snprintf(name, sizeof(name), "HairClip-%06lX",
        static_cast<unsigned long>((ESP.getEfuseMac() >> 24) & 0xffffff));
    network = name;
    WiFi.persistent(false);
    WiFi.mode(WIFI_OFF);
    esp_ota_img_states_t imageState;
    bool firstBoot = esp_ota_get_state_partition(esp_ota_get_running_partition(), &imageState) == ESP_OK &&
        imageState == ESP_OTA_IMG_PENDING_VERIFY;
    filesystem = LittleFS.begin(false);
    if (!filesystem && firstBoot) esp_ota_mark_app_invalid_rollback_and_reboot();
    if (!filesystem && !firstBoot && blankFilesystemPartition() && LittleFS.format()) {
        filesystem = LittleFS.begin(false);
    }
    if (!filesystem) Serial.println("LittleFS unavailable. Stored data left intact.");
    if (filesystem && LittleFS.exists(MediaTemporary)) LittleFS.remove(MediaTemporary);
    if (!initFeeds()) Serial.println("Feed index unavailable, using previous lists");
    configureRoutes();
    if (firstBoot && filesystem) esp_ota_mark_app_valid_cancel_rollback();
    loadStart();
    Serial.println("DigitalHairClip. Commands: KEY, INFO, BAT, SIDE LEFT, SIDE RIGHT");
}

static void updateUsbHost() {
    static uint32_t lastUsbFrame = 0, usbSeenAt = 0;
    static bool seenHost = false;
    const uint32_t frame = REG_READ(USB_SERIAL_JTAG_FRAM_NUM_REG);
    if (frame != lastUsbFrame) {
        usbSeenAt = millis();
        seenHost = true;
    }
    lastUsbFrame = frame;
    const bool host = seenHost && millis() - usbSeenAt < 1500;
    if (host && !usbHostActive) filteredBatteryMv = 0;
    usbHostActive = host;
}

static bool updateBatteryLearning(bool interaction) {
    enum class Phase { Idle, Powered, Settling, Sampling };
    static Phase phase = Phase::Idle;
    static uint32_t nextProbe = 0, powerSince = 0, readyAt = 0, sampleAt = 0;
    static unsigned samples = 0, sum = 0, lowest = 0, highest = 0;
    constexpr uint32_t ProbeMs = 15000;
    constexpr uint32_t MinimumPowerMs = 5 * 60000;
    constexpr uint32_t SettleMs = 60000;
    const uint32_t now = millis();
    const bool canSample = !interaction && !radio && !batteryVisible;

    if (phase == Phase::Sampling && !canSample) phase = Phase::Settling;
    if (phase == Phase::Sampling && !usbHostActive) {
        if (!due(sampleAt)) return true;
        const unsigned mv = readBatteryMillivolts();
        if (validFullSample(mv)) {
            lowest = std::min(lowest, mv);
            highest = std::max(highest, mv);
            sum += mv;
            if (++samples < 3) {
                sampleAt = now + 100;
                return true;
            }
            if (highest - lowest <= 15 && learningArmed) {
                // Consume before voting so a reset cannot count the same charge twice.
                if (settings.putBool(BatteryArmedKey, false) == 1) {
                    learningArmed = false;
                    learnBatteryTop((sum + samples / 2) / samples);
                    learningStatus = "sampled";
                } else learningStatus = "storage_error";
            }
        }
        phase = learningArmed ? Phase::Settling : Phase::Idle;
        return false;
    }

    if (!due(nextProbe) && !(phase == Phase::Sampling && usbHostActive)) return false;
    nextProbe = now + ProbeMs;
    const unsigned mv = readBatteryMillivolts();
    // A wall adapter may have no USB host. On this board the ADC then commonly reads the USB rail.
    const bool powered = usbHostActive || (mv >= 4400 && mv <= 5500);
    if (externalPower != powered) {
        if (powered && batteryLevel >= 0 && beforeUsb != batteryLevel) {
            beforeUsb = batteryLevel;
            settings.putChar("pre-usb", static_cast<int8_t>(beforeUsb));
        }
        externalPower = powered;
        wakeScreen();
    }
    if (powered) {
        if (phase != Phase::Powered) {
            powerSince = now;
            filteredBatteryMv = 0;
        }
        if (!learningArmed && now - powerSince >= MinimumPowerMs)
            learningArmed = settings.putBool(BatteryArmedKey, true) == 1;
        learningStatus = learningArmed ? "armed" : "charging";
        phase = Phase::Powered;
        return false;
    }
    batteryLevel = estimatedBatteryPercent(mv);
    if (batteryLevel < 0) return false;
    if (phase == Phase::Powered || (phase == Phase::Idle && learningArmed)) {
        if (phase == Phase::Powered && !learningArmed && now - powerSince >= MinimumPowerMs)
            learningArmed = settings.putBool(BatteryArmedKey, true) == 1;
        phase = learningArmed ? Phase::Settling : Phase::Idle;
        learningStatus = learningArmed ? "settling" : "short_charge";
        readyAt = now + SettleMs;
        return false;
    }
    if (phase != Phase::Settling || !due(readyAt) || !canSample) return false;
    if (!learningArmed) { phase = Phase::Idle; return false; }
    if (!validFullSample(mv)) {
        if (settings.putBool(BatteryArmedKey, false) == 1) learningArmed = false;
        learningStatus = "outside_range";
        phase = Phase::Idle;
        return false;
    }
    phase = Phase::Sampling;
    samples = sum = highest = 0;
    lowest = MaximumFullSampleMv;
    sampleAt = now + 300;
    return true;
}

static void idleDisplay(bool gesture) {
    // Keep sampling through debounce, a held key and the multi-tap window.
    if (!gesture && !power.taps && !selectButton.taps && usbHostActive && !radio &&
        !batteryVisible && paintPending && !due(nextDraw) && power.stable && selectButton.stable &&
        power.sampled && selectButton.sampled) {
        delay(1);
        return;
    }
    if (gesture || power.taps || selectButton.taps || !power.stable || !selectButton.stable ||
        !power.sampled || !selectButton.sampled || usbHostActive || radio) {
        delay(5);
        return;
    }
    const uint32_t now = millis();
    // Briefly sample USB after startup, then poll sparsely while on battery.
    int32_t waitMs = 15000;
    if (feedTimer) waitMs = std::min(waitMs, static_cast<int32_t>(feedDeadline - now));
    if (batteryVisible) waitMs = std::min(waitMs, static_cast<int32_t>(batteryUntil - now));
    else if (paintPending) waitMs = std::min(waitMs, static_cast<int32_t>(nextDraw - now));
    if (batteryLogging) waitMs = std::min(waitMs, static_cast<int32_t>(nextBatterySample - now));
    static VideoNap videoNap;
    const bool brief=waitMs<int32_t(MinimumNapMs);
    uint32_t napUs=0;
    if (brief && waitMs>=3 && presetVideo && paintPending && !batteryVisible &&
        int32_t(nextDraw-now)==waitMs) {
        // millis() truncates to the start of the tick. Recompute remaining
        // time on the same clock, keeping subtraction safe across rollover.
        const uint64_t us=esp_timer_get_time();
        const int32_t left=int32_t(nextDraw-uint32_t(us/1000));
        if (left>=3 && left<=waitMs)
            napUs=videoNap.request(left*1000-int32_t(us%1000));
    }
    if (brief && !napUs) {
        delay(1);
        return;
    }
    bool slept=false;
    const uint32_t before=brief ? micros() : 0;
    if (gpio_wakeup_enable(GPIO_NUM_0, GPIO_INTR_LOW_LEVEL) == ESP_OK &&
        gpio_wakeup_enable(GPIO_NUM_14, GPIO_INTR_LOW_LEVEL) == ESP_OK &&
        esp_sleep_enable_gpio_wakeup() == ESP_OK &&
        esp_sleep_enable_timer_wakeup(brief ? napUs : uint64_t(waitMs) * 1000) == ESP_OK) {
        if (esp_light_sleep_start() == ESP_OK) {
            slept=true;
            ++idleSleepCount;
            idleSleepMs += millis() - now;
        }
    }
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
    gpio_wakeup_disable(GPIO_NUM_0);
    gpio_wakeup_disable(GPIO_NUM_14);
    if (brief) {
        videoNap.record(slept,uint32_t(micros()-before),napUs);
        if (slept) return;
    }
    delay(1);
}

void loop() {
    if (shuttingDown) {
        // GPIO14 must be released before arming its level-triggered wake-up.
        if (digitalRead(UserButton) == HIGH && digitalRead(BootButton) == HIGH) {
            delay(25);
            if (digitalRead(UserButton) == HIGH && digitalRead(BootButton) == HIGH) sleepNow();
        }
        delay(5);
        return;
    }
    updateUsbHost();
    provision();
    if (wakeButtonLatched && digitalRead(UserButton) == HIGH) wakeButtonLatched = false;
    const bool batteryAction = maintenance::busy() || wakeButtonLatched || batteryGesture();
    int powerAction = batteryAction ? 0 : power.read(PowerHoldMs, true);
    recordButtonEvent(power.pin, powerAction);
    if (powerAction == 4 && !maintenance::busy()) {
        confirmShutdown();
        return;
    }
    if (powerAction == 3 && !maintenance::busy()) {
        if (radio) stopRadio();
        else if (ensurePassword()) startRadio();
    }

    int selectAction = batteryAction ? 0 : selectButton.read();
    recordButtonEvent(selectButton.pin, selectAction);
    if (developerMode && !maintenance::busy()) {
        if ((power.pin == BootButton ? powerAction : selectAction) == 2) advanceChargeTest();
        if ((power.pin == UserButton ? powerAction : selectAction) == 2) toggleBatteryLog();
    }
    if (batteryLogging && due(nextBatterySample)) {
        nextBatterySample = millis() + BatteryLogInterval;
        if (!recordBattery("sample")) {
            batteryLogging = false;
            if (batteryVisible) batteryUntil = millis();
            wakeScreen();
            Serial.println("Battery log stopped: write failed or storage limit reached");
        }
    }
    if (maintenance::busy()) selectAction = 0;
    if (selectAction == 1) nextItem();
    if (selectAction == 3 && book) {
        if (!physicalFeedAction(false)) Serial.println("Feed change failed");
    } else if (selectAction == 3) {
        moods = !moods;
        settings.putBool("moods", moods);
        loadStart();
    }
    if (selectAction == 4) {
        Serial.println((book ? physicalFeedAction(true) : save(confirmed, pinPath())) ? "Startup item saved" : "Startup item not saved");
        wakeScreen();
    }

    if (feedTimer && !maintenance::busy() && !wifiDetailsVisible && !batteryVisible &&
        !selectAction && !selectButton.taps && selectButton.stable && due(feedDeadline)) stepFeed();

    if (maintenance::rebootReady() && digitalRead(BootButton) == HIGH) ESP.restart();
    if (radio && maintenance::busy()) radioEnd = millis() + EditMs;
    if (radio && due(radioEnd)) stopRadio();
    if (radio) {
        if (!maintenance::busy()) {
            editorPower.poll();
            maintenance::handleClient(server);
        }
        if (maintenance::busy()) { delay(10); return; }
    }
    const bool learningHold = updateBatteryLearning(batteryAction || power.taps || selectButton.taps ||
        !power.sampled || !selectButton.sampled || powerAction || selectAction);
    if (radio) setDisplayCpuSpeed(240);
    else if ((!batteryVisible && paintPending && due(nextDraw)) ||
             (batteryVisible && due(batteryUntil))) {
        const bool motion = !wifiDetailsVisible && (presetVideo || confirmed["preset"].is<const char*>() ||
            confirmed["media"].is<const char*>());
        setDisplayCpuSpeed(motion ? playbackClock() : 160);
    }
    if (!learningHold && power.sampled == power.stable && selectButton.sampled == selectButton.stable) draw();
    if (!radio) setDisplayCpuSpeed(80);
    if (learningHold) {
        delay(5);
        return;
    }
    idleDisplay(batteryAction);
}
