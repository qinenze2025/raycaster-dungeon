/*
 * gui.c - 窗口外壳与 HUD
 *
 * 分工：
 *   render.c  负责往 480x300 的帧缓冲里画 3D 画面（纯计算，不碰窗口）
 *   gui.c     负责开窗口、收键盘鼠标、把帧缓冲放大 2 倍贴到窗口，
 *             再用 GDI 在上面画血条、小地图、准星和文字
 *
 * 这样拆的好处是文字用 GDI 绘制，中文清晰不糊；3D 画面按 480x300 渲染，
 * 放大后天然带一层复古颗粒感，同时把每帧的像素计算量压到四分之一。
 */
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "fb.h"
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

/* 缓存画刷，避免每帧创建几百个 GDI 对象 */
static HBRUSH   br_wall, br_floor, br_player, br_enemy, br_exit;
static HBRUSH   br_bar_bg, br_bar_hp, br_bar_ammo, br_shadow;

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

/* 半透明遮罩：隔行填黑，视觉上约等于 50% 变暗，不需要 AlphaBlend */
static void darken(HDC dc, int W, int H, int strength)
{
    int y;
    for (y = 0; y < H; y += strength) box(dc, 0, y, W, 1, br_shadow);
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
    HPEN pen = CreatePen(PS_SOLID, 2, RGB(240, 244, 250));
    HPEN old = (HPEN)SelectObject(dc, pen);

    for (i = 3; i < 11; i++) {
        SetPixelV(dc, cx + i, cy, RGB(240, 244, 250));
        SetPixelV(dc, cx - i, cy, RGB(240, 244, 250));
        SetPixelV(dc, cx, cy + i, RGB(240, 244, 250));
        SetPixelV(dc, cx, cy - i, RGB(240, 244, 250));
    }
    SetPixelV(dc, cx, cy, RGB(255, 210, 90));

    SelectObject(dc, old);
    DeleteObject(pen);
}

