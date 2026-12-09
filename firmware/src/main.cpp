#include <Arduino.h>
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <atomic>
#include <inttypes.h>
#include <math.h>
#include <string>
#include "hal/usb_serial_jtag_ll.h"

#include "aquarium.h"
#include "ltr553.h"
#include "protocol.h"

// ============================================================================
// CoreS3-Lite Neon Holographic Aquarium Firmware
// Features:
//   - BLE Server ("HoloAquarium-S3") receiving tilt-feed commands from iPhone/Web/M5
//   - Pure-black Neon Aquarium with PSRAM double-buffered 50 FPS M5Canvas
//   - 4 Display Modes (Normal 320x240, Prism 30mm 240x240, Prism 25mm 200x200, Mirror-X)
//   - CoreS3-Lite Built-in Sensors:
//       * BMI270 6-axis IMU -> Tap/knock tank glass to startle fish
//       * LTR-553ALS Proximity -> Hand near tank makes fish curious; super close startles
//       * AW88298 1W Speaker -> Splash, chomp, startle synthesized SFX
//       * Capacitive Touch -> Tap screen to feed locally; tap top-left corner to switch mode
// ============================================================================

static M5Canvas       g_canvas(&M5.Display);
// One backing store for all viewport sizes. setBuffer only changes its geometry.
static uint16_t*      g_frameBuffer    = nullptr;
static uint16_t*      g_displayed      = nullptr;
static constexpr int  STRIP_HEIGHT     = 8;
static DMA_ATTR uint16_t g_transfer[320 * STRIP_HEIGHT];
static NeonAquarium   g_tank;
static LTR553Sensor   g_prox;

static std::atomic<bool> g_bleConnected{false};
static std::atomic<bool> g_stateRequested{false};
// Effective BLE feeding gate. Sensorless boards keep it open.
static std::atomic<bool> g_nearTank{false};
static NimBLECharacteristic* g_stateChar = nullptr;
static bool           g_soundEnabled   = true;
static bool           g_speakerReady   = false;
static DisplayMode    g_displayMode    = MODE_NORMAL_FULL;

// Several independent splashes can arrive within one animation frame.
struct FeedCommand {
    int count, xPercent, strength;
    bool fromBle;
};
static constexpr int FEED_QUEUE_SIZE = 32;
static StaticQueue_t  g_feedQueueStorage;
static uint8_t        g_feedBuffer[FEED_QUEUE_SIZE * sizeof(FeedCommand)];
static QueueHandle_t  g_feedQueue;

// Other pending controls are coalesced and consumed once per frame.
static portMUX_TYPE   g_cmdMux         = portMUX_INITIALIZER_UNLOCKED;
static bool           g_pendingTap     = false;
static bool           g_pendingAddFish = false;
static int            g_pendingMode    = -1;
static int            g_pendingSound   = -1;
static int            g_pendingBright  = -1;

// HUD toast banner (fades away automatically so prism stays pure)
static const char*    g_toastText      = "";
static uint32_t       g_toastUntilMs   = 0;

// Viewport geometry for current display mode
static int            g_viewW          = 320;
static int            g_viewH          = 240;
static int            g_viewOffX       = 0;
static int            g_viewOffY       = 0;

// Sensor states
static uint32_t       g_lastKnockMs    = 0;
static uint32_t       g_lastProxReadMs = 0;
static uint32_t       g_lastProxSpookMs = 0;
static uint32_t       g_lastNearMs     = 0;
static uint32_t       g_lastStateMs    = 0;
static uint16_t       g_proximity      = 0;
static float          g_prevAccelMag   = 1.0f;

static void showToast(const char* msg, uint32_t durationMs = 2400) {
    g_toastText = msg;
    g_toastUntilMs = millis() + durationMs;
}

