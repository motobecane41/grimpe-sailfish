/*
 * Grimpe -- a tower climber for Sailfish OS, in the spirit of Nebulus,
 * played with two buttons: touch the left half of the screen to turn the
 * tower left, the right half to turn it right. Touching both halves jumps
 * one floor up.
 *
 * Everything is drawn with rectangles and circles and the sounds are
 * synthesized: no assets.
 */

#include "arcade.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "font.h"

/* ------------------------------------------------------------------ */
/* constants                                                           */

#define MAXENEMIES 10
#define MAXSTARS 8
#define MAXPARTS 160
#define MAXVOICES 12
#define MAXFINGERS 10
#define MAXSKY 48
#define STEP (1.0f / 120.0f)
#define PI 3.14159265f
#define TAU (2 * PI)

enum { S_TITLE, S_PLAY, S_DEAD, S_CLEAR, S_OVER, S_PAUSE };

/* platform colour per tower, cycling with the level */
static const SDL_Color TOWERCOL[] = {
  {229, 72, 77, 255},   /* red */
  {245, 165, 36, 255},  /* orange */
  {70, 167, 88, 255},   /* green */
  {63, 184, 201, 255},  /* cyan */
  {142, 106, 216, 255}, /* violet */
  {242, 217, 78, 255},  /* yellow */
};

static const SDL_Color ENEMYCOL[] = {
  {229, 72, 77, 255},   /* slow */
  {245, 165, 36, 255},  /* fast */
};

/* ------------------------------------------------------------------ */
/* state                                                               */

typedef struct { float ang, dir, spd, turn; int floor, type; } enemy_t;
typedef struct { int floor, type, alive; float ang; } star_t;
typedef struct { float x, y, vx, vy, life; SDL_Color c; } part_t;
typedef struct { SDL_FingerID id; int side; } finger_t;

static SDL_Window *win;
static SDL_Renderer *ren;
static int W, H;

/* layout (pixels) */
static float cx, R, floorH, platH, heroY, heroS;
static float hudY, hudScale;

static int towerH;                  /* floors, 0..towerH-1 */
static enemy_t enemies[MAXENEMIES]; /* floor < 0: none */
static star_t stars[MAXSTARS];
static part_t parts[MAXPARTS];
static float skyX[MAXSKY], skyY[MAXSKY];

static float heroAng;   /* the hero stands at the front of the tower */
static float camFloor;  /* smoothed camera, in floors */
static int heroFloor, heroHighest;
static int jumping, jumpTo;
static float jumpT, invuln, tourShow;

static float stateTime;
static int state = S_TITLE, pausedFrom = S_PLAY;
static int level, lives, score, best;
static int leftHeld, rightHeld, prevBoth, jumpKey;
static finger_t fingers[MAXFINGERS];
static int nfingers;
static char bestPath[512];

/* ------------------------------------------------------------------ */
/* sound: a tiny synthesizer                                           */

typedef struct {
  float f0, f1;   /* start and end frequency */
  float dur, t;   /* duration and time */
  float delay;    /* seconds before it starts */
  float vol;
  int wave;       /* 0 square, 1 triangle, 2 noise */
  float phase;
  int on;
} voice_t;

static voice_t voices[MAXVOICES];
static SDL_AudioDeviceID audio;
static int audioRate = 44100;

static void
audioCallback(void *ud, Uint8 *stream, int len)
{
  float *out = (float *)stream;
  int n = len / (int)sizeof(float), i, v;
  float dt = 1.0f / audioRate;

  (void)ud;
  for (i = 0; i < n; i++) {
    float s = 0;
    for (v = 0; v < MAXVOICES; v++) {
      voice_t *vo = &voices[v];
      float k, f, env, x;
      if (!vo->on) continue;
      if (vo->delay > 0) { vo->delay -= dt; continue; }
      k = vo->t / vo->dur;
      if (k >= 1) { vo->on = 0; continue; }
      f = vo->f0 + (vo->f1 - vo->f0) * k;
      vo->phase += f * dt;
      vo->phase -= floorf(vo->phase);
      env = (1 - k) * (1 - k);
      if (vo->t < 0.004f) env *= vo->t / 0.004f;
      if (vo->wave == 0) x = vo->phase < 0.5f ? 1 : -1;
      else if (vo->wave == 1) x = 4 * fabsf(vo->phase - 0.5f) - 1;
      else x = (float)rand() / RAND_MAX * 2 - 1;
      s += x * env * vo->vol;
      vo->t += dt;
    }
    if (s > 1) s = 1;
    if (s < -1) s = -1;
    out[i] = s;
  }
}

