/*
 * level.c - 程序化关卡生成
 *
 * 生成步骤：
 *   1. 把地图切成 3x3 个 8x8 的格子，每个格子里随机放一个 4~6 格的房间
 *   2. 用 L 形走廊把左右、上下相邻的房间连起来（网格生成树，天然连通）
 *   3. 随机加几条环路，免得走来走去只有一条道
 *   4. 按主题给墙体分配材质，在一格厚的墙上贴几扇装饰门
 *   5. 找出离出生点最远的房间放传送门，再往其余房间撒敌人和补给
 *   6. 用 BFS 验证出生点确实能走到传送门，不通就补一条走廊兜底
 */
#include "level.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct { int x0, y0, x1, y1; } room_t;

/* 15 关的参数表，每 5 关一个章节。
 * 玩家能明显感觉到：怪变多、变硬、跑得快、咬得疼；
 * 每章第 5 关守着一只 Boss，跨章节时连墙面和地面的配色都换掉。 */
static const level_def_t LEVELS[LEVEL_MAX] = {
    /* ---------------- 第一章 · 灰石地牢 ---------------- */
    { "灰石地牢",   "清光敌人，走进绿色传送门",       0, 0,  4, 100.0, 1.55, 12.0, 0, "",         0.0 },
    { "苔藓洞窟",   "洞里的东西比上面更耐打",         0, 1,  5, 130.0, 1.70, 14.0, 0, "",         0.0 },
    { "赤砖墓道",   "砖墙背后藏着更多东西",           0, 2,  6, 160.0, 1.85, 16.0, 0, "",         0.0 },
    { "铁门回廊",   "注意拐角，它们会绕后",           0, 3,  7, 200.0, 2.00, 18.0, 0, "",         0.0 },
    { "深渊王座",   "击败守门的深渊之主，才能逃出去", 0, 4,  5, 230.0, 2.05, 20.0, 1, "深渊之主", 520.0 },

    /* ---------------- 第二章 · 熔火矿脉 ---------------- */
    { "熔岩裂口",   "脚下的缝里全是岩浆，别停",       1, 5,  8, 230.0, 2.10, 21.0, 0, "",         0.0 },
    { "灰烬矿道",   "烧焦的矿车后面有东西在动",       1, 5,  9, 260.0, 2.15, 22.0, 0, "",         0.0 },
    { "熔炉大厅",   "这里的热浪能把人烤干",           1, 6,  9, 290.0, 2.20, 23.0, 0, "",         0.0 },
    { "岩浆回廊",   "它们比你更熟悉这片火海",         1, 6, 10, 320.0, 2.25, 24.0, 0, "",         0.0 },
    { "熔核祭坛",   "熔核巨像醒了，它守着出口",       1, 6,  6, 340.0, 2.30, 26.0, 1, "熔核巨像", 720.0 },

    /* ---------------- 第三章 · 霜寂深渊 ---------------- */
    { "霜蚀岩窟",   "呼吸都结冰了，速战速决",         2, 7, 10, 350.0, 2.30, 25.0, 0, "",         0.0 },
    { "寒晶长廊",   "冰面会反光，别被晃了眼",         2, 7, 11, 380.0, 2.35, 26.0, 0, "",         0.0 },
    { "虚空回廊",   "这里的黑暗是有重量的",           2, 8, 11, 410.0, 2.40, 27.0, 0, "",         0.0 },
    { "星陨前庭",   "再往前就是它沉睡的地方",         2, 8, 12, 440.0, 2.45, 28.0, 0, "",         0.0 },
    { "终焉深渊",   "击败深渊主宰，你就能离开这里",   2, 8,  7, 470.0, 2.50, 30.0, 1, "深渊主宰", 980.0 }
};

static const char *CHAPTER_NAMES[CHAPTER_MAX] = {
    "第一章 · 灰石地牢",
    "第二章 · 熔火矿脉",
    "第三章 · 霜寂深渊"
};

