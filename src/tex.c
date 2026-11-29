#include "tex.h"
#include "fb.h"

#include <math.h>
#include <string.h>

uint32_t g_tex_wall[WALL_KINDS + 1][TEX_AREA];
uint32_t g_tex_floor[TEX_CHAPTERS][TEX_AREA];
uint32_t g_tex_ceil[TEX_CHAPTERS][TEX_AREA];
uint32_t g_tex_spr[SPR_COUNT][TEX_AREA];

/* ---------------- 噪声 ---------------- */

static uint32_t hsh(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

/* 格点上的伪随机值，0..1 */
static double grid(int x, int y, int seed)
{
    uint32_t h = hsh((uint32_t)x * 73856093u ^
                     (uint32_t)y * 19349663u ^
                     (uint32_t)seed * 83492791u);
    return (double)(h & 0xffff) / 65535.0;
}

static double smooth(double t) { return t * t * (3.0 - 2.0 * t); }

/* 双线性插值的值噪声，比纯哈希噪声干净得多 */
static double vnoise(double x, double y, double cell, int seed)
{
    double gx = floor(x / cell), gy = floor(y / cell);
    double fx = smooth(x / cell - gx), fy = smooth(y / cell - gy);
    int ix = (int)gx, iy = (int)gy;

    double a = grid(ix,     iy,     seed);
    double b = grid(ix + 1, iy,     seed);
    double c = grid(ix,     iy + 1, seed);
    double d = grid(ix + 1, iy + 1, seed);

    double top = a + (b - a) * fx;
    double bot = c + (d - c) * fx;
    return top + (bot - top) * fy;
}

/* 三倍频叠加，得到有细节的粗糙表面 */
static double fbm(double x, double y, double cell, int seed)
{
    return vnoise(x, y, cell, seed) * 0.55 +
           vnoise(x, y, cell * 0.45, seed + 17) * 0.30 +
           vnoise(x, y, cell * 0.19, seed + 41) * 0.15;
}

/* ---------------- 墙面 ---------------- */

/* 砖墙：横缝 + 交错砌法 + 每块砖独立的明暗 */
static void gen_brick(uint32_t *t, int seed)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            int row  = y / 16;
            int shift = (row & 1) ? 16 : 0;
            int bx = (x + shift) % 32;
            int by = y % 16;
            double n = fbm((double)x, (double)y, 7.0, seed);

            if (by < 3 || bx < 3) {
                int g = 50 + (int)(n * 28);
                t[y * TEX + x] = fb_rgb(g + 4, g, g - 4);
            } else {
                int r = 132 + (int)(n * 52);
                int g = 64  + (int)(n * 26);
                int b = 50  + (int)(n * 22);
                if (by == 3)  { r += 18; g += 9; b += 6; }   /* 上沿受光 */
                if (by == 15) { r -= 26; g -= 12; b -= 9; }  /* 下沿背光 */
                if (bx == 3)  { r += 10; }
                if (bx == 31) { r -= 14; }
                t[y * TEX + x] = fb_rgb(r, g, b);
            }
        }
    }
}

/* 石墙：粗糙花岗岩 + 每 32 像素一道砌缝 */
static void gen_stone(uint32_t *t, int seed)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double n = fbm((double)x, (double)y, 11.0, seed);
            int g = 96 + (int)(n * 62);

            /* 砌缝 */
            if ((x % 32) < 1 || (y % 32) < 1) g -= 46;
            /* 零星黑点，像石头上的坑 */
            if (grid(x, y, seed + 91) > 0.94) g -= 34;

            t[y * TEX + x] = fb_rgb(g + 4, g + 2, g - 2);
        }
    }
}

/* 苔藓墙：石墙底色，叠一层绿斑 */
static void gen_moss(uint32_t *t, int seed)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double n = fbm((double)x, (double)y, 11.0, seed);
            int g = 88 + (int)(n * 54);
            int r = g + 2, b = g - 6;

            double m = fbm((double)x + 40.0, (double)y - 20.0, 13.0, seed + 300);
            if (m > 0.56) {
                double k = (m - 0.56) / 0.44;      /* 0..1 的苔藓浓度 */
                r = (int)(r * (1.0 - k) + (58 + n * 30) * k);
                g = (int)(g * (1.0 - k) + (112 + n * 46) * k);
                b = (int)(b * (1.0 - k) + (54 + n * 26) * k);
            }
            if ((x % 32) < 1 || (y % 32) < 1) { r -= 30; g -= 26; b -= 30; }

            t[y * TEX + x] = fb_rgb(r, g, b);
        }
    }
}

