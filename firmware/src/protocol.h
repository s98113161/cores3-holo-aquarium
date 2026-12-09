#pragma once
#include <stdint.h>

// ============================================================================
// CoreS3-Lite Holo Aquarium - BLE Protocol Definition
// Shared between CoreS3-Lite firmware, iPhone/Web feeder, and future M5 feeder
// ============================================================================

static constexpr const char* BLE_DEVICE_NAME     = "HoloAquarium-S3";
static constexpr const char* BLE_SERVICE_UUID    = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
static constexpr const char* BLE_CMD_CHAR_UUID   = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";
static constexpr const char* BLE_STATE_CHAR_UUID = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";

// State characteristic (read/notify): "NEAR:<0|1>:<ps>", e.g. "NEAR:1:320".
// ps is the raw 11-bit proximity reading. Sensorless boards report "NEAR:1:0".

// Command packet formats (UTF-8 ASCII or compact binary):
//
// 1) ASCII commands (human-readable, easy for Web Bluetooth / debugging):
//    "FEED:<count>:<x_norm>:<strength>"
//       count    : 1..8 pellets (default 3)
//       x_norm   : 0..100 horizontal drop position % (50 = center)
//       strength : 1..100 tilt/shake intensity
//    "TAP"       : simulate tapping the tank glass
//    "MODE:<n>"  : 0 = Normal full screen (320x240)
//                  1 = Prism 30mm (240x240, flipped Y)
//                  2 = Prism 25mm (200x200, flipped Y)
//                  3 = Prism 30mm (240x240, flipped X)
//    "SOUND:<0|1>": mute/unmute speaker
//    "ADD_FISH"  : spawn an extra neon fish (up to max)
//    "BRIGHT:<10..255>" : set display brightness
//
// 2) Compact 4-byte binary packet (optional for future ESP32/M5Atom feeder):
//    [0xF0, count(1..8), x_pct(0..100), strength(1..100)]

enum DisplayMode : uint8_t {
    MODE_NORMAL_FULL = 0,   // Direct view on screen (320x240)
    MODE_PRISM_30MM  = 1,   // 30mm beam-splitter cube (240x240, mirrored Y)
    MODE_PRISM_25MM  = 2,   // 25.4mm HoloCubic cube (200x200, mirrored Y)
    MODE_PRISM_30_MX = 3,   // 30mm cube alternate orientation (240x240, mirrored X)
    MODE_COUNT       = 4
};
