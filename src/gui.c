/*
 * gui.c - 窗口外壳与 HUD
 *
 * 分工：
 *   render.c  负责往 480x300 的帧缓冲里画 3D 画面（纯计算，不碰窗口）
 *   world.c   负责规则：移动、碰撞、战斗、关卡推进
 *   gui.c     负责开窗口、收键盘鼠标、把帧缓冲放大 2 倍贴到窗口，
 *             再用 GDI 在上面画血条、小地图、准星、暂停菜单
 *
 * 这样拆的好处是文字用 GDI 绘制，中文清晰不糊；3D 画面按 480x300 渲染，
 * 放大后天然带一层复古颗粒感，同时把每帧的像素计算量压到四分之一。
 */
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "fb.h"
#include "level.h"
#include "render.h"
#include "tex.h"
#include "world.h"

#define WIN_W 960
#define WIN_H 600
#define FB_W  480
#define FB_H  300
#define SCALE 2

/* ---------------- 全局状态 ---------------- */

static HWND     g_hwnd;
static HDC      g_memdc;          /* 显存里那张 960x600 的画布 */
static HBITMAP  g_dib;
static void    *g_bits;
static fb_t     g_fb;             /* 480x300 的 3D 帧缓冲 */
static world_t  g_w;
static input_t  g_in;

static int      g_keys[256];
static int      g_mouse_down;
static int      g_captured;
static POINT    g_center;
static double   g_mouse_dx;
static double   g_last_time;

/* 暂停菜单 */
static int      g_menu_sel;
#define MENU_N 3

/* 全屏（F11）：记下切之前的样子，退出全屏时原样还原 */
static int      g_full;
static LONG     g_saved_style;
static WINDOWPLACEMENT g_saved_wp;

/* 缓存画刷，避免每帧创建几百个 GDI 对象 */
static HBRUSH   br_wall, br_floor, br_player, br_enemy, br_exit;
static HBRUSH   br_bar_bg, br_bar_hp, br_bar_ammo, br_shadow;
static HBRUSH   br_sel, br_boss;

static HFONT    f_title, f_h1, f_num, f_ui, f_small, f_tiny;

/* ---------------- 小工具 ---------------- */