static void
tone(float f0, float f1, float dur, float delay, float vol, int wave)
{
  int v;

  if (!audio) return;
  SDL_LockAudioDevice(audio);
  for (v = 0; v < MAXVOICES; v++)
    if (!voices[v].on) break;
  if (v == MAXVOICES) v = 0;
  voices[v].f0 = f0;
  voices[v].f1 = f1;
  voices[v].dur = dur;
  voices[v].t = 0;
  voices[v].delay = delay;
  voices[v].vol = vol;
  voices[v].wave = wave;
  voices[v].phase = 0;
  voices[v].on = 1;
  SDL_UnlockAudioDevice(audio);
}

static void
initAudio(void)
{
  SDL_AudioSpec want, have;

  if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) return;
  SDL_zero(want);
  want.freq = 44100;
  want.format = AUDIO_F32SYS;
  want.channels = 1;
  want.samples = 512;
  want.callback = audioCallback;
  audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
  if (!audio) return;
  audioRate = have.freq;
  SDL_PauseAudioDevice(audio, 0);
}

static void sndJump(void) { tone(280, 720, 0.16f, 0, 0.2f, 1); }
static void sndLand(void) { tone(240, 170, 0.06f, 0, 0.22f, 0); }
static void sndStar(void) { tone(880, 1500, 0.16f, 0, 0.2f, 1); }
static void sndLife(void) { tone(500, 1200, 0.25f, 0, 0.2f, 1); }
static void sndDie(void) { tone(420, 70, 0.8f, 0, 0.25f, 0); }
static void
sndClear(void)
{
  tone(523, 523, 0.15f, 0.00f, 0.2f, 0);
  tone(659, 659, 0.15f, 0.12f, 0.2f, 0);
  tone(784, 784, 0.15f, 0.24f, 0.2f, 0);
  tone(1047, 1047, 0.35f, 0.36f, 0.2f, 0);
}

/* ------------------------------------------------------------------ */
/* drawing helpers                                                     */

static void
color(SDL_Color c, int a)
{
  SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, a);
}

static void
rect(float x, float y, float w, float h)
{
  SDL_FRect r = { x, y, w, h };
  SDL_RenderFillRectF(ren, &r);
}

static void
circle(float cx0, float cy, float rad)
{
  int dy, r = (int)(rad + 0.5f);

  for (dy = -r; dy <= r; dy++) {
    float dx = sqrtf((float)(r * r - dy * dy));
    rect(cx0 - dx, cy + dy, dx * 2, 1);
  }
}

/* rounded horizontal bar, used for the platforms */
static void
capsule(float x, float y, float w, float h)
{
  rect(x + h / 2, y, w - h, h);
  circle(x + h / 2, y + h / 2, h / 2);
  circle(x + w - h / 2, y + h / 2, h / 2);
}

/* a little humanoid standing on the line y, size unit s */
static void
figure(float x, float y, float s, SDL_Color c)
{
  color(c, 255);
  rect(x - s * 0.5f, y - s * 1.9f, s, s * 1.2f);            /* body */
  rect(x - s * 0.45f, y - s * 0.7f, s * 0.35f, s * 0.7f);  /* legs */
  rect(x + s * 0.1f, y - s * 0.7f, s * 0.35f, s * 0.7f);
  circle(x, y - s * 2.5f, s * 0.6f);                        /* head */
}

static float
textWidth(const char *s, float scale)
{
  return (float)strlen(s) * 6 * scale - scale;
}

static void
text(const char *s, float x, float y, float scale)
{
  for (; *s; s++, x += 6 * scale) {
    const char *g = font_glyph(*s);
    int i;
    if (!g) continue;
    for (i = 0; i < 35; i++)
      if (g[i] == '#')
	rect(x + (i % 5) * scale, y + (i / 5) * scale, scale, scale);
  }
}

/* centred, shrunk if needed to fit 90% of the width */
static void
textC(const char *s, float cy, float scale)
{
  float w = textWidth(s, scale);
  if (w > W * 0.9f) {
    scale = floorf(scale * W * 0.9f / w);
    if (scale < 1) scale = 1;
  }
  text(s, (W - textWidth(s, scale)) / 2, cy, scale);
}

