// Native tests for the pure logic in src/core.h. Build and run: sh tests/run.sh
#include "../src/core.h"
#include <cstdio>
#include <cstdlib>
#include <string>

static int g_fail = 0, g_n = 0;
#define CHECK(cond) do { g_n++; if (!(cond)) { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)
static bool Near(float a, float b, float e = 1e-5f) { return fabsf(a - b) <= e; }

static void TestKernels() {
    for (int kind : {K_CATMULL, K_BALANCED, K_SMOOTH}) {
        for (float t = 0; t < 1.0f; t += 0.0625f) {
            float w[4];
            KernelWeights(t, kind, w);
            CHECK(Near(w[0] + w[1] + w[2] + w[3], 1.0f));
        }
    }
    float w[4];
    KernelWeights(0.0f, K_CATMULL, w);  // exactly on a sample: identity
    CHECK(Near(w[0], 0) && Near(w[1], 1) && Near(w[2], 0) && Near(w[3], 0));
    KernelWeights(0.5f, K_CATMULL, w);  // Catmull-Rom half-way: (-1, 9, 9, -1) / 16
    CHECK(Near(w[0], -1 / 16.0f) && Near(w[1], 9 / 16.0f) && Near(w[2], 9 / 16.0f) && Near(w[3], -1 / 16.0f));
    KernelWeights(0.5f, K_SMOOTH, w);  // symmetric about the half-way point
    CHECK(Near(w[0], w[3]) && Near(w[1], w[2]));
    int base;
    ChannelTaps(0.0f, K_CATMULL, base, w);
    CHECK(base == -1 && Near(w[1], 1));
    ChannelTaps(-1.5f, K_CATMULL, base, w);  // floor(-1.5) = -2, taps start at -3
    CHECK(base == -3);
    ChannelTaps(5.0f, K_CATMULL, base, w);   // clamped to +2
    CHECK(base == 1 && Near(w[1], 1));
    ChannelTaps(-9.0f, K_CATMULL, base, w);  // clamped to -2
    CHECK(base == -3 && Near(w[1], 1));
}

static void TestVersions() {
    CHECK(IsNewerVersion("v1.2.0", "1.1.9"));
    CHECK(IsNewerVersion("1.10", "1.9"));
    CHECK(!IsNewerVersion("v1.2", "1.2.0"));      // equal after padding
    CHECK(!IsNewerVersion("1.1.0", "1.2.0"));
    CHECK(!IsNewerVersion("garbage", "1.0.0"));
    CHECK(!IsNewerVersion("1.0.1", "garbage"));
    CHECK(IsNewerVersion("1.0.1", "1.0"));
    std::vector<int> v;
    CHECK(ParseVersion("V2.3.4-beta", v) && v.size() == 3 && v[0] == 2 && v[2] == 4);
    CHECK(!ParseVersion("", v));
}

static void TestWoledNames() {
    CHECK(NameIsWoled(L"27\" 1440p 480 Hz WOLED — RGWB (2024-2025)"));
    CHECK(NameIsWoled(L"Any WOLED — RWBG"));
    CHECK(!NameIsWoled(L"RGB stripe (Tandem RGB WOLED / QD-OLED V-Stripe) — no correction"));
    CHECK(!NameIsWoled(L"27\" 1440p QD-OLED"));
    CHECK(!NameIsWoled(L"My preset"));
}

// ---- ClearType colour-removal gate