static double now_sec(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

static HFONT mkfont(int px, int weight, const wchar_t *face)
{
    return CreateFontW(px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET,
                       OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

static void box(HDC dc, int x, int y, int w, int h, HBRUSH br)
{
    RECT r;
    r.left = x; r.top = y; r.right = x + w; r.bottom = y + h;
    FillRect(dc, &r, br);
}

/* align: 0 左对齐 1 居中 2 右对齐 */
static void text(HDC dc, int x, int y, const wchar_t *s, COLORREF c,
                 HFONT f, int align)
{
    HFONT old;
    SIZE  sz;
    int   w;

    if (!s || !*s) return;
    old = (HFONT)SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);

    GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
    w = sz.cx;
    if (align == 1) x -= w / 2;
    else if (align == 2) x -= w;

    TextOutW(dc, x, y, s, (int)wcslen(s));
    SelectObject(dc, old);
}

static void to_wide(const char *utf8, wchar_t *out, int n)
{
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, n);
}

/* ---------------- 暂停菜单 ---------------- */

static const wchar_t *MENU_TEXT[MENU_N] = {
    L"继 续 游 戏",
    L"重 玩 本 关",
    L"退 出 游 戏"
};

/* 菜单项的位置，绘制与鼠标点击共用同一套计算 */
static void menu_rect(int i, int W, int H, RECT *r)
{
    int bw = 280, bh = 44, gap = 12;
    int top = H / 2 - 10;

    r->left   = W / 2 - bw / 2;
    r->right  = W / 2 + bw / 2;
    r->top    = top + i * (bh + gap);
    r->bottom = r->top + bh;
}

static void release_mouse(void);
static void capture_mouse(HWND hwnd);
static void quit_game(void);

static void retry_level(void)
{
    g_w.hp   = g_w.hp_max;
    g_w.ammo = g_w.ammo_max;
    world_start_level(&g_w, g_w.level);
    g_w.state = ST_PLAY;
    g_last_time = now_sec();
    memset(g_keys, 0, sizeof(g_keys));
}

/* 从第 ch 章（0..2）开头重新开一局。
 * 三章背景完全不同，但正常玩法要从第 1 关一路打过去，
 * 想直接看熔火矿脉或霜寂深渊，就在标题界面按 1 / 2 / 3。 */
static void start_chapter(int ch)
{
    if (ch < 0) ch = 0;
    if (ch >= CHAPTER_MAX) ch = CHAPTER_MAX - 1;

    world_init(&g_w);                                  /* 分数、生命、弹药全部重置 */
    world_start_level(&g_w, ch * LEVELS_PER_CHAPTER + 1);
    g_w.state = ST_PLAY;
    g_last_time = now_sec();
    memset(g_keys, 0, sizeof(g_keys));
    capture_mouse(g_hwnd);
}

static void menu_move(int d)
{
    g_menu_sel = (g_menu_sel + d + MENU_N) % MENU_N;
}

static void menu_choose(int i)
{
    if (i == 0) {                        /* 继续游戏 */
        g_w.state = ST_PLAY;
        g_last_time = now_sec();
        capture_mouse(g_hwnd);
    } else if (i == 1) {                 /* 重玩本关 */
        retry_level();
        capture_mouse(g_hwnd);
    } else {                             /* 退出游戏 */
        quit_game();
    }
}

/* ---------------- HUD ---------------- */

static void draw_minimap(HDC dc, const world_t *w, int x, int y, int cell)
{
    int cx, cy, i;

    box(dc, x - 4, y - 4, MAP_W * cell + 8, MAP_H * cell + 8, br_shadow);

    /* 同一行里连续的同色格子合并成一段，把 576 次绘制调用压到几十次 */
    for (cy = 0; cy < MAP_H; cy++) {
        cx = 0;
        while (cx < MAP_W) {
            int run = 1;
            while (cx + run < MAP_W &&
                   (w->map[cy][cx + run] != 0) == (w->map[cy][cx] != 0)) run++;
            box(dc, x + cx * cell, y + cy * cell, cell * run, cell,
                w->map[cy][cx] ? br_wall : br_floor);
            cx += run;
        }
    }

    /* 传送门一律标出来，方便玩家找路 */
    if (w->exit_x > 0) {
        box(dc, x + (int)(w->exit_x * cell) - 1,
                y + (int)(w->exit_y * cell) - 1, cell - 1, cell - 1, br_exit);
    }

    for (i = 0; i < w->ent_n; i++) {
        const ent_t *e = &w->ents[i];
        if (!e->active || e->type != ENT_ENEMY || e->dying > 0.0) continue;
        if (e->big) continue;                 /* Boss 在血条上单独显示 */
        box(dc, x + (int)(e->x * cell) - 1, y + (int)(e->y * cell) - 1,
            cell - 1, cell - 1, br_enemy);
    }

    box(dc, x + (int)(w->px * cell) - 2, y + (int)(w->py * cell) - 2, 4, 4, br_player);

    /* 朝向短线 */
    {
        int px = x + (int)(w->px * cell);
        int py = y + (int)(w->py * cell);
        int len = cell * 2;
        int k;
        for (k = 1; k <= len; k++) {
            int sx = px + (int)(cos(w->pa) * k);
            int sy = py + (int)(sin(w->pa) * k);
            if (sx < 0 || sy < 0) break;
            SetPixelV(dc, sx, sy, RGB(150, 240, 180));
        }
    }
}

static void draw_crosshair(HDC dc, int W, int H)
{
    int cx = W / 2, cy = H / 2;
    int i;

    for (i = 3; i < 11; i++) {
        SetPixelV(dc, cx + i, cy, RGB(240, 244, 250));
        SetPixelV(dc, cx - i, cy, RGB(240, 244, 250));
        SetPixelV(dc, cx, cy + i, RGB(240, 244, 250));
        SetPixelV(dc, cx, cy - i, RGB(240, 244, 250));
    }
    SetPixelV(dc, cx, cy, RGB(255, 210, 90));
}

static void draw_hud(HDC dc, const world_t *w, int W, int H)
{
    wchar_t buf[128], msg[128], name[64], chname[64];

    /* --- 左上：分数 --- */
    text(dc, 28, 20, L"分数", RGB(168, 176, 190), f_small, 0);
    swprintf(buf, 128, L"%d", w->score);
    text(dc, 28, 36, buf, RGB(246, 248, 252), f_num, 0);

    /* --- 中间：关卡 --- */
    to_wide(w->level_name ? w->level_name : "", name, 64);
    swprintf(buf, 128, L"第 %d / %d 关 · %ls", w->level, LEVEL_MAX, name);
    text(dc, W / 2, 22, buf, RGB(250, 214, 130), f_ui, 1);

    /* --- 中间：章节 + 关卡内用时 --- */
    to_wide(level_chapter_name(level_chapter_of(w->level)), chname, 64);
    swprintf(buf, 128, L"%ls    %.0f 秒", chname, w->level_time);
    text(dc, W / 2, 46, buf, RGB(150, 158, 172), f_small, 1);

    /* --- 右上：剩余敌人 --- */
    text(dc, W - 28, 20, L"剩余敌人", RGB(168, 176, 190), f_small, 2);
    swprintf(buf, 128, L"%d", w->enemies_left);
    text(dc, W - 28, 36, buf, w->enemies_left ? RGB(246, 160, 150) : RGB(150, 240, 180),
         f_num, 2);

    /* --- Boss 血条 --- */
    if (w->boss_alive > 0.0 && w->boss_max > 0.0) {
        int bw = 300, bh = 12;
        int bx = W / 2 - bw / 2, by = H - 92;
        double r = w->boss_hp / w->boss_max;

        if (r < 0.0) r = 0.0;
        to_wide(level_def(w->level)->boss_name, name, 64);
        text(dc, bx, by - 20, name, RGB(220, 160, 230), f_small, 0);
        box(dc, bx, by, bw, bh, br_bar_bg);
        box(dc, bx + 2, by + 2, (int)((bw - 4) * r), bh - 4, br_boss);
    }

    /* --- 左下：生命条 --- */
    {
        int bw = 220, bh = 16, bx = 28, by = H - 62;
        int fill = (int)(bw * (w->hp / w->hp_max));

        swprintf(buf, 128, L"生命  %d", (int)(w->hp + 0.5));
        text(dc, bx, by - 26, buf, RGB(226, 232, 240), f_ui, 0);

        box(dc, bx, by, bw, bh, br_bar_bg);
        if (fill > 0) {
            HBRUSH hb = br_bar_hp;
            if (w->hp < w->hp_max * 0.32) hb = CreateSolidBrush(RGB(220, 72, 62));
            box(dc, bx + 2, by + 2, fill - 4 > 0 ? fill - 4 : 0, bh - 4, hb);
            if (hb != br_bar_hp) DeleteObject(hb);
        }
    }

    /* --- 左下第二行：弹药 --- */
    swprintf(buf, 128, L"弹药  %d / %d", w->ammo, w->ammo_max);
    text(dc, 28, H - 36, buf, RGB(226, 232, 240), f_ui, 0);

    /* --- 底部中间：操作提示 --- */
    text(dc, W / 2, H - 34, L"WASD 移动    左键 开火    Shift 奔跑    Esc 菜单",
         RGB(150, 158, 172), f_small, 1);

    /* --- 右下：小地图 --- */
    draw_minimap(dc, w, W - 148, H - 148, 5);

    /* --- 中间：提示消息（暂停时不画，免得压住菜单标题） --- */
    if (w->state == ST_PLAY && w->msg_t > 0.0 && w->msg[0]) {
        int a = (int)(w->msg_t * 255.0);
        if (a > 255) a = 255;
        to_wide(w->msg, msg, 128);
        text(dc, W / 2 + 1, (int)(H * 0.30) + 1, msg, RGB(20, 20, 20), f_h1, 1);
        text(dc, W / 2, (int)(H * 0.30), msg,
             RGB(255, 226 - (255 - a) / 4, 150), f_h1, 1);
    }

    draw_crosshair(dc, W, H);
}

/* ---------------- 覆盖层 ---------------- */

static void overlay(HDC dc, const world_t *w, int W, int H)
{
    wchar_t buf[128], name[64], chname[64];

    if (w->state == ST_PLAY) return;

    if (w->state == ST_READY) {
        text(dc, W / 2, H / 2 - 132, L"地 牢 逃 逸", RGB(246, 248, 252), f_title, 1);
        text(dc, W / 2, H / 2 - 90, L"纯 C 手写光线投射 · 无引擎 · 无贴图资源 · 十五章闯关",
             RGB(150, 200, 170), f_ui, 1);

        text(dc, W / 2, H / 2 - 40, L"W A S D   移动 / 侧移", RGB(230, 234, 240), f_ui, 1);
        text(dc, W / 2, H / 2 - 10, L"鼠标      转向（点击窗口锁定指针）", RGB(230, 234, 240), f_ui, 1);
        text(dc, W / 2, H / 2 + 20, L"鼠标左键  开火", RGB(230, 234, 240), f_ui, 1);
        text(dc, W / 2, H / 2 + 50, L"Shift  奔跑      R  重新开始      Esc  菜单 / 退出",
             RGB(230, 234, 240), f_ui, 1);
        text(dc, W / 2, H / 2 + 78, L"F11  全屏（窗口拉多大画面就铺多大，不变形）",
             RGB(196, 204, 216), f_small, 1);

        to_wide(level_chapter_name(level_chapter_of(w->level)), chname, 64);
        swprintf(buf, 128, L"%ls   第 %d 关", chname, w->level);
        text(dc, W / 2, H / 2 + 108, buf, RGB(250, 210, 120), f_ui, 1);
        text(dc, W / 2, H / 2 + 132, L"三章共 15 关，每章尽头守着一只 Boss",
             RGB(180, 188, 200), f_small, 1);
        text(dc, W / 2, H / 2 + 160, L"1 / 2 / 3   直接跳到第一 / 二 / 三章",
             RGB(150, 200, 170), f_ui, 1);
        text(dc, W / 2, H / 2 + 190, L"点击窗口开始", RGB(150, 200, 170), f_h1, 1);
    } else if (w->state == ST_PAUSE) {
        int i;

        text(dc, W / 2, H / 2 - 132, L"已 暂 停", RGB(246, 248, 252), f_title, 1);
        to_wide(w->level_name ? w->level_name : "", name, 64);
        swprintf(buf, 128, L"第 %d / %d 关 · %ls", w->level, LEVEL_MAX, name);
        text(dc, W / 2, H / 2 - 84, buf, RGB(160, 196, 176), f_ui, 1);

        for (i = 0; i < MENU_N; i++) {
            RECT r;
            menu_rect(i, W, H, &r);

            if (i == g_menu_sel) {
                box(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, br_sel);
                text(dc, W / 2, r.top + 9, MENU_TEXT[i], RGB(18, 22, 26), f_h1, 1);
            } else {
                text(dc, W / 2, r.top + 9, MENU_TEXT[i], RGB(214, 220, 230), f_h1, 1);
            }
        }

        text(dc, W / 2, H - 74, L"↑ ↓ 选择      Enter 确定      Esc 继续游戏",
             RGB(150, 158, 172), f_small, 1);
        text(dc, W / 2, H - 50, L"也可以直接用鼠标点选",
             RGB(120, 128, 142), f_small, 1);
    } else if (w->state == ST_WIN) {
        text(dc, W / 2, H / 2 - 110, L"逃 出 地 牢", RGB(150, 240, 180), f_title, 1);
        text(dc, W / 2, H / 2 - 58, L"三章十五关全部通过", RGB(180, 210, 190), f_ui, 1);

        swprintf(buf, 128, L"最终得分   %d", w->score);
        text(dc, W / 2, H / 2 - 16, buf, RGB(246, 248, 252), f_num, 1);
        swprintf(buf, 128, L"总用时 %.1f 秒    击杀 %d    命中率 %d%%",
                 w->time, w->kills, w->shots ? (w->hits * 100 / w->shots) : 0);
        text(dc, W / 2, H / 2 + 24, buf, RGB(180, 188, 200), f_ui, 1);
        text(dc, W / 2, H / 2 + 74, L"按 R 再玩一次", RGB(150, 200, 170), f_h1, 1);
        text(dc, W / 2, H / 2 + 108, L"Esc 打开菜单（可退出游戏）", RGB(140, 148, 162), f_small, 1);
    } else if (w->state == ST_DEAD) {
        text(dc, W / 2, H / 2 - 96, L"你 被 吞 噬 了", RGB(236, 110, 100), f_title, 1);
        swprintf(buf, 128, L"得分 %d    击杀 %d", w->score, w->kills);
        text(dc, W / 2, H / 2 - 28, buf, RGB(230, 234, 240), f_num, 1);
        text(dc, W / 2, H / 2 + 28, L"按 R 从本关重试", RGB(150, 200, 170), f_h1, 1);
        text(dc, W / 2, H / 2 + 62, L"Esc 打开菜单（可退出游戏）", RGB(140, 148, 162), f_small, 1);
    }
}

/* ---------------- 画面合成 ---------------- */

/* 3D 帧缓冲 2 倍放大到显存画布 */
static void upscale(void)
{
    uint32_t *dst = (uint32_t *)g_bits;
    int x, y;

    for (y = 0; y < WIN_H; y++) {
        const uint32_t *src = g_fb.px + (size_t)(y / SCALE) * FB_W;
        uint32_t *d = dst + (size_t)y * WIN_W;
        for (x = 0; x < WIN_W; x++) d[x] = src[x / SCALE];
    }
}

static void compose(void)
{
    /* 非游戏状态把 3D 层压暗，HUD 与覆盖层文字仍然清晰 */
    if (g_w.state != ST_PLAY) fb_tint(&g_fb, fb_rgb(0, 0, 0), 158);

    upscale();

    /* 开始界面与暂停菜单只留覆盖层文字，HUD 收起来更干净 */
    if (g_w.state == ST_PLAY || g_w.state == ST_DEAD || g_w.state == ST_WIN)
        draw_hud(g_memdc, &g_w, WIN_W, WIN_H);
    overlay(g_memdc, &g_w, WIN_W, WIN_H);
}

/* 计算画布在窗口里的摆放：等比缩放、居中。
 * 窗口偏窄就宽度顶满、上下留边；偏扁就高度顶满、左右留边。
 * present() 和鼠标点击换算共用这一份，两处的坐标才一定对得上 */
static void layout(int *cw, int *ch, int *dw, int *dh, int *dx, int *dy)
{
    if (*cw * WIN_H <= *ch * WIN_W) {
        *dw = *cw;
        *dh = *cw * WIN_H / WIN_W;
    } else {
        *dh = *ch;
        *dw = *ch * WIN_W / WIN_H;
    }
    if (*dw < 1) *dw = 1;
    if (*dh < 1) *dh = 1;
    *dx = (*cw - *dw) / 2;
    *dy = (*ch - *dh) / 2;
}

/* 窗口客户区坐标 → 960x600 画布坐标。窗口放大以后，
   菜单按钮的位置也跟着放大，点击必须换算回来才点得中 */
static void client_to_canvas(int *x, int *y)
{
    RECT cr;
    int cw, ch, dw, dh, dx, dy;

    GetClientRect(g_hwnd, &cr);
    cw = cr.right;
    ch = cr.bottom;
    if (cw <= 0 || ch <= 0) return;

    layout(&cw, &ch, &dw, &dh, &dx, &dy);

    *x = (*x - dx) * WIN_W / dw;
    *y = (*y - dy) * WIN_H / dh;
    if (*x < 0) *x = 0;
    if (*y < 0) *y = 0;
    if (*x > WIN_W - 1) *x = WIN_W - 1;
    if (*y > WIN_H - 1) *y = WIN_H - 1;
}

static void present(void)
{
    int cw, ch, dw, dh, dx, dy;
    HDC dc;
    RECT cr;

    GetClientRect(g_hwnd, &cr);
    cw = cr.right;
    ch = cr.bottom;
    if (cw <= 0 || ch <= 0) return;
    if (IsIconic(g_hwnd)) return;        /* 最小化了就别白算这一帧 */

    compose();

    /* 960x600 的画布等比铺到窗口里，居中，剩下的边补黑。
       窗口拉多大画面就铺多大，不会再缩在左上角 */
    layout(&cw, &ch, &dw, &dh, &dx, &dy);

    dc = GetDC(g_hwnd);

    /* 先刷留边，否则上一帧的画面会残在黑边里 */
    if (dx > 0) {
        PatBlt(dc, 0, 0, dx, ch, BLACKNESS);
        PatBlt(dc, dx + dw, 0, cw - dx - dw, ch, BLACKNESS);
    }
    if (dy > 0) {
        PatBlt(dc, 0, 0, cw, dy, BLACKNESS);
        PatBlt(dc, 0, dy + dh, cw, ch - dy - dh, BLACKNESS);
    }

    if (dw == WIN_W && dh == WIN_H) {
        BitBlt(dc, dx, dy, WIN_W, WIN_H, g_memdc, 0, 0, SRCCOPY);
    } else {
        /* 整数倍放大保留像素棱角，非整数倍用 HALFTONE 平滑，
           否则放大后满屏都是台阶状的色块 */
        if (dw % WIN_W == 0 && dh % WIN_H == 0) {
            SetStretchBltMode(dc, COLORONCOLOR);
        } else {
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, NULL);
        }
        StretchBlt(dc, dx, dy, dw, dh, g_memdc, 0, 0, WIN_W, WIN_H, SRCCOPY);
    }

    ReleaseDC(g_hwnd, dc);
}

