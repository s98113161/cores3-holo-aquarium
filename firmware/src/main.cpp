#include <Arduino.h>
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <math.h>
#include <string>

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

    // LovyanGFX / M5GFX rotation reference:
    //   1 = Landscape normal (USB-C right)
    //   5 = Landscape mirrored X (horizontal flip)
    //   7 = Landscape mirrored Y (180 + horizontal flip = vertical flip for Beam Splitter Cube)
    switch (mode) {
        case MODE_NORMAL_FULL:
            M5.Display.setRotation(1);
            g_viewW = 320; g_viewH = 240;
            g_viewOffX = 0; g_viewOffY = 0;
            showToast("MODE: NORMAL 320x240");
            break;
        case MODE_PRISM_30MM:
            M5.Display.setRotation(7); // Vertical flip for 45-deg Beam Splitter Cube
            g_viewW = 240; g_viewH = 240;
            g_viewOffX = 40; g_viewOffY = 0;
            showToast("MODE: PRISM 30mm (FLIP-Y)");
            break;
        case MODE_PRISM_25MM:
            M5.Display.setRotation(7);
            g_viewW = 200; g_viewH = 200;
            g_viewOffX = 60; g_viewOffY = 20;
            showToast("MODE: PRISM 25mm (FLIP-Y)");
            break;
        case MODE_PRISM_30_MX:
            M5.Display.setRotation(5); // Horizontal mirror fallback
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
    g_canvas.createSprite(g_viewW, g_viewH);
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

        // 2) UTF-8 ASCII command
        String cmd(val.c_str());
        cmd.trim();

        if (cmd.startsWith("FEED")) {
            int cnt = 3;
            int xpc = 50;
            int str = 60;
            int c1 = cmd.indexOf(':');
            if (c1 > 0) {
                int c2 = cmd.indexOf(':', c1 + 1);
                if (c2 > 0) {
                    cnt = cmd.substring(c1 + 1, c2).toInt();
                    int c3 = cmd.indexOf(':', c2 + 1);
                    if (c3 > 0) {
                        xpc = cmd.substring(c2 + 1, c3).toInt();
                        str = cmd.substring(c3 + 1).toInt();
                    } else {
                        xpc = cmd.substring(c2 + 1).toInt();
                    }
                } else {
                    cnt = cmd.substring(c1 + 1).toInt();
                }
            }
            portENTER_CRITICAL(&g_cmdMux);
            g_pendingFeed  = true;
            g_pendingCount = cnt;
            g_pendingXNorm = xpc / 100.0f;
            g_pendingStr   = str / 100.0f;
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
            int m = cmd.substring(5).toInt();
            if (m >= 0 && m < MODE_COUNT) {
                portENTER_CRITICAL(&g_cmdMux);
                g_pendingMode = m;
                portEXIT_CRITICAL(&g_cmdMux);
            }
        } else if (cmd.startsWith("SOUND:")) {
            int s = cmd.substring(6).toInt();
            portENTER_CRITICAL(&g_cmdMux);
            g_pendingSound = (s != 0) ? 1 : 0;
            portEXIT_CRITICAL(&g_cmdMux);
        } else if (cmd.startsWith("BRIGHT:")) {
            int b = cmd.substring(7).toInt();
            portENTER_CRITICAL(&g_cmdMux);
            g_pendingBright = constrain(b, 20, 255);
            portEXIT_CRITICAL(&g_cmdMux);
        }
    }
};

static void setupBLE() {
    NimBLEDevice::init(BLE_DEVICE_NAME);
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
    pAdv->addServiceUUID(BLE_SERVICE_UUID);
    pAdv->setName(BLE_DEVICE_NAME);
    pAdv->enableScanResponse(true);
    pAdv->start();
}

// ============================================================================
// Arduino Entry Points
// ============================================================================

void setup() {
    auto cfg = M5.config();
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
    setupBLE();
    showToast("BLE: HoloAquarium-S3", 3200);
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

    // 1. Drain pending BLE commands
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
        if (touch.x < 72 && touch.y < 52) {
            // Top-left corner tap -> cycle display mode (Normal / Prism 30mm / Prism 25mm / Mirror-X)
            DisplayMode next = static_cast<DisplayMode>((g_displayMode + 1) % MODE_COUNT);
            applyDisplayMode(next);
        } else {
            // Tap anywhere else -> drop food at touched X position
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

    // 5. Step physics & render to PSRAM sprite
    g_tank.update(dt, sfx);
    g_tank.render(g_canvas, g_bleConnected);

    // Optional brief HUD toast (disappears automatically)
    if (now < g_toastUntilMs && g_toastText.length() > 0) {
        g_canvas.setTextColor(TFT_CYAN, TFT_BLACK);
        g_canvas.setTextDatum(TC_DATUM);
        g_canvas.setTextSize(1);
        g_canvas.drawString(g_toastText, g_viewW / 2, 6);
    }

    g_canvas.pushSprite(g_viewOffX, g_viewOffY);
    playSoundEffects(sfx);
}