static void draw_hud(HDC dc, const world_t *w, int W, int H)
{
    wchar_t buf[128], msg[128];

    /* --- 左上：分数 --- */
    text(dc, 28, 20, L"分数", RGB(168, 176, 190), f_small, 0);
    swprintf(buf, 128, L"%d", w->score);
    text(dc, 28, 36, buf, RGB(246, 248, 252), f_num, 0);

    /* --- 右上：剩余敌人 --- */
    text(dc, W - 28, 20, L"剩余敌人", RGB(168, 176, 190), f_small, 2);
    swprintf(buf, 128, L"%d", w->enemies_left);
    text(dc, W - 28, 36, buf, w->enemies_left ? RGB(246, 160, 150) : RGB(150, 240, 180),
         f_num, 2);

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
    text(dc, W / 2, H - 34, L"WASD 移动    左键 开火    Shift 奔跑    R 重来",
         RGB(150, 158, 172), f_small, 1);

    /* --- 右下：小地图 --- */
    draw_minimap(dc, w, W - 148, H - 148, 5);

    /* --- 中间：提示消息 --- */
    if (w->msg_t > 0.0 && w->msg[0]) {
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
    wchar_t buf[128];

    if (w->state == ST_PLAY) return;

    darken(dc, W, H, 2);

    if (w->state == ST_READY) {
        text(dc, W / 2, H / 2 - 116, L"地 牢 逃 逸", RGB(246, 248, 252), f_title, 1);
        text(dc, W / 2, H / 2 - 74, L"纯 C 手写光线投射 · 无引擎 · 无贴图资源",
             RGB(150, 200, 170), f_small, 1);

        text(dc, W / 2, H / 2 - 24, L"W A S D   移动 / 侧移", RGB(230, 234, 240), f_ui, 1);
        text(dc, W / 2, H / 2 + 6,  L"鼠标      转向（点击窗口锁定指针）", RGB(230, 234, 240), f_ui, 1);
        text(dc, W / 2, H / 2 + 36, L"鼠标左键  开火", RGB(230, 234, 240), f_ui, 1);
        text(dc, W / 2, H / 2 + 66, L"Shift     奔跑      R  重新开始      Esc  释放指针",
             RGB(230, 234, 240), f_ui, 1);

        text(dc, W / 2, H / 2 + 116, L"清除六个敌人，走进绿色传送门即可逃出",
             RGB(250, 210, 120), f_ui, 1);
        text(dc, W / 2, H / 2 + 148, L"点击窗口开始", RGB(150, 200, 170), f_h1, 1);
    } else if (w->state == ST_PAUSE) {
        text(dc, W / 2, H / 2 - 40, L"已暂停", RGB(246, 248, 252), f_title, 1);
        text(dc, W / 2, H / 2 + 14, L"按 P 继续", RGB(180, 188, 200), f_ui, 1);
    } else if (w->state == ST_WIN) {
        text(dc, W / 2, H / 2 - 96, L"逃 出 地 牢", RGB(150, 240, 180), f_title, 1);
        swprintf(buf, 128, L"最终得分   %d", w->score);
        text(dc, W / 2, H / 2 - 24, buf, RGB(246, 248, 252), f_num, 1);
        swprintf(buf, 128, L"用时 %.1f 秒    击杀 %d    命中率 %d%%",
                 w->time, w->kills, w->shots ? (w->hits * 100 / w->shots) : 0);
        text(dc, W / 2, H / 2 + 16, buf, RGB(180, 188, 200), f_ui, 1);
        text(dc, W / 2, H / 2 + 66, L"按 R 再来一次", RGB(150, 200, 170), f_h1, 1);
    } else if (w->state == ST_DEAD) {
        text(dc, W / 2, H / 2 - 76, L"你 被 吞 噬 了", RGB(236, 110, 100), f_title, 1);
        swprintf(buf, 128, L"得分 %d    击杀 %d", w->score, w->kills);
        text(dc, W / 2, H / 2 - 8, buf, RGB(230, 234, 240), f_num, 1);
        text(dc, W / 2, H / 2 + 52, L"按 R 重新开始", RGB(150, 200, 170), f_h1, 1);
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
    upscale();
    draw_hud(g_memdc, &g_w, WIN_W, WIN_H);
    overlay(g_memdc, &g_w, WIN_W, WIN_H);
}

static void present(void)
{
    HDC dc = GetDC(g_hwnd);
    compose();
    BitBlt(dc, 0, 0, WIN_W, WIN_H, g_memdc, 0, 0, SRCCOPY);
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

/* ---------------- 窗口过程 ---------------- */

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        tick();
        return 0;

    case WM_KEYDOWN:
        if (wp < 256) g_keys[wp] = 1;
        if (!(lp & (1 << 30))) {                 /* 忽略系统自动重复 */
            if (wp == VK_ESCAPE) {
                release_mouse();
            } else if (wp == 'P') {
                if (g_w.state == ST_PLAY)       g_w.state = ST_PAUSE;
                else if (g_w.state == ST_PAUSE) { g_w.state = ST_PLAY; g_last_time = now_sec(); }
            } else if (wp == 'R') {
                world_restart(&g_w);
                g_last_time = now_sec();
            } else if (wp == VK_SPACE && g_w.state == ST_READY) {
                g_w.state = ST_PLAY;
                g_last_time = now_sec();
            }
        }
        return 0;

    case WM_KEYUP:
        if (wp < 256) g_keys[wp] = 0;
        return 0;

    case WM_LBUTTONDOWN:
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

    f_title = mkfont(46, FW_BOLD,   L"Microsoft YaHei UI");
    f_h1    = mkfont(22, FW_BOLD,   L"Microsoft YaHei UI");
    f_num   = mkfont(26, FW_BOLD,   L"Consolas");
    f_ui    = mkfont(16, FW_NORMAL, L"Microsoft YaHei UI");
    f_small = mkfont(13, FW_NORMAL, L"Microsoft YaHei UI");
    f_tiny  = mkfont(11, FW_NORMAL, L"Consolas");
}

/* ---------------- 无窗口截图模式 ---------------- */

static int shot_mode(const char *out, double px, double py, double pa_deg, int fire)
{
    int i;
    input_t in;

    world_init(&g_w);
    g_w.state = ST_PLAY;
    if (px > 0.0) {
        g_w.px = px;
        g_w.py = py;
        g_w.pa = pa_deg * 3.14159265358979 / 180.0;
    }

    /* 先跑几十帧把动画相位、敌我距离跑到自然状态 */
    memset(&in, 0, sizeof(in));
    for (i = 0; i < 40; i++) world_update(&g_w, &in, 1.0 / 60.0);

    if (fire) {                       /* 让截图停在开火那一瞬 */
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
    printf("saved %s  (%dx%d)\n", out, WIN_W, WIN_H);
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

    argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    tex_init();
    if (fb_create(&g_fb, FB_W, FB_H) != 0) return 1;
    world_init(&g_w);

    if (make_canvas() != 0) return 1;
    make_gdi();

    if (argv && argc >= 3) {
        int wide = 0;
        char path[512];
        WideCharToMultiByte(CP_ACP, 0, argv[2], -1, path, sizeof(path), NULL, NULL);
        for (wide = 0; path[wide]; wide++);

        if (wcscmp(argv[1], L"--shot") == 0) {
            double px = (argc > 3) ? _wtof(argv[3]) : 0.0;
            double py = (argc > 4) ? _wtof(argv[4]) : 0.0;
            double pa = (argc > 5) ? _wtof(argv[5]) : 0.0;
            int fire = (argc > 6 && wcscmp(argv[6], L"fire") == 0);
            return shot_mode(path, px, py, pa, fire);
        }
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

    if (argv && argc >= 2) {
        char path[512];
        WideCharToMultiByte(CP_UTF8, 0, argv[1], -1, path, sizeof(path), NULL, NULL);
        (void)path;
    }

    g_last_time = now_sec();
    SetTimer(g_hwnd, 1, 16, NULL);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    fb_destroy(&g_fb);
    return 0;
}