/* ---------------- 每帧推进 ---------------- */

static void tick(void)
{
    double now = now_sec();
    double dt  = now - g_last_time;

    if (dt < 0.0) dt = 0.0;
    if (dt > 0.1) dt = 0.1;
    g_last_time = now;

    g_in.fwd   = g_keys['W'] || g_keys[VK_UP];
    g_in.back  = g_keys['S'] || g_keys[VK_DOWN];
    g_in.left  = g_keys['A'];
    g_in.right = g_keys['D'];
    g_in.tl    = g_keys[VK_LEFT];
    g_in.tr    = g_keys[VK_RIGHT];
    g_in.run   = g_keys[VK_SHIFT];
    g_in.shoot = g_mouse_down || g_keys[VK_CONTROL];
    g_in.mouse_dx = g_mouse_dx;
    g_mouse_dx = 0.0;

    world_update(&g_w, &g_in, dt);
    render_frame(&g_fb, &g_w);
    present();
}

/* ---------------- 输入 ---------------- */

static void capture_mouse(HWND hwnd)
{
    RECT rc;

    if (!hwnd) return;
    GetClientRect(hwnd, &rc);
    g_center.x = rc.right / 2;
    g_center.y = rc.bottom / 2;
    ClientToScreen(hwnd, &g_center);
    SetCursorPos(g_center.x, g_center.y);
    ShowCursor(FALSE);
    SetCapture(hwnd);
    g_captured = 1;
}