/* 木门：竖条木板 + 两道铁箍 + 门环 */
static void gen_door(uint32_t *t, int seed)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            int plank = x / 16;
            int seam  = (x % 16) < 2;
            double n  = fbm((double)x * 0.6, (double)y * 3.0, 9.0, seed + plank);
            int r = 104 + (int)(n * 44) + plank * 5;
            int g = 68  + (int)(n * 30) + plank * 3;
            int b = 40  + (int)(n * 20);

            if (seam) { r -= 40; g -= 28; b -= 18; }

            /* 铁箍 */
            if ((y > 6 && y < 14) || (y > 48 && y < 56)) {
                int m = 86 + (int)(n * 40);
                r = m; g = m + 2; b = m + 8;
                /* 铆钉 */
                if ((x % 16) == 8 && (y % 8) < 3) { r += 34; g += 34; b += 36; }
            }

            /* 门环 */
            if (y > 30 && y < 40) {
                double dx = x - 32.0, dy = y - 35.0;
                double d = sqrt(dx * dx + dy * dy);
                if (d > 4.0 && d < 7.0) { r = 178; g = 146; b = 62; }
            }

            t[y * TEX + x] = fb_rgb(r, g, b);
        }
    }
}

/* ---------------- 第二、三章的墙材质 ---------------- */

static int cl(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

/* 玄武岩 + 岩浆裂缝：暗色岩体里透出橙红色光。
 * 裂缝用 |噪声 - 0.5| 很窄的区间来刻，比随机撒点更像裂纹 */
static void gen_basalt(uint32_t *t, int seed)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double n = fbm((double)x, (double)y, 9.0, seed);
            int v = 34 + (int)(n * 30);
            int r = v + 7, g = v + 2, b = v;

            double c = fbm((double)x * 0.85 + 11.0, (double)y * 0.85 - 7.0,
                           17.0, seed + 77);
            double d = fabs(c - 0.5);

            if (d < 0.032) {                       /* 裂缝芯，最亮 */
                double k = 1.0 - d / 0.032;
                r = cl((int)(118 + 137 * k));
                g = cl((int)(38 + 96 * k));
                b = cl((int)(14 + 34 * k));
            } else if (d < 0.070) {                /* 裂缝外一圈余温 */
                double k = (0.070 - d) / 0.038;
                r = cl(r + (int)(78 * k));
                g = cl(g + (int)(30 * k));
                b = cl(b + (int)(8 * k));
            }
            if ((x % 32) < 1 || (y % 32) < 1) { r -= 14; g -= 12; b -= 10; }

            t[y * TEX + x] = fb_rgb(cl(r), cl(g), cl(b));
        }
    }
}

/* 冰晶墙：青蓝色晶体，斜向裂纹 + 块状晶面明暗 */
static void gen_ice(uint32_t *t, int seed)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double n = fbm((double)x, (double)y, 10.0, seed);
            int v = 104 + (int)(n * 76);
            /* 每个 32x32 的晶面单独一个明暗，晶体才有块感 */
            int facet = (int)(grid(x / 32, y / 32, seed + 13) * 36.0) - 13;
            int r = (int)(v * 0.46) + facet;
            int g = (int)(v * 0.84) + 34 + facet;
            int b = (int)(v * 0.99) + 52 + facet;

            /* 冰裂：细白线 */
            double c = fbm((double)x * 1.1 - 5.0, (double)y * 1.1 + 9.0,
                           22.0, seed + 55);
            double d = fabs(c - 0.5);
            if (d < 0.020) {
                double k = 1.0 - d / 0.020;
                r = cl(r + (int)(130 * k));
                g = cl(g + (int)(120 * k));
                b = cl(b + (int)(96 * k));
            }
            /* 斜向切面反光 */
            if (((x + y * 2) % 64) < 2) { r += 30; g += 34; b += 38; }
            /* 砌缝，比石墙浅，冰面不该有深沟 */
            if ((x % 32) < 1 || (y % 32) < 1) { r -= 20; g -= 24; b -= 26; }

            t[y * TEX + x] = fb_rgb(cl(r), cl(g), cl(b));
        }
    }
}

