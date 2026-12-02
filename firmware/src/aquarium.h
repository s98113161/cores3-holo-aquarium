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
        float baseX = clampf(xNorm, 0.12f, 0.88f) * _w;
        float spread = 12.0f + strength * 24.0f;

        for (int n = 0; n < count; ++n) {
            for (int i = 0; i < MAX_PELLETS; ++i) {
                if (!_pellets[i].active) {
                    Pellet& p = _pellets[i];
                    p.active = true;
                    p.x = clampf(baseX + randFloat(-spread, spread), 14.0f, _w - 14.0f);
                    p.y = randFloat(2.0f, _waterY * 0.65f);
                    p.vx = randFloat(-14.0f, 14.0f);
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
                    spawnBubble(p.x, _waterY + 4.0f, 2.0f);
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
                // Hand near sensor: fish curiously gather toward center
                float tx = _w * 0.5f + sinf(_time * 1.4f + f.tailPhase) * 28.0f;
                float ty = _h * 0.48f + cosf(_time * 1.1f + f.tailPhase) * 20.0f;
                float dx = tx - f.x;
                float dy = ty - f.y;
                ax += dx * 1.4f * _curiousLevel;
                ay += dy * 1.4f * _curiousLevel;
            } else {
                // Gentle natural wandering
                f.wanderAngle += randFloat(-1.8f, 1.8f) * dt;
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
            f.tailPhase += dt * (6.0f + speed * 0.22f);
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
            s.vx *= 0.94f;
            s.vy *= 0.94f;
        }
    }

    void render(M5Canvas& canvas, bool bleConnected) {
        // Pure black background -> completely transparent in beam-splitter prism!
        canvas.fillScreen(TFT_BLACK);

        drawWaterSurface(canvas);
        drawKelp(canvas);
        drawRipples(canvas);
        drawPellets(canvas);
        drawFish(canvas);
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

    void spawnSparkles(float x, float y, int count, uint16_t color) {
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
                s.life = randFloat(0.28f, 0.55f);
                s.color = color;
                if (++spawned >= count) return;
            }
        }
    }

    void drawWaterSurface(M5Canvas& canvas) {
        uint16_t lineGlow = rgb565(0, 75, 115);
        uint16_t lineCore = rgb565(40, 215, 255);
        int prevX = 0;
        int prevY = (int)(_waterY + sinf(_time * 2.2f) * 2.2f);
        for (int x = 8; x <= _w; x += 8) {
            float wave = sinf(_time * 2.2f + x * 0.045f) * 2.2f + cosf(_time * 1.4f - x * 0.025f) * 1.2f;
            int y = (int)(_waterY + wave);
            canvas.drawLine(prevX, prevY + 1, x, y + 1, lineGlow);
            canvas.drawLine(prevX, prevY, x, y, lineCore);
            prevX = x;
            prevY = y;
        }
    }

    void drawKelp(M5Canvas& canvas) {
        for (int i = 0; i < NUM_KELP; ++i) {
            const Kelp& k = _kelp[i];
            float baseX = k.xNorm * _w;
            float baseY = _h - 2.0f;
            float segH = k.height / k.segments;

            float px = baseX;
            float py = baseY;
            for (int s = 1; s <= k.segments; ++s) {
                float ratio = (float)s / k.segments;
                float sway = sinf(_time * 1.9f + k.phase + ratio * 2.4f) * (7.0f * ratio);
                float nx = baseX + sway;
                float ny = baseY - s * segH;
                uint16_t col = (s >= k.segments - 2) ? k.colorTip : k.colorDim;
                canvas.drawLine((int)px, (int)py, (int)nx, (int)ny, col);
                if (s < k.segments - 1) {
                    canvas.drawLine((int)px + 1, (int)py, (int)nx + 1, (int)ny, k.colorDim);
                }
                px = nx;
                py = ny;
            }
            // Glowing tip node
            canvas.fillCircle((int)px, (int)py, 1, k.colorTip);
        }
    }

    void drawRipples(M5Canvas& canvas) {
        for (const auto& r : _ripples) {
            if (!r.active) continue;
            int rx = (int)r.radius;
            int ry = (int)(r.radius * 0.28f);
            if (ry < 1) ry = 1;
            canvas.drawEllipse((int)r.x, (int)r.y, rx, ry, r.color);
        }
    }

    void drawPellets(M5Canvas& canvas) {
        uint16_t halo = rgb565(130, 80, 0);
        uint16_t core = rgb565(255, 225, 70);
        for (const auto& p : _pellets) {
            if (!p.active) continue;
            canvas.fillCircle((int)p.x, (int)p.y, 3, halo);
            canvas.fillCircle((int)p.x, (int)p.y, 2, core);
        }
    }

    void drawFish(M5Canvas& canvas) {
        for (const auto& f : _fish) {
            if (!f.active) continue;
            const NeonPalette& pal = _palettes[f.paletteIdx];

            int dir = (f.vx >= 0.0f) ? 1 : -1;
            float rx = f.size;
            float ry = f.size * 0.56f;
            float wag = sinf(f.tailPhase) * (f.size * 0.36f);
            int cx = (int)f.x;
            int cy = (int)f.y;

            // Tail fin coordinates (behind fish body)
            int tailBaseX = cx - dir * (int)(rx * 0.85f);
            int tailTipX  = cx - dir * (int)(rx * 1.75f);
            int tailTopY  = cy - (int)(ry * 0.95f) + (int)wag;
            int tailBotY  = cy + (int)(ry * 0.95f) + (int)wag;

            // Outer neon halo
            canvas.fillTriangle(tailBaseX, cy, tailTipX - dir * 2, tailTopY - 1, tailTipX - dir * 2, tailBotY + 1, pal.glow);
            canvas.fillEllipse(cx, cy, (int)rx + 2, (int)ry + 2, pal.glow);

            // Dorsal fin
            canvas.fillTriangle(
                cx + dir * (int)(rx * 0.1f), cy - (int)(ry * 0.8f),
                cx - dir * (int)(rx * 0.55f), cy - (int)(ry * 1.45f),
                cx - dir * (int)(rx * 0.65f), cy - (int)(ry * 0.55f),
                pal.stripe
            );

            // Tail & core body
            canvas.fillTriangle(tailBaseX, cy, tailTipX, tailTopY, tailTipX, tailBotY, pal.stripe);
            canvas.fillEllipse(cx, cy, (int)rx, (int)ry, pal.body);

            // Neon inner glow / stripe
            canvas.drawFastVLine(cx - dir * (int)(rx * 0.12f), cy - (int)(ry * 0.7f), (int)(ry * 1.4f), pal.stripe);
            canvas.drawFastVLine(cx - dir * (int)(rx * 0.12f) + 1, cy - (int)(ry * 0.6f), (int)(ry * 1.2f), pal.stripe);

            // Happy sparkle ring when recently fed
            if (f.happyTimer > 0.0f) {
                canvas.drawEllipse(cx, cy, (int)rx + 3, (int)ry + 3, rgb565(255, 240, 140));
            }

            // Bright eye
            int eyeX = cx + dir * (int)(rx * 0.48f);
            int eyeY = cy - (int)(ry * 0.22f);
            canvas.fillCircle(eyeX, eyeY, 2, TFT_WHITE);
            canvas.drawPixel(eyeX + dir, eyeY, TFT_BLACK);
        }
    }

    void drawBubbles(M5Canvas& canvas) {
        uint16_t colRing = rgb565(75, 225, 255);
        for (const auto& b : _bubbles) {
            if (!b.active) continue;
            int r = (int)b.radius;
            canvas.drawCircle((int)b.x, (int)b.y, r, colRing);
            if (r >= 2) {
                canvas.drawPixel((int)b.x - r / 2, (int)b.y - r / 2, TFT_WHITE);
            }
        }
    }

    void drawSparkles(M5Canvas& canvas) {
        for (const auto& s : _sparkles) {
            if (!s.active) continue;
            canvas.drawPixel((int)s.x, (int)s.y, s.color);
            canvas.drawPixel((int)s.x + 1, (int)s.y, TFT_WHITE);
        }
    }
};