static void release_mouse(void)
{
    if (!g_captured) return;
    ShowCursor(TRUE);
    ReleaseCapture();
    g_captured = 0;
    g_mouse_down = 0;
}

static void quit_game(void)
{
    release_mouse();
    if (g_hwnd) DestroyWindow(g_hwnd);   /* WM_DESTROY 里 PostQuitMessage */
}

static void open_menu(void)
{
    release_mouse();                     /* 先放开指针，才能点菜单和关闭按钮 */
    g_menu_sel = 0;
    g_w.state  = ST_PAUSE;
    memset(g_keys, 0, sizeof(g_keys));
    g_mouse_down = 0;
}

/* F11：窗口全屏 / 还原。占满整个屏幕并去掉标题栏，
   画面由 present() 等比铺开，两侧该留的黑边照旧留着，不变形 */
static void toggle_fullscreen(void)
{
    if (!g_full) {
        HMONITOR mon = MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;

        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(mon, &mi)) return;

        g_saved_wp.length = sizeof(g_saved_wp);
        GetWindowPlacement(g_hwnd, &g_saved_wp);
        g_saved_style = GetWindowLongW(g_hwnd, GWL_STYLE);

        SetWindowLongW(g_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(g_hwnd, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        g_full = 1;
    } else {
        SetWindowLongW(g_hwnd, GWL_STYLE, g_saved_style);
        SetWindowPlacement(g_hwnd, &g_saved_wp);
        SetWindowPos(g_hwnd, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        g_full = 0;
    }

    /* 指针要按新的窗口大小重新居中，否则一转视角就偏 */
    if (g_captured) {
        release_mouse();
        capture_mouse(g_hwnd);
    }
}

/* ---------------- 窗口过程 ---------------- */

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        tick();
        return 0;

    case WM_SIZE:
        /* 窗口大小一变，锁定的指针要重新回到画面正中，
           否则鼠标一转视角就会越跑越偏 */
        if (g_captured && wp != SIZE_MINIMIZED) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            g_center.x = rc.right / 2;
            g_center.y = rc.bottom / 2;
            ClientToScreen(hwnd, &g_center);
            SetCursorPos(g_center.x, g_center.y);
        }
        return 0;

    case WM_KEYDOWN:
        if (wp < 256) g_keys[wp] = 1;

        if (lp & (1 << 30)) return 0;            /* 忽略系统自动重复 */

        if (wp == VK_F11) {                      /* 全屏切换，暂停时也能用 */
            toggle_fullscreen();
            return 0;
        }

        if (g_w.state == ST_PAUSE) {
            if (wp == VK_UP || wp == 'W')        menu_move(-1);
            else if (wp == VK_DOWN || wp == 'S') menu_move(1);
            else if (wp == VK_RETURN || wp == VK_SPACE) menu_choose(g_menu_sel);
            else if (wp == VK_ESCAPE)                 menu_choose(0);
            else if (wp == 'Q')                       quit_game();
            return 0;
        }

        if (wp == VK_ESCAPE) {                   /* 任何时候都能叫出菜单 */
            open_menu();
        } else if (wp == 'P') {
            if (g_w.state == ST_PLAY) open_menu();
        } else if (g_w.state == ST_READY && wp >= '1' && wp <= '3') {
            start_chapter((int)(wp - '1'));      /* 标题界面按 1/2/3 直接跳章 */
        } else if (g_w.state == ST_READY && wp >= VK_NUMPAD1 && wp <= VK_NUMPAD3) {
            start_chapter((int)(wp - VK_NUMPAD1));
        } else if (wp == 'R') {
            if (g_w.state == ST_DEAD) retry_level();     /* 死了从本关重试 */
            else {
                world_restart(&g_w);
                g_w.state = ST_PLAY;
                g_last_time = now_sec();
            }
        } else if (wp == VK_SPACE && g_w.state == ST_READY) {
            g_w.state = ST_PLAY;
            g_last_time = now_sec();
        }
        return 0;

    case WM_KEYUP:
        if (wp < 256) g_keys[wp] = 0;
        return 0;

    case WM_LBUTTONDOWN:
        if (g_w.state == ST_PAUSE) {             /* 鼠标点菜单 */
            int i, mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            client_to_canvas(&mx, &my);          /* 窗口可能被放大过，换算回画布坐标 */
            for (i = 0; i < MENU_N; i++) {
                RECT r;
                POINT p;
                p.x = mx;
                p.y = my;
                menu_rect(i, WIN_W, WIN_H, &r);
                if (PtInRect(&r, p)) {
                    g_menu_sel = i;
                    menu_choose(i);
                    return 0;
                }
            }
            return 0;
        }

        if (!g_captured) {
            capture_mouse(hwnd);
            if (g_w.state == ST_READY) {
                g_w.state = ST_PLAY;
                g_last_time = now_sec();
            }
        } else {
            g_mouse_down = 1;
        }
        return 0;

    case WM_LBUTTONUP:
        g_mouse_down = 0;
        return 0;

    case WM_MOUSEMOVE:
        if (g_captured) {
            POINT p;
            GetCursorPos(&p);
            g_mouse_dx += p.x - g_center.x;
            SetCursorPos(g_center.x, g_center.y);
        }
        return 0;

    case WM_KILLFOCUS:
        memset(g_keys, 0, sizeof(g_keys));
        g_mouse_down = 0;
        /* 切出去就自动暂停，免得回来时已经被打死了 */
        if (g_w.state == ST_PLAY) open_menu();
        return 0;

    case WM_CLOSE:
        release_mouse();
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        release_mouse();
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---------------- 资源准备 ---------------- */

static int make_canvas(void)
{
    BITMAPINFO bi;
    HDC screen;

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = WIN_W;
    bi.bmiHeader.biHeight = -WIN_H;          /* 负数＝自上而下 */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    screen = GetDC(NULL);
    g_dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &g_bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!g_dib || !g_bits) return -1;

    g_memdc = CreateCompatibleDC(NULL);
    SelectObject(g_memdc, g_dib);
    return 0;
}