static void applyDisplayMode(DisplayMode mode) {
    g_displayMode = mode;
    M5.Display.fillScreen(TFT_BLACK);

    // CoreS3 uses offset_rotation 3 in M5GFX 0.2.36 and 0 in 0.3.1.
    // Cancel that offset for native landscape (MADCTL index 0). Panel_LCD
    // index 4 reverses Y (MY/ML), and index 6 reverses X (MX/MH).
    const auto offset = M5.Display.getPanel()->config().offset_rotation;
    const uint8_t landscape = (4 - offset) & 3;
    const uint8_t flipY = 4 | landscape;
    const uint8_t flipX = 4 | ((landscape + 2) & 3);
    switch (mode) {
        case MODE_NORMAL_FULL:
            M5.Display.setRotation(landscape);
            g_viewW = 320; g_viewH = 240;
            g_viewOffX = 0; g_viewOffY = 0;
            showToast("MODE: NORMAL 320x240");
            break;
        case MODE_PRISM_30MM:
            M5.Display.setRotation(flipY);
            g_viewW = 240; g_viewH = 240;
            g_viewOffX = 40; g_viewOffY = 0;
            showToast("MODE: PRISM 30mm (FLIP-Y)");
            break;
        case MODE_PRISM_25MM:
            M5.Display.setRotation(flipY);
            g_viewW = 200; g_viewH = 200;
            g_viewOffX = 60; g_viewOffY = 20;
            showToast("MODE: PRISM 25mm (FLIP-Y)");
            break;
        case MODE_PRISM_30_MX:
            M5.Display.setRotation(flipX);
            g_viewW = 240; g_viewH = 240;
            g_viewOffX = 40; g_viewOffY = 0;
            showToast("MODE: PRISM 30mm (FLIP-X)");
            break;
        default:
            break;
    }

    if (g_frameBuffer) g_canvas.setBuffer(g_frameBuffer, g_viewW, g_viewH, 16);
    if (g_displayed) memset(g_displayed, 0, g_viewW * g_viewH * sizeof(uint16_t));
    g_tank.resize(g_viewW, g_viewH);
}

// At 40 MHz a full 320x240 frame alone takes 30.7 ms on the wire.
// Compare 16x8 tiles, then pack adjacent changed tiles into one LCD window.
static void presentFrame() {
    if (!g_displayed) { g_canvas.pushSprite(g_viewOffX, g_viewOffY); return; }
    constexpr int tileWidth = 16;
    M5.Display.startWrite();
    for (int y = 0; y < g_viewH; y += STRIP_HEIGHT) {
        int rows = std::min(STRIP_HEIGHT, g_viewH - y);
        int run = -1;
        for (int x = 0; ; x = std::min(x + tileWidth, g_viewW)) {
            int cols = std::min(tileWidth, g_viewW - x);
            bool changed = false;
            for (int row = 0; cols && row < rows; ++row) {
                int pos = (y + row) * g_viewW + x;
                if (memcmp(g_frameBuffer + pos, g_displayed + pos, cols * sizeof(uint16_t))) {
                    changed = true;
                    break;
                }
            }
            if (changed && run < 0) run = x;
            if (!changed && run >= 0) {
                int span = x - run;
                M5.Display.waitDMA();
                for (int row = 0; row < rows; ++row) {
                    int pos = (y + row) * g_viewW + run;
                    memcpy(g_transfer + row * span, g_frameBuffer + pos, span * sizeof(uint16_t));
                    memcpy(g_displayed + pos, g_transfer + row * span, span * sizeof(uint16_t));
                }
                M5.Display.pushImageDMA(g_viewOffX + run, g_viewOffY + y, span, rows,
                                        reinterpret_cast<const lgfx::swap565_t*>(g_transfer));
                run = -1;
            }
            if (x == g_viewW) break;
        }
    }
    M5.Display.endWrite();
}

static void playSoundEffects(const SoundEvents& sfx) {
    if (!g_soundEnabled || !g_speakerReady) return;
    if (sfx.startle) {
        M5.Speaker.tone(360, 45);
        M5.Speaker.tone(220, 70);
    } else if (sfx.chomp) {
        M5.Speaker.tone(1180, 35);
    } else if (sfx.splash) {
        M5.Speaker.tone(540, 40);
        M5.Speaker.tone(760, 45);
    }
}

// ============================================================================
// NimBLE v2 Callbacks
// ============================================================================

class AquariumServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo) override {
        g_bleConnected = true;
        g_stateRequested = true;
    }

    void onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) override {
        g_bleConnected = pServer->getConnectedCount() > 0;
        NimBLEDevice::startAdvertising();
    }
};

// Consume one colon-prefixed unsigned field, leaving the next ':' or end of line.
static bool readField(const char*& cursor, int low, int high, int& result) {
    if (*cursor++ != ':' || *cursor < '0' || *cursor > '9') return false;
    int value = 0;
    while (*cursor >= '0' && *cursor <= '9') {
        value = value * 10 + (*cursor++ - '0');
        if (value > high) return false;
    }
    if (value < low) return false;
    result = value;
    return true;
}

static char* trimCommand(char* cmd) {
    while (*cmd && isspace((unsigned char)*cmd)) ++cmd;
    char* end = cmd + strlen(cmd);
    while (end > cmd && isspace((unsigned char)end[-1])) --end;
    *end = 0;
    return cmd;
}