/* ------------------------------------------------------------------ */
/* projection: the hero stands at the front of the tower, the world    */
/* turns around him                                                    */

static float
screenY(int f)
{
  return heroY + (camFloor - f) * floorH;
}

/* screen x of an object at angle a, or -1 when on the hidden side */
static float
projX(float a, float *scale)
{
  float c = cosf(a);
  if (c <= 0.06f) return -1;
  *scale = 0.55f + 0.45f * c;
  return cx + R * sinf(a) * 0.96f;
}

static float
angDist(float a, float b)
{
  float d = fmodf(a - b, TAU);
  if (d > PI) d -= TAU;
  if (d < -PI) d += TAU;
  return fabsf(d);
}

/* ------------------------------------------------------------------ */
/* game logic                                                          */

static void
saveBest(void)
{
  FILE *f;

  if (!bestPath[0]) return;
  f = fopen(bestPath, "w");
  if (f) { fprintf(f, "%d\n", best); fclose(f); }
}

static void
loadBest(void)
{
  char *dir = SDL_GetPrefPath("grimpe", "grimpe");
  FILE *f;

  if (!dir) return;
  snprintf(bestPath, sizeof bestPath, "%sbest.txt", dir);
  SDL_free(dir);
  f = fopen(bestPath, "r");
  if (f) { if (fscanf(f, "%d", &best) != 1) best = 0; fclose(f); }
}

static void
layout(void)
{
  SDL_GetRendererOutputSize(ren, &W, &H);
  hudScale = floorf(W / 160.0f);
  if (hudScale < 2) hudScale = 2;
  hudY = H * 0.035f;
  heroY = H * 0.58f;
  cx = W / 2.0f;
  R = W * 0.44f;
  floorH = W * 0.17f;
  platH = floorH * 0.16f;
  heroS = W * 0.030f;
}

static int
towerHeight(int lv)
{
  int h = 10 + lv * 2;
  return h > 22 ? 22 : h;
}

static float
rotV(void)
{
  float v = 1.4f + 0.12f * level;
  return v > 2.6f ? 2.6f : v;
}

static void
loadTower(int lv)
{
  int i, h;

  towerH = towerHeight(lv);
  for (i = 0; i < MAXENEMIES; i++) enemies[i].floor = -1;
  for (i = 0; i < MAXSTARS; i++) stars[i].alive = 0;
  for (i = 0, h = 0; i < MAXENEMIES && h < 2 + lv; i++, h++) {
    enemies[i].floor = 2 + rand() % (towerH - 3);
    enemies[i].ang = (float)rand() / RAND_MAX * TAU;
    enemies[i].dir = rand() % 2 ? 1 : -1;
    enemies[i].spd = 0.5f + 0.12f * lv + (float)rand() / RAND_MAX * 0.35f;
    if (enemies[i].spd > 1.6f) enemies[i].spd = 1.6f;
    enemies[i].type = rand() % 2;
    enemies[i].turn = 2 + (float)rand() / RAND_MAX * 4;
  }
  for (i = 0; i < 3; i++) {
    stars[i].floor = 2 + rand() % (towerH - 2);
    stars[i].ang = (float)rand() / RAND_MAX * TAU;
    stars[i].type = rand() % 10 == 0 ? 1 : 0;
    stars[i].alive = 1;
  }
  tourShow = 1.6f;
}

static void
newGame(void)
{
  level = 0;
  lives = 3;
  score = 0;
  heroAng = 0;
  heroFloor = 0;
  heroHighest = 0;
  camFloor = 0;
  jumping = 0;
  invuln = 1.0f;
  prevBoth = 0;
  jumpKey = 0;
  loadTower(level);
  state = S_PLAY;
  stateTime = 0;
}

static void
startJump(void)
{
  jumping = 1;
  jumpT = 0;
  jumpTo = heroFloor + 1;
  sndJump();
}

static void
burst(float x, float y, SDL_Color c, int n)
{
  int i, k = 0;

  for (i = 0; i < MAXPARTS && k < n; i++) {
    if (parts[i].life > 0) continue;
    parts[i].x = x;
    parts[i].y = y;
    parts[i].vx = ((float)rand() / RAND_MAX - 0.5f) * W * 0.6f;
    parts[i].vy = ((float)rand() / RAND_MAX - 0.7f) * W * 0.6f;
    parts[i].life = 0.5f + (float)rand() / RAND_MAX * 0.3f;
    parts[i].c = c;
    k++;
  }
}

