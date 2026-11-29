/*
 * render.h - 渲染入口
 *
 * 只依赖 fb_t（像素缓冲）与 world_t（世界状态），不碰任何窗口 API。
 */
#ifndef RENDER_H
#define RENDER_H

#include "fb.h"
#include "world.h"

/* 把当前世界状态渲染到帧缓冲，会覆盖整屏 */
void render_frame(fb_t *fb, const world_t *w);

#endif /* RENDER_H */
