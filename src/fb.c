#include "fb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int fb_create(fb_t *fb, int w, int h)
{
    fb->w  = w;
    fb->h  = h;
    fb->px = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    return fb->px ? 0 : -1;
}

void fb_destroy(fb_t *fb)
{
    free(fb->px);
    fb->px = NULL;
    fb->w = fb->h = 0;
}

void fb_fill(fb_t *fb, int x, int y, int w, int h, uint32_t c)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > fb->w ? fb->w : x + w;
    int y1 = y + h > fb->h ? fb->h : y + h;

    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = fb->px + (size_t)yy * fb->w;
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}

void fb_tint(fb_t *fb, uint32_t color, int amount)
{
    if (amount <= 0) return;
    if (amount > 255) amount = 255;

    int tr = (int)((color >> 16) & 0xff);
    int tg = (int)((color >> 8) & 0xff);
    int tb = (int)(color & 0xff);
    int inv = 255 - amount;
    size_t n = (size_t)fb->w * fb->h;

    for (size_t i = 0; i < n; i++) {
        uint32_t c = fb->px[i];
        int r = (int)((c >> 16) & 0xff);
        int g = (int)((c >> 8) & 0xff);
        int b = (int)(c & 0xff);
        r = (r * inv + tr * amount) / 255;
        g = (g * inv + tg * amount) / 255;
        b = (b * inv + tb * amount) / 255;
        fb->px[i] = fb_rgb(r, g, b);
    }
}

static void put_u16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
}

static void put_u32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v & 0xff);
    p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff);
    p[3] = (unsigned char)((v >> 24) & 0xff);
}

int fb_save_bmp(const fb_t *fb, const char *path)
{
    int row = (fb->w * 3 + 3) & ~3;
    int size = row * fb->h;
    unsigned char hdr[54];
    unsigned char *line;
    FILE *f;
    int x, y;

    f = fopen(path, "wb");
    if (!f) return -1;

    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B';
    hdr[1] = 'M';
    put_u32(hdr + 2,  (unsigned)(54 + size));
    put_u32(hdr + 10, 54);
    put_u32(hdr + 14, 40);
    put_u32(hdr + 18, (unsigned)fb->w);
    put_u32(hdr + 22, (unsigned)fb->h);
    put_u16(hdr + 26, 1);
    put_u16(hdr + 28, 24);
    put_u32(hdr + 34, (unsigned)size);

    fwrite(hdr, 1, sizeof(hdr), f);

    line = (unsigned char *)calloc((size_t)row, 1);
    if (!line) { fclose(f); return -1; }

    /* BMP 是自下而上存的 */
    for (y = fb->h - 1; y >= 0; y--) {
        const uint32_t *src = fb->px + (size_t)y * fb->w;
        for (x = 0; x < fb->w; x++) {
            line[x * 3 + 0] = (unsigned char)(src[x] & 0xff);
            line[x * 3 + 1] = (unsigned char)((src[x] >> 8) & 0xff);
            line[x * 3 + 2] = (unsigned char)((src[x] >> 16) & 0xff);
        }
        fwrite(line, 1, (size_t)row, f);
    }

    free(line);
    fclose(f);
    return 0;
}
