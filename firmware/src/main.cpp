#include <Arduino.h>
#include <M5Unified.h>
#include <NimBLEDevice.h>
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
static NeonAquarium   g_tank;
static LTR553Sensor   g_prox;

static volatile bool  g_bleConnected   = false;
static bool           g_soundEnabled   = true;
static DisplayMode    g_displayMode    = MODE_NORMAL_FULL;

// Thread-safe pending command mailbox (written by NimBLE callback, consumed by loop)
static portMUX_TYPE   g_cmdMux         = portMUX_INITIALIZER_UNLOCKED;
static bool           g_pendingFeed    = false;
static int            g_pendingCount   = 3;
static float          g_pendingXNorm   = 0.5f;
static float          g_pendingStr     = 0.6f;
static bool           g_pendingTap     = false;
static bool           g_pendingAddFish = false;
static int            g_pendingMode    = -1;
static int            g_pendingSound   = -1;
static int            g_pendingBright  = -1;

// HUD toast banner (fades away automatically so prism stays pure)
static String         g_toastText      = "";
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

    g_canvas.deleteSprite();
    g_canvas.setColorDepth(16);
    g_canvas.setPsram(true);
    if (g_canvas.createSprite(g_viewW, g_viewH) == nullptr) {
        g_canvas.setPsram(false);
        g_canvas.createSprite(g_viewW, g_viewH);
    }
    g_tank.resize(g_viewW, g_viewH);
}

static void playSoundEffects(const SoundEvents& sfx) {
    if (!g_soundEnabled || !M5.Speaker.isEnabled()) return;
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
    }

    void onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) override {
        g_bleConnected = false;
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

static bool handleAsciiCommand(const String& rawCmd) {
    String cmd = rawCmd;
    cmd.trim();
    const char* cursor = cmd.c_str();
    int value;
    if (cmd == "FEED" || cmd.startsWith("FEED:")) {
        int count = 3, x = 50, strength = 60;
        cursor += 4;
        if ((*cursor && !readField(cursor, 1, 8, count))
            || (*cursor && !readField(cursor, 0, 100, x))
            || (*cursor && !readField(cursor, 1, 100, strength))
            || *cursor) return false;
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingFeed = true;
        g_pendingCount = count;
        g_pendingXNorm = x / 100.0f;
        g_pendingStr = strength / 100.0f;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (cmd == "TAP") {
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingTap = true;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (cmd == "ADD_FISH") {
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingAddFish = true;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (cmd.startsWith("MODE:")) {
        cursor += 4;
        if (!readField(cursor, 0, MODE_COUNT - 1, value) || *cursor) return false;
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingMode = value;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (cmd.startsWith("SOUND:")) {
        cursor += 5;
        if (!readField(cursor, 0, 1, value) || *cursor) return false;
        portENTER_CRITICAL(&g_cmdMux);
        g_pendingSound = value;
        portEXIT_CRITICAL(&g_cmdMux);
    } else if (cmd.startsWith("BRIGHT:")) {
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
        String cmd(line);
        cmd.trim();
        if (cmd == "PING") {
            Serial.print("PONG\n");
            Serial.flush();
        } else if (handleAsciiCommand(cmd)) {
            Serial.printf("OK:%s\n", cmd.c_str());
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
            portENTER_CRITICAL(&g_cmdMux);
            g_pendingFeed  = true;
            g_pendingCount = cnt;
            g_pendingXNorm = xpc / 100.0f;
            g_pendingStr   = str / 100.0f;
            portEXIT_CRITICAL(&g_cmdMux);
            return;
        }

        handleAsciiCommand(String(val.c_str()));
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
    M5.Speaker.setVolume(140);

    // Initialize LTR-553ALS proximity sensor on CoreS3-Lite internal I2C
    g_prox.begin();

    // Initialize tank & display canvas
    g_tank.init(320, 240);
    applyDisplayMode(MODE_NORMAL_FULL);

    // Start BLE Server
    const bool advertising = setupBLE();
    showToast(advertising ? "BLE: HoloAquarium-S3" : "BLE: unavailable", 3200);
    Serial.printf("board=%u display=%" PRId32 "x%" PRId32 " psram_bytes=%" PRIu32 " psram_free_bytes=%" PRIu32 " "
                  "canvas_ok=%d imu_enabled=%d ltr553_ready=%d speaker_enabled=%d ble_advertising=%d\n",
                  static_cast<unsigned>(M5.getBoard()), M5.Display.width(), M5.Display.height(),
                  ESP.getPsramSize(), ESP.getFreePsram(), g_canvas.getBuffer() != nullptr,
                  M5.Imu.isEnabled(), g_prox.isReady(), M5.Speaker.isEnabled(), advertising);
}

void loop() {
    static uint32_t lastFrameMs = millis();
    uint32_t now = millis();
    float dt = (now - lastFrameMs) * 0.001f;
    if (dt < 0.018f) {
        delay(2);
        return;
    }
    lastFrameMs = now;

    M5.update();
    SoundEvents sfx;

    pollSerialCommands();

    // 1. Drain pending BLE and USB commands
    bool doFeed = false, doTap = false, doAddFish = false;
    int feedCnt = 3, newMode = -1, newSound = -1, newBright = -1;
    float feedX = 0.5f, feedStr = 0.6f;

    portENTER_CRITICAL(&g_cmdMux);
    if (g_pendingFeed) {
        doFeed = true; feedCnt = g_pendingCount; feedX = g_pendingXNorm; feedStr = g_pendingStr;
        g_pendingFeed = false;
    }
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
    if (doFeed)         g_tank.dropFood(feedCnt, feedX, feedStr, sfx);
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

    // 4. Built-in LTR-553ALS Proximity Sensor -> Hand near fish tank
    if (g_prox.isReady() && (now - g_lastProxReadMs) >= 80) {
        g_lastProxReadMs = now;
        uint16_t ps = g_prox.readProximity();
        if (ps > 1100 && (now - g_lastProxSpookMs) > 2200) {
            // Hand suddenly right on top of the sensor -> spook!
            g_lastProxSpookMs = now;
            g_tank.startleFish(sfx);
        } else if (ps > 120) {
            // Hand hovering nearby -> fish curiously gather!
            float curious = constrain((float)(ps - 120) / 700.0f, 0.0f, 1.0f);
            g_tank.setCuriousLevel(curious);
        } else {
            g_tank.setCuriousLevel(0.0f);
        }
    }

    // 5. Step physics and render when the sprite is available
    g_tank.update(dt, sfx);
    playSoundEffects(sfx);
    if (g_canvas.getBuffer() == nullptr) return;

    g_tank.render(g_canvas, g_bleConnected);

    // Optional brief HUD toast (disappears automatically)
    if (now < g_toastUntilMs && g_toastText.length() > 0) {
        g_canvas.setTextColor(TFT_CYAN, TFT_BLACK);
        g_canvas.setTextDatum(TC_DATUM);
        g_canvas.setTextSize(1);
        g_canvas.drawString(g_toastText, g_viewW / 2, 6);
    }

    g_canvas.pushSprite(g_viewOffX, g_viewOffY);
}