const level_def_t *level_def(int level)
{
    if (level < 1) level = 1;
    if (level > LEVEL_MAX) level = LEVEL_MAX;
    return &LEVELS[level - 1];
}

int level_chapter_of(int level)
{
    int ch;
    if (level < 1) level = 1;
    if (level > LEVEL_MAX) level = LEVEL_MAX;
    ch = (level - 1) / LEVELS_PER_CHAPTER;
    if (ch < 0) ch = 0;
    if (ch >= CHAPTER_MAX) ch = CHAPTER_MAX - 1;
    return ch;
}

const char *level_chapter_name(int chapter)
{
    if (chapter < 0) chapter = 0;
    if (chapter >= CHAPTER_MAX) chapter = CHAPTER_MAX - 1;
    return CHAPTER_NAMES[chapter];
}

/* ---------------- 随机数 ---------------- */

static unsigned int g_rs;

static unsigned int rnd(void)
{
    g_rs ^= g_rs << 13;
    g_rs ^= g_rs >> 17;
    g_rs ^= g_rs << 5;
    return g_rs;
}

static int rr(int lo, int hi)
{
    if (hi <= lo) return lo;
    return lo + (int)(rnd() % (unsigned int)(hi - lo + 1));
}

/* 坐标哈希，用来让相邻墙块拿到同一个材质，画面不会碎成马赛克 */
static int hash2(int x, int y)
{
    unsigned int h = (unsigned int)(x * 374761393 + y * 668265263);
    h = (h ^ (h >> 13)) * 1274126177u;
    return (int)((h ^ (h >> 16)) % 1000u);
}

/* ---------------- 地图雕刻 ---------------- */

static void set_floor(world_t *w, int x, int y)
{
    if (x < 1 || y < 1 || x >= MAP_W - 1 || y >= MAP_H - 1) return;
    w->map[y][x] = 0;
}

static void carve_rect(world_t *w, int x0, int y0, int x1, int y1)
{
    int x, y;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++)
            set_floor(w, x, y);
}

static void carve_h(world_t *w, int xa, int xb, int y, int th)
{
    int x, k, t;
    if (xa > xb) { t = xa; xa = xb; xb = t; }
    for (x = xa; x <= xb; x++)
        for (k = 0; k < th; k++)
            set_floor(w, x, y + k);
}

static void carve_v(world_t *w, int ya, int yb, int x, int th)
{
    int y, k, t;
    if (ya > yb) { t = ya; ya = yb; yb = t; }
    for (y = ya; y <= yb; y++)
        for (k = 0; k < th; k++)
            set_floor(w, x + k, y);
}

/* 两房间之间挖一条 L 形走廊，拐角方向随机 */
static void link_rooms(world_t *w, const room_t *a, const room_t *b, int th)
{
    int ax = (a->x0 + a->x1) / 2, ay = (a->y0 + a->y1) / 2;
    int bx = (b->x0 + b->x1) / 2, by = (b->y0 + b->y1) / 2;

    if (rnd() & 1) {
        carve_h(w, ax, bx, ay, th);
        carve_v(w, ay, by, bx, th);
    } else {
        carve_v(w, ay, by, ax, th);
        carve_h(w, ax, bx, by, th);
    }
}

/* ---------------- 墙体材质 ---------------- */

