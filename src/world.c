#include "world.h"
#include "level.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define PLAYER_RADIUS 0.26

/* ---------------- 基础查询 ---------------- */

static int tile_at(const world_t *w, int cx, int cy)
{
    if (cx < 0 || cy < 0 || cx >= MAP_W || cy >= MAP_H) return 1;
    return w->map[cy][cx];
}

int world_can_stand(const world_t *w, double x, double y)
{
    const double r = PLAYER_RADIUS;
    int x0 = (int)floor(x - r), x1 = (int)floor(x + r);
    int y0 = (int)floor(y - r), y1 = (int)floor(y + r);
    int cx, cy;

    for (cy = y0; cy <= y1; cy++)
        for (cx = x0; cx <= x1; cx++)
            if (tile_at(w, cx, cy)) return 0;
    return 1;
}

/* 两点之间是否被墙挡住：沿线段采样，够用且比 DDA 好懂 */
int world_los(const world_t *w, double x0, double y0, double x1, double y1)
{
    double dx = x1 - x0, dy = y1 - y0;
    double d  = sqrt(dx * dx + dy * dy);
    int steps = (int)(d / 0.08);
    int i;

    if (steps < 1) steps = 1;
    if (steps > 900) steps = 900;

    for (i = 1; i < steps; i++) {
        double t = (double)i / (double)steps;
        int cx = (int)floor(x0 + dx * t);
        int cy = (int)floor(y0 + dy * t);
        if (tile_at(w, cx, cy)) return 0;
    }
    return 1;
}

void world_say(world_t *w, const char *text)
{
    snprintf(w->msg, sizeof(w->msg), "%s", text);
    w->msg_t = 2.4;
}

/* ---------------- 构建 ---------------- */

int world_add_ent(world_t *w, int type, double x, double y)
{
    ent_t *e;

    if (w->ent_n >= MAX_ENT) return -1;

    e = &w->ents[w->ent_n++];
    memset(e, 0, sizeof(*e));
    e->active = 1;
    e->type   = type;
    e->x = x;
    e->y = y;
    e->hp = 100.0;
    e->speed = 1.55;
    e->dmg   = 12.0;
    e->scale = 1.0;

    if (type == ENT_ENEMY) w->enemies_left++;
    return 0;
}

void world_start_level(world_t *w, int level)
{
    char buf[96];
    const level_def_t *def;

    if (level < 1) level = 1;
    if (level > LEVEL_MAX) level = LEVEL_MAX;

    w->level      = level;
    w->level_name = level_def(level)->name;
    w->level_time = 0.0;

    w->muzzle = 0.0;
    w->recoil = 0.0;
    w->shake  = 0.0;
    w->flash_red = 0.0;
    w->flash_green = 0.0;

    /* level_build 只重写地图与实体，玩家状态由调用方负责保留 */
    level_build(w, level);

    /* 每章第一关额外报一次章节名，让玩家知道换地图了 */
    def = level_def(level);
    if (level > 1 && level_chapter_of(level - 1) != def->chapter)
        snprintf(buf, sizeof(buf), "%s —— %s", level_chapter_name(def->chapter), def->hint);
    else
        snprintf(buf, sizeof(buf), "%s", def->hint);
    world_say(w, buf);
}

void world_init(world_t *w)
{
    memset(w, 0, sizeof(*w));

    w->hp_max   = 100.0;
    w->hp       = 100.0;
    w->ammo_max = 60;
    w->ammo     = 30;
    w->state    = ST_READY;

    world_start_level(w, 1);
    w->state = ST_READY;
    world_say(w, level_def(1)->hint);
}

void world_restart(world_t *w)
{
    world_init(w);
    w->state = ST_PLAY;
}

/* ---------------- 战斗 ---------------- */

/* 把敌人换算到摄像机坐标系。
 * 返回深度（正数表示在前方），横坐标写进 *tx。 */