static float Lum(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
static float Chroma(const float* c) {
    float y = Lum(c), a = c[0] - y, b = c[1] - y, d = c[2] - y;
    return sqrtf(a * a + b * b + d * d);
}

// Grey text in RGB ClearType: subpixel coverage low-passed with the FIR [1 2 3 2 1]/9 (the classic ClearType filter),
// then read as R,G,B of consecutive subpixels. A white 2-px stem on black, optionally with a coloured foreground.
static void MakeText(float px[24][3], float x0sub, float widthSub, const float fg[3], bool bgr) {
    float cov[3 * 24 + 8] = {};
    for (int k = 0; k < 3 * 24; k++) cov[k + 4] = (k >= x0sub && k < x0sub + widthSub) ? 1.0f : 0.0f;
    static const float f[5] = {1, 2, 3, 2, 1};
    for (int x = 0; x < 24; x++)
        for (int ch = 0; ch < 3; ch++) {
            int k = 3 * x + ch;
            float s = 0;
            for (int j = 0; j < 5; j++) s += f[j] * cov[k + 4 - 2 + j];
            s /= 9.0f;
            int outCh = bgr ? 2 - ch : ch;
            px[x][outCh] = s * fg[outCh];
        }
}

static void TestGate() {
    const float white[3] = {1, 1, 1};
    CtParams P;
    float px[24][3], win[7][3], o[3];

    // 1. Pure grey input is returned unchanged for every window position.
    float grey[24][3];
    for (int x = 0; x < 24; x++) grey[x][0] = grey[x][1] = grey[x][2] = (x % 5) * 0.2f;
    for (int x = 3; x < 21; x++) {
        for (int i = 0; i < 7; i++) memcpy(win[i], grey[x + i - 3], sizeof win[i]);
        CtGate(win, P, o);
        CHECK(Near(o[0], grey[x][0], 1e-4f) && Near(o[1], grey[x][1], 1e-4f) && Near(o[2], grey[x][2], 1e-4f));
    }

    // 2. ClearType text: the gate fires on edge pixels and chroma shrinks; luminance of every pixel is preserved.
    for (int bgr = 0; bgr < 2; bgr++) {
        MakeText(px, 30.0f, 6.0f, white, bgr != 0);
        P.bgr = bgr != 0;
        float maxG = 0, chromaBefore = 0, chromaAfter = 0;
        for (int x = 3; x < 21; x++) {
            for (int i = 0; i < 7; i++) memcpy(win[i], px[x + i - 3], sizeof win[i]);
            float g = CtGate(win, P, o);
            maxG = std::max(maxG, g);
            chromaBefore += Chroma(px[x]);
            chromaAfter += Chroma(o);
            CHECK(Near(Lum(o), Lum(px[x]), 1e-4f));
            for (int k = 0; k < 3; k++) CHECK(o[k] >= -1e-4f && o[k] <= 1.0001f);
        }
        printf("  ClearType %s: max gate %.2f, chroma sum %.3f -> %.3f\n", bgr ? "BGR" : "RGB", maxG, chromaBefore, chromaAfter);
        CHECK(maxG > 0.5f);
        CHECK(chromaAfter < 0.5f * chromaBefore);
    }

    // 3. Wrong orientation: ClearType BGR text read as RGB must not be 'cleaned' better than the right orientation.
    {
        MakeText(px, 30.0f, 6.0f, white, true);
        float afterRight = 0, afterWrong = 0;
        for (int wrong = 0; wrong < 2; wrong++) {
            P.bgr = wrong == 0;
            for (int x = 3; x < 21; x++) {
                for (int i = 0; i < 7; i++) memcpy(win[i], px[x + i - 3], sizeof win[i]);
                CtGate(win, P, o);
                (wrong ? afterWrong : afterRight) += Chroma(o);
            }
        }
        CHECK(afterRight <= afterWrong + 1e-4f);
    }

    // 4. Saturated coloured UI (1-px red/blue checkerboard, coloured 1-px lines) is left untouched.
    {
        float ui[24][3];
        for (int x = 0; x < 24; x++) {
            bool a = x % 2 == 0;
            ui[x][0] = a ? 0.9f : 0.0f; ui[x][1] = 0.05f; ui[x][2] = a ? 0.0f : 0.9f;
        }
        P.bgr = false;
        for (int x = 3; x < 21; x++) {
            for (int i = 0; i < 7; i++) memcpy(win[i], ui[x + i - 3], sizeof win[i]);
            float g = CtGate(win, P, o);
            CHECK(g < 0.05f);
            CHECK(Near(o[0], ui[x][0], 0.05f) && Near(o[2], ui[x][2], 0.05f));
        }
    }

    // 5. A flat saturated colour field (no luma contrast) is untouched.
    {
        float c[7][3];
        for (auto& p : c) { p[0] = 0.8f; p[1] = 0.2f; p[2] = 0.1f; }
        float g = CtGate(c, P, o);
        CHECK(g == 0.0f && Near(o[0], 0.8f) && Near(o[1], 0.2f) && Near(o[2], 0.1f));
    }

    // 6. amount = 0 disables the effect.
    {
        MakeText(px, 30.0f, 6.0f, white, false);
        P.amount = 0;
        P.bgr = false;
        for (int x = 3; x < 21; x++) {
            for (int i = 0; i < 7; i++) memcpy(win[i], px[x + i - 3], sizeof win[i]);
            CtGate(win, P, o);
            CHECK(Near(o[0], px[x][0]) && Near(o[1], px[x][1]) && Near(o[2], px[x][2]));
        }
    }
}


struct TRect { long left, top, right, bottom; };
static void TestRefine() {
    const int tile = 64, tw = 4, th = 3;  // 250 x 150 screen: last column/row tiles are partial
    std::vector<unsigned char> ch(tw * th, 0);
    std::vector<TRect> full{{0, 0, 250, 150}};
    CHECK(RefineRects(full, ch, tw, th, tile, 250, 150).empty());  // nothing changed
    ch[1 * tw + 1] = ch[1 * tw + 2] = 1;                            // a run of two tiles in row 1
    auto r = RefineRects(full, ch, tw, th, tile, 250, 150);
    CHECK(r.size() == 1 && r[0].left == 64 && r[0].top == 64 && r[0].right == 192 && r[0].bottom == 128);
    ch.assign(tw * th, 0);
    ch[2 * tw + 3] = 1;                                             // partial corner tile is clipped to the screen
    r = RefineRects(full, ch, tw, th, tile, 250, 150);
    CHECK(r.size() == 1 && r[0].left == 192 && r[0].top == 128 && r[0].right == 250 && r[0].bottom == 150);
    // the result never leaves the reported rects (outside them the new capture was not copied)
    std::vector<TRect> two{{10, 10, 70, 70}, {100, 0, 120, 20}};
    ch.assign(tw * th, 1);
    r = RefineRects(two, ch, tw, th, tile, 250, 150);
    long area = 0;
    for (auto& q : r) {
        bool inside = false;
        for (auto& o : two) inside |= q.left >= o.left && q.top >= o.top && q.right <= o.right && q.bottom <= o.bottom;
        CHECK(inside);
        area += (q.right - q.left) * (q.bottom - q.top);
    }
    CHECK(area == 60 * 60 + 20 * 20);
    CHECK(RefineRects(two, std::vector<unsigned char>(2, 1), tw, th, tile, 250, 150).size() == 2);  // bad mask: unchanged
}

static void TestInsideMask() {
    struct R { long left, top, right, bottom; };
    const int tw = 4, th = 3, tile = 64;
    std::vector<unsigned char> m(tw * th, 0);
    m[1 * tw + 1] = m[1 * tw + 2] = 255;  // tiles (1,1) and (2,1) are moving: x 64..191, y 64..127
    std::vector<R> game = {{70, 70, 180, 120}};
    CHECK(RectsInsideMask(game, m, tw, th, tile, 256, 192, 2, 2));
    CHECK(!RectsInsideMask(game, m, tw, th, tile, 256, 192, 8, 2));   // the reach crosses into a still tile
    std::vector<R> edge = {{64, 64, 192, 128}};                       // exactly the moving tiles
    CHECK(RectsInsideMask(edge, m, tw, th, tile, 256, 192, 0, 0));
    CHECK(!RectsInsideMask(edge, m, tw, th, tile, 256, 192, 1, 0));
    std::vector<R> two = {{70, 70, 80, 80}, {10, 10, 20, 20}};        // one rect in a still tile
    CHECK(!RectsInsideMask(two, m, tw, th, tile, 256, 192, 0, 0));
    CHECK(!RectsInsideMask(std::vector<R>{}, m, tw, th, tile, 256, 192, 0, 0));  // nothing changed: not "hidden"
    CHECK(!RectsInsideMask(game, std::vector<unsigned char>{}, tw, th, tile, 256, 192, 0, 0));  // no mask drawn yet
    std::fill(m.begin(), m.end(), 255);
    std::vector<R> all = {{0, 0, 256, 192}};
    CHECK(RectsInsideMask(all, m, tw, th, tile, 256, 192, 9, 9));     // reach clamped at the screen border
}

// DrawRegions against a brute-force model of the shader: each output pixel is a 4x4 filter of clamped source pixels
// starting at p + base (as PSMain), and 0 in tiles the motion mask hides. After a random source change and mask change,
// every output pixel whose value changed must lie in a returned region (otherwise a partial redraw would leave it stale).
static void TestDrawRegions() {
    const long W = 150, H = 100;
    const int tile = 16, tw = (int)((W + tile - 1) / tile), th = (int)((H + tile - 1) / tile);
    std::vector<float> s0(W * H), s1;
    std::vector<unsigned char> m0((size_t)tw * th), m1;
    unsigned rng = 12345;
    auto rnd = [&](int n) { rng = rng * 1103515245u + 12345u; return (int)((rng >> 8) % (unsigned)n); };
    auto out = [&](const std::vector<float>& s, const std::vector<unsigned char>& m, int bx, int by, long x, long y) {
        if (m[(size_t)(y / tile) * tw + x / tile]) return -1.0f;
        float v = 0;
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < 4; i++) {
                long sx = std::min(std::max(x + bx + i, 0L), W - 1), sy = std::min(std::max(y + by + j, 0L), H - 1);
                v += (float)(1 + i + 4 * j) * s[(size_t)sy * W + sx];
            }
        return v;
    };
    int stale = 0, outside = 0, trials = 0;
    for (int t = 0; t < 300; t++) {
        for (auto& v : s0) v = (float)rnd(256);
        for (auto& v : m0) v = rnd(4) == 0 ? 255 : 0;
        const int bx = rnd(9) - 6, by = rnd(9) - 6;  // taps at base .. base + 3, as from ChannelTaps
        const int rx = std::max(-bx, bx + 3), ry = std::max(-by, by + 3);  // the reach Render() computes
        s1 = s0;
        m1 = m0;
        std::vector<TRect> ch;
        for (int k = rnd(4); k > 0; k--) {
            long x0 = rnd((int)W), y0 = rnd((int)H), x1 = std::min(W, x0 + 1 + rnd(30)), y1 = std::min(H, y0 + 1 + rnd(30));
            ch.push_back({x0, y0, x1, y1});
            for (long y = y0; y < y1; y++)
                for (long x = x0; x < x1; x++) s1[(size_t)y * W + x] += 1.0f + (float)rnd(50);
        }
        for (int k = rnd(3); k > 0; k--) { size_t i = (size_t)rnd(tw * th); m1[i] = m1[i] ? 0 : 255; }
        auto regs = DrawRegions(ch, rx, ry, m1, m0, tw, th, tile, W, H, (size_t)(1 + rnd(8)));
        for (auto& r : regs) outside += r.left < 0 || r.top < 0 || r.right > W || r.bottom > H || r.left >= r.right || r.top >= r.bottom;
        for (long y = 0; y < H; y++)
            for (long x = 0; x < W; x++) {
                if (out(s0, m0, bx, by, x, y) == out(s1, m1, bx, by, x, y)) continue;
                bool in = false;
                for (auto& r : regs) in |= x >= r.left && x < r.right && y >= r.top && y < r.bottom;
                stale += !in;
            }
        trials++;
    }
    printf("  DrawRegions: %d random updates, %d stale pixels, %d bad regions\n", trials, stale, outside);
    CHECK(stale == 0 && outside == 0);
    // nothing changed: nothing to draw; a mask of the wrong size: the whole screen
    std::vector<unsigned char> m(tw * th, 0);
    CHECK(DrawRegions(std::vector<TRect>{}, 5, 5, m, m, tw, th, tile, W, H, 48).empty());
    auto f = DrawRegions(std::vector<TRect>{}, 5, 5, m, std::vector<unsigned char>{}, tw, th, tile, W, H, 48);
    CHECK(f.size() == 1 && f[0].left == 0 && f[0].top == 0 && f[0].right == W && f[0].bottom == H);
    // a small change grows by the reach only (and is clipped at the border)
    auto g = DrawRegions(std::vector<TRect>{{10, 2, 12, 4}}, 5, 3, m, m, tw, th, tile, W, H, 48);
    CHECK(g.size() == 1 && g[0].left == 5 && g[0].top == 0 && g[0].right == 17 && g[0].bottom == 7);
    // a run of changed mask tiles is one region; a partial last tile is clipped
    std::vector<unsigned char> m2 = m;
    m2[(size_t)(th - 1) * tw + tw - 2] = m2[(size_t)(th - 1) * tw + tw - 1] = 255;
    auto k = DrawRegions(std::vector<TRect>{}, 0, 0, m2, m, tw, th, tile, W, H, 48);
    CHECK(k.size() == 1 && k[0].left == (tw - 2) * tile && k[0].top == (th - 1) * tile && k[0].right == W && k[0].bottom == H);
    // too many regions: their bounding box
    auto b = DrawRegions(std::vector<TRect>{{0, 0, 1, 1}, {50, 60, 51, 61}, {100, 10, 101, 11}}, 0, 0, m, m, tw, th, tile, W, H, 2);
    CHECK(b.size() == 1 && b[0].left == 0 && b[0].top == 0 && b[0].right == 101 && b[0].bottom == 61);
}

