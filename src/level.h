/*
 * level.h - 关卡定义与程序化生成
 *
 * 每一关的地牢都由同一套算法现场生成：先把 24x24 的地图切成 3x3 个格子，
 * 每个格子里随机放一个房间，再用走廊把相邻房间连成一张连通图。
 * 随机数用关卡号做种子，所以第 3 关每次都长得一样，但和第 1 关完全不同。
 *
 * 五关的敌人数量、血量、速度、伤害逐关提高，第五关守着一只 Boss。
 */
#ifndef LEVEL_H
#define LEVEL_H

#include "world.h"

#define LEVEL_MAX 5

typedef struct {
    const char *name;      /* 关卡名 */
    const char *hint;      /* 开始时的提示语 */
    int    enemies;        /* 普通敌人数量 */
    double hp;             /* 敌人血量 */
    double speed;          /* 敌人追击速度 */
    double dmg;            /* 敌人接触伤害 */
    int    boss;           /* 1 = 本关有 Boss */
    int    theme;          /* 墙体材质主题 0..4 */
} level_def_t;

/* 取第 level 关（1..LEVEL_MAX）的定义 */
const level_def_t *level_def(int level);

/* 生成第 level 关的地图、实体与出生点，会覆盖 w 里的地图与实体，
   但保留分数、生命、弹药等玩家状态 */
void level_build(world_t *w, int level);

#endif /* LEVEL_H */