/* 虚空石：紫黑岩体 + 零星星点 + 边缘幽光 */
static void gen_void(uint32_t *t, int seed)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double n = fbm((double)x, (double)y, 12.0, seed);
            int v = 26 + (int)(n * 26);
            int r = v + 14, g = (int)(v * 0.72), b = v + 30;

            /* 紫色雾斑 */
            double m = fbm((double)x - 30.0, (double)y + 18.0, 15.0, seed + 21);
            if (m > 0.58) {
                double k = (m - 0.58) / 0.42;
                r = cl(r + (int)(60 * k));
                b = cl(b + (int)(86 * k));
            }
            /* 星点 */
            if (grid(x, y, seed + 91) > 0.986) { r = 226; g = 216; b = 246; }
            /* 砌缝 */
            if ((x % 32) < 1 || (y % 32) < 1) { r -= 10; g -= 10; b -= 8; }

            t[y * TEX + x] = fb_rgb(cl(r), cl(g), cl(b));
        }
    }
}

/* 寒铁门：两块金属门板 + 中缝 + 横向加强筋 + 铆钉 */
static void gen_iron_door(uint32_t *t, int seed)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double n = fbm((double)x * 0.7, (double)y * 2.2, 8.0, seed);
            int v = 86 + (int)(n * 40);
            int r = v - 6, g = v + 2, b = v + 18;

            if (x >= 30 && x <= 33) { r -= 40; g -= 40; b -= 36; }  /* 门缝 */
            if (x < 4 || x > 59)     { r -= 18; g -= 18; b -= 14; }  /* 边框 */

            /* 两道加强筋 */
            if ((y > 14 && y < 21) || (y > 43 && y < 50)) {
                r += 22; g += 24; b += 26;
                if (y == 15 || y == 44) { r += 14; g += 14; b += 14; }
            }
            /* 铆钉 */
            if ((y % 16) == 6 && (x % 16) == 7) { r += 54; g += 54; b += 58; }

            t[y * TEX + x] = fb_rgb(cl(r), cl(g), cl(b));
        }
    }
}

/* ---------------- 地面与天花板 ---------------- */

/* style 0 石砖地牢，1 熔岩矿道，2 冰霜深渊 */
static void gen_floor(uint32_t *t, int seed, int style)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            int tx = x / 32, ty = y / 32;
            double n = fbm((double)x, (double)y, 6.0, seed + tx * 7 + ty * 13);
            int v, r, g, b;
            int seam = ((x % 32) < 2 || (y % 32) < 2);

            if (style == 1) {                      /* 熔岩地面：黑岩缝里透红光 */
                v = 30 + (int)(n * 26);
                r = v + 12; g = (int)(v * 0.62); b = (int)(v * 0.55);
                if (seam) {
                    double k = 0.45 + 0.55 * vnoise((double)x, (double)y, 9.0, seed + 3);
                    r = cl((int)(116 + 78 * k));
                    g = cl((int)(34 + 44 * k));
                    b = cl((int)(16 + 18 * k));
                } else if (grid(x, y, seed + 5) > 0.972) {
                    r += 40; g += 14;
                }
            } else if (style == 2) {               /* 冰面：霜蓝 + 白霜纹 */
                v = 84 + (int)(n * 60) + (tx ^ ty) * 5;
                r = (int)(v * 0.58);
                g = (int)(v * 0.80) + 18;
                b = (int)(v * 0.96) + 34;
                if (seam) { r -= 26; g -= 30; b -= 30; }
                if (grid(x, y, seed + 5) > 0.968) { r += 34; g += 34; b += 34; }
            } else {                               /* 石砖地面 */
                v = 92 + (int)(n * 46) + (tx ^ ty) * 6;
                r = v + 6; g = v; b = v - 10;
                if (seam) v -= 40;
                if (grid(x, y, seed + 5) > 0.965) v += 26;
                r = v + 6; g = v; b = v - 10;
            }

            t[y * TEX + x] = fb_rgb(cl(r), cl(g), cl(b));
        }
    }
}