static void
die(void)
{
  SDL_Color red = { 229, 72, 77, 255 };

  sndDie();
  burst(cx, heroY - heroS, red, 14);
  jumping = 0;
  state = S_DEAD;
  stateTime = 0;
}

static void
respawn(void)
{
  heroAng = 0;
  heroFloor = 0;
  camFloor = 0;
  jumping = 0;
  invuln = 2.0f;
  jumpKey = 0;
  state = S_PLAY;
  stateTime = 0;
}

static void
update(float dt)
{
  int i;

  stateTime += dt;
  if (tourShow > 0) tourShow -= dt;
  for (i = 0; i < MAXPARTS; i++)
    if (parts[i].life > 0) {
      parts[i].life -= dt;
      parts[i].x += parts[i].vx * dt;
      parts[i].y += parts[i].vy * dt;
      parts[i].vy += W * 2.0f * dt;
    }

  if (state == S_DEAD) {
    if (stateTime > 1.0f) {
      lives--;
      if (lives <= 0) {
        if (score > best) { best = score; saveBest(); }
        state = S_OVER;
        stateTime = 0;
      }
      else
        respawn();
    }
    return;
  }
  if (state != S_PLAY)
    return;

  if (invuln > 0) invuln -= dt;

  /* turn the tower: left and right halves */
  heroAng += (rightHeld - leftHeld) * rotV() * dt;
  heroAng = fmodf(heroAng, TAU);
  if (heroAng < 0) heroAng += TAU;

  /* both buttons at once (or space/up): jump one floor up */
  {
    int both = leftHeld && rightHeld;
    if (!jumping && heroFloor < towerH - 1 &&
        ((both && !prevBoth) || jumpKey))
      startJump();
    prevBoth = both;
  }
  jumpKey = 0;

  if (jumping) {
    jumpT += dt / 0.38f;
    if (jumpT >= 1) {
      SDL_Color dust = { 184, 188, 196, 255 };
      jumping = 0;
      heroFloor = jumpTo;
      sndLand();
      burst(cx, heroY, dust, 4);
      if (heroFloor > heroHighest) {
        score += 10 * (heroFloor - heroHighest);
        heroHighest = heroFloor;
      }
      if (heroFloor >= towerH - 1) {
        score += 250 + 100 * level;
        sndClear();
        state = S_CLEAR;
        stateTime = 0;
        return;
      }
    }
  }

  /* enemies patrol the tower */
  for (i = 0; i < MAXENEMIES; i++) {
    enemy_t *e = &enemies[i];
    if (e->floor < 0) continue;
    e->ang += e->dir * e->spd * dt;
    e->ang = fmodf(e->ang, TAU);
    if (e->ang < 0) e->ang += TAU;
    e->turn -= dt;
    if (e->turn <= 0) {
      e->dir = -e->dir;
      e->turn = 2 + (float)rand() / RAND_MAX * 4;
    }
  }

  /* touched by an enemy while standing: fall */
  if (!jumping && invuln <= 0) {
    for (i = 0; i < MAXENEMIES; i++)
      if (enemies[i].floor == heroFloor &&
 	   angDist(enemies[i].ang, heroAng) < 0.26f) {
        die();
        return;
      }
  }

  /* stars and extra lives */
  if (!jumping) {
    for (i = 0; i < MAXSTARS; i++) {
      star_t *st = &stars[i];
      if (!st->alive || st->floor != heroFloor) continue;
      if (angDist(st->ang, heroAng) < 0.3f) {
        SDL_Color col = st->type
	  ? (SDL_Color){ 229, 72, 77, 255 }
	  : (SDL_Color){ 242, 217, 78, 255 };
        st->alive = 0;
        if (st->type) { if (lives < 9) lives++; sndLife(); }
        else { score += 100; sndStar(); }
        burst(cx, heroY - heroS * 2, col, 8);
      }
    }
  }

  /* camera follows the hero up */
  camFloor += (heroFloor - camFloor) * (dt * 8 > 1 ? 1 : dt * 8);
}

/* ------------------------------------------------------------------ */
/* rendering                                                           */

