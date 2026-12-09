#pragma once
#include <M5Unified.h>
#include <math.h>
#include <stdint.h>

// ============================================================================
// Neon Holographic Aquarium Simulation & Renderer (M5Canvas / PSRAM)
// Designed for pure-black (#000000) Beam-Splitter Cube (Pepper's Ghost) display
// ============================================================================

struct SoundEvents {
    bool splash  = false;
    bool chomp   = false;
    bool startle = false;
    bool bubble  = false;
};

struct NeonPalette {
    uint16_t glow;   // outer soft halo (RGB565)
    uint16_t body;   // main neon color
    uint16_t stripe; // accent stripe / fin
};

struct Fish {
    float x, y;
    float vx, vy;
    float maxSpeed;
    float size;         // base radius (8..15 px)
    float tailPhase;
    float wanderAngle;
    float facing, pitch, depth;
    float happyTimer;   // glows brighter after eating
    float spookTimer;   // fast flee duration
    uint8_t paletteIdx;
    bool active;
};

struct Pellet {
    float x, y;
    float vx, vy;
    float wobblePhase;
    float life;
    bool inWater;
    bool active;
};

struct Bubble {
    float x, y;
    float vy;
    float radius;
    float wobblePhase;
    bool active;
};

struct Ripple {
    float x, y;
    float radius;
    float maxRadius;
    uint16_t color;
    bool active;
};

struct Sparkle {
    float duration;
    bool droplet;
    float x, y;
    float vx, vy;
    float life;
    uint16_t color;
    bool active;
};

struct Kelp {
    float xNorm;     // 0.0..1.0 across tank width
    float height;    // pixels
    float phase;
    uint8_t segments;
    uint16_t colorDim;
    uint16_t colorTip;
};

class NeonAquarium {
public:
    static constexpr int MAX_FISH     = 10;
    static constexpr int MAX_PELLETS  = 32;
    static constexpr int MAX_BUBBLES  = 28;
    static constexpr int MAX_RIPPLES  = 12;
    static constexpr int MAX_SPARKLES = 40;
    static constexpr int NUM_KELP     = 7;

    void init(int width, int height) {
        _w = width;
        _h = height;
        _waterY = (float)_h * 0.14f;
        _time = 0.0f;
        _curiousLevel = 0.0f;
        _eatenCount = 0;

        _fishCount = 0;
        initPalettes();
        initKelp();

        for (int i = 0; i < MAX_FISH; ++i) _fish[i].active = false;
        for (int i = 0; i < MAX_PELLETS; ++i) _pellets[i].active = false;
        for (int i = 0; i < MAX_BUBBLES; ++i) _bubbles[i].active = false;
        for (int i = 0; i < MAX_RIPPLES; ++i) _ripples[i].active = false;
        for (int i = 0; i < MAX_SPARKLES; ++i) _sparkles[i].active = false;

        // Spawn 6 starter neon tropical fish
        for (int i = 0; i < 6; ++i) {
            spawnFish(i % 6);
        }
        // Seed initial ambient bubbles
        for (int i = 0; i < 10; ++i) {
            spawnBubble(randFloat(14.0f, _w - 14.0f), randFloat(_waterY + 20.0f, _h - 10.0f), randFloat(1.5f, 3.8f));
        }
    }

    void resize(int width, int height) {
        if (width == _w && height == _h) return;
        float sx = (float)width / (float)_w;
        float sy = (float)height / (float)_h;
        _w = width;
        _h = height;
        _waterY = (float)_h * 0.14f;
        for (auto& f : _fish) {
            if (!f.active) continue;
            f.x = clampf(f.x * sx, 18.0f, _w - 18.0f);
            f.y = clampf(f.y * sy, _waterY + 18.0f, _h - 18.0f);
        }
        for (auto& p : _pellets) {
            if (!p.active) continue;
            p.x = clampf(p.x * sx, 10.0f, _w - 10.0f);
            p.y = clampf(p.y * sy, 0.0f, _h - 6.0f);
        }
        for (auto& b : _bubbles) if (b.active) { b.x *= sx; b.y *= sy; }
        for (auto& r : _ripples) if (r.active) { r.x *= sx; r.y = _waterY; }
        for (auto& s : _sparkles) if (s.active) { s.x *= sx; s.y *= sy; }
    }

