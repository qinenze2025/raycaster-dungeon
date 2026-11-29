/*
 * tex.h - 程序化纹理
 *
 * 整个项目不含任何图片文件。墙面砖块、地面石砖、怪物、金币、药水
 * 全部在启动时用哈希噪声 + 简单几何公式算出来，存成 64x64 的颜色表。
 *
 * 这样做的两个好处：
 *   1. 仓库里没有二进制素材，clone 下来就能编译运行；
 *   2. 答辩时可以说"连贴图都是我算的"，而不是"贴图是我从网上找的"。
 */
#ifndef TEX_H
#define TEX_H

#include <stdint.h>

#define TEX 64          /* 单张贴图边长 */
#define TEX_AREA (TEX * TEX)

/* 墙体类型，与地图里的数字一一对应：
 *   1 石墙   2 砖墙   3 苔藓   4 木门      —— 第一章 灰石地牢
 *   5 玄武岩 6 冰晶   7 虚空石 8 寒铁门    —— 第二、三章换的背景
 * 每章换一套材质，玩家一眼就知道自己走到第几个章节了。 */
#define WALL_KINDS 8

/* 章节数，每一章有自己的地面与天花板配色 */
#define TEX_CHAPTERS 3

enum {
    SPR_SLIME = 0,   /* 怪物 */
    SPR_COIN,        /* 金币 */
    SPR_POTION,      /* 药水 */
    SPR_AMMO,        /* 弹药 */
    SPR_PORTAL,      /* 出口传送门 */
    SPR_COUNT
};

extern uint32_t g_tex_wall[WALL_KINDS + 1][TEX_AREA];  /* 下标从 1 开始用 */
extern uint32_t g_tex_floor[TEX_CHAPTERS][TEX_AREA];
extern uint32_t g_tex_ceil[TEX_CHAPTERS][TEX_AREA];
extern uint32_t g_tex_spr[SPR_COUNT][TEX_AREA];        /* 0 表示透明 */

void tex_init(void);

#endif /* TEX_H */