static void
drawTower(void)
{
  SDL_Color plat = TOWERCOL[level % 6];
  float top = screenY(towerH - 1) - floorH * 0.6f;
  float bottom = screenY(0) + platH;
  int i, f, N = 32;

  /* ground under the tower */
  if (bottom < H) {
    SDL_SetRenderDrawColor(ren, 16, 18, 34, 255);
    rect(0, bottom, W, H - bottom);
    SDL_SetRenderDrawColor(ren, 60, 66, 96, 255);
    rect(0, bottom, W, 2);
  }

  /* cylinder body, lit from the front */
  if (bottom > 0 && top < H) {
    if (top < 0) top = 0;
    if (bottom > H) bottom = H;
    for (i = 0; i < N; i++) {
      float f0 = -1 + 2.0f * i / N;
      float f1 = -1 + 2.0f * (i + 1) / N;
      float b = sqrtf(1 - f0 * f0);
      SDL_SetRenderDrawColor(ren,
			     (int)(26 + 62 * b), (int)(30 + 70 * b),
			     (int)(52 + 92 * b), 255);
      rect(cx + R * f0, top, R * (f1 - f0) + 1, bottom - top);
    }
  }

  /* platforms */
  for (f = 0; f < towerH; f++) {
    float y = screenY(f);
    if (y < -floorH || y > H + floorH) continue;
    color(plat, 255);
    capsule(cx - R, y, 2 * R, platH);
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 60);
    rect(cx - R + platH / 2, y, 2 * R - platH, platH * 0.25f);
  }

  /* flag on the top floor */
  {
    float y = screenY(towerH - 1);
    if (y > -floorH && y < H + floorH) {
      SDL_SetRenderDrawColor(ren, 200, 204, 214, 255);
      rect(cx - 1.5f, y - floorH * 0.55f, 3, floorH * 0.55f);
      color((SDL_Color){ 242, 217, 78, 255 }, 255);
      for (i = 0; i < (int)(floorH * 0.28f); i++)
 rect(cx + 1.5f, y - floorH * 0.55f + i,
	      (floorH * 0.28f - i) * 0.9f, 1);
    }
  }
}

static void
drawStars(void)
{
  int i;

  for (i = 0; i < MAXSTARS; i++) {
    star_t *st = &stars[i];
    float sc, x, y, r;
    if (!st->alive) continue;
    x = projX(st->ang - heroAng, &sc);
    if (x < 0) continue;
    y = screenY(st->floor) - platH - W * 0.02f * sc;
    r = W * 0.014f * sc;
    if (st->type) {  /* extra life: a plus */
      SDL_Color red = { 229, 72, 77, 255 };
      color(red, 255);
      rect(x - r, y - r / 3, r * 2, r / 1.5f);
      rect(x - r / 3, y - r, r / 1.5f, r * 2);
    }
    else {           /* star: a spinning diamond */
      SDL_Color yel = { 242, 217, 78, 255 };
      color(yel, 255);
      circle(x, y, r);
      SDL_SetRenderDrawColor(ren, 255, 255, 255, 150);
      rect(x - r * 1.6f, y - 1, r * 3.2f, 2);
      rect(x - 1, y - r * 1.6f, 2, r * 3.2f);
    }
  }
}

static void
drawEnemies(void)
{
  int i;

  for (i = 0; i < MAXENEMIES; i++) {
    enemy_t *e = &enemies[i];
    float sc, x;
    if (e->floor < 0) continue;
    x = projX(e->ang - heroAng, &sc);
    if (x < 0) continue;
    figure(x, screenY(e->floor), heroS * 0.9f * sc, ENEMYCOL[e->type]);
  }
}

static void
drawHero(void)
{
  float y = heroY, s = heroS;
  SDL_Color cyan = { 63, 184, 201, 255 };
  SDL_Color white = { 245, 245, 250, 255 };

  if (state == S_DEAD)
    y += stateTime * stateTime * H * 1.6f;   /* falling */
  else if (jumping)
    y -= floorH * 1.15f * 4 * jumpT * (1 - jumpT);
  if (state == S_DEAD && y > H + heroS * 4) return;
  if (invuln > 0 && fmodf(stateTime, 0.2f) < 0.1f) return;  /* blink */

  figure(cx, y, s, cyan);
  SDL_SetRenderDrawColor(ren, white.r, white.g, white.b, 255);
  circle(cx, y - s * 2.5f, s * 0.6f);        /* white head */
}