static void queueFeed(int count, int x, int strength, bool fromBle) {
    if (fromBle && !g_nearTank) return;
    FeedCommand feed{count, x, strength, fromBle};
    xQueueSend(g_feedQueue, &feed, 0);
}

static bool handleAsciiCommand(const char* cmd, bool fromBle) {
    const char* cursor = cmd;
    int value;
    if (strcmp(cmd, "FEED") == 0 || strncmp(cmd, "FEED:", 5) == 0) {
        int count = 3, x = 50, strength = 60;
        cursor += 4;
        if ((*cursor && !readField(cursor, 1, 8, count))
            || (*cursor && !readField(cursor, 0, 100, x))
            || (*cursor && !readField(cursor, 1, 100, strength))
            || *cursor) return false;
        queueFeed(count, x, strength, fromBle);
    } else if (strcmp(cmd, "TAP") == 0) {
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingTap = true;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (strcmp(cmd, "ADD_FISH") == 0) {
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingAddFish = true;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (strncmp(cmd, "MODE:", 5) == 0) {
        cursor += 4;
        if (!readField(cursor, 0, MODE_COUNT - 1, value) || *cursor) return false;
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingMode = value;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (strncmp(cmd, "SOUND:", 6) == 0) {
        cursor += 5;
        if (!readField(cursor, 0, 1, value) || *cursor) return false;
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingSound = value;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (strncmp(cmd, "BRIGHT:", 7) == 0) {
        cursor += 6;
        if (!readField(cursor, 10, 255, value) || *cursor) return false;
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingBright = constrain(value, 20, 255);
        portEXIT_CRITICAL(&g_cmdMux);
    } else {
        return false;
    }
    return true;
}

static void feedSerialByte(int c, bool& handledLine) {
    static char line[65];
    static size_t length = 0;
    static bool discard = false;
    if (c == '\r' || c == '\n') {
        line[length] = 0;
        bool complete = !discard && length > 0;
        length = 0;
        discard = false;
        if (!complete) return;
        const char* cmd = trimCommand(line);
        if (strcmp(cmd, "PING") == 0) {
            Serial.print("PONG\n");
            Serial.flush();
        } else if (strcmp(cmd, "PROX") == 0) {
            Serial.printf("PROX:%d:%d:%u\n", g_prox.isReady(), int(g_nearTank.load()), unsigned(g_proximity));
            Serial.flush();
        } else if (handleAsciiCommand(cmd, false)) {
            Serial.printf("OK:%s\n", cmd);
            Serial.flush();
        }
        handledLine = true;
        return;
    }
    if (length == sizeof(line) - 1 || c < 32 || c > 126) discard = true;
    if (!discard) line[length++] = static_cast<char>(c);
}

static void pollSerialCommands() {
    bool handledLine = false;
    for (int budget = 0; budget < 128 && Serial.available() > 0 && !handledLine; ++budget) {
        int c = Serial.read();
        if (c < 0) break;
        feedSerialByte(c, handledLine);
    }
    // Fallback: drain ESP32-S3 USB-Serial/JTAG hardware RX FIFO directly if IRQ was missed.
    if (!handledLine && usb_serial_jtag_ll_rxfifo_data_available()) {
        uint8_t buf[64];
        uint32_t n = usb_serial_jtag_ll_read_rxfifo(buf, sizeof(buf));
        for (uint32_t i = 0; i < n && !handledLine; ++i) {
            feedSerialByte(buf[i], handledLine);
        }
    }
}

class AquariumCmdCallbacks : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* pCharacteristic, NimBLEConnInfo& connInfo) override {
        std::string val = pCharacteristic->getValue();
        if (val.empty()) return;

        // 1) Compact binary packet: [0xF0, count, x_pct, strength]
        if (val.size() >= 4 && static_cast<uint8_t>(val[0]) == 0xF0) {
            int cnt = static_cast<uint8_t>(val[1]);
            int xpc = static_cast<uint8_t>(val[2]);
            int str = static_cast<uint8_t>(val[3]);
            queueFeed(cnt, xpc, str, true);
            return;
        }

        handleAsciiCommand(trimCommand(&val[0]), true);
    }
};

static bool setupBLE() {
    if (!NimBLEDevice::init(BLE_DEVICE_NAME)) return false;
    NimBLEDevice::setPower(9);

    NimBLEServer* pServer = NimBLEDevice::createServer();
    pServer->setCallbacks(new AquariumServerCallbacks());

    NimBLEService* pService = pServer->createService(BLE_SERVICE_UUID);
    NimBLECharacteristic* pCmdChar = pService->createCharacteristic(
        BLE_CMD_CHAR_UUID,
        NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR
    );
    pCmdChar->setCallbacks(new AquariumCmdCallbacks());
    g_stateChar = pService->createCharacteristic(BLE_STATE_CHAR_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
    g_stateChar->setValue(g_nearTank ? "NEAR:1:0" : "NEAR:0:0");
    pService->start();

    NimBLEAdvertising* pAdv = NimBLEDevice::getAdvertising();
    pAdv->enableScanResponse(true);
    return pAdv->addServiceUUID(BLE_SERVICE_UUID)
        && pAdv->setName(BLE_DEVICE_NAME)
        && pAdv->start();
}

// ============================================================================
// Arduino Entry Points
// ============================================================================

void setup() {
    Serial.begin(115200);
    // Drain any stale RX FIFO bytes left over from esptool before starting.
    while (usb_serial_jtag_ll_rxfifo_data_available()) {
        uint8_t dump[64];
        usb_serial_jtag_ll_read_rxfifo(dump, sizeof(dump));
    }
    auto cfg = M5.config();
    cfg.serial_baudrate = 0; // Keep Serial already initialized above
    cfg.internal_imu = true;
    cfg.internal_spk = true;
    M5.begin(cfg);

    randomSeed(esp_random());

    M5.Display.setBrightness(220);
    // Start the I2S task here so the first chomp cannot allocate it mid-frame.
    g_speakerReady = M5.Speaker.isEnabled() && M5.Speaker.begin();
    M5.Speaker.setVolume(140);

    // Initialize LTR-553ALS proximity sensor on CoreS3-Lite internal I2C
    g_nearTank = !g_prox.begin();

    // Initialize tank & display canvas
    constexpr size_t frameBytes = (320 * 240 + 1) * sizeof(uint16_t);
    g_frameBuffer = static_cast<uint16_t*>(heap_caps_malloc(frameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!g_frameBuffer) g_frameBuffer = static_cast<uint16_t*>(heap_caps_malloc(frameBytes, MALLOC_CAP_DMA));
    g_displayed = static_cast<uint16_t*>(heap_caps_malloc(frameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    g_canvas.setColorDepth(16);
    g_tank.init(320, 240);
    applyDisplayMode(MODE_NORMAL_FULL);

    g_feedQueue = xQueueCreateStatic(FEED_QUEUE_SIZE, sizeof(FeedCommand), g_feedBuffer, &g_feedQueueStorage);

    // Start BLE Server
    const bool advertising = setupBLE();
    showToast(advertising ? "BLE: HoloAquarium-S3" : "BLE: unavailable", 3200);
    Serial.printf("board=%u display=%" PRId32 "x%" PRId32 " psram_bytes=%" PRIu32 " psram_free_bytes=%" PRIu32 " "
                  "canvas_ok=%d imu_enabled=%d ltr553_ready=%d speaker_enabled=%d ble_advertising=%d\n",
                  static_cast<unsigned>(M5.getBoard()), M5.Display.width(), M5.Display.height(),
                  ESP.getPsramSize(), ESP.getFreePsram(), g_canvas.getBuffer() != nullptr,
                  M5.Imu.isEnabled(), g_prox.isReady(), g_speakerReady, advertising);
}

static void updateProximity(uint32_t now, SoundEvents& sfx) {
    const bool wasNear = g_nearTank;
    if (g_prox.isReady() && now - g_lastProxReadMs >= 60) {
        g_lastProxReadMs = now;
        g_proximity = g_prox.readProximity();
        if (g_proximity >= 55) g_lastNearMs = now;
        if (g_proximity >= 75) g_nearTank = true;
        else if (now - g_lastNearMs > 1100) g_nearTank = false;

        if (!g_bleConnected && g_proximity > 1100 && now - g_lastProxSpookMs > 2200) {
            g_lastProxSpookMs = now;
            g_tank.startleFish(sfx);
        }
        float curious = constrain((g_proximity - 120) / 700.0f, 0.0f, 1.0f);
        if (g_bleConnected && g_nearTank) curious = std::max(0.6f, curious);
        g_tank.setCuriousLevel(curious);
    }
    const bool onConnect = g_stateRequested.exchange(false);
    if (g_stateChar && (wasNear != g_nearTank || onConnect || (g_bleConnected && now - g_lastStateMs >= 1500))) {
        char state[20];
        const int length = snprintf(state, sizeof(state), "NEAR:%d:%u", int(g_nearTank.load()), unsigned(g_proximity));
        g_stateChar->setValue(reinterpret_cast<const uint8_t*>(state), length);
        if (g_bleConnected) g_stateChar->notify();
        g_lastStateMs = now;
    }
}

void loop() {
    static uint32_t lastFrameMs = millis();
    static uint32_t nextFrameMs = lastFrameMs + 20;
    uint32_t now = millis();
    int32_t waitMs = static_cast<int32_t>(nextFrameMs - now);
    if (waitMs > 0) {
        delay(waitMs);
        return;
    }
    // Keep the 50 Hz cadence across a late tick without replaying missed frames.
    nextFrameMs += 20;
    if (static_cast<int32_t>(now - nextFrameMs) >= 0) nextFrameMs = now + 20;
    float dt = (now - lastFrameMs) * 0.001f;
    lastFrameMs = now;

    M5.update();
    SoundEvents sfx;

    updateProximity(now, sfx);
    pollSerialCommands();

    // 1. Drain pending BLE and USB commands
    bool doTap = false, doAddFish = false;
    int newMode = -1, newSound = -1, newBright = -1;

    portENTER_CRITICAL(&g_cmdMux);
    if (g_pendingTap)     { doTap = true; g_pendingTap = false; }
    if (g_pendingAddFish) { doAddFish = true; g_pendingAddFish = false; }
    if (g_pendingMode >= 0)   { newMode = g_pendingMode; g_pendingMode = -1; }
    if (g_pendingSound >= 0)  { newSound = g_pendingSound; g_pendingSound = -1; }
    if (g_pendingBright >= 0) { newBright = g_pendingBright; g_pendingBright = -1; }
    portEXIT_CRITICAL(&g_cmdMux);

    if (newMode >= 0)   applyDisplayMode(static_cast<DisplayMode>(newMode));
    if (newSound >= 0)  { g_soundEnabled = (newSound != 0); showToast(g_soundEnabled ? "SOUND: ON" : "SOUND: OFF", 1600); }
    if (newBright >= 0) M5.Display.setBrightness(newBright);
    if (doAddFish)      { g_tank.spawnFish(); showToast("+1 NEON FISH", 1500); }
    FeedCommand feed;
    for (int i = 0; i < FEED_QUEUE_SIZE && xQueueReceive(g_feedQueue, &feed, 0); ++i) {
        if (!feed.fromBle || g_nearTank) {
            g_tank.dropFood(feed.count, feed.xPercent / 100.0f, feed.strength / 100.0f, sfx);
        }
    }
    if (doTap)          g_tank.startleFish(sfx);

    // 2. Touch screen controls (for testing without prism / quick mode toggle)
    auto touch = M5.Touch.getDetail();
    if (touch.wasPressed()) {
        if (touch.x >= 0 && touch.x < 72 && touch.y >= 0 && touch.y < 52) {
            // Top-left corner tap -> cycle display mode (Normal / Prism 30mm / Prism 25mm / Mirror-X)
            DisplayMode next = static_cast<DisplayMode>((g_displayMode + 1) % MODE_COUNT);
            applyDisplayMode(next);
        } else if (touch.x >= g_viewOffX && touch.x < g_viewOffX + g_viewW &&
                   touch.y >= g_viewOffY && touch.y < g_viewOffY + g_viewH) {
            float xNorm = (float)(touch.x - g_viewOffX) / (float)g_viewW;
            g_tank.dropFood(3, xNorm, 0.55f, sfx);
        }
    }

    // 3. Built-in BMI270 6-axis IMU -> Knock / Tap tank glass detection
    if (M5.Imu.isEnabled()) {
        float ax = 0, ay = 0, az = 1.0f;
        if (M5.Imu.getAccel(&ax, &ay, &az)) {
            float mag = sqrtf(ax * ax + ay * ay + az * az);
            float jerk = fabsf(mag - g_prevAccelMag);
            g_prevAccelMag = mag * 0.7f + g_prevAccelMag * 0.3f;
            if (jerk > 0.55f && (now - g_lastKnockMs) > 1200) {
                g_lastKnockMs = now;
                g_tank.startleFish(sfx);
            }
        }
    }

    // 4. Step physics and render when the sprite is available
    g_tank.update(dt, sfx);
    playSoundEffects(sfx);
    if (g_canvas.getBuffer() == nullptr) return;

    g_tank.render(g_canvas, g_bleConnected);

    // Optional brief HUD toast (disappears automatically)
    if (now < g_toastUntilMs && *g_toastText) {
        g_canvas.setTextColor(TFT_CYAN, TFT_BLACK);
        g_canvas.setTextDatum(TC_DATUM);
        g_canvas.setTextSize(1);
        g_canvas.drawString(g_toastText, g_viewW / 2, 6);
    }

    presentFrame();
}
