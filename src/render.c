#include "render.h"
#include "tex.h"

#include <math.h>
#include <string.h>

#define MAX_W 2048          /* 一帧最多多少列 */
#define VIEW_DIST 20.0      /* 超过这个距离就完全没入黑暗 */
#define SHADE_MAX 64        /* 明暗查找表的档位数 */

/* 摄像机：位置 + 朝向 + 屏幕平面。渲染、精灵、射击判定都基于它 */
typedef struct {
    double x, y;
    double dirX, dirY;
    double planeX, planeY;
} cam_t;

static double  zbuf[MAX_W];        /* 每列最近的墙面距离，精灵用来做遮挡 */
static uint8_t shade_lut[SHADE_MAX + 1][256];
static int     lut_ready = 0;

static void build_lut(void)
{
    int i, v;
    for (i = 0; i <= SHADE_MAX; i++)
        for (v = 0; v < 256; v++)
            shade_lut[i][v] = (uint8_t)((v * i) / SHADE_MAX);
    lut_ready = 1;
}

/* 按明暗档位压暗一个颜色 */
static inline uint32_t shade(uint32_t c, int lvl)
{
    const uint8_t *m;
    if (lvl >= SHADE_MAX) return c;
    if (lvl < 0) lvl = 0;
    m = shade_lut[lvl];
    return ((uint32_t)m[(c >> 16) & 0xff] << 16) |
           ((uint32_t)m[(c >>  8) & 0xff] <<  8) |
           ((uint32_t)m[ c        & 0xff]);
}

static inline int fog_level(double dist, int extra_dark)
{
    double f = 1.0 - dist / VIEW_DIST;
    int lvl;
    if (f < 0.0) f = 0.0;
    lvl = (int)(f * SHADE_MAX);
    if (lvl < 3) lvl = 3;          /* 留一点环境光，远处不至于纯黑一块 */
    if (extra_dark) lvl = lvl * 72 / 100;
    if (lvl < 2) lvl = 2;
    return lvl;
}

static void make_cam(const world_t *w, cam_t *c, double yaw_off)
{
    double a = w->pa + yaw_off;
    c->x = w->px;
    c->y = w->py;
    c->dirX   = cos(a);
    c->dirY   = sin(a);
    c->planeX = -c->dirY * CAM_FOV;
    c->planeY =  c->dirX * CAM_FOV;
}

/* ---------------- 粗线段，用来画手里的枪 ---------------- */

static void bar(fb_t *fb, double x0, double y0, double x1, double y1,
                double wid, uint32_t c)
{
    double dx = x1 - x0, dy = y1 - y0;
    double len = sqrt(dx * dx + dy * dy);
    int    steps = (int)len;
    int    i;

    if (steps < 1) steps = 1;
    for (i = 0; i <= steps; i++) {
        double t = (double)i / steps;
        int cx = (int)(x0 + dx * t);
        int cy = (int)(y0 + dy * t);
        int half = (int)(wid * 0.5);
        fb_fill(fb, cx - half, cy - half, half * 2 + 1, half * 2 + 1, c);
    }
}

/* ---------------- 地面与天花板 ---------------- */

static void draw_planes(fb_t *fb, const world_t *w, const cam_t *c)
{
    int W = fb->w, H = fb->h;
    int half = H / 2;
    int y, x;
    int ch = w->chapter;

    if (ch < 0 || ch >= TEX_CHAPTERS) ch = 0;
    const uint32_t *texF = g_tex_floor[ch];      /* 每章换一套地面/天花板配色 */
    const uint32_t *texC = g_tex_ceil[ch];

    double rdx0 = c->dirX - c->planeX, rdy0 = c->dirY - c->planeY;
    double rdx1 = c->dirX + c->planeX, rdy1 = c->dirY + c->planeY;

    /* 一行地面配一行天花板（关于地平线镜像），保证 0..H-1 全部被写到 */
    for (y = half; y < H; y++) {
        double p       = (double)(y - half) + 0.5;
        double rowDist = (0.5 * H) / p;

        double stepX = rowDist * (rdx1 - rdx0) / W;
        double stepY = rowDist * (rdy1 - rdy0) / W;
        double fx = c->x + rowDist * rdx0;
        double fy = c->y + rowDist * rdy0;

        int lvl = fog_level(rowDist, 1) * 108 / 100;
        if (lvl > SHADE_MAX) lvl = SHADE_MAX;
        int yc  = H - 1 - y;
        uint32_t *rowF = fb->px + (size_t)y  * W;
        uint32_t *rowC = fb->px + (size_t)yc * W;

        for (x = 0; x < W; x++) {
            int cx = (int)floor(fx);
            int cy = (int)floor(fy);
            int tx = (int)(TEX * (fx - cx)) & (TEX - 1);
            int ty = (int)(TEX * (fy - cy)) & (TEX - 1);
            int off = ty * TEX + tx;

            rowF[x] = shade(texF[off], lvl);
            rowC[x] = shade(texC[off], lvl);

            fx += stepX;
            fy += stepY;
        }
    }
}