static void make_gdi(void)
{
    br_wall   = CreateSolidBrush(RGB(96, 100, 112));
    br_floor  = CreateSolidBrush(RGB(34, 36, 44));
    br_player = CreateSolidBrush(RGB(120, 240, 160));
    br_enemy  = CreateSolidBrush(RGB(232, 88, 80));
    br_exit   = CreateSolidBrush(RGB(90, 230, 170));
    br_bar_bg = CreateSolidBrush(RGB(22, 24, 30));
    br_bar_hp = CreateSolidBrush(RGB(206, 68, 58));
    br_bar_ammo = CreateSolidBrush(RGB(90, 140, 220));
    br_shadow = CreateSolidBrush(RGB(8, 8, 12));
    br_sel    = CreateSolidBrush(RGB(150, 226, 180));
    br_boss   = CreateSolidBrush(RGB(178, 92, 206));

    f_title = mkfont(46, FW_BOLD,   L"Microsoft YaHei UI");
    f_h1    = mkfont(22, FW_BOLD,   L"Microsoft YaHei UI");
    f_num   = mkfont(26, FW_BOLD,   L"Consolas");
    f_ui    = mkfont(16, FW_NORMAL, L"Microsoft YaHei UI");
    f_small = mkfont(13, FW_NORMAL, L"Microsoft YaHei UI");
    f_tiny  = mkfont(11, FW_NORMAL, L"Consolas");
}

