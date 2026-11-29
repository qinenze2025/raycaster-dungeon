/*
 * level.h - 关卡定义与程序化生成
 *
 * 每一关的地牢都由同一套算法现场生成：先把 24x24 的地图切成 3x3 个格子，
 * 每个格子里随机放一个房间，再用走廊把相邻房间连成一张连通图。
 * 随机数用关卡号做种子，所以第 3 关每次都长得一样，但和第 1 关完全不同。
 *
 * 一共 15 关，每 5 关为一个章节，换一套背景材质：
 *   第一章 灰石地牢   1-5    石墙 / 砖墙 / 苔藓
 *   第二章 熔火矿脉   6-10   玄武岩 + 岩浆裂纹
 *   第三章 霜寂深渊   11-15  冰晶 / 虚空石
 *
 * 每一章的第 5 关守着一只 Boss，血量、体型、伤害随章节递增。
 */
#ifndef LEVEL_H
#define LEVEL_H

#include "world.h"

#define LEVEL_MAX     15
#define CHAPTER_MAX   3
#define LEVELS_PER_CHAPTER 5

typedef struct {
    const char *name;      /* 关卡名 */
    const char *hint;      /* 开始时的提示语 */
    int    chapter;        /* 章节 0..2，决定背景材质 */
    int    theme;          /* 墙体材质混合方案 */
    int    enemies;        /* 普通敌人数量 */
    double hp;             /* 敌人血量 */
    double speed;          /* 敌人追击速度 */
    double dmg;            /* 敌人接触伤害 */
    int    boss;           /* 1 = 本关有 Boss */
    const char *boss_name; /* Boss 名字，没有 Boss 时为空串 */
    double boss_hp;        /* Boss 血量 */
} level_def_t;

/* 取第 level 关（1..LEVEL_MAX）的定义 */
const level_def_t *level_def(int level);

/* 章节名，如"第二章 · 熔火矿脉"；chapter 越界会夹到合法范围 */
const char *level_chapter_name(int chapter);

/* 这一关属于第几章（0..2） */
int level_chapter_of(int level);

/* 生成第 level 关的地图、实体与出生点，会覆盖 w 里的地图与实体，
   但保留分数、生命、弹药等玩家状态 */
void level_build(world_t *w, int level);

#endif /* LEVEL_H */