    void spawnFish(int paletteIdx = -1) {
        for (int i = 0; i < MAX_FISH; ++i) {
            if (!_fish[i].active) {
                Fish& f = _fish[i];
                f.active = true;
                f.x = randFloat(30.0f, _w - 30.0f);
                f.y = randFloat(_waterY + 28.0f, _h - 32.0f);
                float dir = (random(2) == 0) ? 1.0f : -1.0f;
                f.maxSpeed = randFloat(34.0f, 52.0f);
                f.facing = dir;
                f.pitch = 0;
                // Stratify the initial school across the water column.
                f.depth = (float)((i * 7) % 10) * 0.1f + randFloat(0.0f, 0.1f);
                int layer = _fishCount++;
                while (layer > 0 && _fish[_depthOrder[layer - 1]].depth > f.depth) {
                    _depthOrder[layer] = _depthOrder[layer - 1];
                    --layer;
                }
                _depthOrder[layer] = i;
                f.vx = dir * f.maxSpeed * 0.7f;
                f.vy = randFloat(-8.0f, 8.0f);
                f.size = randFloat(8.5f, 13.5f);
                f.tailPhase = randFloat(0.0f, 6.28f);
                f.wanderAngle = randFloat(0.0f, 6.28f);
                f.happyTimer = 0.0f;
                f.spookTimer = 0.0f;
                f.paletteIdx = (paletteIdx >= 0) ? (paletteIdx % 6) : (random(6));
                return;
            }
        }
    }

    // Drop food pellets from above the surface (xNorm: 0..1, strength: 0..1)
    void dropFood(int count, float xNorm, float strength, SoundEvents& sfx) {
        count = (count < 1) ? 1 : (count > 8 ? 8 : count);
        float baseX = clampf(xNorm, 0.06f, 0.94f) * _w;
        float spread = 4.0f + strength * 8.0f;

        for (int n = 0; n < count; ++n) {
            for (int i = 0; i < MAX_PELLETS; ++i) {
                if (!_pellets[i].active) {
                    Pellet& p = _pellets[i];
                    p.active = true;
                    p.x = clampf(baseX + randFloat(-spread, spread), 10.0f, _w - 10.0f);
                    p.y = randFloat(2.0f, _waterY * 0.65f);
                    p.vx = randFloat(-5.0f, 5.0f);
                    p.vy = randFloat(42.0f, 68.0f);
                    p.wobblePhase = randFloat(0.0f, 6.28f);
                    p.life = 14.0f;
                    p.inWater = false;
                    break;
                }
            }
        }
        sfx.splash = true;
    }

    // Triggered by IMU tap / glass knock or sudden very close hand
    void startleFish(SoundEvents& sfx) {
        float cx = _w * 0.5f;
        float cy = _h * 0.55f;
        for (auto& f : _fish) {
            if (!f.active) continue;
            float dx = f.x - cx + randFloat(-20.0f, 20.0f);
            float dy = f.y - cy + randFloat(-20.0f, 20.0f);
            float len = sqrtf(dx * dx + dy * dy);
            if (len < 1.0f) { dx = 1.0f; dy = -0.3f; len = 1.0f; }
            f.vx = (dx / len) * f.maxSpeed * 2.7f;
            f.vy = (dy / len) * f.maxSpeed * 2.2f;
            f.spookTimer = 1.5f;
        }
        spawnRipple(_w * 0.5f, _waterY, _w * 0.35f, rgb565(0, 220, 255));
        for (int i = 0; i < 6; ++i) {
            spawnBubble(randFloat(20.0f, _w - 20.0f), randFloat(_h * 0.4f, _h - 12.0f), randFloat(2.0f, 4.2f));
        }
        sfx.startle = true;
    }

    // 0.0 = nobody near, 0.3..0.8 = curious hand near tank
    void setCuriousLevel(float level) {
        _curiousLevel = clampf(level, 0.0f, 1.0f);
    }

    uint32_t getEatenCount() const { return _eatenCount; }