static void paint_walls(world_t *w, int theme, int level)
{
    int x, y, doors = 0;
    int door_tile = (theme >= 7) ? 8 : 4;         /* 冰窟里换成寒铁门 */
    int max_doors = (theme == 3 || theme == 6 || theme == 8) ? 10 : 7;

    for (y = 0; y < MAP_H; y++) {
        for (x = 0; x < MAP_W; x++) {
            int  h, t;

            if (w->map[y][x] == 0) continue;

            h = hash2(x / 3, y / 3) % 100;
            switch (theme) {
            case 1:  t = (h < 62) ? 3 : (h < 92 ? 1 : 2); break;   /* 苔洞 */
            case 2:  t = (h < 62) ? 2 : (h < 92 ? 1 : 3); break;   /* 砖窑 */
            case 3:  t = (h < 46) ? 1 : (h < 90 ? 2 : 3); break;   /* 铁厅 */
            case 4:  t = (h < 42) ? 3 : (h < 82 ? 1 : 2); break;   /* 深渊 */
            case 5:  t = (h < 70) ? 5 : (h < 92 ? 2 : 1); break;   /* 熔岩浅层 */
            case 6:  t = (h < 54) ? 5 : (h < 86 ? 2 : 1); break;   /* 熔岩深处 */
            case 7:  t = (h < 78) ? 6 : (h < 94 ? 1 : 7); break;   /* 冰窟 */
            case 8:  t = (h < 60) ? 7 : (h < 88 ? 6 : 1); break;   /* 虚空 */
            default: t = (h < 68) ? 1 : (h < 90 ? 2 : 3); break;   /* 石牢 */
            }
            w->map[y][x] = t;
        }
    }

    /* 只在一格厚、并且两侧都能走的墙上贴装饰门，纯装饰，
       门和墙一样拦人，不会把路封死 */
    for (y = 1; y < MAP_H - 1 && doors < max_doors; y++) {
        for (x = 1; x < MAP_W - 1 && doors < max_doors; x++) {
            int up, dn, lf, rt, vert, horz;

            if (w->map[y][x] == 0) continue;
            up = (w->map[y - 1][x] == 0);
            dn = (w->map[y + 1][x] == 0);
            lf = (w->map[y][x - 1] == 0);
            rt = (w->map[y][x + 1] == 0);
            vert = up && dn && !lf && !rt;
            horz = lf && rt && !up && !dn;

            if ((vert || horz) && (rnd() % 100) < 40) {
                w->map[y][x] = door_tile;
                doors++;
            }
        }
    }

    (void)level;
}

/* ---------------- 地面格子表 ---------------- */

#define MAX_CELLS (MAP_W * MAP_H)

static int g_cx[MAX_CELLS], g_cy[MAX_CELLS], g_cn;
static int g_order[MAX_CELLS];

static void collect_floor(const world_t *w)
{
    int x, y, i;

    g_cn = 0;
    for (y = 0; y < MAP_H; y++)
        for (x = 0; x < MAP_W; x++)
            if (w->map[y][x] == 0) {
                g_cx[g_cn] = x;
                g_cy[g_cn] = y;
                g_cn++;
            }

    for (i = 0; i < g_cn; i++) g_order[i] = i;
    for (i = g_cn - 1; i > 0; i--) {          /* Fisher-Yates 洗牌 */
        int j = rr(0, i);
        int t = g_order[i];
        g_order[i] = g_order[j];
        g_order[j] = t;
    }
}

/* ---------------- 连通性 ---------------- */

static int reachable(const world_t *w, int sx, int sy, int tx, int ty)
{
    static unsigned char seen[MAP_H][MAP_W];
    static short qx[MAP_H * MAP_W], qy[MAP_H * MAP_W];
    int head = 0, tail = 0;

    memset(seen, 0, sizeof(seen));
    if (sx < 0 || sy < 0 || sx >= MAP_W || sy >= MAP_H) return 0;
    if (w->map[sy][sx] != 0) return 0;

    seen[sy][sx] = 1;
    qx[tail] = (short)sx;
    qy[tail] = (short)sy;
    tail++;

    while (head < tail) {
        int x = qx[head], y = qy[head];
        int d;
        head++;

        if (x == tx && y == ty) return 1;

        for (d = 0; d < 4; d++) {
            int nx = x + ((d == 0) - (d == 1));
            int ny = y + ((d == 2) - (d == 3));
            if (nx < 0 || ny < 0 || nx >= MAP_W || ny >= MAP_H) continue;
            if (seen[ny][nx] || w->map[ny][nx] != 0) continue;
            seen[ny][nx] = 1;
            qx[tail] = (short)nx;
            qy[tail] = (short)ny;
            tail++;
        }
    }
    return 0;
}

