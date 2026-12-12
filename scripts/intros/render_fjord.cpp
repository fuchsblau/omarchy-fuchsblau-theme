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

    // Exact measured lighthouse lantern center
    const float LH_X = 0.5734f;
    const float LH_Y = 0.4972f;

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

    // 1. Fox mask (x in [0.265..0.330], y in [0.700..0.812]) + upper-sky stars
    std::vector<float> foxCore(N, 0.0f);
    std::vector<float> foxMask(N, 0.0f);
    std::vector<float> starMask(N, 0.0f);

    const int starOff = std::max(6, int(std::round(10.0f * S)));
    const int ringOff = std::max(8, int(std::round(12.0f * S)));
    const int rimRad  = std::max(3, int(std::round(5.0f * S)));

    #pragma omp parallel for schedule(static)
    for (int y = 0; y < H; ++y) {
        float yn = float(y) / H;
        for (int x = 0; x < W; ++x) {
            float xn = float(x) / W;
            int idx = y * W + x;
            float r = srcR[idx], g = srcG[idx], b = srcB[idx];
            float h, s, v;
            rgb2hsv(r, g, b, h, s, v);

            if (xn > 0.265f && xn < 0.330f && yn > 0.700f && yn < 0.812f) {
                float fox = 0.0f;
                if ((h < 58.0f || h > 340.0f) && s > 0.16f && v > 0.15f) {
                    fox = clamp01((s - 0.16f) * 5.5f);
                }
                // white tail tip
                if (xn > 0.270f && xn < 0.295f && yn > 0.775f && yn < 0.805f && v > 0.35f && r > 0.35f) {
                    fox = std::max(fox, clamp01((v - 0.35f) * 4.0f));
                }
                foxCore[idx] = fox;
            }

            // Stars in dark upper sky (yn < 0.44, well clear of lighthouse halo)
            if (yn < 0.44f && x >= starOff && x < W - starOff && y >= starOff && y < H - starOff) {
                int i1 = (y - starOff) * W + x, i2 = (y + starOff) * W + x;
                int i3 = y * W + (x - starOff), i4 = y * W + (x + starOff);
                float bg = 0.25f * (
                    (srcR[i1] + srcG[i1] + srcB[i1]) +
                    (srcR[i2] + srcG[i2] + srcB[i2]) +
                    (srcR[i3] + srcG[i3] + srcB[i3]) +
                    (srcR[i4] + srcG[i4] + srcB[i4])
                ) / 3.0f;
                float cur = (r + g + b) / 3.0f;
                if (cur - bg > 0.045f) {
                    starMask[idx] = clamp01((cur - bg - 0.04f) * 10.0f);
                }
            }
        }
    }

    // Catch crisp pale chest/ear rim highlight on fox
    #pragma omp parallel for schedule(static)
    for (int y = int(H * 0.700f); y < int(H * 0.812f); ++y) {
        for (int x = int(W * 0.265f); x < int(W * 0.330f); ++x) {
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
                float lum = (r + g + b) / 3.0f;
                if (lum > 0.40f && r > 0.36f && g < b + 0.06f) {
                    fc = std::max(fc, smoothstep(0.36f, 0.52f, r));
                }
            }
            foxMask[idx] = fc;
        }
    }

    // 2. Luminance-preserving neutral ramp projection for BOTH the lighthouse halo AND the fjord water reflection!
    // Keeps soft outer halos and water reflection edges 100% glass-smooth with zero noise/speckle.
    std::vector<float> darkR = srcR, darkG = srcG, darkB = srcB;
    std::vector<float> lightR(N, 0.0f), lightG(N, 0.0f), lightB(N, 0.0f);
    std::vector<float> tealStrength(N, 0.0f);

    // Smooth reference sky brightness around lighthouse row (sampled cleanly at x=0.42..0.48, left of lighthouse)
    std::vector<float> skyRefY(H, 0.35f);
    for (int y = int(H * 0.36f); y < int(H * 0.60f); ++y) {
        double sy = 0; int cnt = 0;
        for (int x = int(W * 0.40f); x < int(W * 0.48f); x += 2) {
            int idx = y * W + x;
            sy += 0.2126f * srcR[idx] + 0.7152f * srcG[idx] + 0.0722f * srcB[idx];
            cnt++;
        }
        skyRefY[y] = (cnt > 0) ? float(sy / cnt) : 0.35f;
    }

    // Sample clean calm fjord water directly to the left (xL) and right (xR) of the vertical reflection column
    // so horizontal water bands continue seamlessly behind the reflection when unlit (zero muddy core/outline!).
    const int reflHalfW = int(std::round(0.068f * W));
    const int lhPx = int(std::round(LH_X * W));
    const int xLeft  = std::max(0, lhPx - reflHalfW);
    const int xRight = std::min(W - 1, lhPx + reflHalfW);

    std::vector<float> calmR(H, 0.30f), calmG(H, 0.34f), calmB(H, 0.50f);
    std::vector<float> calmRL(H, 0.30f), calmGL(H, 0.34f), calmBL(H, 0.50f);
    std::vector<float> calmRR(H, 0.30f), calmGR(H, 0.34f), calmBR(H, 0.50f);
    for (int y = int(H * 0.55f); y < H; ++y) {
        // Average a small 16px horizontal strip just outside left and right edges of the reflection glow
        int span = std::max(8, int(std::round(16.0f * S)));
        double lR = 0, lG = 0, lB = 0, rR = 0, rG = 0, rB = 0;
        int cnt = 0;
        for (int dx = 0; dx < span; ++dx) {
            int iL = y * W + std::max(0, xLeft - dx);
            int iR = y * W + std::min(W - 1, xRight + dx);
            lR += srcR[iL]; lG += srcG[iL]; lB += srcB[iL];
            rR += srcR[iR]; rG += srcG[iR]; rB += srcB[iR];
            cnt++;
        }
        calmRL[y] = float(lR / cnt); calmGL[y] = float(lG / cnt); calmBL[y] = float(lB / cnt);
        calmRR[y] = float(rR / cnt); calmGR[y] = float(rG / cnt); calmBR[y] = float(rB / cnt);
        // Guard against the small foreground rock to the left of the column around y≈0.80
        float lLum = calmRL[y] + calmGL[y] + calmBL[y];
        float rLum = calmRR[y] + calmGR[y] + calmBR[y];
        if (y > int(H * 0.75f) && lLum < rLum * 0.82f) {
            calmRL[y] = calmRR[y]; calmGL[y] = calmGR[y]; calmBL[y] = calmBR[y];
        }
        calmR[y] = 0.5f * (calmRL[y] + calmRR[y]);
        calmG[y] = 0.5f * (calmGL[y] + calmGR[y]);
        calmB[y] = 0.5f * (calmBL[y] + calmBR[y]);
    }

    #pragma omp parallel for schedule(static)
    for (int y = 0; y < H; ++y) {
        float yn = float(y) / H;
        for (int x = 0; x < W; ++x) {
            float xn = float(x) / W;
            int idx = y * W + x;

            // Stars: replace in dark base with local sky ring average
            if (yn < 0.44f && starMask[idx] > 0.01f && x >= ringOff && x < W - ringOff && y >= ringOff) {
                float m = starMask[idx];
                int i1 = (y - ringOff) * W + x, i2 = (y + ringOff) * W + x;
                int i3 = y * W + (x - ringOff), i4 = y * W + (x + ringOff);
                float ar = 0.25f * (srcR[i1] + srcR[i2] + srcR[i3] + srcR[i4]);
                float ag = 0.25f * (srcG[i1] + srcG[i2] + srcG[i3] + srcG[i4]);
                float ab = 0.25f * (srcB[i1] + srcB[i2] + srcB[i3] + srcB[i4]);
                darkR[idx] = darkR[idx] * (1.0f - m) + ar * m;
                darkG[idx] = darkG[idx] * (1.0f - m) + ag * m;
                darkB[idx] = darkB[idx] * (1.0f - m) + ab * m;
                continue;
            }

            if (foxMask[idx] > 0.05f) continue;

            float r = srcR[idx], g = srcG[idx], b = srcB[idx];
            float g_neutral = 0.76f * r + 0.24f * b;
            float cyanDelta = std::max(0.0f, g - g_neutral - 0.008f);

            // Spatial gates for (A) lighthouse lantern & halo, and (B) vertical water reflection column
            float aspectX = (xn - LH_X) * (float(W) / H);
            float aspectY = (yn - LH_Y);
            float distLH = std::hypot(aspectX, aspectY);
            float lhGate = (1.0f - smoothstep(0.08f, 0.22f, distLH)) * (1.0f - smoothstep(0.555f, 0.580f, yn));
            float reflGate = smoothstep(0.555f, 0.580f, yn) * (1.0f - smoothstep(0.042f, 0.072f, std::abs(xn - LH_X))) * (1.0f - smoothstep(0.89f, 0.94f, yn));

            float activeGate = std::max(lhGate, reflGate);
            if (activeGate <= 0.001f) continue;

            // Detect ONLY the tiny lantern glass panes (distLH < 0.009) — never the open sky around the tower!
            float bulbCore = (1.0f - smoothstep(0.004f, 0.010f, distLH)) * smoothstep(0.50f, 0.80f, g);

            float Y = 0.2126f * r + 0.7152f * g + 0.0722f * b;

            if (lhGate >= reflGate) {
                // Lighthouse sky halo: smoothly clamp bright glow down to exact surrounding twilight sky refY
                float Y_unlit = Y;
                float refY = skyRefY[y];
                if (Y_unlit > refY) {
                    float brightAboveSky = smoothstep(0.005f, 0.08f, Y_unlit - refY);
                    float pull = clamp01(std::max(smoothstep(0.01f, 0.14f, cyanDelta), brightAboveSky) + bulbCore) * lhGate;
                    float targetY = refY * (1.0f - bulbCore) + 0.18f * bulbCore;
                    Y_unlit = Y_unlit * (1.0f - pull) + targetY * pull;
                }
                float r_ramp = std::max(0.04f, (Y_unlit - 0.0355f) / 1.0173f);
                float g_ramp = r_ramp + 0.036f;
                float b_ramp = r_ramp * 1.24f + 0.135f;
                float haloAboveSky = smoothstep(0.005f, 0.08f, Y - refY) * lhGate;
                float desat = clamp01(smoothstep(0.004f, 0.055f, cyanDelta) + bulbCore + haloAboveSky) * lhGate;
                darkR[idx] = r * (1.0f - desat) + r_ramp * desat;
                darkG[idx] = g * (1.0f - desat) + g_ramp * desat;
                darkB[idx] = b * (1.0f - desat) + b_ramp * desat;
            } else {
                // Water reflection column: interpolate calm fjord water horizontally across the column.
                // Replace BOTH the cyan core AND its soft pale outer glow smoothly with calm water
                // (never touching dark tower silhouette or dark water bands where Y < calmY && cyanDelta == 0!).
                float u = clamp01(float(x - xLeft) / std::max(1, xRight - xLeft));
                float cR = calmRL[y] * (1.0f - u) + calmRR[y] * u;
                float cG = calmGL[y] * (1.0f - u) + calmGR[y] * u;
                float cB = calmBL[y] * (1.0f - u) + calmBR[y] * u;
                float calmY = 0.2126f * cR + 0.7152f * cG + 0.0722f * cB;

                // Continuous, smooth blend driven by ANY glow (either cyan hue OR brightness above calm water)
                float brightExcess = std::max(0.0f, Y - calmY);
                float glowSignal = std::max(smoothstep(0.003f, 0.040f, cyanDelta),
                                            smoothstep(0.006f, 0.055f, brightExcess));
                // Also smoothly catch soft lavender glow around dark wedges where B exceeds calmB
                float blueExcess = std::max(0.0f, b - cB - 0.012f);
                glowSignal = std::max(glowSignal, smoothstep(0.004f, 0.045f, blueExcess));

                float blend = clamp01(glowSignal) * reflGate;
                darkR[idx] = r * (1.0f - blend) + cR * blend;
                darkG[idx] = g * (1.0f - blend) + cG * blend;
                darkB[idx] = b * (1.0f - blend) + cB * blend;
            }

            lightR[idx] = srcR[idx] - darkR[idx];
            lightG[idx] = srcG[idx] - darkG[idx];
            lightB[idx] = srcB[idx] - darkB[idx];
            tealStrength[idx] = clamp01(cyanDelta * 2.8f + bulbCore);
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

    // Detect star centers
    struct StarPoint { float x, y, phase, birth; };
    std::vector<StarPoint> stars;
    const int sStep = std::max(4, int(std::round(8.0f * S)));
    const int sPad  = sStep * 2;
    for (int y = sPad; y < int(H * 0.43f); y += sStep) {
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
                    stars.push_back({float(bx), float(by), h * 6.28318f, 0.25f + h * 1.20f});
                }
            }
        }
    }
    fprintf(stderr, "Fjord (%dx%d@%dfps): detected %zu stars, rendering %d frames...\n", W, H, FPS, stars.size(), TOTAL_FRAMES);

    for (int f = 0; f < TOTAL_FRAMES; ++f) {
        float t = float(f) / FPS;

        // Global envelopes
        float baseReveal  = 0.34f + 0.66f * smootherstep(0.0f, 1.95f, t);
        float motionFade  = 1.0f - smootherstep(3.65f, 4.95f, t);
        float exactLock   = smootherstep(4.90f, 5.12f, t);

        // Lighthouse ignition: radial expansion from lantern center (0.90s -> 2.45s)
        float lhRadius = -0.02f + 0.30f * smootherstep(0.90f, 2.50f, t);
        // Brief warm-up beacon pulse that peaks around t = 1.75s and settles cleanly
        float beaconPulse = std::exp(-std::pow((t - 1.75f) / 0.65f, 2.0f)) * motionFade;

        // Vertical water reflection cascades downward from shoreline (y=0.56) -> foreground (y=0.96)
        float reflFrontY = 0.54f + 0.50f * smootherstep(1.20f, 3.60f, t);

        // Fox warm awakening as the reflection reaches across the fjord (1.70s -> 3.30s)
        float foxLight = smootherstep(1.70f, 3.30f, t);
        float foxPulse = std::sin(clamp01((t - 1.85f) / 1.75f) * 3.1415926f) * motionFade;

        #pragma omp parallel for schedule(static)
        for (int y = 0; y < H; ++y) {
            float yn = float(y) / H;
            float y4 = float(y) * 0.25f;
            float isWater = smoothstep(0.555f, 0.580f, yn);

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

                // Unlit twilight fjord stage
                float r = darkR[idx] * baseReveal + 0.026f * (1.0f - baseReveal);
                float g = darkG[idx] * baseReveal + 0.035f * (1.0f - baseReveal);
                float b = darkB[idx] * baseReveal + 0.058f * (1.0f - baseReveal);

                float aspectX = (xn - LH_X) * (float(W) / H);
                float aspectY = (yn - LH_Y);
                float distLH = std::hypot(aspectX, aspectY);

                // Lighthouse halo + water reflection light
                if (yn > 0.34f && foxMask[idx] < 0.5f && std::abs(xn - LH_X) < 0.16f) {
                    // Activation for lighthouse halo (radially expanding from lantern)
                    float lhAct = smootherstep(distLH - 0.04f, distLH + 0.04f, lhRadius);
                    // Activation for vertical water reflection (cascading downward from shoreline)
                    float reflAct = smootherstep(yn - 0.09f, yn + 0.05f, reflFrontY);
                    float act = lhAct * (1.0f - isWater) + reflAct * isWater;

                    if (act > 0.001f) {
                        // Keep lightRGB pixel-aligned with darkRGB (zero lateral shear -> zero muddy double-edges!)
                        float lr = lightR[idx], lg = lightG[idx], lb = lightB[idx];

                        if (std::abs(lr) > 0.001f || std::abs(lg) > 0.001f || std::abs(lb) > 0.001f) {
                            // Subtle vertical-traveling ripple modulation on the reflection cascade
                            float ripMod = 1.0f;
                            if (isWater > 0.1f && motionFade > 0.005f) {
                                float wave = std::sin(yn * 65.0f - t * 5.2f) * 0.12f
                                           + std::cos(yn * 32.0f + t * 3.1f) * 0.06f;
                                ripMod = 1.0f + wave * motionFade * isWater;
                            }
                            float effAct = clamp01(act * ripMod);

                            float fullR = darkR[idx] + lr * effAct;
                            float fullG = darkG[idx] + lg * effAct;
                            float fullB = darkB[idx] + lb * effAct;

                            float stageR = fullR * baseReveal + 0.026f * (1.0f - baseReveal);
                            float stageG = fullG * baseReveal + 0.035f * (1.0f - baseReveal);
                            float stageB = fullB * baseReveal + 0.058f * (1.0f - baseReveal);

                            float glowBreak = clamp01(effAct * tealStrength[idx]);
                            r = stageR * (1.0f - glowBreak) + fullR * glowBreak;
                            g = stageG * (1.0f - glowBreak) + fullG * glowBreak;
                            b = stageB * (1.0f - glowBreak) + fullB * glowBreak;

                            // Delicate luminous shimmer crest as the reflection cascades downward
                            if (isWater > 0.1f && motionFade > 0.005f) {
                                float wShim = (0.5f + 0.5f * std::sin(yn * 55.0f - t * 5.0f)) * motionFade * effAct * tealStrength[idx] * isWater;
                                float frontCrest = std::exp(-std::pow((reflFrontY - yn - 0.02f) / 0.07f, 2.0f)) * motionFade * tealStrength[idx] * isWater;
                                float boost = (wShim * 0.10f + frontCrest * 0.18f);
                                r += boost * 0.12f;
                                g += boost * 0.48f;
                                b += boost * 0.45f;
                            }
                        }
                    }
                }

                // Delicate radial + horizontal anamorphic beacon flare as the lighthouse ignites (eases to 0!)
                if (beaconPulse > 0.003f && distLH < 0.42f && yn < 0.62f) {
                    float radFlare = std::exp(-distLH * 13.5f) * 0.42f;
                    // Subtle horizontal light sweep across the lantern horizon
                    float horizSweep = std::exp(-std::abs(aspectY) * 58.0f) * std::exp(-std::abs(aspectX) * 5.5f) * 0.22f;
                    float flare = (radFlare + horizSweep) * beaconPulse * (1.0f - smoothstep(0.56f, 0.60f, yn));
                    r += flare * 0.18f;
                    g += flare * 0.88f;
                    b += flare * 0.84f;
                }

                // Staggered starfield appearance
                if (yn < 0.44f) {
                    float sm = starMask[idx];
                    float sg = starGlow[idx];
                    if (sm > 0.005f || sg > 0.005f) {
                        float cellBirth = 0.25f + hash21(std::floor(xn * 22.0f), std::floor(yn * 12.0f)) * 1.20f;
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

                // Fox warm awakening on the foreground rock
                if (foxMask[idx] > 0.005f) {
                    float fm = foxMask[idx];
                    float silR = 0.080f * baseReveal + 0.026f;
                    float silG = 0.090f * baseReveal + 0.032f;
                    float silB = 0.128f * baseReveal + 0.050f;
                    float warmBoost = 1.0f + 0.12f * foxPulse;
                    float fr = silR * (1.0f - foxLight) + srcR[idx] * warmBoost * foxLight;
                    float fg = silG * (1.0f - foxLight) + srcG[idx] * warmBoost * foxLight;
                    float fb = silB * (1.0f - foxLight) + srcB[idx] * warmBoost * foxLight;
                    r = r * (1.0f - fm) + fr * fm;
                    g = g * (1.0f - fm) + fg * fm;
                    b = b * (1.0f - fm) + fb * fm;
                }

                // Subtle warm aura around the fox
                if (xn > 0.23f && xn < 0.37f && yn > 0.66f && yn < 0.85f && foxPulse > 0.005f) {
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