/* ---------------- 无窗口截图模式 ---------------- */

/* 截图取景用：机位附近有没有金币/药水/弹药。
 * 有的话镜头会贴在一个巨大的精灵上，整幅画面都被糊住 */
static int pickup_near(const world_t *w, double x, double y)
{
    int k;
    for (k = 0; k < w->ent_n; k++) {
        const ent_t *e = &w->ents[k];
        double dx, dy;
        if (!e->active || e->type == ENT_ENEMY || e->type == ENT_PORTAL) continue;
        dx = e->x - x;
        dy = e->y - y;
        if (dx * dx + dy * dy < 0.72) return 1;      /* 约 0.85 格 */
    }
    return 0;
}

/* mode: 0 游戏中  1 开火瞬间  2 开始界面  3 暂停菜单 */
static int shot_mode(const char *out, int level, int mode)
{
    int i;
    input_t in;

    world_init(&g_w);
    world_start_level(&g_w, level);
    g_w.state = ST_PLAY;

    /* 先跑几十帧把动画相位、敌我位置跑到自然状态 */
    memset(&in, 0, sizeof(in));
    for (i = 0; i < 40; i++) world_update(&g_w, &in, 1.0 / 60.0);

    if (mode == 2) {
        g_w.state = ST_READY;                 /* 标题界面：保持出生点视角 */
    } else if (mode == 3) {
        g_w.state = ST_PAUSE;                 /* 暂停菜单 */
        g_menu_sel = 0;
    } else {
        /* 走完帧数之后再取景，保证这一刻确实看得见怪 */
        const ent_t *target = NULL;
        double bd = 1e9;
        int k, a;

        for (k = 0; k < g_w.ent_n; k++) {      /* 有 Boss 优先拍 Boss */
            const ent_t *e = &g_w.ents[k];
            double dx, dy;
            if (!e->active || e->type != ENT_ENEMY || !e->big) continue;
            dx = e->x - g_w.px;
            dy = e->y - g_w.py;
            if (dx * dx + dy * dy < bd) { bd = dx * dx + dy * dy; target = e; }
        }
        if (!target) {
            for (k = 0; k < g_w.ent_n; k++) {
                const ent_t *e = &g_w.ents[k];
                double dx, dy;
                if (!e->active || e->type != ENT_ENEMY) continue;
                dx = e->x - g_w.px;
                dy = e->y - g_w.py;
                if (dx * dx + dy * dy < bd) { bd = dx * dx + dy * dy; target = e; }
            }
        }

        if (target) {
            double dist  = target->big ? 7.4 : 5.0;
            double clears[3] = { 0.7, 0.45, 0.0 };
            int ci, placed = 0;

            /* 先找宽敞的站位，找不到就逐步放宽要求 */
            for (ci = 0; ci < 3 && !placed; ci++) {
                double cl = clears[ci];

                for (a = 0; a < 32; a++) {
                    double ang = a * 6.283185307 / 32.0;
                    double cx  = target->x - cos(ang) * dist;
                    double cy  = target->y - sin(ang) * dist;

                    if (!world_can_stand(&g_w, cx, cy)) continue;
                    if (pickup_near(&g_w, cx, cy)) continue;
                    if (cl > 0.0 &&
                        (!world_can_stand(&g_w, cx - cl, cy) ||
                         !world_can_stand(&g_w, cx + cl, cy) ||
                         !world_can_stand(&g_w, cx, cy - cl) ||
                         !world_can_stand(&g_w, cx, cy + cl))) continue;
                    if (!world_los(&g_w, cx, cy, target->x, target->y)) continue;

                    g_w.px = cx;
                    g_w.py = cy;
                    g_w.pa = atan2(target->y - cy, target->x - cx);
                    placed = 1;
                    break;
                }
            }

            (void)placed;
            /* 找不到合适机位就站在原地，至少把镜头对准它 */
            if (!placed)
                g_w.pa = atan2(target->y - g_w.py, target->x - g_w.px);
        }
    }

    if (mode == 1) {                          /* 停在开火那一瞬 */
        in.shoot = 1;
        world_update(&g_w, &in, 1.0 / 60.0);
    }

    render_frame(&g_fb, &g_w);
    compose();

    {
        fb_t shot;
        shot.w = WIN_W;
        shot.h = WIN_H;
        shot.px = (uint32_t *)g_bits;
        if (fb_save_bmp(&shot, out) != 0) {
            fprintf(stderr, "write %s failed\n", out);
            return 1;
        }
    }
    printf("saved %s  (level %d)\n", out, level);
    return 0;
}

