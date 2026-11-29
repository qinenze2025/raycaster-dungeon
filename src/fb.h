/*
 * fb.h - 32 位帧缓冲
 *
 * 整个光线投射渲染器只往这块内存里写像素，不碰任何 Windows 绘图 API。
 * 这样同一套渲染代码既能贴到窗口上，也能在无窗口模式下直接存成 BMP，
 * 方便自动化验证画面是否正确。
 *
 * 像素格式固定为 0x00RRGGBB，小端存储时内存里正好是 B,G,R,0，
 * 与 Windows 32 位 DIB 的 BGRA 布局一致，可以零拷贝送给窗口。
 */
#ifndef FB_H_INCLUDED
#define FB_H_INCLUDED

#include <stdint.h>

typedef struct {
    int       w;
    int       h;
    uint32_t *px;   /* 行优先，长度 w*h */
} fb_t;

/* 分配像素缓冲，成功返回 0 */
int  fb_create(fb_t *fb, int w, int h);
void fb_destroy(fb_t *fb);

/* 存成 24 位 BMP，成功返回 0 */
int  fb_save_bmp(const fb_t *fb, const char *path);

static inline uint32_t fb_rgb(int r, int g, int b)
{
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline void fb_put(fb_t *fb, int x, int y, uint32_t c)
{
    if ((unsigned)x < (unsigned)fb->w && (unsigned)y < (unsigned)fb->h)
        fb->px[y * fb->w + x] = c;
}

/* 实心矩形，自动裁剪到画面内 */
void fb_fill(fb_t *fb, int x, int y, int w, int h, uint32_t c);

/* 整屏乘以一个明暗系数（0..256），用于受击闪红、拾取闪绿 */
void fb_tint(fb_t *fb, uint32_t color, int amount);

#endif /* FB_H_INCLUDED */
