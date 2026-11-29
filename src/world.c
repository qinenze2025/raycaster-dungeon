#include "world.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/*
 * 地牢地图（24x24）
 *
 *   #  石墙      B  砖墙      M  苔藓墙      D  封死的木门（仍是墙）
 *   .  地面      X  出口      P  出生点
 *   e  敌人      c  金币      h  药水        a  弹药
 *
 * 这张图是用脚本随机生成房间与走廊、再用 BFS 验证过连通性的，
 * 保证从出生点一定能走到出口和每一个实体。
 */
static const char *MAP[MAP_H] = {
    "########################",   /*  0 */
    "#ac.....BB.......D.....#",   /*  1 */
    "#.......BB.......#.....#",   /*  2 */
    "#...............c#.....#",   /*  3 */
    "#...................X..#",   /*  4 */
    "#.......##.c...e.......#",   /*  5 */
    "#...c...####B..BBB.....#",   /*  6 */
    "#BB..BBB####B..BBB.....#",   /*  7 */
    "#BB..BBBBBBB#..#BBBBBBB#",   /*  8 */
    "#......##...ee..########",   /*  9 */
    "#......##.......D..e...#",   /* 10 */
    "#c.....##..D.D..#a.....#",   /* 11 */
    "#.h....B#.......B......#",   /* 12 */
    "#....c.B#..D.#.........#",   /* 13 */
    "#......B#..............#",   /* 14 */
    "#MMMBBBB#.......B......#",   /* 15 */
    "#MMMBBBB####..MDM......#",   /* 16 */
    "#.........##...........#",   /* 17 */
    "#.....c...##.e..e..D.#.#",   /* 18 */
    "#......................#",   /* 19 */
    "#.P....c......h........#",   /* 20 */
    "#.........BB...........#",   /* 21 */
    "####MMMMBBBB####MMMMMMM#",   /* 22 */
    "########################"    /* 23 */
};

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

static int add_ent(world_t *w, int type, double x, double y)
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
    if (type == ENT_ENEMY) w->enemies_left++;
    return 0;
}

void world_init(world_t *w)
{
    int x, y;

    memset(w, 0, sizeof(*w));
    w->hp_max   = 100.0;
    w->hp       = 100.0;
    w->ammo_max = 60;
    w->ammo     = 30;
    w->state    = ST_READY;
    w->px = 2.5;
    w->py = 20.5;
    w->pa = 0.0;

    for (y = 0; y < MAP_H; y++) {
        for (x = 0; x < MAP_W; x++) {
            char c = MAP[y][x];
            int  t = 0;

            switch (c) {
            case '#': t = 1; break;
            case 'B': t = 2; break;
            case 'M': t = 3; break;
            case 'D': t = 4; break;
            case 'P': w->px = x + 0.5; w->py = y + 0.5; break;
            case 'X':
                w->exit_x = x + 0.5;
                w->exit_y = y + 0.5;
                add_ent(w, ENT_PORTAL, w->exit_x, w->exit_y);
                break;
            case 'e': add_ent(w, ENT_ENEMY,  x + 0.5, y + 0.5); break;
            case 'c': add_ent(w, ENT_COIN,   x + 0.5, y + 0.5); break;
            case 'h': add_ent(w, ENT_POTION, x + 0.5, y + 0.5); break;
            case 'a': add_ent(w, ENT_AMMO,   x + 0.5, y + 0.5); break;
            default: break;
            }
            w->map[y][x] = t;
        }
    }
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

    if (best->hp <= 0.0) {
        best->dying = 0.001;
        best->hp    = 0.0;
        w->kills++;
        w->enemies_left--;
        w->score += 250;
        world_say(w, "击杀 +250");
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
                double step = 1.55 * dt;
                double nx = e->x + dx / d * step;
                double ny = e->y + dy / d * step;
                if (world_can_stand(w, nx, e->y)) e->x = nx;
                if (world_can_stand(w, e->x, ny)) e->y = ny;
            } else if (e->cool <= 0.0) {
                w->hp -= 12.0;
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
        } else if (e->type == ENT_PORTAL && d < 0.75) {
            if (w->enemies_left <= 0) {
                w->state = ST_WIN;
                w->score += 500 + (int)(w->time * 10.0);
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
