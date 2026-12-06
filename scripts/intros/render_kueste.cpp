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
            int add_idx = std::min(x + r + 1, W - 1);
            int sub_idx = std::max(x - r, 0);
            sum += row[add_idx] - row[sub_idx];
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
            int add_y = std::min(y + r + 1, H - 1);
            int sub_y = std::max(y - r, 0);
            sum += src[add_y * W + x] - src[sub_y * W + x];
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

    // 1. Fox mask (orange body + white tail tip + white chest/ear rim highlight)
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

            if (xn > 0.255f && xn < 0.340f && yn > 0.685f && yn < 0.815f) {
                float fox = 0.0f;
                if ((h < 58.0f || h > 340.0f) && s > 0.16f && v > 0.16f) {
                    fox = clamp01((s - 0.16f) * 5.5f);
                }
                if (xn > 0.264f && xn < 0.308f && yn > 0.770f && yn < 0.808f && v > 0.28f && r > 0.28f) {
                    fox = std::max(fox, clamp01((v - 0.28f) * 4.0f));
                }
                foxCore[idx] = fox;
            }

            // Stars in upper sky
            if (yn < 0.48f && x >= starOff && x < W - starOff && y >= starOff && y < H - starOff) {
                int i1 = (y - starOff) * W + x;
                int i2 = (y + starOff) * W + x;
                int i3 = y * W + (x - starOff);
                int i4 = y * W + (x + starOff);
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

    // Include the fox's crisp pale rim-light (chest/ears) by checking pixels within rimRad of foxCore
    // that are distinctly brighter/warmer than the dark background behind the fox
    #pragma omp parallel for schedule(static)
    for (int y = int(H * 0.685f); y < int(H * 0.815f); ++y) {
        for (int x = int(W * 0.255f); x < int(W * 0.340f); ++x) {
            int idx = y * W + x;
            float fc = foxCore[idx];
            if (fc > 0.5f) {
                foxMask[idx] = fc;
                continue;
            }
            float nearFox = 0.0f;
            for (int dy = -rimRad; dy <= rimRad; ++dy) {
                for (int dx = -rimRad; dx <= rimRad; ++dx) {
                    nearFox = std::max(nearFox, foxCore[(y + dy) * W + (x + dx)]);
                }
            }
            if (nearFox > 0.5f) {
                float r = srcR[idx], g = srcG[idx], b = srcB[idx];
                float lum = (r + g + b) / 3.0f;
                // Pale chest/ear rim highlight has higher R & luminance than the slate water/rock
                if (lum > 0.42f && r > 0.38f && g < b + 0.06f) {
                    fc = std::max(fc, smoothstep(0.38f, 0.54f, r));
                }
            }
            foxMask[idx] = fc;
        }
    }

    // 2. Noise-free, ZERO-AMPLIFICATION ramp projection for bioluminescent light separation!
    // Every unlit surface on the Fuchsblau slate-indigo ramp satisfies:
    //   g <= r + 0.036   and   b <= r * 1.24 + 0.135
    // Clamping/projecting G and B directly onto this neutral ramp leaves EVERY unlit pixel
    // untouched and removes cyan light with gain <= 1.0 (zero JPEG/AI chroma-noise amplification,
    // zero dark blotches, zero fuzzy edges on far-coast reflections or near-side waves!).
    std::vector<float> darkR = srcR, darkG = srcG, darkB = srcB;
    std::vector<float> tealStrength(N, 0.0f);
    std::vector<float> brightCrest(N, 0.0f);

    // Precompute smooth white-foam core map (only the blazing white-cyan wave crests in foreground)
    std::vector<float> whiteFoamMap(N, 0.0f);
    #pragma omp parallel for schedule(static)
    for (int y = int(H * 0.65f); y < H; ++y) {
        float yn = float(y) / H;
        float fgGate = smoothstep(0.66f, 0.70f, yn);
        for (int x = 0; x < W; ++x) {
            int idx = y * W + x;
            float r = srcR[idx], g = srcG[idx], b = srcB[idx];
            // White-cyan foam has high G & B (> 0.62) and G noticeably above R
            float wf = smoothstep(0.56f, 0.88f, std::min(g, b)) * smoothstep(0.03f, 0.16f, g - r) * fgGate * (1.0f - foxMask[idx]);
            whiteFoamMap[idx] = wf;
        }
    }
    std::vector<float> tmp(N);
    gaussianBlur(whiteFoamMap, tmp, W, H, std::max(1, int(std::round(2.0f * S))), 2);

    #pragma omp parallel for schedule(static)
    for (int y = 0; y < H; ++y) {
        float yn = float(y) / H;
        for (int x = 0; x < W; ++x) {
            int idx = y * W + x;

            // Stars: replace with local sky ring average
            if (yn < 0.48f && starMask[idx] > 0.01f && x >= ringOff && x < W - ringOff && y >= ringOff) {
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

            float waterGate = smoothstep(0.49f, 0.52f, yn) * (1.0f - foxMask[idx]);
            if (waterGate <= 0.001f) continue;

            float r = srcR[idx], g = srcG[idx], b = srcB[idx];

            // Measure continuous cyan excess above the neutral Fuchsblau slate-indigo ramp
            float g_neutral = 0.76f * r + 0.24f * b;
            float cyanDelta = std::max(0.0f, g - g_neutral - 0.008f);
            float wf = whiteFoamMap[idx];

            // Compute perceptual luminance Y, which stays smooth across painterly turquoise->lavender
            // transitions where the Red channel alone dips!
            float Y = 0.2126f * r + 0.7152f * g + 0.0722f * b;

            // Gently compress only the very brightest neon wave crests (Y > 0.52) so they start
            // as subtle moonlit water ripples before igniting into bright cyan surf
            float Y_unlit = Y;
            if (Y_unlit > 0.42f) {
                float excessY = Y_unlit - 0.42f;
                // Stronger gentle compression on foreground bright foam cores and distant neon ribbons
                float compressAmt = clamp01(wf * 0.85f + smoothstep(0.14f, 0.36f, cyanDelta) * 0.65f);
                Y_unlit = Y_unlit - excessY * 0.62f * compressAmt;
            }

            // Map Y_unlit onto the exact Fuchsblau neutral slate-indigo ramp:
            // On the neutral ramp: g = r + 0.036, b = r * 1.24 + 0.135
            // => Y = 0.2126*r + 0.7152*(r+0.036) + 0.0722*(1.24*r+0.135) = 1.0173*r + 0.0355
            float r_ramp = std::max(0.035f, (Y_unlit - 0.0355f) / 1.0173f);
            float g_ramp = r_ramp + 0.036f;
            float b_ramp = r_ramp * 1.24f + 0.135f;

            // Smoothly blend from original pixel to luminance-matched neutral slate ramp
            // proportional to how cyan the pixel is (0% on non-cyan pixels -> untouched;
            // 100% on cyan reflections & surf -> zero Red-dip speckle, glass-smooth water!)
            float desat = clamp01(smoothstep(0.004f, 0.065f, cyanDelta) + wf) * waterGate;

            darkR[idx] = r * (1.0f - desat) + r_ramp * desat;
            darkG[idx] = g * (1.0f - desat) + g_ramp * desat;
            darkB[idx] = b * (1.0f - desat) + b_ramp * desat;

            tealStrength[idx] = clamp01(cyanDelta * 2.8f + wf);
            brightCrest[idx]  = smoothstep(0.32f, 0.78f, tealStrength[idx]);
        }
    }

    // Precompute star halo glow & fox aura
    std::vector<float> starGlow = starMask;
    gaussianBlur(starGlow, tmp, W, H, std::max(3, int(std::round(6.0f * S))), 2);

    int W4 = W / 4, H4 = H / 4;
    std::vector<float> foxGlow4(W4 * H4), tmp4(W4 * H4);
    downsample4(foxMask, foxGlow4, W, H);
    gaussianBlur(foxGlow4, tmp4, W4, H4, std::max(6, int(std::round(12.0f * S))), 3);

    std::vector<float> bloomWide4(W4 * H4);
    std::vector<float> bloomSource(N);
    std::vector<uint8_t> outFrame(N * 3);

    // Detect star centers for delicate 4-point starlight glints
    struct StarPoint { float x, y, phase, birth; };
    std::vector<StarPoint> stars;
    const int sStep = std::max(4, int(std::round(8.0f * S)));
    const int sPad  = sStep * 2;
    for (int y = sPad; y < int(H * 0.46f); y += sStep) {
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
                    stars.push_back({float(bx), float(by), h * 6.28318f, 0.35f + h * 1.35f});
                }
            }
        }
    }
    fprintf(stderr, "Kueste (%dx%d@%dfps): detected %zu stars, rendering %d frames...\n", W, H, FPS, stars.size(), TOTAL_FRAMES);

    // Subtle drifting bioluminescent sparkle motes inside the foreground surf core
    struct Mote { float x, y, phase, speed, size; };
    std::vector<Mote> motes;
    for (int i = 0; i < 140; ++i) {
        float h1 = hash21(float(i) * 1.37f, 7.13f);
        float h2 = hash21(float(i) * 2.91f, 19.41f);
        float h3 = hash21(float(i) * 4.17f, 3.77f);
        int mx = int(h1 * (W - 20)) + 10;
        int my = int((0.68f + h2 * 0.30f) * H);
        if (brightCrest[my * W + mx] > 0.45f) {
            motes.push_back({float(mx), float(my), h3 * 6.28318f, 0.8f + h3 * 1.4f, (2.2f + h2 * 3.0f) * S});
        }
    }

    for (int f = 0; f < TOTAL_FRAMES; ++f) {
        float t = float(f) / FPS;

        // Global envelopes
        float baseReveal    = 0.34f + 0.66f * smootherstep(0.0f, 2.1f, t);
        float horizonReveal = 0.26f + 0.74f * smootherstep(0.12f, 2.3f, t);
        float motionFade    = 1.0f - smootherstep(3.55f, 4.95f, t);
        float exactLock     = smootherstep(4.90f, 5.12f, t);

        // Distant island glow wave (sweeps softly across islands from 0.70s -> 2.55s)
        float bgWavePos = -0.15f + 1.45f * smootherstep(0.70f, 2.55f, t);

        // Foreground bioluminescent shoreline surge (sweeps left -> right from 0.95s -> 3.80s)
        float fgWavePos = -0.18f + 1.50f * smootherstep(0.95f, 3.80f, t);

        // Fox warm awakening as the coastal wave reaches the fox rock (x ≈ 0.30)
        float foxLight = smootherstep(1.60f, 3.20f, t);
        float foxPulse = std::sin(clamp01((t - 1.75f) / 1.8f) * 3.1415926f) * motionFade;

        // Compute dynamic bloom source (ONLY from active bright surf crests, keeping reflections crisp!)
        #pragma omp parallel for schedule(static)
        for (int y = 0; y < H; ++y) {
            float yn = float(y) / H;
            for (int x = 0; x < W; ++x) {
                int idx = y * W + x;
                float bc = brightCrest[idx];
                if (bc <= 0.005f || motionFade <= 0.002f) {
                    bloomSource[idx] = 0.0f;
                    continue;
                }
                float xn = float(x) / W;
                float val = 0.0f;
                if (yn < 0.67f) {
                    float localDelay = xn * 0.75f + 0.05f * std::sin(xn * 10.0f);
                    float act = smootherstep(localDelay - 0.20f, localDelay + 0.14f, bgWavePos);
                    float crest = std::exp(-std::pow((bgWavePos - localDelay - 0.04f) / 0.14f, 2.0f));
                    val = bc * act * (0.35f + 0.65f * crest);
                } else {
                    float shoreCurve = xn * 0.92f + (yn - 0.75f) * 0.22f;
                    float noiseOff = (fbm(xn * 6.0f - t * 0.3f, yn * 6.0f) - 0.5f) * 0.06f;
                    float act = smootherstep(shoreCurve + noiseOff - 0.18f, shoreCurve + noiseOff + 0.12f, fgWavePos);
                    float distToFront = fgWavePos - (shoreCurve + noiseOff);
                    float crest = std::exp(-std::pow((distToFront - 0.04f) / 0.12f, 2.0f));
                    val = bc * act * (0.30f + 0.90f * crest);
                }
                bloomSource[idx] = val;
            }
        }

        // Wide, soft ambient teal atmosphere bloom only (no muddy tight blur!)
        downsample4(bloomSource, bloomWide4, W, H);
        gaussianBlur(bloomWide4, tmp4, W4, H4, std::max(10, int(std::round(20.0f * S))), 3);

        // Composite final frame
        #pragma omp parallel for schedule(static)
        for (int y = 0; y < H; ++y) {
            float yn = float(y) / H;
            float y4 = float(y) * 0.25f;
            float horizonWeight = std::exp(-std::pow((yn - 0.54f) / 0.15f, 2.0f));
            float stageFade = baseReveal * (1.0f - horizonWeight) + horizonReveal * horizonWeight;
            float fgBlend = smootherstep(0.64f, 0.68f, yn);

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

                // Smoothly revealed unlit twilight stage
                float r = darkR[idx] * stageFade + 0.030f * (1.0f - stageFade);
                float g = darkG[idx] * stageFade + 0.040f * (1.0f - stageFade);
                float b = darkB[idx] * stageFade + 0.068f * (1.0f - stageFade);

                // Exact luminance-preserving bioluminescence transition:
                //   color = dark + act * (src - dark) + (shimmer - 1) * positive_cyan_glow
                // Zero luminance dip, zero speckle, exact interpolation into src!
                float lr = srcR[idx] - darkR[idx];
                float lg = srcG[idx] - darkG[idx];
                float lb = srcB[idx] - darkB[idx];

                if (yn > 0.49f && (std::abs(lr) > 0.001f || std::abs(lg) > 0.001f || std::abs(lb) > 0.001f)) {
                    // Distant island activation
                    float bgDelay = xn * 0.75f + 0.05f * std::sin(xn * 10.0f);
                    float bgAct = smootherstep(bgDelay - 0.20f, bgDelay + 0.14f, bgWavePos);
                    float bgShimmer = 1.0f + 0.10f * std::sin(t * 3.8f - xn * 12.0f) * motionFade;

                    // Foreground coast activation
                    float shoreCurve = xn * 0.92f + (yn - 0.75f) * 0.22f;
                    float noiseOff = (fbm(xn * 6.0f - t * 0.30f, yn * 6.0f) - 0.5f) * 0.06f;
                    float fgAct = smootherstep(shoreCurve + noiseOff - 0.18f, shoreCurve + noiseOff + 0.12f, fgWavePos);
                    float distToFront = fgWavePos - (shoreCurve + noiseOff);
                    float crest = std::exp(-std::pow((distToFront - 0.04f) / 0.11f, 2.0f)) * motionFade;
                    float ripple = 0.5f + 0.5f * std::sin(xn * 30.0f - t * 4.8f + fbm(xn * 10.0f, yn * 10.0f) * 3.2f);
                    float coreWeight = brightCrest[idx];
                    float fgShimmer = 1.0f + (0.14f * (ripple - 0.4f) * (0.35f + 0.65f * coreWeight) + 0.26f * crest * (0.4f + 0.6f * coreWeight)) * motionFade;

                    float act = bgAct * (1.0f - fgBlend) + fgAct * fgBlend;
                    float shimmer = bgShimmer * (1.0f - fgBlend) + fgShimmer * fgBlend;

                    // Stage-scaled blend from unlit dark water to lit original pixel
                    float litR = (darkR[idx] + lr * act) * stageFade + 0.030f * (1.0f - stageFade);
                    float litG = (darkG[idx] + lg * act) * stageFade + 0.040f * (1.0f - stageFade);
                    float litB = (darkB[idx] + lb * act) * stageFade + 0.068f * (1.0f - stageFade);
                    // Only let the ignited bioluminescence break brightly through stageFade
                    float glowBreak = clamp01(act * tealStrength[idx]);
                    r = litR * (1.0f - glowBreak) + (darkR[idx] + lr * act) * glowBreak;
                    g = litG * (1.0f - glowBreak) + (darkG[idx] + lg * act) * glowBreak;
                    b = litB * (1.0f - glowBreak) + (darkB[idx] + lb * act) * glowBreak;

                    // Add gentle wave-crest shimmer overdrive purely on luminous cyan energy
                    float over = (shimmer - 1.0f) * act * coreWeight;
                    r += over * 0.12f;
                    g += over * 0.48f;
                    b += over * 0.46f;
                }

                // Subtle wide ambient teal glow spilling onto wet rocks & surrounding water during surge
                if (yn > 0.46f && motionFade > 0.002f) {
                    float bw = sampleBilinear(bloomWide4, W4, H4, x4, y4);
                    float nonFox = 1.0f - foxMask[idx] * 0.90f;
                    float glowAmt = bw * 0.34f * motionFade * nonFox;
                    r += glowAmt * 0.08f;
                    g += glowAmt * 0.78f;
                    b += glowAmt * 0.74f;
                }

                // Stars staggered appearance + delicate halo
                if (yn < 0.49f) {
                    float sm = starMask[idx];
                    float sg = starGlow[idx];
                    if (sm > 0.005f || sg > 0.005f) {
                        float cellBirth = 0.35f + hash21(std::floor(xn * 22.0f), std::floor(yn * 12.0f)) * 1.35f;
                        float sAct = smootherstep(cellBirth, cellBirth + 0.65f, t);
                        float sTwinkle = std::sin(clamp01((t - cellBirth) / 1.1f) * 3.1415926f) * motionFade;
                        r = r * (1.0f - sm * sAct) + srcR[idx] * (sm * sAct);
                        g = g * (1.0f - sm * sAct) + srcG[idx] * (sm * sAct);
                        b = b * (1.0f - sm * sAct) + srcB[idx] * (sm * sAct);
                        float halo = sg * sTwinkle * 0.42f;
                        r += halo * 0.55f;
                        g += halo * 0.85f;
                        b += halo * 1.00f;
                    }
                }

                // Fox warm awakening from crisp dark silhouette to rich Fuchs orange
                if (foxMask[idx] > 0.005f) {
                    float fm = foxMask[idx];
                    float silR = 0.082f * baseReveal + 0.028f;
                    float silG = 0.092f * baseReveal + 0.034f;
                    float silB = 0.132f * baseReveal + 0.052f;
                    float warmBoost = 1.0f + 0.10f * foxPulse;
                    float fr = silR * (1.0f - foxLight) + srcR[idx] * warmBoost * foxLight;
                    float fg = silG * (1.0f - foxLight) + srcG[idx] * warmBoost * foxLight;
                    float fb = silB * (1.0f - foxLight) + srcB[idx] * warmBoost * foxLight;
                    r = r * (1.0f - fm) + fr * fm;
                    g = g * (1.0f - fm) + fg * fm;
                    b = b * (1.0f - fm) + fb * fm;
                }

                // Subtle warm ember aura around the fox as it illuminates
                if (xn > 0.22f && xn < 0.38f && yn > 0.64f && yn < 0.85f && foxPulse > 0.005f) {
                    float fglow = sampleBilinear(foxGlow4, W4, H4, x4, y4) * foxPulse * 0.16f * (1.0f - foxMask[idx]);
                    r += fglow * 0.94f;
                    g += fglow * 0.56f;
                    b += fglow * 0.28f;
                }

                // Pixel-exact lock into source at end of clip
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

        // Delicate 4-point starlight glints during star ignition
        if (motionFade > 0.02f && t > 0.30f && t < 3.4f) {
            for (const auto &sp : stars) {
                float age = t - sp.birth;
                if (age <= 0.0f || age >= 1.35f) continue;
                float env = std::sin((age / 1.35f) * 3.1415926f);
                env = env * env * motionFade;
                float rayLen = (10.0f + 9.0f * env) * S;
                int rad = int(std::ceil(rayLen));
                int cx = int(sp.x), cy = int(sp.y);
                for (int d = -rad; d <= rad; ++d) {
                    float fall = std::exp(-std::abs(float(d)) / (rayLen * 0.28f)) * env * 0.55f;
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

        // Subtle drifting bioluminescent glints/sparkles inside the active surf crest
        if (motionFade > 0.02f && t > 1.0f && t < 4.8f) {
            for (const auto &m : motes) {
                float mx = m.x + std::sin(t * m.speed + m.phase) * (7.0f * S);
                float my = m.y + std::cos(t * m.speed * 0.7f + m.phase) * (2.0f * S);
                float xn = mx / W, yn = my / H;
                float shoreCurve = xn * 0.92f + (yn - 0.75f) * 0.22f;
                float dist = fgWavePos - shoreCurve;
                if (dist < -0.05f || dist > 0.50f) continue;
                float env = std::exp(-std::pow((dist - 0.10f) / 0.15f, 2.0f)) * motionFade;
                float pulse = 0.5f + 0.5f * std::sin(t * 7.5f + m.phase * 3.0f);
                float alpha = env * pulse * 0.65f;
                if (alpha < 0.03f) continue;

                int rad = int(std::ceil(m.size));
                int cx = int(mx), cy = int(my);
                for (int dy = -rad; dy <= rad; ++dy) {
                    int py = cy + dy;
                    if (py < 0 || py >= H) continue;
                    for (int dx = -rad; dx <= rad; ++dx) {
                        int px = cx + dx;
                        if (px < 0 || px >= W) continue;
                        float d2 = (dx * dx + dy * dy) / (m.size * m.size);
                        if (d2 >= 1.0f) continue;
                        float w = std::exp(-d2 * 3.5f) * alpha;
                        int pidx = (py * W + px) * 3;
                        outFrame[pidx]     = uint8_t(std::min(255.0f, outFrame[pidx]     + w * 130.0f));
                        outFrame[pidx + 1] = uint8_t(std::min(255.0f, outFrame[pidx + 1] + w * 245.0f));
                        outFrame[pidx + 2] = uint8_t(std::min(255.0f, outFrame[pidx + 2] + w * 235.0f));
                    }
                }
            }
        }

        fwrite(outFrame.data(), 1, outFrame.size(), stdout);
    }

    return 0;
}