/* ---------------- 墙体 ---------------- */

static void draw_walls(fb_t *fb, const world_t *w, const cam_t *c)
{
    int W = fb->w, H = fb->h;
    int x;

    for (x = 0; x < W; x++) {
        double camX = 2.0 * x / (double)W - 1.0;
        double rayX = c->dirX + c->planeX * camX;
        double rayY = c->dirY + c->planeY * camX;

        int mapX = (int)floor(c->x);
        int mapY = (int)floor(c->y);

        double ddx = (rayX == 0.0) ? 1e30 : fabs(1.0 / rayX);
        double ddy = (rayY == 0.0) ? 1e30 : fabs(1.0 / rayY);
        double sdx, sdy;
        int stepX, stepY;

        if (rayX < 0) { stepX = -1; sdx = (c->x - mapX) * ddx; }
        else          { stepX =  1; sdx = (mapX + 1.0 - c->x) * ddx; }
        if (rayY < 0) { stepY = -1; sdy = (c->y - mapY) * ddy; }
        else          { stepY =  1; sdy = (mapY + 1.0 - c->y) * ddy; }

        int side = 0, tile = 0, guard = 0;
        while (guard++ < 160) {
            if (sdx < sdy) { sdx += ddx; mapX += stepX; side = 0; }
            else           { sdy += ddy; mapY += stepY; side = 1; }
            if (mapX < 0 || mapY < 0 || mapX >= MAP_W || mapY >= MAP_H) { tile = 1; break; }
            tile = w->map[mapY][mapX];
            if (tile) break;
        }
        if (tile <= 0) tile = 1;
        if (tile > WALL_KINDS) tile = WALL_KINDS;

        /* 垂直距离而不是欧氏距离：少乘这个 cos 就会变成鱼眼 */
        double perp = (side == 0) ? (mapX - c->x + (1 - stepX) / 2.0) / rayX
                                  : (mapY - c->y + (1 - stepY) / 2.0) / rayY;
        if (perp < 0.02) perp = 0.02;
        zbuf[x] = perp;

        int lineH = (int)(H / perp);
        int y0 = -lineH / 2 + H / 2;
        int y1 =  lineH / 2 + H / 2;
        if (y0 < 0) y0 = 0;
        if (y1 > H) y1 = H;

        /* 打在墙的哪一段上，换算成贴图横坐标 */
        double wallX = (side == 0) ? c->y + perp * rayY
                                   : c->x + perp * rayX;
        wallX -= floor(wallX);
        int texX = (int)(wallX * TEX);
        if ((side == 0 && rayX > 0) || (side == 1 && rayY < 0)) texX = TEX - texX - 1;
        if (texX < 0) texX = 0;
        if (texX >= TEX) texX = TEX - 1;

        double texStep = (double)TEX / lineH;
        double texPos  = (y0 - H / 2 + lineH / 2) * texStep;

        int lvl = fog_level(perp, side);
        const uint32_t *tex = g_tex_wall[tile];
        uint32_t *row = fb->px + (size_t)y0 * W + x;
        int y;

        for (y = y0; y < y1; y++) {
            int ty = (int)texPos & (TEX - 1);
            *row = shade(tex[ty * TEX + texX], lvl);
            texPos += texStep;
            row += W;
        }
    }
}

/* ---------------- 精灵 ---------------- */

static int spr_of_ent(int type)
{
    switch (type) {
    case ENT_ENEMY:  return SPR_SLIME;
    case ENT_COIN:   return SPR_COIN;
    case ENT_POTION: return SPR_POTION;
    case ENT_AMMO:   return SPR_AMMO;
    default:         return SPR_PORTAL;
    }
}

static void spr_size(int type, double *size, double *hover)
{
    switch (type) {
    case ENT_ENEMY:  *size = 0.90; *hover = 0.0;  break;
    case ENT_COIN:   *size = 0.30; *hover = 0.30; break;
    case ENT_POTION: *size = 0.34; *hover = 0.12; break;
    case ENT_AMMO:   *size = 0.30; *hover = 0.10; break;
    default:         *size = 0.95; *hover = 0.16; break;
    }
}

