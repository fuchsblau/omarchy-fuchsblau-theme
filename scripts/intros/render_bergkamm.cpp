#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static inline float clamp01(float x) {
    return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}

static inline float smoothstep(float e0, float e1, float x) {
    float t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

static inline float smootherstep(float e0, float e1, float x) {
    float t = clamp01((x - e0) / (e1 - e0));
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

static inline void rgb2hsv(float r, float g, float b, float &h, float &s, float &v) {
    float mx = std::max({r, g, b});
    float mn = std::min({r, g, b});
    float d = mx - mn;
    v = mx;
    s = (mx > 1e-6f) ? (d / mx) : 0.0f;
    if (d < 1e-6f) { h = 0.0f; return; }
    if (mx == r) h = 60.0f * fmodf((g - b) / d + 6.0f, 6.0f);
    else if (mx == g) h = 60.0f * ((b - r) / d + 2.0f);
    else h = 60.0f * ((r - g) / d + 4.0f);
}

static void boxBlurH(const std::vector<float> &src, std::vector<float> &dst, int W, int H, int r) {
    float inv = 1.0f / (2 * r + 1);
    #pragma omp parallel for schedule(static)
    for (int y = 0; y < H; ++y) {
        const float *row = &src[y * W];
        float *out = &dst[y * W];
        float sum = row[0] * (r + 1);
        for (int i = 1; i <= r; ++i) sum += row[std::min(i, W - 1)];
        for (int x = 0; x < W; ++x) {
            out[x] = sum * inv;
            sum += row[std::min(x + r + 1, W - 1)] - row[std::max(x - r, 0)];
        }
    }
}

static void boxBlurV(const std::vector<float> &src, std::vector<float> &dst, int W, int H, int r) {
    float inv = 1.0f / (2 * r + 1);
    #pragma omp parallel for schedule(static)
    for (int x = 0; x < W; ++x) {
        float sum = src[x] * (r + 1);
        for (int i = 1; i <= r; ++i) sum += src[std::min(i, H - 1) * W + x];
        for (int y = 0; y < H; ++y) {
            dst[y * W + x] = sum * inv;
            sum += src[std::min(y + r + 1, H - 1) * W + x] - src[std::max(y - r, 0) * W + x];
        }
    }
}

static void gaussianBlur(std::vector<float> &buf, std::vector<float> &tmp, int W, int H, int radius, int passes = 3) {
    if (radius <= 0) return;
    for (int p = 0; p < passes; ++p) {
        boxBlurH(buf, tmp, W, H, radius);
        boxBlurV(tmp, buf, W, H, radius);
    }
}

static void downsample4(const std::vector<float> &src, std::vector<float> &dst, int W, int H) {
    int W4 = W / 4, H4 = H / 4;
    #pragma omp parallel for schedule(static)
    for (int y = 0; y < H4; ++y) {
        for (int x = 0; x < W4; ++x) {
            float s = 0.0f;
            for (int dy = 0; dy < 4; ++dy) {
                const float *row = &src[(y * 4 + dy) * W + x * 4];
                s += row[0] + row[1] + row[2] + row[3];
            }
            dst[y * W4 + x] = s * (1.0f / 16.0f);
        }
    }
}

static inline float sampleBilinear(const std::vector<float> &buf, int W, int H, float x, float y) {
    x = std::clamp(x, 0.0f, float(W - 1));
    y = std::clamp(y, 0.0f, float(H - 1));
    int x0 = int(x), y0 = int(y);
    int x1 = std::min(x0 + 1, W - 1);
    int y1 = std::min(y0 + 1, H - 1);
    float fx = x - x0, fy = y - y0;
    float a = buf[y0 * W + x0] * (1.0f - fx) + buf[y0 * W + x1] * fx;
    float b = buf[y1 * W + x0] * (1.0f - fx) + buf[y1 * W + x1] * fx;
    return a * (1.0f - fy) + b * fy;
}

static inline float hash21(float x, float y) {
    float p = std::sin(x * 127.1f + y * 311.7f) * 43758.5453123f;
    return p - std::floor(p);
}

static inline float valueNoise(float x, float y) {
    float ix = std::floor(x), iy = std::floor(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float a = hash21(ix, iy);
    float b = hash21(ix + 1.0f, iy);
    float c = hash21(ix, iy + 1.0f);
    float d = hash21(ix + 1.0f, iy + 1.0f);
    return (a + (b - a) * fx) + ((c - a) + (a - b - c + d) * fx) * fy;
}

static inline float fbm(float x, float y) {
    float v = 0.0f;
    float amp = 0.5f;
    for (int i = 0; i < 3; ++i) {
        v += amp * valueNoise(x, y);
        x *= 2.03f;
        y *= 2.03f;
        amp *= 0.5f;
    }
    return v;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <input.rgb> [W] [H] [FPS]\n", argv[0]);
        return 1;
    }

    const int W = (argc >= 3) ? std::atoi(argv[2]) : 3840;
    const int H = (argc >= 4) ? std::atoi(argv[3]) : 2160;
    const int FPS = (argc >= 5) ? std::atoi(argv[4]) : 24;
    const float S = float(W) / 2560.0f;
    const int N = W * H;
    const float DURATION = 5.5f;
    const int TOTAL_FRAMES = int(std::round(DURATION * FPS));

    std::vector<uint8_t> raw(N * 3);
    FILE *fin = fopen(argv[1], "rb");
    if (!fin || fread(raw.data(), 1, raw.size(), fin) != raw.size()) {
        fprintf(stderr, "Failed to read input rgb\n");
        return 1;
    }
    fclose(fin);

    std::vector<float> srcR(N), srcG(N), srcB(N);
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < N; ++i) {
        srcR[i] = raw[i * 3] / 255.0f;
        srcG[i] = raw[i * 3 + 1] / 255.0f;
        srcB[i] = raw[i * 3 + 2] / 255.0f;
    }

    // 1. Fox mask (center ridge: x in [0.470..0.525], y in [0.672..0.765]) + stars in upper sky
    std::vector<float> foxCore(N, 0.0f);
    std::vector<float> foxMask(N, 0.0f);
    std::vector<float> starMask(N, 0.0f);

    const int starOff = std::max(4, int(std::round(6.0f * S)));
    const int ringOff = std::max(6, int(std::round(8.0f * S)));
    const int rimRad  = std::max(3, int(std::round(4.0f * S)));

    #pragma omp parallel for schedule(static)
    for (int y = 0; y < H; ++y) {
        float yn = float(y) / H;
        for (int x = 0; x < W; ++x) {
            float xn = float(x) / W;
            int idx = y * W + x;
            float r = srcR[idx], g = srcG[idx], b = srcB[idx];
            float h, s, v;
            rgb2hsv(r, g, b, h, s, v);

            if (xn > 0.470f && xn < 0.525f && yn > 0.672f && yn < 0.765f) {
                float fox = 0.0f;
                // Orange fox fur (strictly warmer than the blue-white snow ridge: r > b)
                if ((h < 58.0f || h > 340.0f) && s > 0.18f && v > 0.14f && r > b) {
                    fox = clamp01((s - 0.18f) * 5.5f);
                }
                // Warm cream/white tail tip only (never blue-tinted snow where b > r + 0.04)
                if (xn > 0.474f && xn < 0.495f && yn > 0.735f && yn < 0.752f && v > 0.40f && r >= b - 0.02f) {
                    fox = std::max(fox, clamp01((v - 0.40f) * 4.0f));
                }
                foxCore[idx] = fox;
            }

            // True isolated pinpoint stars only: strictly brighter than ALL 4 surrounding points (never an aurora ridge/edge!)
            // and not strongly cyan aurora light.
            if (yn < 0.60f && x >= ringOff && x < W - ringOff && y >= ringOff && y < H - ringOff) {
                float cyanDelta = g - (0.78f * r + 0.22f * b);
                if (cyanDelta < 0.08f) {
                    int i1 = (y - starOff) * W + x, i2 = (y + starOff) * W + x;
                    int i3 = y * W + (x - starOff), i4 = y * W + (x + starOff);
                    float v1 = (srcR[i1] + srcG[i1] + srcB[i1]) / 3.0f;
                    float v2 = (srcR[i2] + srcG[i2] + srcB[i2]) / 3.0f;
                    float v3 = (srcR[i3] + srcG[i3] + srcB[i3]) / 3.0f;
                    float v4 = (srcR[i4] + srcG[i4] + srcB[i4]) / 3.0f;
                    float cur = (r + g + b) / 3.0f;
                    float maxNbr = std::max({v1, v2, v3, v4});
                    if (cur - maxNbr > 0.055f) {
                        starMask[idx] = clamp01((cur - maxNbr - 0.05f) * 12.0f);
                    }
                }
            }
        }
    }

    // Catch crisp rim-light on the fox silhouette
    #pragma omp parallel for schedule(static)
    for (int y = int(H * 0.672f); y < int(H * 0.765f); ++y) {
        for (int x = int(W * 0.470f); x < int(W * 0.525f); ++x) {
            int idx = y * W + x;
            float fc = foxCore[idx];
            if (fc > 0.5f) { foxMask[idx] = fc; continue; }
            float nearFox = 0.0f;
            for (int dy = -rimRad; dy <= rimRad; ++dy) {
                for (int dx = -rimRad; dx <= rimRad; ++dx) {
                    nearFox = std::max(nearFox, foxCore[(y + dy) * W + (x + dx)]);
                }
            }
            if (nearFox > 0.5f) {
                float r = srcR[idx], g = srcG[idx], b = srcB[idx];
                // Only warm rim pixels on the fox's chest/ears — exclude blue-white snow (b > r + 0.03)
                if (r > 0.38f && r >= b - 0.02f && (float(y) / H) < 0.742f) {
                    fc = std::max(fc, smoothstep(0.38f, 0.54f, r));
                }
            }
            foxMask[idx] = fc;
        }
    }

    // 2. Smooth dark midnight sky gradient profile (sampled from the clean dark left edge x in [0.02..0.09])
    std::vector<float> skyR(H), skyG(H), skyB(H);
    for (int y = 0; y < H; ++y) {
        // Above y=0.66 the left edge is pure unlit arctic night sky
        int sy = std::min(y, int(H * 0.65f));
        double sr = 0, sg = 0, sb = 0;
        int cnt = 0;
        for (int x = int(W * 0.02f); x < int(W * 0.09f); x += 2) {
            int idx = sy * W + x;
            if (starMask[idx] > 0.05f) continue;
            sr += srcR[idx]; sg += srcG[idx]; sb += srcB[idx]; cnt++;
        }
        float yn = float(y) / H;
        if (cnt > 0) {
            skyR[y] = float(sr / cnt);
            skyG[y] = float(sg / cnt);
            skyB[y] = float(sb / cnt);
        }
        // Gently continue sky gradient below 0.65 toward the horizon
        if (y > int(H * 0.65f)) {
            float dy = yn - 0.65f;
            skyR[y] = std::min(0.28f, skyR[y] + dy * 0.22f);
            skyG[y] = std::min(0.32f, skyG[y] + dy * 0.25f);
            skyB[y] = std::min(0.46f, skyB[y] + dy * 0.35f);
        }
    }
    // Smooth the vertical sky gradient
    for (int pass = 0; pass < 20; ++pass) {
        std::vector<float> nr = skyR, ng = skyG, nb = skyB;
        for (int y = 1; y < H - 1; ++y) {
            nr[y] = 0.25f * skyR[y - 1] + 0.5f * skyR[y] + 0.25f * skyR[y + 1];
            ng[y] = 0.25f * skyG[y - 1] + 0.5f * skyG[y] + 0.25f * skyG[y + 1];
            nb[y] = 0.25f * skyB[y - 1] + 0.5f * skyB[y] + 0.25f * skyB[y + 1];
        }
        skyR.swap(nr); skyG.swap(ng); skyB.swap(nb);
    }

    // 3. Separate aurora light layer (pure sky additive glow) from clean unlit night stage!
    // Above the mountain silhouettes (yn < 0.64), ANY brightness above skyBG(y) is aurora light.
    // Between yn = 0.64..0.84 (horizon & snow-dusted mountain ridges), only pixels with cyan excess
    // above the slate-indigo ramp (or bright glow above the ridge) belong to the aurora/horizon light,
    // keeping dark silhouetted mountains and far purple ridges 100% razor-sharp!
    std::vector<float> darkR = srcR, darkG = srcG, darkB = srcB;
    std::vector<float> aurR(N, 0.0f), aurG(N, 0.0f), aurB(N, 0.0f);
    std::vector<float> aurEnergy(N, 0.0f);

    #pragma omp parallel for schedule(static)
    for (int y = 0; y < H; ++y) {
        float yn = float(y) / H;
        // Pure open sky above 0.62; mountain ridges begin below ~0.64
        float openSky = 1.0f - smootherstep(0.60f, 0.72f, yn);
        float mtnZone = smoothstep(0.60f, 0.72f, yn) * (1.0f - smootherstep(0.84f, 0.90f, yn));

        for (int x = 0; x < W; ++x) {
            int idx = y * W + x;
            float r = srcR[idx], g = srcG[idx], b = srcB[idx];

            // For pinpoint stars: compute aurora from the local ring average (never leaving an aur=0 hole!)
            float effR = r, effG = g, effB = b;
            if (starMask[idx] > 0.01f && x >= ringOff && x < W - ringOff && y >= ringOff && yn < 0.60f) {
                float m = starMask[idx];
                int i1 = (y - ringOff) * W + x, i2 = (y + ringOff) * W + x;
                int i3 = y * W + (x - ringOff), i4 = y * W + (x + ringOff);
                float ar = 0.25f * (srcR[i1] + srcR[i2] + srcR[i3] + srcR[i4]);
                float ag = 0.25f * (srcG[i1] + srcG[i2] + srcG[i3] + srcG[i4]);
                float ab = 0.25f * (srcB[i1] + srcB[i2] + srcB[i3] + srcB[i4]);
                effR = r * (1.0f - m) + ar * m;
                effG = g * (1.0f - m) + ag * m;
                effB = b * (1.0f - m) + ab * m;
            }

            if (foxMask[idx] > 0.05f) continue;

            // Open sky (yn < 0.64): cleanly decompose into dark midnight sky + aurora light
            if (openSky > 0.001f) {
                float dR = std::min(effR, skyR[y]);
                float dG = std::min(effG, skyG[y]);
                float dB = std::min(effB, skyB[y]);
                // Keep subtle sky darkness where src is darker than skyBG (e.g. far top-right corner)
                darkR[idx] = effR * (1.0f - openSky) + dR * openSky;
                darkG[idx] = effG * (1.0f - openSky) + dG * openSky;
                darkB[idx] = effB * (1.0f - openSky) + dB * openSky;
            }

            // Mountain/horizon transition zone (0.60..0.88): luminance-preserving slate ramp projection
            // ONLY removes the cyan aurora horizon glow & cyan snow reflection without touching slate mountains!
            if (mtnZone > 0.001f) {
                float g_neutral = 0.78f * effR + 0.22f * effB;
                float cyanDelta = std::max(0.0f, effG - g_neutral - 0.010f);
                if (cyanDelta > 0.001f) {
                    float Y = 0.2126f * effR + 0.7152f * effG + 0.0722f * effB;
                    // Compress the bright glowing horizon behind the central ridge gently down to twilight sky level
                    float Y_unlit = Y;
                    if (Y_unlit > 0.28f) {
                        float pull = smoothstep(0.04f, 0.26f, cyanDelta) * (1.0f - smoothstep(0.75f, 0.84f, yn));
                        Y_unlit = Y_unlit - (Y_unlit - 0.28f) * 0.58f * pull;
                    }
                    float r_ramp = std::max(0.04f, (Y_unlit - 0.032f) / 1.017f);
                    float g_ramp = r_ramp + 0.032f;
                    float b_ramp = r_ramp * 1.32f + 0.095f;
                    float desat = smoothstep(0.004f, 0.08f, cyanDelta) * mtnZone;

                    float curR = darkR[idx], curG = darkG[idx], curB = darkB[idx];
                    darkR[idx] = curR * (1.0f - desat) + r_ramp * desat;
                    darkG[idx] = curG * (1.0f - desat) + g_ramp * desat;
                    darkB[idx] = curB * (1.0f - desat) + b_ramp * desat;
                }
            }

            aurR[idx] = effR - darkR[idx];
            aurG[idx] = effG - darkG[idx];
            aurB[idx] = effB - darkB[idx];
            aurEnergy[idx] = clamp01(std::max({0.0f, aurG[idx], aurB[idx]}) * 1.8f);
        }
    }

    // Precompute star halo & fox aura
    std::vector<float> tmp(N);
    std::vector<float> starGlow = starMask;
    gaussianBlur(starGlow, tmp, W, H, std::max(3, int(std::round(6.0f * S))), 2);

    int W4 = W / 4, H4 = H / 4;
    std::vector<float> foxGlow4(W4 * H4), tmp4(W4 * H4);
    downsample4(foxMask, foxGlow4, W, H);
    gaussianBlur(foxGlow4, tmp4, W4, H4, std::max(6, int(std::round(12.0f * S))), 3);

    std::vector<uint8_t> outFrame(N * 3);

    // Detect star centers for delicate 4-point glints
    struct StarPoint { float x, y, phase, birth; };
    std::vector<StarPoint> stars;
    const int sStep = std::max(4, int(std::round(8.0f * S)));
    const int sPad  = sStep * 2;
    for (int y = sPad; y < int(H * 0.58f); y += sStep) {
        for (int x = sPad; x < W - sPad; x += sStep) {
            float best = 0.0f;
            int bx = x, by = y;
            for (int dy = 0; dy < sStep; ++dy) {
                for (int dx = 0; dx < sStep; ++dx) {
                    float v = starMask[(y + dy) * W + (x + dx)];
                    if (v > best) { best = v; bx = x + dx; by = y + dy; }
                }
            }
            if (best > 0.35f) {
                bool dup = false;
                for (const auto &sp : stars) {
                    if (std::hypot(sp.x - bx, sp.y - by) < 18.0f * S) { dup = true; break; }
                }
                if (!dup) {
                    float h = hash21(float(bx), float(by));
                    stars.push_back({float(bx), float(by), h * 6.28318f, 0.25f + h * 1.25f});
                }
            }
        }
    }
    fprintf(stderr, "Bergkamm (%dx%d@%dfps): detected %zu stars, rendering %d frames...\n", W, H, FPS, stars.size(), TOTAL_FRAMES);

    for (int f = 0; f < TOTAL_FRAMES; ++f) {
        float t = float(f) / FPS;

        // Global envelopes
        float baseReveal  = 0.36f + 0.64f * smootherstep(0.0f, 1.9f, t);
        float motionFade  = 1.0f - smootherstep(3.65f, 4.95f, t);
        float exactLock   = smootherstep(4.90f, 5.12f, t);

        // Horizon teal glow behind the central ridge rises gently first (0.55s -> 2.35s)
        float horizonGlowAct = smootherstep(0.55f, 2.35f, t);

        // Sweeping diagonal aurora front: unfurls from lower-left (0.05, 0.70) up-right to (0.95, 0.0)
        // Runs from 0.85s -> 3.95s
        float auroraSweep = -0.22f + 1.58f * smootherstep(0.85f, 3.95f, t);

        // Fox warm awakening right as the aurora crowns above the central ridge (x ≈ 0.50)
        float foxLight = smootherstep(1.65f, 3.25f, t);
        float foxPulse = std::sin(clamp01((t - 1.80f) / 1.75f) * 3.1415926f) * motionFade;

        #pragma omp parallel for schedule(static)
        for (int y = 0; y < H; ++y) {
            float yn = float(y) / H;
            float y4 = float(y) * 0.25f;
            // Weight separating upper aurora ribbons from lower horizon glow behind the ridge
            float lowerHorizonW = smootherstep(0.58f, 0.72f, yn);

            for (int x = 0; x < W; ++x) {
                float xn = float(x) / W;
                float x4 = float(x) * 0.25f;
                int idx = y * W + x;

                if (exactLock >= 0.9999f) {
                    outFrame[idx * 3]     = raw[idx * 3];
                    outFrame[idx * 3 + 1] = raw[idx * 3 + 1];
                    outFrame[idx * 3 + 2] = raw[idx * 3 + 2];
                    continue;
                }

                // Unlit twilight stage (dark sky + silhouetted mountain ridge)
                float r = darkR[idx] * baseReveal + 0.025f * (1.0f - baseReveal);
                float g = darkG[idx] * baseReveal + 0.033f * (1.0f - baseReveal);
                float b = darkB[idx] * baseReveal + 0.054f * (1.0f - baseReveal);

                // Aurora ribbons & horizon glow (only above the dark foreground slope yn < 0.86)
                if (yn < 0.86f && foxMask[idx] < 0.5f) {
                    // Diagonal sweep coordinate along the natural slant of the aurora ribbons
                    float diagCoord = xn * 0.78f + (1.0f - yn) * 0.34f - 0.12f;
                    float noiseOff = (fbm(xn * 4.5f - t * 0.22f, yn * 4.5f + t * 0.12f) - 0.5f) * 0.14f;
                    float ribbonAct = smootherstep(diagCoord + noiseOff - 0.26f, diagCoord + noiseOff + 0.16f, auroraSweep);

                    // Blend horizon glow timing smoothly near the ridge
                    float act = ribbonAct * (1.0f - lowerHorizonW) + std::max(ribbonAct, horizonGlowAct * 0.85f) * lowerHorizonW;

                    if (act > 0.001f) {
                        // Gentle, organic northern-lights ribbon drift in open sky ONLY (zero drift near mountains!)
                        float driftGate = (1.0f - smootherstep(0.54f, 0.64f, yn)) * motionFade;
                        float dx = 0.0f, dy = 0.0f;
                        if (driftGate > 0.005f) {
                            float wave1 = std::sin(xn * 9.0f - t * 1.9f + yn * 4.0f);
                            float wave2 = std::cos(xn * 15.0f + t * 1.4f - yn * 6.0f);
                            dx = (wave1 * 6.5f + wave2 * 2.5f) * driftGate * S;
                            dy = (std::sin(xn * 7.5f - t * 1.5f) * 5.0f) * driftGate * S;
                        }

                        // Sample aurora light smoothly with bilinear interpolation so drift is silky-smooth
                        float ar, ag, ab;
                        if (driftGate > 0.005f) {
                            ar = sampleBilinear(aurR, W, H, float(x) + dx, float(y) + dy);
                            ag = sampleBilinear(aurG, W, H, float(x) + dx, float(y) + dy);
                            ab = sampleBilinear(aurB, W, H, float(x) + dx, float(y) + dy);
                        } else {
                            ar = aurR[idx]; ag = aurG[idx]; ab = aurB[idx];
                        }

                        // Subtle vertical aurora curtain shimmer + unfolding crest luminescence
                        float distFront = auroraSweep - (diagCoord + noiseOff);
                        float crest = std::exp(-std::pow((distFront - 0.05f) / 0.16f, 2.0f)) * motionFade * (1.0f - lowerHorizonW * 0.6f);
                        float curtain = 0.5f + 0.5f * std::sin(xn * 22.0f - t * 2.8f + fbm(xn * 6.0f, yn * 4.0f) * 3.0f);
                        float shimmer = 1.0f + ((curtain - 0.45f) * 0.16f + crest * 0.24f) * motionFade;

                        // Exact transition from dark -> dark + aur (reaches 100% src smoothly by t≈4.1s, zero pop at exactLock!)
                        float fullR = darkR[idx] + ar * act;
                        float fullG = darkG[idx] + ag * act;
                        float fullB = darkB[idx] + ab * act;

                        float stageR = fullR * baseReveal + 0.025f * (1.0f - baseReveal);
                        float stageG = fullG * baseReveal + 0.033f * (1.0f - baseReveal);
                        float stageB = fullB * baseReveal + 0.054f * (1.0f - baseReveal);

                        // Let active glowing aurora shine brightly even while baseReveal finishes
                        float glowBreak = clamp01(std::max({0.0f, ag, ab}) * 2.2f * act);
                        r = stageR * (1.0f - glowBreak) + fullR * glowBreak;
                        g = stageG * (1.0f - glowBreak) + fullG * glowBreak;
                        b = stageB * (1.0f - glowBreak) + fullB * glowBreak;

                        // Add pure positive shimmer boost on active aurora ribbons
                        float over = (shimmer - 1.0f) * act * clamp01(std::max(0.0f, ag) * 2.0f);
                        r += over * 0.10f;
                        g += over * 0.42f;
                        b += over * 0.38f;
                    }
                }

                // Staggered starfield appearance
                if (yn < 0.60f) {
                    float sm = starMask[idx];
                    float sg = starGlow[idx];
                    if (sm > 0.005f || sg > 0.005f) {
                        float cellBirth = 0.25f + hash21(std::floor(xn * 22.0f), std::floor(yn * 14.0f)) * 1.25f;
                        float sAct = smootherstep(cellBirth, cellBirth + 0.60f, t);
                        float sTwinkle = std::sin(clamp01((t - cellBirth) / 1.1f) * 3.1415926f) * motionFade;
                        r = r * (1.0f - sm * sAct) + srcR[idx] * (sm * sAct);
                        g = g * (1.0f - sm * sAct) + srcG[idx] * (sm * sAct);
                        b = b * (1.0f - sm * sAct) + srcB[idx] * (sm * sAct);
                        float halo = sg * sTwinkle * 0.40f;
                        r += halo * 0.55f;
                        g += halo * 0.85f;
                        b += halo * 1.00f;
                    }
                }

                // Fox warm awakening on the central snowy ridge
                if (foxMask[idx] > 0.005f) {
                    float fm = foxMask[idx];
                    float silR = 0.072f * baseReveal + 0.025f;
                    float silG = 0.082f * baseReveal + 0.030f;
                    float silB = 0.118f * baseReveal + 0.048f;
                    float warmBoost = 1.0f + 0.12f * foxPulse;
                    float fr = silR * (1.0f - foxLight) + srcR[idx] * warmBoost * foxLight;
                    float fg = silG * (1.0f - foxLight) + srcG[idx] * warmBoost * foxLight;
                    float fb = silB * (1.0f - foxLight) + srcB[idx] * warmBoost * foxLight;
                    r = r * (1.0f - fm) + fr * fm;
                    g = g * (1.0f - fm) + fg * fm;
                    b = b * (1.0f - fm) + fb * fm;
                }

                // Subtle warm aura around the fox as it illuminates
                if (xn > 0.44f && xn < 0.56f && yn > 0.64f && yn < 0.80f && foxPulse > 0.005f) {
                    float fglow = sampleBilinear(foxGlow4, W4, H4, x4, y4) * foxPulse * 0.16f * (1.0f - foxMask[idx]);
                    r += fglow * 0.94f;
                    g += fglow * 0.56f;
                    b += fglow * 0.28f;
                }

                // Pixel-exact lock into source
                if (exactLock > 0.0f) {
                    r = r * (1.0f - exactLock) + srcR[idx] * exactLock;
                    g = g * (1.0f - exactLock) + srcG[idx] * exactLock;
                    b = b * (1.0f - exactLock) + srcB[idx] * exactLock;
                }

                outFrame[idx * 3]     = uint8_t(std::round(clamp01(r) * 255.0f));
                outFrame[idx * 3 + 1] = uint8_t(std::round(clamp01(g) * 255.0f));
                outFrame[idx * 3 + 2] = uint8_t(std::round(clamp01(b) * 255.0f));
            }
        }

        // Delicate 4-point starlight glints
        if (motionFade > 0.02f && t > 0.22f && t < 3.2f) {
            for (const auto &sp : stars) {
                float age = t - sp.birth;
                if (age <= 0.0f || age >= 1.30f) continue;
                float env = std::sin((age / 1.30f) * 3.1415926f);
                env = env * env * motionFade;
                float rayLen = (9.0f + 8.0f * env) * S;
                int rad = int(std::ceil(rayLen));
                int cx = int(sp.x), cy = int(sp.y);
                for (int d = -rad; d <= rad; ++d) {
                    float fall = std::exp(-std::abs(float(d)) / (rayLen * 0.28f)) * env * 0.50f;
                    if (cx + d >= 0 && cx + d < W) {
                        int pidx = (cy * W + (cx + d)) * 3;
                        outFrame[pidx]     = uint8_t(std::min(255.0f, outFrame[pidx]     + fall * 150.0f));
                        outFrame[pidx + 1] = uint8_t(std::min(255.0f, outFrame[pidx + 1] + fall * 225.0f));
                        outFrame[pidx + 2] = uint8_t(std::min(255.0f, outFrame[pidx + 2] + fall * 255.0f));
                    }
                    if (cy + d >= 0 && cy + d < H) {
                        int pidx = ((cy + d) * W + cx) * 3;
                        outFrame[pidx]     = uint8_t(std::min(255.0f, outFrame[pidx]     + fall * 150.0f));
                        outFrame[pidx + 1] = uint8_t(std::min(255.0f, outFrame[pidx + 1] + fall * 225.0f));
                        outFrame[pidx + 2] = uint8_t(std::min(255.0f, outFrame[pidx + 2] + fall * 255.0f));
                    }
                }
            }
        }

        fwrite(outFrame.data(), 1, outFrame.size(), stdout);
    }

    return 0;
}