static double to_camera(const world_t *w, double ex, double ey, double *tx)
{
    double dirX = cos(w->pa), dirY = sin(w->pa);
    double planeX = -dirY * CAM_FOV, planeY = dirX * CAM_FOV;
    double inv = 1.0 / (planeX * dirY - dirX * planeY);
    double sx = ex - w->px, sy = ey - w->py;

    *tx = inv * (dirY * sx - dirX * sy);
    return inv * (-planeY * sx + planeX * sy);
}

static void do_shoot(world_t *w)
{
    ent_t *best = NULL;
    double bestd = 1e9;
    int i;

    w->ammo--;
    w->shots++;
    w->muzzle = 0.10;
    w->recoil = 1.0;
    w->shake  = 0.55;

    for (i = 0; i < w->ent_n; i++) {
        ent_t *e = &w->ents[i];
        double tx, ty;

        if (!e->active || e->type != ENT_ENEMY || e->dying > 0.0) continue;

        ty = to_camera(w, e->x, e->y, &tx);
        if (ty <= 0.12) continue;              /* 在身后 */
        if (fabs(tx) > 0.34) continue;         /* 不在准星宽度内 */
        if (ty >= bestd) continue;
        if (!world_los(w, w->px, w->py, e->x, e->y)) continue;

        best  = e;
        bestd = ty;
    }

    if (!best) return;

    best->hp  -= 55.0;
    best->hurt = 0.18;
    w->hits++;

    if (best->big) {
        w->boss_hp = best->hp > 0.0 ? best->hp : 0.0;
    }

    if (best->hp <= 0.0) {
        best->dying = 0.001;
        best->hp    = 0.0;
        w->kills++;
        w->enemies_left--;

        if (best->big) {
            char buf[96];
            w->boss_alive = 0;
            w->boss_hp    = 0.0;
            w->score += 1500;
            snprintf(buf, sizeof(buf), "%s 倒下了 · +1500",
                     level_def(w->level)->boss_name);
            world_say(w, buf);
        } else {
            w->score += 250;
            world_say(w, "击杀 +250");
        }
    }
}

/* ---------------- 每帧推进 ---------------- */