/* ---------------- 演示动图录制 ---------------- */

/* 逐帧推进世界并整屏导出，用来在 README 里放一段真实运行的 GIF。
 * 和 --shot 一样不需要人工操作，跑一遍就是一段可复现的演示。 */
static int anim_mode(const wchar_t *dir, int level, int frames)
{
    char dir_mb[512];
    int i;

    if (frames < 2) frames = 2;
    if (frames > 400) frames = 400;
    WideCharToMultiByte(CP_ACP, 0, dir, -1, dir_mb, sizeof(dir_mb), NULL, NULL);

    world_init(&g_w);
    world_start_level(&g_w, level);
    g_w.state = ST_PLAY;
    g_w.msg_t = 0.0;                       /* 演示时不要过场提示挡住画面 */

    /* 出生点的朝向是"出口方向"，可能正对着一面很近的墙。
     * 先扫一圈，挑最开阔的方向起步，录出来才有纵深 */
    {
        double best = -1.0, besta = g_w.pa;
        int a, s;
        for (a = 0; a < 48; a++) {
            double ang = a * 6.283185307179586 / 48.0;
            double reach = 0.0;
            for (s = 1; s <= 8; s++) {
                double tx = g_w.px + cos(ang) * (double)s;
                double ty = g_w.py + sin(ang) * (double)s;
                if (!world_can_stand(&g_w, tx, ty)) break;
                reach = (double)s;
            }
            if (reach > best) { best = reach; besta = ang; }
        }
        g_w.pa = besta;
    }

    for (i = 0; i < frames; i++) {
        char path[640];
        input_t in;
        fb_t shot;
        int blocked;
        double target_d = 1e9;

        /* 前方 1.4 格走不过去就原地转头，免得整段动画都在怼墙 */
        blocked = !world_can_stand(&g_w,
                                   g_w.px + cos(g_w.pa) * 1.4,
                                   g_w.py + sin(g_w.pa) * 1.4);
        if (blocked) g_w.pa -= 0.13;

        /* 有敌人就慢慢把镜头转过去，动图里才能拍到"打中"的那一下 */
        {
            const ent_t *target = NULL;
            double nd = 1e9;
            int k;

            for (k = 0; k < g_w.ent_n; k++) {
                const ent_t *e = &g_w.ents[k];
                double dx, dy, d2;
                if (!e->active || e->type != ENT_ENEMY || e->dying > 0.0) continue;
                dx = e->x - g_w.px;
                dy = e->y - g_w.py;
                d2 = dx * dx + dy * dy;
                if (d2 > 42.0) continue;
                if (!world_los(&g_w, g_w.px, g_w.py, e->x, e->y)) continue;
                if (d2 < nd) { nd = d2; target = e; }
            }
            if (target) {
                double want = atan2(target->y - g_w.py, target->x - g_w.px);
                double diff = want - g_w.pa;
                while (diff >  3.14159265358979) diff -= 6.283185307179586;
                while (diff < -3.14159265358979) diff += 6.283185307179586;
                g_w.pa += diff * 0.45;
                target_d = sqrt(nd);
            }
        }

        memset(&in, 0, sizeof(in));
        /* 走走停停；贴近敌人就站定开火，免得整张脸糊在镜头上 */
        in.fwd   = !blocked && target_d > 2.2 && (i % 44) < 36;
        in.run   = (i % 44) >= 22;
        in.shoot = (i % 12 == 0) || (i % 12 == 1);

        world_update(&g_w, &in, 1.0 / 20.0);
        render_frame(&g_fb, &g_w);
        compose();

        snprintf(path, sizeof(path), "%s\\frame%03d.bmp", dir_mb, i);
        shot.w = WIN_W;
        shot.h = WIN_H;
        shot.px = (uint32_t *)g_bits;
        if (fb_save_bmp(&shot, path) != 0) {
            fprintf(stderr, "write %s failed\n", path);
            return 1;
        }
    }

    printf("wrote %d frames to %s\n", frames, dir_mb);
    return 0;
}