    void update(float dt, SoundEvents& sfx) {
        if (dt > 0.08f) dt = 0.08f;
        _time += dt;

        // Ambient random bubbles from kelp
        if (random(1000) < (int)(dt * 1200.0f)) {
            int k = random(NUM_KELP);
            float bx = _kelp[k].xNorm * _w + randFloat(-6.0f, 6.0f);
            spawnBubble(bx, _h - 8.0f, randFloat(1.4f, 3.4f));
        }

        // Update pellets
        for (auto& p : _pellets) {
            if (!p.active) continue;
            p.life -= dt;
            if (p.life <= 0.0f) {
                p.active = false;
                continue;
            }
            if (!p.inWater) {
                p.vy += 120.0f * dt; // gravity in air
                p.x += p.vx * dt;
                p.y += p.vy * dt;
                if (p.y >= _waterY) {
                    p.inWater = true;
                    p.vy *= 0.25f;
                    p.vx *= 0.2f;
                    spawnRipple(p.x, _waterY, 26.0f, rgb565(255, 210, 80));
                    spawnBubble(p.x + 2, _waterY + 7.0f, 1.6f);
                    spawnSparkles(p.x, _waterY, 3, rgb565(145, 220, 225), true);
                }
            } else {
                p.wobblePhase += dt * 4.5f;
                p.vx += (sinf(p.wobblePhase) * 14.0f - p.vx) * dt * 2.5f;
                p.vy += (16.0f - p.vy) * dt * 2.2f; // gentle sinking terminal velocity
                p.x = clampf(p.x + p.vx * dt, 10.0f, _w - 10.0f);
                p.y += p.vy * dt;
                if (p.y > _h - 8.0f) {
                    p.y = _h - 8.0f;
                    p.vx *= 0.85f;
                    p.vy = 0.0f;
                }
            }
        }

        // Update fish
        for (auto& f : _fish) {
            if (!f.active) continue;

            if (f.happyTimer > 0.0f) f.happyTimer -= dt;
            if (f.spookTimer > 0.0f) f.spookTimer -= dt;

            // 1. Seek nearest in-water food pellet
            int targetPellet = -1;
            float bestDistSq = 999999.0f;
            if (f.spookTimer <= 0.0f) {
                for (int i = 0; i < MAX_PELLETS; ++i) {
                    if (!_pellets[i].active || !_pellets[i].inWater) continue;
                    float dx = _pellets[i].x - f.x;
                    float dy = _pellets[i].y - f.y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 < bestDistSq) {
                        bestDistSq = d2;
                        targetPellet = i;
                    }
                }
            }

            float ax = 0.0f;
            float ay = 0.0f;
            float curMaxSpeed = f.maxSpeed;

            if (f.spookTimer > 0.0f) {
                curMaxSpeed = f.maxSpeed * 2.5f;
            } else if (targetPellet >= 0) {
                Pellet& p = _pellets[targetPellet];
                float dx = p.x - f.x;
                float dy = p.y - f.y;
                float dist = sqrtf(bestDistSq);
                if (dist < f.size + 4.0f) {
                    // Eat pellet!
                    p.active = false;
                    f.happyTimer = 1.4f;
                    if (f.size < 16.0f) f.size += 0.25f;
                    _eatenCount++;
                    spawnSparkles(p.x, p.y, 7, rgb565(255, 225, 90));
                    spawnBubble(f.x, f.y - 4.0f, 2.5f);
                    sfx.chomp = true;
                } else {
                    curMaxSpeed = f.maxSpeed * 1.65f;
                    ax += (dx / dist) * 150.0f;
                    ay += (dy / dist) * 150.0f;
                }
            } else if (_curiousLevel > 0.25f) {
                // A stronger proximity signal draws the school closer to the surface.
                float tx = _w * 0.5f + sinf(_time * 1.4f + f.tailPhase) * 28.0f;
                float ty = _h * (0.48f - 0.20f * _curiousLevel) + cosf(_time * 1.1f + f.tailPhase) * 20.0f;
                float dx = tx - f.x;
                float dy = ty - f.y;
                ax += dx * 1.4f * _curiousLevel;
                ay += dy * 1.4f * _curiousLevel;
            } else {
                // Gentle natural wandering
                f.wanderAngle += sinf(_time * 0.6f + f.depth * 19.0f) * dt * 0.85f;
                ax += cosf(f.wanderAngle) * 28.0f;
                ay += sinf(f.wanderAngle) * 14.0f;
            }

            // Soft boundary repulsion (keep fish inside tank)
            const float marginX = 24.0f;
            const float topY = _waterY + 18.0f;
            const float botY = _h - 24.0f;
            if (f.x < marginX)          ax += (marginX - f.x) * 8.0f;
            if (f.x > _w - marginX)     ax -= (f.x - (_w - marginX)) * 8.0f;
            if (f.y < topY)             ay += (topY - f.y) * 9.0f;
            if (f.y > botY)             ay -= (f.y - botY) * 9.0f;

            // Subtle separation between fish so they don't clump on one pixel
            for (const auto& other : _fish) {
                if (!other.active || &other == &f) continue;
                float dx = f.x - other.x;
                float dy = f.y - other.y;
                float d2 = dx * dx + dy * dy;
                if (d2 > 0.1f && d2 < 625.0f) { // within 25px
                    float d = sqrtf(d2);
                    float push = (25.0f - d) * 2.2f;
                    ax += (dx / d) * push;
                    ay += (dy / d) * push;
                }
            }

            f.vx += ax * dt;
            f.vy += ay * dt;

            // Damping & speed clamp
            float speed = sqrtf(f.vx * f.vx + f.vy * f.vy);
            if (speed > curMaxSpeed) {
                f.vx = (f.vx / speed) * curMaxSpeed;
                f.vy = (f.vy / speed) * curMaxSpeed;
            } else if (speed < 12.0f && targetPellet < 0) {
                f.vx += (f.vx >= 0 ? 18.0f : -18.0f) * dt;
            }

            f.x = clampf(f.x + f.vx * dt, 10.0f, _w - 10.0f);
            f.y = clampf(f.y + f.vy * dt, _waterY + 8.0f, _h - 10.0f);
            f.tailPhase += dt * (5.0f + speed * 0.17f);
            if (f.tailPhase > 6.2832f) f.tailPhase -= 6.2832f;
            float heading = clampf(f.vx / 13.0f, -1.0f, 1.0f);
            float incline = clampf(atan2f(f.vy, 18.0f + fabsf(f.vx)), -0.65f, 0.65f);
            f.facing += (heading - f.facing) * dt * 4.6f;
            f.pitch += (incline - f.pitch) * dt * 4.0f;
        }

