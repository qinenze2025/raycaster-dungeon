/*
 * world.h - 游戏世界：地图、玩家、敌人、拾取物、战斗判定
 *
 * 这一层只管"发生了什么"，完全不知道屏幕有多大、像素怎么画。
 * 渲染层只读这里的结构体，所以逻辑和渲染可以分开测试。
 */
#ifndef WORLD_H
#define WORLD_H

#define MAP_W 24
#define MAP_H 24
#define MAX_ENT 128

/* 摄像机水平张角。渲染和射击判定必须用同一个值，
   否则准星指着的敌人和真正打中的敌人会对不上。 */
#define CAM_FOV 0.72

enum {
    ST_READY = 0,   /* 还没开始，显示操作说明 */
    ST_PLAY,
    ST_WIN,         /* 全部章节通关 */
    ST_DEAD,
    ST_PAUSE
};

enum { ENT_ENEMY = 0, ENT_COIN, ENT_POTION, ENT_AMMO, ENT_PORTAL };

typedef struct {
    int    active;
    int    type;
    double x, y;
    double hp;
    double hurt;     /* 受击闪白剩余时间 */
    double dying;    /* 死亡动画进度，>=1 就移除 */
    double bob;      /* 浮动相位 */
    double cool;     /* 攻击冷却 */
    double speed;    /* 追击速度 */
    double dmg;      /* 接触伤害 */
    double scale;    /* 精灵放大倍数，Boss 用 1.75 */
    int    big;      /* 1 = 关底 Boss */
} ent_t;

typedef struct {
    int    fwd, back, left, right;
    int    tl, tr;          /* 键盘转向 */
    int    run;
    int    shoot;           /* 本帧是否按下了开火 */
    double mouse_dx;        /* 鼠标水平位移（像素） */
} input_t;

typedef struct {
    int    map[MAP_H][MAP_W];      /* 0 空地，1..4 墙体材质 */
    ent_t  ents[MAX_ENT];
    int    ent_n;

    double px, py, pa;             /* 玩家位置与朝向 */
    double hp, hp_max;
    int    ammo, ammo_max;
    int    score;
    int    enemies_left;

    int    state;
    double exit_x, exit_y;

    int    level;                  /* 当前关卡 1..LEVEL_MAX */
    int    chapter;                /* 所属章节 0..2，决定地面与墙体的背景配色 */
    const char *level_name;
    double level_time;             /* 本关用时 */

    double boss_alive;
    double boss_hp, boss_max;

    double time;                   /* 整局累计用时 */
    double muzzle;                 /* 枪口闪光剩余时间 */
    double recoil;
    double shake;
    double flash_red, flash_green;

    char   msg[96];
    double msg_t;

    int    shots, hits, kills, pickups;
} world_t;

void world_init(world_t *w);
void world_restart(world_t *w);
void world_update(world_t *w, const input_t *in, double dt);

/* 进入第 level 关：重新生成地图与实体，保留分数、生命、弹药 */
void world_start_level(world_t *w, int level);

/* 往世界里加一个实体，成功返回 0 */
int  world_add_ent(world_t *w, int type, double x, double y);

int  world_can_stand(const world_t *w, double x, double y);
int  world_los(const world_t *w, double x0, double y0, double x1, double y1);
void world_say(world_t *w, const char *text);

#endif /* WORLD_H */