/* ---------------- 生成入口 ---------------- */

void level_build(world_t *w, int level)
{
    const level_def_t *def = level_def(level);
    room_t rooms[9];
    int    cx, cy, i, placed;
    int    corr_w = (level >= 3) ? 2 : 1;
    int    start_room = 0, exit_room = 0;
    double bestd = -1.0;

    g_rs = 0x9E3779B9u ^ ((unsigned int)level * 2654435761u);
    if (g_rs == 0) g_rs = 12345u;

    w->chapter = def->chapter;

    /* 1. 清空成实心墙，再挖房间 */
    memset(w->map, 0, sizeof(w->map));
    for (cy = 0; cy < MAP_H; cy++)
        for (cx = 0; cx < MAP_W; cx++)
            w->map[cy][cx] = 1;

    for (cy = 0; cy < 3; cy++) {
        for (cx = 0; cx < 3; cx++) {
            int basex = cx * 8 + 1, basey = cy * 8 + 1;
            int rw = rr(4, 6), rh = rr(4, 6);
            int ox = basex + rr(0, 6 - rw);
            int oy = basey + rr(0, 6 - rh);
            room_t *r = &rooms[cy * 3 + cx];

            r->x0 = ox;
            r->y0 = oy;
            r->x1 = ox + rw - 1;
            r->y1 = oy + rh - 1;
            carve_rect(w, r->x0, r->y0, r->x1, r->y1);
        }
    }

    /* 2. 相邻房间连走廊 */
    for (cy = 0; cy < 3; cy++) {
        for (cx = 0; cx < 3; cx++) {
            int idx = cy * 3 + cx;
            if (cx < 2) link_rooms(w, &rooms[idx], &rooms[idx + 1], corr_w);
            if (cy < 2) link_rooms(w, &rooms[idx], &rooms[idx + 3], corr_w);
            /* 多挖几条环路，路网不那么单调 */
            if (cx < 2 && cy < 2 && (rnd() % 100) < 35)
                link_rooms(w, &rooms[idx], &rooms[idx + 4], corr_w);
        }
    }

    /* 3. 大房间的角落里立柱子，增加遮挡与纵深 */
    for (i = 0; i < 9; i++) {
        room_t *r = &rooms[i];
        if (r->x1 - r->x0 >= 5 && r->y1 - r->y0 >= 5 && (rnd() % 100) < 70) {
            w->map[r->y0 + 1][r->x0 + 1] = 1;
            if (rnd() & 1) w->map[r->y1 - 1][r->x1 - 1] = 1;
        }
    }

    paint_walls(w, def->theme, level);

    /* 4. 出生点放在 0 号房间中心，出口放在离它最远的房间 */
    {
        room_t *r = &rooms[start_room];
        w->px = (r->x0 + r->x1) / 2 + 0.5;
        w->py = (r->y0 + r->y1) / 2 + 0.5;
    }

    for (i = 1; i < 9; i++) {
        room_t *r = &rooms[i];
        double dx = (r->x0 + r->x1) * 0.5 - w->px;
        double dy = (r->y0 + r->y1) * 0.5 - w->py;
        double d  = dx * dx + dy * dy;
        if (d > bestd) {
            bestd = d;
            exit_room = i;
        }
    }

    {
        room_t *r = &rooms[exit_room];
        w->exit_x = (r->x0 + r->x1) / 2 + 0.5;
        w->exit_y = (r->y0 + r->y1) / 2 + 0.5;
    }

    /* 万一不连通（柱子、走廊随机性导致），直接补一条走廊 */
    if (!reachable(w, (int)w->px, (int)w->py, (int)w->exit_x, (int)w->exit_y)) {
        carve_h(w, (int)w->px, (int)w->exit_x, (int)w->py, 1);
        carve_v(w, (int)w->py, (int)w->exit_y, (int)w->exit_x, 1);
    }

    /* 5. 摆实体 */
    w->ent_n = 0;
    memset(w->ents, 0, sizeof(w->ents));
    w->enemies_left = 0;
    w->boss_alive   = 0;
    w->boss_hp      = 0.0;
    w->boss_max     = 0.0;

    world_add_ent(w, ENT_PORTAL, w->exit_x, w->exit_y);

    collect_floor(w);

    /* 敌人：随机撒在离出生点足够远的地面上 */
    placed = 0;
    for (i = 0; i < g_cn && placed < def->enemies; i++) {
        int idx = g_order[i];
        double ex = g_cx[idx] + 0.5, ey = g_cy[idx] + 0.5;
        double dx = ex - w->px, dy = ey - w->py;

        if (dx * dx + dy * dy < 42.0) continue;                      /* 别贴脸刷怪 */
        if (fabs(ex - w->exit_x) < 1.2 && fabs(ey - w->exit_y) < 1.2) continue;

        if (world_add_ent(w, ENT_ENEMY, ex, ey) == 0) {
            int k = w->ent_n - 1;
            w->ents[k].hp    = def->hp;
            w->ents[k].speed = def->speed;
            w->ents[k].dmg   = def->dmg;
            w->ents[k].scale = 1.0;
            placed++;
        }
    }

    /* Boss：守在传送门旁边，明显更大一圈，越往后的章节越难缠 */
    if (def->boss) {
        double bx = w->exit_x, by = w->exit_y - 1.3;
        double bhp = def->boss_hp > 0.0 ? def->boss_hp : 520.0;
        if (fabs(bx - w->px) < 2.0 && fabs(by - w->py) < 2.0) by = w->exit_y + 1.3;

        if (world_add_ent(w, ENT_ENEMY, bx, by) == 0) {
            int k = w->ent_n - 1;
            w->ents[k].hp    = bhp;
            w->ents[k].speed = 1.45 + 0.10 * def->chapter;
            w->ents[k].dmg   = 26.0 + 4.0 * def->chapter;
            w->ents[k].scale = 1.75 + 0.10 * def->chapter;
            w->ents[k].big   = 1;
            w->boss_alive = 1;
            w->boss_hp    = bhp;
            w->boss_max   = bhp;
        }
    }

    /* 补给 */
    {
        int coins  = 4 + level;
        int potion = 2 + (level >= 4 ? 1 : 0);
        int ammo   = 3;

        for (i = 0, placed = 0; i < g_cn && placed < coins; i++) {
            int idx = g_order[(i * 7 + 3) % g_cn];
            double ex = g_cx[idx] + 0.5, ey = g_cy[idx] + 0.5;
            if (fabs(ex - w->exit_x) < 1.0 && fabs(ey - w->exit_y) < 1.0) continue;
            if (world_add_ent(w, ENT_COIN, ex, ey) == 0) placed++;
        }
        for (i = 0, placed = 0; i < g_cn && placed < potion; i++) {
            int idx = g_order[(i * 11 + 5) % g_cn];
            double ex = g_cx[idx] + 0.5, ey = g_cy[idx] + 0.5;
            if (fabs(ex - w->exit_x) < 1.0 && fabs(ey - w->exit_y) < 1.0) continue;
            if (world_add_ent(w, ENT_POTION, ex, ey) == 0) placed++;
        }
        for (i = 0, placed = 0; i < g_cn && placed < ammo; i++) {
            int idx = g_order[(i * 13 + 9) % g_cn];
            double ex = g_cx[idx] + 0.5, ey = g_cy[idx] + 0.5;
            if (fabs(ex - w->exit_x) < 1.0 && fabs(ey - w->exit_y) < 1.0) continue;
            if (world_add_ent(w, ENT_AMMO, ex, ey) == 0) placed++;
        }
    }

    /* 6. 面朝出口方向开局，省得玩家一进来不知道该往哪走 */
    w->pa = atan2(w->exit_y - w->py, w->exit_x - w->px);
}