        // Update bubbles
        for (auto& b : _bubbles) {
            if (!b.active) continue;
            b.wobblePhase += dt * 4.0f;
            b.x += sinf(b.wobblePhase) * 8.0f * dt;
            b.y -= b.vy * dt;
            if (b.y <= _waterY) {
                b.active = false;
                if (b.radius > 3.0f) {
                    spawnRipple(b.x, _waterY, 12.0f, rgb565(60, 220, 255));
                }
            }
        }

        // Update ripples
        for (auto& r : _ripples) {
            if (!r.active) continue;
            r.radius += dt * 48.0f;
            if (r.radius >= r.maxRadius) r.active = false;
        }

        // Update sparkles
        for (auto& s : _sparkles) {
            if (!s.active) continue;
            s.life -= dt;
            if (s.life <= 0.0f) {
                s.active = false;
                continue;
            }
            s.x += s.vx * dt;
            s.y += s.vy * dt;
            s.vx *= 1.0f - 2.3f * dt;
            if (s.droplet) {
                s.vy += 190.0f * dt;
                if (s.y > _waterY + 1) s.active = false;
            } else {
                s.vy *= 1.0f - 2.3f * dt;
            }
        }
    }

    void render(M5Canvas& canvas, bool bleConnected) {
        // Pure black background -> completely transparent in beam-splitter prism!
        canvas.fillScreen(TFT_BLACK);

        drawOpenWater(canvas);
        drawWaterSurface(canvas);
        drawReef(canvas);
        drawKelp(canvas);
        drawRipples(canvas);
        int layer = 0;
        while (layer < _fishCount && _fish[_depthOrder[layer]].depth < 0.5f) {
            drawFish(canvas, _fish[_depthOrder[layer++]]);
        }
        drawPellets(canvas);
        while (layer < _fishCount) drawFish(canvas, _fish[_depthOrder[layer++]]);
        drawBubbles(canvas);
        drawSparkles(canvas);

        // Subtle glowing corner indicator for BLE status (2px dot so prism stays clean)
        uint16_t bleCol = bleConnected ? rgb565(0, 255, 190) : rgb565(50, 70, 110);
        canvas.fillCircle(_w - 8, 8, 2, bleCol);
    }