static void
drawArrow(float cx0, float cy, float s, int dir, int held)
{
  int i;

  SDL_SetRenderDrawColor(ren, 255, 255, 255, held ? 150 : 45);
  for (i = 0; i < (int)s; i++) {
    float h = s - i;   /* triangle pointing toward dir */
    rect(cx0 + dir * (i - s / 2) - 0.5f, cy - h / 2, 1.5f, h);
  }
}

static void
render(void)
{
  int i;
  char buf[64];
  SDL_Color white = { 240, 240, 245, 255 };

  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  /* background: vertical gradient and a few fixed stars */
  for (i = 0; i < 32; i++) {
    SDL_SetRenderDrawColor(ren, 13 + i / 3, 16 + i / 3, 32 + i * 3 / 4, 255);
    rect(0, H * i / 32.0f, W, H / 32.0f + 1);
  }
  SDL_SetRenderDrawColor(ren, 255, 255, 255, 90);
  for (i = 0; i < MAXSKY; i++)
    rect(skyX[i] * W, skyY[i] * H * 0.9f, 2, 2);

  drawTower();
  drawStars();
  drawEnemies();
  drawHero();

  /* HUD */
  color(white, 255);
  if (state != S_TITLE) {
    snprintf(buf, sizeof buf, "%d", score);
    text(buf, W * 0.02f, hudY, hudScale);
    snprintf(buf, sizeof buf, "TOUR %d", level + 1);
    textC(buf, hudY, hudScale);
    for (i = 0; i < lives && i < 9; i++) {
      SDL_SetRenderDrawColor(ren, 229, 72, 77, 255);
      rect(W * 0.98f - (i + 1) * hudScale * 7, hudY + hudScale * 2,
	   hudScale * 5, hudScale * 3);
    }
  }

  for (i = 0; i < MAXPARTS; i++)
    if (parts[i].life > 0) {
      color(parts[i].c, (int)(255 * (parts[i].life > 0.5f ? 1 : parts[i].life * 2)));
      rect(parts[i].x, parts[i].y, W * 0.008f, W * 0.008f);
    }

  /* bottom: the two touch zones */
  SDL_SetRenderDrawColor(ren, 255, 255, 255, 25);
  rect(W / 2.0f - 1, H * 0.88f, 2, H * 0.1f);
  drawArrow(W * 0.25f, H * 0.93f, W * 0.09f, -1, leftHeld);
  drawArrow(W * 0.75f, H * 0.93f, W * 0.09f, 1, rightHeld);
  if (leftHeld && rightHeld) {   /* jump hint in the middle */
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 150);
    for (i = 0; i < (int)(W * 0.06f); i++) {
      float h = W * 0.06f - i;
      rect(W / 2 - h / 2, H * 0.93f - i, h, 1.5f);
    }
  }

  color(white, 255);
  if (state == S_TITLE) {
    textC("GRIMPE", H * 0.22f, floorf(W / 40.0f));
    snprintf(buf, sizeof buf, "RECORD %d", best);
    textC(buf, H * 0.37f, hudScale * 1.5f);
    if (fmodf(stateTime, 1.2f) < 0.8f)
      textC("TOUCHE POUR JOUER", H * 0.52f, hudScale * 1.5f);
    textC("GAUCHE: TOURNER A GAUCHE", H * 0.63f, hudScale);
    textC("DROITE: TOURNER A DROITE", H * 0.63f + hudScale * 12, hudScale);
    textC("LES DEUX: SAUTER ETAGE", H * 0.63f + hudScale * 24, hudScale);
  }
  else if (tourShow > 0 && state == S_PLAY) {
    snprintf(buf, sizeof buf, "TOUR %d", level + 1);
    textC(buf, H * 0.30f, hudScale * 2.5f);
  }

  if (state == S_CLEAR) {
    textC("TOUR TERMINE !", H * 0.42f, hudScale * 2.5f);
    snprintf(buf, sizeof buf, "SCORE %d", score);
    textC(buf, H * 0.50f, hudScale * 1.5f);
  }
  else if (state == S_OVER) {
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 120);
    rect(0, H * 0.38f, W, H * 0.22f);
    color(white, 255);
    textC("PARTIE TERMINEE", H * 0.41f, hudScale * 2.5f);
    snprintf(buf, sizeof buf, "SCORE %d", score);
    textC(buf, H * 0.49f, hudScale * 1.5f);
    if (score >= best && score > 0)
      textC("NOUVEAU RECORD !", H * 0.54f, hudScale * 1.5f);
  }
  else if (state == S_PAUSE) {
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 140);
    rect(0, 0, W, H);
    color(white, 255);
    textC("PAUSE", H * 0.42f, hudScale * 3);
    textC("TOUCHE POUR REPRENDRE", H * 0.50f, hudScale * 1.5f);
  }

  SDL_RenderPresent(ren);
}