// Largest ClearTypeGate value along a 24-px row of linear pixels shown on a dark background (sRGB-encoded first)
static float MaxCtGate(const float lin[24][3], bool bgr) {
    const float bg = 0.07f;
    float enc[24][3], win[7][3], m = 0;
    for (int x = 0; x < 24; x++)
        for (int k = 0; k < 3; k++) enc[x][k] = CtLinToSrgb(bg + (1 - bg) * lin[x][k]);
    for (int x = 3; x < 21; x++) {
        for (int i = 0; i < 7; i++) memcpy(win[i], enc[x + i - 3], sizeof win[i]);
        m = std::max(m, ClearTypeGate(win, bgr));
    }
    return m;
}

static void TestClearTypeGate() {
    const float white[3] = {1, 1, 1}, orange[3] = {0.8f, 0.3f, 0.05f}, blue[3] = {0.1f, 0.35f, 0.9f};
    float px[24][3];
    float ct[4];
    // ClearType text in white and in colour, RGB and BGR: detected (the 1/3 px ClearType shift is taken off)
    for (int bgr = 0; bgr < 2; bgr++) {
        MakeText(px, 30.0f, 6.0f, white, bgr != 0);   ct[0] = MaxCtGate(px, bgr != 0);
        MakeText(px, 30.0f, 6.0f, orange, bgr != 0);  ct[1] = MaxCtGate(px, bgr != 0);
        MakeText(px, 31.0f, 4.0f, blue, bgr != 0);    ct[2] = MaxCtGate(px, bgr != 0);
        printf("  ClearTypeGate %s: white %.2f, orange %.2f, blue %.2f\n", bgr ? "BGR" : "RGB", ct[0], ct[1], ct[2]);
        CHECK(ct[0] > 0.5f && ct[1] > 0.5f && ct[2] > 0.5f);
    }
    // greyscale-antialiased text (same coverage in all channels): not ClearType
    for (int x = 0; x < 24; x++) {
        float c = std::min(std::max(std::min(x + 1 - 10.3f, 12.4f - x), 0.0f), 1.0f);
        px[x][0] = px[x][1] = px[x][2] = c;
    }
    ct[3] = MaxCtGate(px, false);
    CHECK(ct[3] < 0.1f);
    // icon-like coloured blocks and edges, 1-px coloured checkerboard, photo-like texture: not ClearType
    float icon[24][3], board[24][3], photo[24][3];
    for (int x = 0; x < 24; x++) {
        const float* c = x < 8 ? orange : x < 15 ? blue : white;
        for (int k = 0; k < 3; k++) icon[x][k] = (x % 8 == 0) ? 0.5f * c[k] : c[k];
        bool a = x % 2 == 0;
        board[x][0] = a ? 0.9f : 0.0f; board[x][1] = 0.05f; board[x][2] = a ? 0.0f : 0.9f;
        photo[x][0] = 0.4f + 0.25f * sinf(1.7f * x); photo[x][1] = 0.35f + 0.2f * sinf(2.3f * x + 1); photo[x][2] = 0.3f + 0.25f * sinf(0.9f * x + 2);
    }
    float gi = MaxCtGate(icon, false), gb = MaxCtGate(board, false), gp = MaxCtGate(photo, false);
    printf("  ClearTypeGate non-ClearType: greyscale text %.2f, icon %.2f, checkerboard %.2f, photo %.2f\n", ct[3], gi, gb, gp);
    CHECK(gb < 0.1f && gp < 0.1f);
    CHECK(gi < 0.25f);  // a hard coloured edge can partly fire it (on a real screenshot: 0.03% of icon pixels)
}

int main() {
    TestKernels();
    TestVersions();
    TestWoledNames();
    TestGate();
    TestRefine();
    TestInsideMask();
    TestDrawRegions();
    TestClearTypeGate();
    printf("%d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