private:
    int _w = 320;
    int _h = 240;
    float _waterY = 34.0f;
    float _time = 0.0f;
    float _curiousLevel = 0.0f;
    uint32_t _eatenCount = 0;

    NeonPalette _palettes[6];
    Fish    _fish[MAX_FISH];
    uint8_t _depthOrder[MAX_FISH];
    int _fishCount = 0;
    Pellet  _pellets[MAX_PELLETS];
    Bubble  _bubbles[MAX_BUBBLES];
    Ripple  _ripples[MAX_RIPPLES];
    Sparkle _sparkles[MAX_SPARKLES];
    Kelp    _kelp[NUM_KELP];

    static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
        return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    }

    static float clampf(float v, float lo, float hi) {
        return (v < lo) ? lo : (v > hi ? hi : v);
    }

    static float randFloat(float lo, float hi) {
        return lo + ((float)random(10000) / 10000.0f) * (hi - lo);
    }

    void initPalettes() {
        // High-contrast neon palettes optimized for transparent optical prisms
        _palettes[0] = { rgb565(0, 70, 110),   rgb565(0, 240, 255),   rgb565(180, 255, 255) }; // Electric Cyan
        _palettes[1] = { rgb565(110, 0, 75),   rgb565(255, 45, 190),  rgb565(255, 180, 240) }; // Hot Magenta
        _palettes[2] = { rgb565(110, 55, 0),   rgb565(255, 175, 20),  rgb565(255, 245, 150) }; // Solar Gold
        _palettes[3] = { rgb565(20, 95, 45),   rgb565(65, 255, 140),  rgb565(210, 255, 225) }; // Neon Mint
        _palettes[4] = { rgb565(115, 25, 20),  rgb565(255, 95, 55),   rgb565(255, 225, 170) }; // Neon Coral
        _palettes[5] = { rgb565(65, 25, 120),  rgb565(175, 95, 255),  rgb565(230, 195, 255) }; // Cyber Violet
    }

    void initKelp() {
        const float positions[NUM_KELP] = { 0.08f, 0.17f, 0.30f, 0.52f, 0.71f, 0.84f, 0.92f };
        const float heights[NUM_KELP]   = { 48.0f, 34.0f, 56.0f, 30.0f, 52.0f, 38.0f, 46.0f };
        for (int i = 0; i < NUM_KELP; ++i) {
            _kelp[i].xNorm = positions[i];
            _kelp[i].height = heights[i];
            _kelp[i].phase = i * 0.95f;
            _kelp[i].segments = 7;
            _kelp[i].colorDim = (i % 2 == 0) ? rgb565(0, 80, 85) : rgb565(10, 85, 55);
            _kelp[i].colorTip = (i % 2 == 0) ? rgb565(0, 230, 220) : rgb565(50, 255, 165);
        }
    }

    void spawnBubble(float x, float y, float radius) {
        for (auto& b : _bubbles) {
            if (!b.active) {
                b.active = true;
                b.x = x;
                b.y = y;
                b.vy = randFloat(18.0f, 34.0f);
                b.radius = radius;
                b.wobblePhase = randFloat(0.0f, 6.28f);
                return;
            }
        }
    }

    void spawnRipple(float x, float y, float maxRadius, uint16_t color) {
        for (auto& r : _ripples) {
            if (!r.active) {
                r.active = true;
                r.x = x;
                r.y = y;
                r.radius = 2.0f;
                r.maxRadius = maxRadius;
                r.color = color;
                return;
            }
        }
    }

    void spawnSparkles(float x, float y, int count, uint16_t color, bool droplet = false) {
        int spawned = 0;
        for (auto& s : _sparkles) {
            if (!s.active) {
                s.active = true;
                s.x = x;
                s.y = y;
                float ang = randFloat(0.0f, 6.283f);
                float spd = randFloat(18.0f, 55.0f);
                s.vx = cosf(ang) * spd;
                s.vy = sinf(ang) * spd;
                s.droplet = droplet;
                if (droplet) s.vy = -randFloat(16.0f, 38.0f);
                s.duration = randFloat(0.28f, 0.55f);
                s.life = s.duration;
                s.color = color;
                if (++spawned >= count) return;
            }
        }
    }

    static uint16_t shade(uint16_t color, float light) {
        int k = (int)(clampf(light, 0, 1) * 256);
        return ((((color >> 11) * k) >> 8) << 11)
             | (((((color >> 5) & 63) * k) >> 8) << 5)
             | (((color & 31) * k) >> 8);
    }

    float surface(float x) const {
        return _waterY + 1.8f * sinf(x * 0.041f - _time * 1.45f)
                       + 0.9f * sinf(x * 0.084f + _time * 0.91f);
    }

    void drawOpenWater(M5Canvas& c) {
        // Short overlapping shafts dissolve into black well above the reef.
        for (int i = 0; i < 4; ++i) {
            float phase = _time * 0.31f + i * 2.4f;
            float x = _w * (0.09f + i * 0.26f) + sinf(phase) * 9;
            float y = surface(x);
            float drift = 2.6f + 1.4f * sinf(phase + 1);
            float step = _h * (0.027f + 0.009f * cosf(phase));
            for (int j = 0; j < 9; ++j) {
                // A diffuse penumbra wraps the narrower, brighter part of each shaft.
                for (int edge = 2; edge >= 0; --edge) {
                    float half = 1 + (j + 1) * (0.16f + 0.33f * edge);
                    float endHalf = half + 0.16f + 0.33f * edge;
                    uint16_t ink = shade(rgb565(15, 38, 47), (1 - edge * 0.31f) * (9 - j) / 9);
                    c.fillTriangle(x - half, y, x + half, y, x + drift - endHalf, y + step, ink);
                    c.fillTriangle(x + half, y, x + drift + endHalf, y + step, x + drift - endHalf, y + step, ink);
                }
                x += drift;
                y += step;
            }
        }
        for (int i = 0; i < 25; ++i) {
            float phase = i * 2.39f;
            float x = fmodf(i * 47.0f + _time * (1.4f + (i % 3)), (float)_w);
            float y = _h * (0.21f + ((i * 31) % 70) * 0.01f) + sinf(_time * 0.52f + phase) * 3;
            float glow = 0.53f + 0.43f * sinf(_time * 1.2f + phase);
            c.drawPixel(x, y, shade(rgb565(68, 158, 150), glow));
        }
    }

    void drawWaterSurface(M5Canvas& c) {
        float prev = surface(0);
        for (int x = 0; x < _w; x += 5) {
            int end = (x + 5 < _w) ? x + 5 : _w - 1;
            float next = surface(end);
            float glint = sinf(x * 0.072f + _time * 1.7f);
            c.drawLine(x, prev + 2, end, next + 2, rgb565(0, 48, 68));
            c.drawLine(x, prev, end, next, shade(rgb565(86, 220, 228), 0.63f + 0.33f * glint));
            if (glint > 0.96f) c.drawLine(x, prev - 1, end, next - 1, rgb565(158, 237, 235));
            prev = next;
        }
    }

    void drawReef(M5Canvas& c) {
        for (int layer = 0; layer < 2; ++layer) {
            int last = _h;
            for (int x = 0; x <= _w + 8; x += 8) {
                int y = _h - 6 - (1 - layer) * 5 + 3 * sinf(x * 0.034f + layer * 2)
                      + 2 * cosf(x * 0.081f);
                if (x) {
                    uint16_t col = layer ? rgb565(6, 31, 34) : rgb565(0, 17, 23);
                    c.fillTriangle(x - 8, last, x, y, x, _h, col);
                    c.fillTriangle(x - 8, last, x, _h, x - 8, _h, col);
                    c.drawLine(x - 8, last, x, y, layer ? rgb565(12, 55, 56) : rgb565(4, 30, 36));
                }
                last = y;
            }
        }
        for (int i = 0; i < 3; ++i) {
            int root = _w * (0.11f + 0.38f * i);
            int base = _h - 5 - 2 * i;
            float sway = 1.5f * sinf(_time * 0.8f + i);
            uint16_t col = i == 1 ? rgb565(72, 47, 96) : rgb565(112, 57, 64);
            int x = root, y = base;
            int lean = i == 1 ? -1 : 1;
            for (int joint = 0; joint < 4; ++joint) {
                int nx = root + lean * (joint + 1) + sway * joint * 0.35f;
                int ny = y - 4 - (i + joint) % 3;
                int side = (joint & 1) ? lean : -lean;
                int fork = nx + side * (6 - joint);
                c.drawLine(x, y, nx, ny, col);
                c.drawLine(x, y, fork, ny + 1, col);
                c.drawLine(fork, ny + 1, fork + side * 2, ny - 4, col);
                c.drawLine(fork, ny + 1, fork + side * 5, ny - 1, col);
                c.drawPixel(fork + side * 2, ny - 4, rgb565(193, 124, 134));
                x = nx;
                y = ny;
            }
            c.drawPixel(x, y - 1, rgb565(210, 153, 155));
        }
    }

    void drawKelp(M5Canvas& c) {
        for (const Kelp& k : _kelp) {
            float root = k.xNorm * _w;
            float px = root, py = _h - 3;
            for (int i = 1; i <= k.segments; ++i) {
                float t = (float)i / k.segments;
                float bend = sinf(_time * 0.96f + k.phase - t * 2.8f);
                float x = root + (bend * 7 + cosf(k.phase) * 5) * t;
                float y = _h - 3 - k.height * t * (_h / 240.0f);
                float reach = (i & 1 ? -1 : 1) * (10 - 5 * t);
                uint16_t leaf = shade(k.colorDim, 0.6f + t * 0.4f);
                c.drawLine(px, py, x, y, k.colorDim);
                c.fillTriangle(px, py, px + reach * 0.59f, py - 1, x + reach + bend, y - 4, leaf);
                c.fillTriangle(px, py, x + reach + bend, y - 4, px + reach * 0.32f, y - 1, leaf);
                c.drawLine(px, py, x + reach + bend, y - 3, shade(k.colorTip, 0.32f + 0.22f * t));
                px = x;
                py = y;
            }
        }
    }

    void drawRipples(M5Canvas& c) {
        for (const auto& r : _ripples) {
            if (!r.active) continue;
            float fade = 1 - r.radius / r.maxRadius;
            int ry = 1 + r.radius * 0.13f;
            c.drawEllipse(r.x, r.y, r.radius, ry, shade(r.color, fade));
            if (r.radius > 6) c.drawEllipse(r.x, r.y, r.radius - 5, ry - 1, shade(r.color, fade * 0.45f));
        }
    }

    void drawPellets(M5Canvas& c) {
        for (const auto& p : _pellets) {
            if (!p.active) continue;
            c.fillCircle(p.x, p.y, 3, rgb565(68, 35, 9));
            c.fillCircle(p.x, p.y, 2, rgb565(207, 125, 40));
            c.drawFastHLine(p.x - 1, p.y - 1, 2, rgb565(255, 231, 145));
        }
    }

    struct Point { int x, y; };

    // Work in body lengths. 'beam' is the visible breadth as the fish turns head on.
    struct Pose {
        float x, y, size, facing, beam, cosine, sine;
        Point at(float u, float v, float breadth = 0) const {
            float across = u * facing + breadth * beam;
            return { (int)lroundf(x + size * (across * cosine - v * sine)),
                     (int)lroundf(y + size * (across * sine + v * cosine)) };
        }
    };

    static void tri(M5Canvas& c, Point a, Point b, Point d, uint16_t color) {
        c.fillTriangle(a.x, a.y, b.x, b.y, d.x, d.y, color);
    }

    static void line(M5Canvas& c, Point a, Point b, uint16_t color) {
        c.drawLine(a.x, a.y, b.x, b.y, color);
    }

    static void quad(M5Canvas& c, Point a, Point b, Point d, Point e, uint16_t color) {
        tri(c, a, b, d, color);
        tri(c, a, d, e, color);
    }

    void drawFish(M5Canvas& c, const Fish& f) {
        int species = f.paletteIdx % 3;
        const NeonPalette& pal = _palettes[f.paletteIdx];
        float light = 0.56f + f.depth * 0.44f;
        float incline = f.pitch * f.facing;
        Pose p { f.x, f.y, f.size * (0.95f + 0.40f * f.depth), f.facing,
                 1 - fabsf(f.facing), cosf(incline), sinf(incline) };
        uint16_t fin = shade(pal.glow, light);
        uint16_t silk = shade(pal.body, light * 0.59f);
        uint16_t pearl = shade(pal.stripe, light);
        float beat = sinf(f.tailPhase);
        float hinge = 0.15f * beat, tip = 0.35f * sinf(f.tailPhase - 0.9f);
        Point root = p.at(-0.78f, 0), joint = p.at(-1.19f, hinge);
        Point top = p.at(-1.84f, tip - 0.46f), low = p.at(-1.77f, tip + 0.49f);

        if (f.happyTimer > 0) {
            float t = f.happyTimer / 1.4f;
            float pulse = t * (0.78f + 0.22f * cosf(t * 13));
            float swell = 1.5f * (1 - cosf(t * 13));
            int rx = p.size * (0.40f + 0.67f * fabsf(f.facing)) + swell;
            int ry = p.size * (species == 0 ? 0.45f : 0.68f) + swell;
            for (int rim = 3; rim >= 0; --rim) {
                uint16_t mist = shade(pal.body, pulse * (4 - rim) * 0.055f);
                if (mist) c.drawEllipse(p.x, p.y, rx + rim, ry + rim, mist);
            }
        }

        quad(c, p.at(-0.69f, -0.16f), joint, p.at(-1.17f, hinge + 0.11f), p.at(-0.69f, 0.17f), silk);
        if (species == 0) {
            Point notch = p.at(-1.44f, tip);
            tri(c, joint, p.at(-1.56f, tip - .38f), top, silk);
            tri(c, joint, top, notch, fin);
            tri(c, joint, notch, low, fin);
            tri(c, joint, low, p.at(-1.48f, tip + .33f), silk);
            line(c, joint, top, silk);
            line(c, joint, low, silk);
            tri(c, p.at(-0.58f, -0.28f), p.at(-0.49f, -0.66f), p.at(0.15f, -0.32f), silk);
        } else if (species == 1) {
            Point ribbon = p.at(-2.02f, tip + 0.22f);
            quad(c, joint, p.at(-1.53f, tip - 0.22f), ribbon, p.at(-1.62f, tip + 0.30f), fin);
            line(c, joint, ribbon, silk);
            for (int side = -1; side <= 1; side += 2) {
                Point peak = p.at(-0.69f, side * 1.31f + hinge * 0.35f);
                Point fold = p.at(-.51f, side * .67f);
                quad(c, p.at(0.45f, side * 0.24f), peak, fold, root, fin);
                tri(c, peak, fold, p.at(-.88f, side * .92f + hinge), shade(silk, .65f));
                line(c, p.at(0.39f, side * 0.35f), peak, silk);
                line(c, p.at(-0.18f, side * 0.40f), peak, shade(silk, 0.65f));
            }
        } else {
            Point outer = p.at(-1.73f, tip);
            Point upper = p.at(-1.46f, tip - 0.36f), lower = p.at(-1.46f, tip + 0.36f);
            Point rimTop = p.at(-1.66f, tip - .25f), rimBottom = p.at(-1.66f, tip + .24f);
            quad(c, joint, upper, rimTop, outer, silk);
            quad(c, joint, outer, rimBottom, lower, silk);
            line(c, upper, rimTop, pearl);
            line(c, rimTop, outer, pearl);
            line(c, joint, outer, shade(pearl, .60f));
            tri(c, p.at(-0.45f, 0.38f), p.at(-0.32f, 0.76f + hinge), p.at(0.04f, 0.44f), fin);
            tri(c, p.at(-0.66f, -0.31f), p.at(-0.30f, -0.73f), p.at(0.38f, -0.45f), silk);
        }

        // Horizontal ribbons sculpt the silhouette and carry its markings over the flank.
        struct HullRow { float y, rear, nose, breadth; };
        static constexpr HullRow hull[3][8] = {
            {{-.38f,-.24f,.16f,.12f},{-.33f,-.53f,.44f,.20f},{-.24f,-.73f,.69f,.26f},
             {-.08f,-.92f,.96f,.32f},{.04f,-.93f,1.02f,.33f},{.20f,-.70f,.82f,.27f},
             {.31f,-.45f,.54f,.19f},{.35f,-.14f,.25f,.08f}},
            {{-.79f,-.18f,-.05f,.09f},{-.62f,-.34f,.20f,.18f},{-.39f,-.54f,.50f,.25f},
             {-.10f,-.88f,.84f,.31f},{.10f,-.85f,.81f,.31f},{.34f,-.54f,.53f,.25f},
             {.57f,-.31f,.23f,.17f},{.75f,-.13f,-.02f,.08f}},
            {{-.57f,-.20f,.32f,.15f},{-.51f,-.49f,.58f,.26f},{-.37f,-.73f,.85f,.34f},
             {-.13f,-.87f,.99f,.41f},{.12f,-.86f,1.00f,.42f},{.36f,-.68f,.87f,.36f},
             {.50f,-.45f,.63f,.25f},{.57f,-.16f,.34f,.14f}}
        };
        static constexpr float tones[] = {.75f, .88f, .98f, .91f, .74f, .59f, .48f};
        float nearSide = f.facing >= 0 ? 1 : -1;
        Point back{}, front{}, bandLeft[2]{}, bandRight[2]{};
        for (int j = 0; j < 8; ++j) {
            const HullRow& row = hull[species][j];
            Point a = p.at(row.rear, row.y, -nearSide * row.breadth);
            Point b = p.at(row.nose, row.y, nearSide * row.breadth);
            if (j) {
                uint16_t ink = species == 0 && j == 4 ? pearl : shade(pal.body, tones[j - 1] * light);
                // Both edge labels reverse together when yaw passes through zero.
                quad(c, back, front, b, a, ink);
            }
            if (species != 0) {
                for (int n = 0; n < 2; ++n) {
                    float span = row.nose - row.rear;
                    float curve = row.y * row.y * (n ? 0.45f : -0.38f);
                    float u = row.rear + span * ((n ? 0.68f : 0.31f) + curve);
                    float w = span * (species == 1 ? .045f : .067f);
                    Point left = p.at(u - w, row.y), right = p.at(u + w, row.y);
                    if (j) {
                        quad(c, bandLeft[n], bandRight[n], right, left, species == 1 ? fin : shade(pearl, .80f));
                        line(c, bandLeft[n], left, species == 1 ? shade(pearl, .73f) : pearl);
                    }
                    bandLeft[n] = left;
                    bandRight[n] = right;
                }
            }
            back = a;
            front = b;
        }
        line(c, p.at(-0.42f, hull[species][0].y + .025f), p.at(0.16f, hull[species][0].y), pearl);
        // A broken iridescent highlight along the tetra’s lateral stripe.
        if (species == 0) {
            line(c, p.at(-.65f, -.12f), p.at(-.09f, -.15f), shade(pal.stripe, light));
            line(c, p.at(-.08f, -.15f), p.at(.46f, -.12f), shade(TFT_WHITE, light * .88f));
        }
        line(c, p.at(.36f, -.18f), p.at(.29f, .05f), shade(pal.glow, light));
        line(c, p.at(.29f, .05f), p.at(.35f, .20f), silk);
        Point finRoot = p.at(.21f, .10f);
        Point flutter = p.at(-.22f, .25f + .16f * sinf(2 * f.tailPhase), .16f);
        tri(c, finRoot, flutter, p.at(-.05f, .32f), silk);
        line(c, finRoot, flutter, pearl);

        Point eye = p.at(species == 1 ? .48f : .64f, -.14f, .17f);
        int r = p.size > 14 ? 2 : 1;
        c.fillCircle(eye.x, eye.y, r, pearl);
        c.drawPixel(eye.x, eye.y, rgb565(4, 10, 17));
        c.drawPixel(eye.x, eye.y - 1, shade(TFT_WHITE, light));
    }

    void drawBubbles(M5Canvas& c) {
        for (const auto& b : _bubbles) {
            if (!b.active) continue;
            int r = (int)b.radius;
            c.drawCircle(b.x, b.y, r, rgb565(16, 75, 91));
            c.drawPixel(b.x - r / 2, b.y - r, rgb565(125, 205, 212));
        }
    }

    void drawSparkles(M5Canvas& c) {
        for (const auto& s : _sparkles) {
            if (!s.active) continue;
            float fade = s.life / s.duration;
            c.drawPixel(s.x, s.y, shade(s.color, fade));
            if (fade > 0.45f) c.drawPixel(s.x + 1, s.y, shade(s.color, fade * 0.53f));
        }
    }
};