static void draw_sprites(fb_t *fb, const world_t *w, const cam_t *c)
{
    int W = fb->w, H = fb->h;
    int    order[MAX_ENT];
    double dist[MAX_ENT];
    int n = 0, i, j;

    /* 按距离从远到近排序，近的盖住远的 */
    for (i = 0; i < w->ent_n; i++) {
        const ent_t *e = &w->ents[i];
        double dx, dy;
        if (!e->active) continue;
        dx = e->x - c->x;
        dy = e->y - c->y;
        order[n] = i;
        dist[n]  = dx * dx + dy * dy;
        n++;
    }
    for (i = 1; i < n; i++) {
        int    oi = order[i];
        double di = dist[i];
        for (j = i - 1; j >= 0 && dist[j] < di; j--) {
            order[j + 1] = order[j];
            dist[j + 1]  = dist[j];
        }
        order[j + 1] = oi;
        dist[j + 1]  = di;
    }

    for (i = 0; i < n; i++) {
        const ent_t *e = &w->ents[order[i]];
        double sx = e->x - c->x;
        double sy = e->y - c->y;
        double inv = 1.0 / (c->planeX * c->dirY - c->dirX * c->planeY);
        double tx  = inv * (c->dirY * sx - c->dirX * sy);
        double ty  = inv * (-c->planeY * sx + c->planeX * sy);
        double size, hover, unit, floorY, bob, sh;
        int screenX, x0, x1, y0, y1, x, y;
        int lvl;
        const uint32_t *tex;

        if (ty <= 0.18) continue;

        spr_size(e->type, &size, &hover);
        if (e->type == ENT_ENEMY) size *= e->scale;   /* Boss 更大一圈 */
        tex = g_tex_spr[spr_of_ent(e->type)];

        unit   = H / ty;                    /* 1 世界单位在屏幕上多高 */
        floorY = H * 0.5 + 0.5 * unit;      /* 眼睛高 0.5，地面落在这行 */
        bob    = (e->type == ENT_ENEMY)  ? sin(e->bob) * 0.05
               : (e->type == ENT_PORTAL) ? sin(e->bob * 0.6) * 0.03 : 0.0;

        sh = size * unit;
        if (e->dying > 0.0) sh *= (1.0 - e->dying);      /* 死亡时塌下去 */

        y1 = (int)(floorY - (hover + bob) * unit);
        y0 = (int)(y1 - sh);
        screenX = (int)((W / 2) * (1.0 + tx / ty));
        x0 = screenX - (int)(sh * 0.5);
        x1 = screenX + (int)(sh * 0.5);

        if (x1 < 0 || x0 >= W || y1 <= 0 || y1 <= y0) continue;

        lvl = fog_level(ty, 0);

        /* 地面投影：没有影子精灵会像浮在空中 */
        {
            int rx = (int)(sh * 0.36);
            int ry = (int)(sh * 0.11);
            int fy = (int)floorY;
            int sx2, sy2;

            if (rx >= 1 && ry >= 1) {
                for (sy2 = -ry; sy2 <= ry; sy2++) {
                    for (sx2 = -rx; sx2 <= rx; sx2++) {
                        double e = (double)(sx2 * sx2) / (double)(rx * rx) +
                                   (double)(sy2 * sy2) / (double)(ry * ry);
                        int px2 = screenX + sx2;
                        int py2 = fy + sy2;
                        if (e > 1.0) continue;
                        if (px2 < 0 || px2 >= W || py2 < 0 || py2 >= H) continue;
                        if (ty >= zbuf[px2]) continue;
                        fb->px[(size_t)py2 * W + px2] =
                            shade(fb->px[(size_t)py2 * W + px2], 30);
                    }
                }
            }
        }

        for (x = x0; x < x1; x++) {
            int texX;
            if (x < 0 || x >= W) continue;
            if (ty >= zbuf[x]) continue;                  /* 被墙挡住 */

            texX = (int)((double)(x - x0) / (x1 - x0) * TEX);
            if (texX < 0) texX = 0;
            if (texX >= TEX) texX = TEX - 1;

            for (y = y0; y < y1; y++) {
                uint32_t col;
                int texY;

                if (y < 0 || y >= H) continue;

                texY = (int)((double)(y - y0) / (y1 - y0) * TEX);
                if (texY < 0) texY = 0;
                if (texY >= TEX) texY = TEX - 1;

                col = tex[texY * TEX + texX];
                if (!col) continue;                        /* 透明像素 */
                col = shade(col, lvl);

                /* Boss 染成暗紫，和普通史莱姆一眼能分开 */
                if (e->big) {
                    int r = (int)((col >> 16) & 0xff);
                    int g = (int)((col >> 8) & 0xff);
                    int b = (int)(col & 0xff);
                    r = r * 3 / 4 + 46;
                    g = g / 3;
                    b = b * 2 / 3 + 54;
                    col = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
                }

                /* 受击闪白 */
                if (e->hurt > 0.0) {
                    int r = (int)((col >> 16) & 0xff);
                    int g = (int)((col >> 8) & 0xff);
                    int b = (int)(col & 0xff);
                    r += (255 - r) / 2;
                    g += (255 - g) / 2;
                    b += (255 - b) / 2;
                    col = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
                }
                fb->px[(size_t)y * W + x] = col;
            }
        }
    }
}