void world_update(world_t *w, const input_t *in, double dt)
{
    double dirX, dirY;
    int i;

    if (dt > 0.1) dt = 0.1;          /* 切窗口回来时别一下跳太多 */
    w->time += dt;

    if (w->muzzle > 0.0) w->muzzle -= dt;
    if (w->recoil > 0.0) w->recoil -= dt * 6.0;
    if (w->shake  > 0.0) w->shake  -= dt * 3.0;
    if (w->msg_t  > 0.0) w->msg_t  -= dt;
    if (w->flash_red   > 0.0) w->flash_red   -= dt * 2.2;
    if (w->flash_green > 0.0) w->flash_green -= dt * 2.2;

    if (w->state != ST_PLAY) return;

    w->level_time += dt;

    dirX = cos(w->pa);
    dirY = sin(w->pa);

    /* 转向：鼠标优先，键盘补一个固定速度 */
    w->pa += in->mouse_dx * 0.0026;
    if (in->tl) w->pa -= 2.6 * dt;
    if (in->tr) w->pa += 2.6 * dt;

    /* 移动 */
    {
        double spd = (in->run ? 4.2 : 2.7) * dt;
        double mx = 0.0, my = 0.0;

        if (in->fwd)   { mx += dirX * spd;  my += dirY * spd; }
        if (in->back)  { mx -= dirX * spd;  my -= dirY * spd; }
        if (in->right) { mx += -dirY * spd; my += dirX * spd; }
        if (in->left)  { mx -= -dirY * spd; my -= dirX * spd; }

        /* 两个轴分开判定，贴墙时可以顺着滑而不是卡死 */
        if (world_can_stand(w, w->px + mx, w->py)) w->px += mx;
        if (world_can_stand(w, w->px, w->py + my)) w->py += my;
    }

    /* 开火 */
    if (in->shoot && w->muzzle <= 0.0 && w->ammo > 0) do_shoot(w);

    /* 敌人 */
    for (i = 0; i < w->ent_n; i++) {
        ent_t *e = &w->ents[i];
        double dx, dy, d;

        if (!e->active) continue;

        if (e->dying > 0.0) {
            e->dying += dt * 3.0;
            if (e->dying >= 1.0) e->active = 0;
            continue;
        }

        e->bob  += dt * 3.0;
        e->hurt -= dt;
        if (e->cool > 0.0) e->cool -= dt;
        if (e->type != ENT_ENEMY) continue;

        dx = w->px - e->x;
        dy = w->py - e->y;
        d  = sqrt(dx * dx + dy * dy);

        if (d < 8.5 && world_los(w, e->x, e->y, w->px, w->py)) {
            /* 看见玩家就扑过来 */
            if (d > 0.62) {
                double step = e->speed * dt;
                double nx = e->x + dx / d * step;
                double ny = e->y + dy / d * step;
                if (world_can_stand(w, nx, e->y)) e->x = nx;
                if (world_can_stand(w, e->x, ny)) e->y = ny;
            } else if (e->cool <= 0.0) {
                w->hp -= e->dmg;
                w->flash_red = 0.45;
                w->shake = 1.0;
                e->cool = 0.75;
            }
        } else {
            /* 看不见就原地小幅游荡 */
            double nx = e->x + cos(e->bob * 0.42) * 0.38 * dt;
            double ny = e->y + sin(e->bob * 0.37) * 0.38 * dt;
            if (world_can_stand(w, nx, ny)) { e->x = nx; e->y = ny; }
            else e->bob += dt * 5.0;
        }
    }

    /* 拾取与出口 */
    for (i = 0; i < w->ent_n; i++) {
        ent_t *e = &w->ents[i];
        double dx, dy, d;

        if (!e->active) continue;
        dx = e->x - w->px;
        dy = e->y - w->py;
        d  = sqrt(dx * dx + dy * dy);

        if (e->type == ENT_COIN && d < 0.55) {
            e->active = 0;
            w->score += 100;
            w->pickups++;
            w->flash_green = 0.22;
            world_say(w, "金币 +100");
        } else if (e->type == ENT_POTION && d < 0.55) {
            e->active = 0;
            w->hp += 30.0;
            if (w->hp > w->hp_max) w->hp = w->hp_max;
            w->pickups++;
            w->flash_green = 0.30;
            world_say(w, "治疗 +30");
        } else if (e->type == ENT_AMMO && d < 0.55) {
            e->active = 0;
            w->ammo += 12;
            if (w->ammo > w->ammo_max) w->ammo = w->ammo_max;
            w->pickups++;
            w->flash_green = 0.22;
            world_say(w, "弹药 +12");
        } else if (e->type == ENT_PORTAL && d < 0.85) {
            if (w->enemies_left <= 0) {
                if (w->level < LEVEL_MAX) {
                    /* 过关：回一点血、补一点弹药，进入下一关 */
                    w->score += 400 + w->level * 100;
                    w->hp += 30.0;
                    if (w->hp > w->hp_max) w->hp = w->hp_max;
                    w->ammo += 18;
                    if (w->ammo > w->ammo_max) w->ammo = w->ammo_max;
                    w->flash_green = 0.5;

                    world_start_level(w, w->level + 1);
                    return;          /* 实体数组已经换新，不能再碰旧的 */
                }

                w->state = ST_WIN;
                w->score += 1000 + (int)(w->time * 10.0);
            } else if (w->msg_t <= 0.0) {
                char buf[96];
                snprintf(buf, sizeof(buf), "传送门被封印：还剩 %d 个敌人", w->enemies_left);
                world_say(w, buf);
            }
        }
    }

    if (w->hp <= 0.0) {
        w->hp = 0.0;
        w->state = ST_DEAD;
    }
}