/* ------------------------------------------------------------------ */
/* input                                                               */

static void
recountFingers(void)
{
  int i;

  leftHeld = rightHeld = 0;
  for (i = 0; i < nfingers; i++) {
    if (fingers[i].side < 0) leftHeld = 1;
    else rightHeld = 1;
  }
}

/* a new touch (or key) while not playing */
static void
tap(void)
{
  if (state == S_TITLE && stateTime > 0.3f) newGame();
  else if (state == S_OVER && stateTime > 1.0f) { state = S_TITLE; stateTime = 0; }
  else if (state == S_PAUSE) { state = pausedFrom; stateTime = 0; }
}

static void
handle(SDL_Event *e)
{
  int i;

  switch (e->type) {
  case SDL_FINGERDOWN:
    if (nfingers < MAXFINGERS) {
      fingers[nfingers].id = e->tfinger.fingerId;
      fingers[nfingers].side = e->tfinger.x < arcade_option("ARCADE_SPLIT",50,35,65)/100.f ? -1 : 1;
      nfingers++;
    }
    recountFingers();
    tap();
    break;
  case SDL_FINGERUP:
    for (i = 0; i < nfingers; i++)
      if (fingers[i].id == e->tfinger.fingerId) {
	fingers[i] = fingers[--nfingers];
	break;
      }
    recountFingers();
    break;
  case SDL_KEYDOWN:
  case SDL_KEYUP:
    if (e->key.repeat) break;
    if (e->key.keysym.sym == SDLK_LEFT) leftHeld = e->type == SDL_KEYDOWN;
    else if (e->key.keysym.sym == SDLK_RIGHT) rightHeld = e->type == SDL_KEYDOWN;
    else if (e->type == SDL_KEYDOWN &&
	     (e->key.keysym.sym == SDLK_UP || e->key.keysym.sym == SDLK_SPACE))
      jumpKey = 1;
    if (e->type == SDL_KEYDOWN) tap();
    break;
  case SDL_WINDOWEVENT:
    if (e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) layout();
    if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST &&
	(state == S_PLAY || state == S_DEAD)) {
      pausedFrom = state;
      state = S_PAUSE;
      nfingers = 0;
      recountFingers();
    }
    break;
  }
}

/* ------------------------------------------------------------------ */

int
main(int argc, char **argv)
{
  SDL_Event e;
  Uint64 last, now;
  float acc = 0;
  int running = 1, i;

  (void)argc; (void)argv;
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) < 0) {
    fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  win = SDL_CreateWindow("Grimpe", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
			 540, 1170, SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_RESIZABLE);
  if (!win) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
  ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
  if (!ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
  SDL_ShowCursor(SDL_DISABLE);

  srand((unsigned)SDL_GetTicks() ^ 0x5eed);
  for (i = 0; i < MAXSKY; i++) {
    skyX[i] = (float)rand() / RAND_MAX;
    skyY[i] = (float)rand() / RAND_MAX;
  }
  initAudio();
  loadBest();
  layout();
  loadTower(0);

  last = SDL_GetPerformanceCounter();
  while (running) {
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_QUIT) running = 0;
      else handle(&e);
    }

    now = SDL_GetPerformanceCounter();
    acc += (float)(now - last) / SDL_GetPerformanceFrequency();
    last = now;
    if (acc > 0.25f) acc = 0.25f;
    while (acc >= STEP) {
      if (state != S_PAUSE) update(STEP);
      acc -= STEP;
    }

    if (state == S_CLEAR && stateTime > 1.8f) {
      level++;
      loadTower(level);
      heroAng = 0;
      heroFloor = 0;
      heroHighest = 0;
      camFloor = 0;
      jumping = 0;
      invuln = 1.0f;
      prevBoth = 0;
      jumpKey = 0;
      state = S_PLAY;
      stateTime = 0;
    }

    render();
    if (state == S_PAUSE) SDL_Delay(50);
  }

  if (score > best) { best = score; saveBest(); }
  if (audio) SDL_CloseAudioDevice(audio);
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}