/* ---------------- 入口 ---------------- */

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    WNDCLASSEXW wc;
    RECT rc;
    MSG msg;
    int argc = 0;
    LPWSTR *argv;

    (void)prev;
    (void)cmdline;
    (void)show;

    /* 不声明 DPI 感知的话，Windows 会把整个窗口位图放大，
       高缩放下画面发虚，鼠标坐标也会和画面对不上 */
    SetProcessDPIAware();

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    tex_init();
    if (fb_create(&g_fb, FB_W, FB_H) != 0) return 1;
    world_init(&g_w);

    if (make_canvas() != 0) return 1;
    make_gdi();

    /* --shot 出图 out.bmp [关卡 1-15] [fire|ready|menu]：无窗口渲染一帧并存盘 */
    if (argv && argc >= 3 && wcscmp(argv[1], L"--shot") == 0) {
        char path[512];
        int  level = (argc > 3) ? _wtoi(argv[3]) : 1;
        int  mode  = 0;

        if (argc > 4) {
            if (wcscmp(argv[4], L"fire")  == 0) mode = 1;
            if (wcscmp(argv[4], L"ready") == 0) mode = 2;
            if (wcscmp(argv[4], L"menu")  == 0) mode = 3;
        }

        WideCharToMultiByte(CP_ACP, 0, argv[2], -1, path, sizeof(path), NULL, NULL);
        return shot_mode(path, level, mode);
    }

    /* --anim <目录> [关卡 1-15] [帧数]：逐帧导出，用来合成 README 里的演示动图 */
    if (argv && argc >= 3 && wcscmp(argv[1], L"--anim") == 0) {
        int level  = (argc > 3) ? _wtoi(argv[3]) : 1;
        int frames = (argc > 4) ? _wtoi(argv[4]) : 60;
        return anim_mode(argv[2], level, frames);
    }

    /* ---- 正常窗口模式 ---- */

    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = wnd_proc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"RaycastDungeon";
    RegisterClassExW(&wc);

    rc.left = 0; rc.top = 0; rc.right = WIN_W; rc.bottom = WIN_H;
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);

    g_hwnd = CreateWindowExW(
        0, L"RaycastDungeon", L"地牢逃逸 · 纯 C 光线投射",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        NULL, NULL, inst, NULL);
    if (!g_hwnd) return 1;

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    g_last_time = now_sec();
    SetTimer(g_hwnd, 1, 16, NULL);


    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    fb_destroy(&g_fb);
    return 0;
}