static void gen_ceil(uint32_t *t, int seed, int style)
{
    int x, y;
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double n = fbm((double)x, (double)y, 14.0, seed);
            int v = 40 + (int)(n * 30);
            int r = v + 4, g = v + 2, b = v;

            if (style == 1) { r += 16; g = (int)(g * 0.7); b = (int)(b * 0.6); }
            else if (style == 2) { r = (int)(r * 0.7); g += 8; b += 30; }

            if ((x % 32) < 1 || (y % 32) < 1) { r -= 12; g -= 12; b -= 12; }
            t[y * TEX + x] = fb_rgb(cl(r), cl(g), cl(b));
        }
    }
}

/* ---------------- 精灵 ---------------- */

static void clear_spr(uint32_t *t) { memset(t, 0, TEX_AREA * sizeof(uint32_t)); }

/* 史莱姆：椭圆软体 + 高光 + 两只眼睛 + 嘴 */
static void gen_slime(uint32_t *t)
{
    int x, y;
    clear_spr(t);

    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double dx = (x - 31.5) / 25.0;
            double dy = (y - 34.0) / 22.0;
            double r  = sqrt(dx * dx + dy * dy);

            /* 顶部收窄、底部更宽，像一坨趴着的软体 */
            double widen = 1.0 + (y > 40 ? (y - 40) * 0.012 : 0.0);
            r /= widen;
            if (y > 56) continue;
            if (r > 1.0) continue;

            /* 竖向渐变：上亮下暗 */
            double v = (y - 10.0) / 46.0;
            if (v < 0.0) v = 0.0;
            if (v > 1.0) v = 1.0;

            int R = (int)(150 - v * 118);
            int G = (int)(238 - v * 128);
            int B = (int)(160 - v * 106);

            /* 左上高光 */
            double hx = (x - 23.0) / 9.0, hy = (y - 22.0) / 7.0;
            if (hx * hx + hy * hy < 1.0) { R += 60; G += 24; B += 52; }

            /* 边缘描一圈暗色 */
            if (r > 0.88) { R -= 62; G -= 74; B -= 58; }

            t[y * TEX + x] = fb_rgb(R, G, B);
        }
    }

    /* 眼睛 */
    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            int ex = (x < 32) ? 24 : 40;
            double dx = (x - ex) / 7.0, dy = (y - 27.0) / 7.5;
            if (dx * dx + dy * dy < 1.0 && t[y * TEX + x]) {
                t[y * TEX + x] = fb_rgb(248, 250, 244);
            }
            dx = (x - ex) / 3.2; dy = (y - 28.0) / 3.6;
            if (dx * dx + dy * dy < 1.0 && t[y * TEX + x]) {
                t[y * TEX + x] = fb_rgb(26, 34, 30);
            }
        }
    }

    /* 嘴 */
    for (x = 27; x < 38; x++) {
        double u = (x - 32.5) / 5.5;
        int yy = (int)(43.0 + u * u * 3.0);
        if (yy >= 0 && yy < TEX && t[yy * TEX + x])
            t[yy * TEX + x] = fb_rgb(30, 60, 40);
    }
}

/* 金币：金色圆盘 + 内圈 + 高光弧 */
static void gen_coin(uint32_t *t)
{
    int x, y;
    clear_spr(t);

    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double dx = x - 31.5, dy = y - 31.5;
            double d = sqrt(dx * dx + dy * dy);
            if (d > 19.0) continue;

            int R = 236, G = 190, B = 62;
            if (d > 15.5) { R = 176; G = 128; B = 34; }        /* 外圈压暗 */
            if (d > 18.0) { R = 120; G = 88;  B = 24; }        /* 边缘阴影 */

            /* 左上高光 */
            double hx = dx + 6.0, hy = dy + 7.0;
            if (hx * hx + hy * hy < 26.0) { R += 24; G += 38; B += 40; }

            t[y * TEX + x] = fb_rgb(R, G, B);
        }
    }
}