/* ---------------- 手里的枪 ---------------- */

static void draw_weapon(fb_t *fb, const world_t *w)
{
    int W = fb->w;
    double rec = w->recoil > 0.0 ? w->recoil : 0.0;

    /* 枪口位置，开火时向后下方顶一下 */
    double bx = W * 0.52 - rec * 7.0;
    double by = 206.0 + rec * 11.0;

    /* 小臂与袖口，从画面右下角伸进来 */
    bar(fb, bx + 150, by + 132, bx + 104, by + 66, 54, fb_rgb(44, 41, 40));
    bar(fb, bx + 146, by + 124, bx + 106, by + 62, 36, fb_rgb(58, 53, 50));

    /* 手背 */
    bar(fb, bx + 100, by + 46, bx + 108, by + 92, 32, fb_rgb(168, 120, 86));
    bar(fb, bx + 96,  by + 44, bx + 100, by + 86, 20, fb_rgb(196, 146, 106));

    /* 握把 */
    bar(fb, bx + 78, by + 20, bx + 100, by + 78, 26, fb_rgb(38, 40, 46));
    /* 护圈 */
    bar(fb, bx + 60, by + 26, bx + 76, by + 34, 8,  fb_rgb(30, 32, 36));

    /* 套筒：从枪口往右下方 */
    bar(fb, bx, by, bx + 82, by + 24, 24, fb_rgb(48, 52, 60));
    /* 套筒上沿高光 */
    bar(fb, bx + 3, by - 8, bx + 78, by + 14, 6, fb_rgb(78, 84, 94));
    /* 套筒下沿阴影 */
    bar(fb, bx + 4, by + 10, bx + 80, by + 32, 6, fb_rgb(30, 33, 39));
    /* 枪口 */
    bar(fb, bx - 2, by - 2, bx + 4, by + 2, 18, fb_rgb(22, 24, 28));
    /* 准星 */
    bar(fb, bx + 6, by - 10, bx + 9, by - 6, 5, fb_rgb(96, 102, 112));

    if (w->muzzle > 0.0) {
        double t = w->muzzle / 0.10;
        int mx = (int)bx - 4, my = (int)by;
        int r  = (int)(15 * t);
        int i, j;

        for (j = -r; j <= r; j++) {
            for (i = -r; i <= r; i++) {
                double d = sqrt((double)(i * i + j * j));
                uint32_t c;
                if (d > r) continue;
                if (d < r * 0.34)      c = fb_rgb(255, 255, 252);
                else if (d < r * 0.62) c = fb_rgb(255, 240, 170);
                else                   c = fb_rgb(252, 176, 60);
                fb_put(fb, mx + i, my + j, c);
            }
        }
        /* 四道尖刺 */
        for (i = 1; i <= r + 8; i++) {
            int a = 255 - i * 4;
            if (a < 60) a = 60;
            fb_put(fb, mx + i, my,     fb_rgb(255, a + 70, 90));
            fb_put(fb, mx - i, my,     fb_rgb(255, a + 70, 90));
            fb_put(fb, mx, my + i,     fb_rgb(255, a + 70, 90));
            fb_put(fb, mx, my - i,     fb_rgb(255, a + 70, 90));
        }
        fb_put(fb, mx, my, fb_rgb(255, 255, 240));
    }
}

/* ---------------- 入口 ---------------- */

void render_frame(fb_t *fb, const world_t *w)
{
    cam_t cam;

    if (!lut_ready) build_lut();
    if (fb->w > MAX_W || fb->w <= 0) return;

    /* 屏震做成轻微摇头，比平移整幅画面自然得多 */
    double yaw = 0.0;
    if (w->shake > 0.0) yaw = sin(w->time * 61.0) * w->shake * 0.02;

    make_cam(w, &cam, yaw);

    draw_planes(fb, w, &cam);
    draw_walls(fb, w, &cam);
    draw_sprites(fb, w, &cam);
    draw_weapon(fb, w);

    if (w->flash_red > 0.0) {
        int a = (int)(w->flash_red * 150.0);
        if (a > 0) fb_tint(fb, fb_rgb(190, 30, 30), a);
    }
    if (w->flash_green > 0.0) {
        int a = (int)(w->flash_green * 120.0);
        if (a > 0) fb_tint(fb, fb_rgb(60, 210, 120), a);
    }
}