/* 药水：红色液体 + 玻璃高光 + 木塞 */
static void gen_potion(uint32_t *t)
{
    int x, y;
    clear_spr(t);

    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            /* 瓶身 */
            double dx = (x - 32.0) / 14.0, dy = (y - 40.0) / 16.0;
            if (dx * dx + dy * dy <= 1.0) {
                int R = 196, G = 44, B = 52;
                if (dy < -0.45) { R = 232; G = 74; B = 78; }   /* 液面亮一点 */
                double hx = (x - 26.0) / 4.5, hy = (y - 34.0) / 8.0;
                if (hx * hx + hy * hy < 1.0) { R += 46; G += 36; B += 36; }
                if (dx * dx + dy * dy > 0.86) { R -= 60; G -= 20; B -= 22; }
                t[y * TEX + x] = fb_rgb(R, G, B);
                continue;
            }
            /* 瓶颈 */
            if (x >= 27 && x <= 37 && y >= 16 && y <= 30) {
                int R = 120, G = 150, B = 150;
                if (x < 30) { R += 50; G += 60; B += 60; }
                t[y * TEX + x] = fb_rgb(R, G, B);
                continue;
            }
            /* 木塞 */
            if (x >= 26 && x <= 38 && y >= 9 && y <= 17) {
                t[y * TEX + x] = fb_rgb(140, 96, 52);
            }
        }
    }
}

/* 弹药箱：军绿铁箱 + 三颗子弹 */
static void gen_ammo(uint32_t *t)
{
    int x, y;
    clear_spr(t);

    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            if (x >= 14 && x <= 50 && y >= 26 && y <= 52) {
                int R = 74, G = 92, B = 62;
                if (y < 30) { R += 26; G += 28; B += 18; }         /* 顶盖受光 */
                if (y > 48) { R -= 22; G -= 26; B -= 18; }
                if (x == 14 || x == 50) { R -= 24; G -= 28; B -= 20; }
                if (y == 40) { R -= 18; G -= 22; B -= 14; }        /* 箱盖缝 */
                t[y * TEX + x] = fb_rgb(R, G, B);
                continue;
            }
            /* 露出来的弹头 */
            if (y >= 20 && y <= 27 && ((x >= 20 && x <= 25) ||
                                       (x >= 30 && x <= 35) ||
                                       (x >= 40 && x <= 45))) {
                t[y * TEX + x] = fb_rgb(214, 174, 74);
            }
        }
    }
}

/* 出口传送门：绿色能量环 + 内部流光 */
static void gen_portal(uint32_t *t)
{
    int x, y;
    clear_spr(t);

    for (y = 0; y < TEX; y++) {
        for (x = 0; x < TEX; x++) {
            double dx = x - 31.5, dy = (y - 32.0) * 1.25;
            double d = sqrt(dx * dx + dy * dy);
            if (d > 28.0) continue;

            double a = atan2(dy, dx);
            double swirl = sin(a * 3.0 + d * 0.42);

            int R, G, B;
            if (d > 22.0) {
                /* 外环最亮 */
                double k = (d - 22.0) / 6.0;
                R = (int)(60 + 90 * (1.0 - k));
                G = (int)(200 + 50 * (1.0 - k));
                B = (int)(120 + 80 * (1.0 - k));
            } else {
                double k = d / 22.0;
                double v = 0.45 + 0.55 * (swirl * 0.5 + 0.5);
                R = (int)(18 + 40 * v * (1.0 - k));
                G = (int)(110 + 130 * v * (1.0 - k * 0.5));
                B = (int)(80 + 90 * v * (1.0 - k));
            }
            t[y * TEX + x] = fb_rgb(R, G, B);
        }
    }
}

/* ---------------- 入口 ---------------- */

void tex_init(void)
{
    int ch;

    /* 第一章 · 灰石地牢 */
    gen_stone(g_tex_wall[1], 1001);
    gen_brick(g_tex_wall[2], 2002);
    gen_moss (g_tex_wall[3], 3003);
    gen_door (g_tex_wall[4], 4004);

    /* 第二章 · 熔火矿脉 / 第三章 · 霜寂深渊 */
    gen_basalt   (g_tex_wall[5], 7007);
    gen_ice      (g_tex_wall[6], 8008);
    gen_void     (g_tex_wall[7], 9009);
    gen_iron_door(g_tex_wall[8], 10010);

    for (ch = 0; ch < TEX_CHAPTERS; ch++) {
        gen_floor(g_tex_floor[ch], 5005 + ch * 101, ch);
        gen_ceil (g_tex_ceil[ch],  6006 + ch * 101, ch);
    }

    gen_slime (g_tex_spr[SPR_SLIME]);
    gen_coin  (g_tex_spr[SPR_COIN]);
    gen_potion(g_tex_spr[SPR_POTION]);
    gen_ammo  (g_tex_spr[SPR_AMMO]);
    gen_portal(g_tex_spr[SPR_PORTAL]);
}
