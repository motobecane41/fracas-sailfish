/*
 * Fracas -- a brick breaker for Sailfish OS, played with two buttons:
 * touch the left half of the screen to move left, the right half to move
 * right. Touching both sides launches the ball.
 *
 * Everything is drawn with rectangles and synthesized sounds: no assets.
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

#define COLS 12
#define MAXROWS 10
#define MAXBALLS 8
#define MAXDROPS 6
#define MAXPARTS 160
#define MAXVOICES 12
#define MAXFINGERS 10
#define STEP (1.0f / 120.0f)

enum { B_NONE = 0, B_C1, B_C2, B_C3, B_C4, B_C5, B_C6, B_HARD, B_STEEL };
enum { P_WIDE, P_MULTI, P_SLOW, P_LIFE, P_COUNT };
enum { S_TITLE, S_SERVE, S_PLAY, S_CLEAR, S_OVER, S_PAUSE };

/* original level layouts, 12 columns:
   . empty, 1-6 coloured (1 hit), H hard (2 hits), X steel (unbreakable) */
static const char *LEVELS[][MAXROWS] = {
  { "............",
    "111111111111",
    "222222222222",
    "333333333333",
    "444444444444",
    "555555555555", NULL },
  { ".....66.....",
    "....5555....",
    "...444444...",
    "..33333333..",
    ".2222222222.",
    "111111111111", NULL },
  { "1.2.3.4.5.6.",
    ".1.2.3.4.5.6",
    "HHHHHHHHHHHH",
    "6.5.4.3.2.1.",
    ".6.5.4.3.2.1", NULL },
  { "..11....11..",
    ".1111..1111.",
    "111111111111",
    "111111111111",
    ".1111111111.",
    "..11111111..",
    "...111111...",
    "....1111....", NULL },
  { "X..........X",
    "X.33333333.X",
    "X.3HHHHHH3.X",
    "X.3H4444H3.X",
    "X.3HHHHHH3.X",
    "X.33333333.X", NULL },
  { ".....HH.....",
    "....H33H....",
    "...H3443H...",
    "..H345543H..",
    "...H3443H...",
    "....H33H....",
    ".....HH.....", NULL },
  { "222.HHHH.222",
    "333.4444.333",
    "444.5555.444",
    "XXX......XXX",
    "555.6666.555",
    "666.1111.666", NULL },
  { "11........11",
    "222......222",
    "3333....3333",
    "HHHHH..HHHHH",
    "5555....5555",
    "666......666", NULL },
  { "XXXXX..XXXXX",
    "............",
    ".5555555555.",
    ".5HHHHHHHH5.",
    ".5H666666H5.",
    ".5HHHHHHHH5.",
    ".5555555555.", NULL },
  { "HHHHHHHHHHHH",
    "H6666666666H",
    "H5555555555H",
    "H4444444444H",
    "H3333333333H",
    "H2222222222H",
    "H1111111111H",
    "HHHHHHHHHHHH", NULL },
};
#define NLEVELS ((int)(sizeof LEVELS / sizeof LEVELS[0]))

static const SDL_Color BRICKCOL[] = {
  {0, 0, 0, 0},
  {229, 72, 77, 255},   /* red */
  {245, 165, 36, 255},  /* orange */
  {242, 217, 78, 255},  /* yellow */
  {70, 167, 88, 255},   /* green */
  {63, 184, 201, 255},  /* cyan */
  {142, 106, 216, 255}, /* violet */
  {184, 188, 196, 255}, /* hard */
  {120, 98, 62, 255},   /* steel */
};

static const SDL_Color DROPCOL[P_COUNT] = {
  {63, 184, 201, 255},  /* wide */
  {242, 217, 78, 255},  /* multi */
  {142, 106, 216, 255}, /* slow */
  {229, 72, 77, 255},   /* life */
};

/* ------------------------------------------------------------------ */
/* state                                                               */

typedef struct { float x, y, vx, vy; int alive; } ball_t;
typedef struct { float x, y; int type, alive; } drop_t;
typedef struct { float x, y, vx, vy, life; SDL_Color c; } part_t;
typedef struct { SDL_FingerID id; int side; } finger_t;

static SDL_Window *win;
static SDL_Renderer *ren;
static int W, H;

/* layout (pixels) */
static float fieldL, fieldR, fieldT, fieldB;
static float gridX, gridY, brickW, brickH;
static float padY, padH, padBaseW, ballR;
static float hudY, hudScale;

static unsigned char bricks[MAXROWS][COLS];
static unsigned char hits[MAXROWS][COLS];

static ball_t balls[MAXBALLS];
static drop_t drops[MAXDROPS];
static part_t parts[MAXPARTS];

static float padX, padW, padV;
static float wideTime, slowTime;
static float speed;        /* ball speed, pixels per second */
static int bricksHit;
static float serveTime;    /* time spent with the ball on the paddle */
static float stateTime;
static int showLevel;     /* level name shown until the first launch */

static int state = S_TITLE, pausedFrom = S_PLAY;
static int level, lives, score, best;
static int leftHeld, rightHeld;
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

static void sndWall(void) { tone(520, 500, 0.05f, 0, 0.18f, 1); }
static void sndPaddle(void) { tone(330, 300, 0.08f, 0, 0.25f, 0); }
static void sndBrick(int row) { float f = 880 - row * 45; tone(f, f * 1.05f, 0.07f, 0, 0.18f, 0); }
static void sndHard(void) { tone(1400, 1300, 0.06f, 0, 0.12f, 0); }
static void sndSteel(void) { tone(200, 180, 0.05f, 0, 0.2f, 2); }
static void sndBonus(void) { tone(500, 1200, 0.25f, 0, 0.2f, 1); }
static void sndLose(void) { tone(440, 90, 0.7f, 0, 0.25f, 0); }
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
circle(float cx, float cy, float rad)
{
  int dy, r = (int)(rad + 0.5f);

  for (dy = -r; dy <= r; dy++) {
    float dx = sqrtf((float)(r * r - dy * dy));
    rect(cx - dx, cy + dy, dx * 2, 1);
  }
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
  char *dir = SDL_GetPrefPath("fracas", "fracas");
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
  float top;

  SDL_GetRendererOutputSize(ren, &W, &H);
  top = H * 0.035f;                    /* room for the status area */
  hudScale = floorf(W / 160.0f);
  if (hudScale < 2) hudScale = 2;
  hudY = top;
  fieldT = top + hudScale * 7 + H * 0.02f;
  fieldL = W * 0.02f;
  fieldR = W - W * 0.02f;
  fieldB = H * 0.86f;
  brickW = (fieldR - fieldL) / COLS;
  brickH = brickW * 0.45f;
  gridX = fieldL;
  gridY = fieldT + brickH * 3.0f;
  padY = H * 0.80f;
  padH = W * 0.026f;
  padBaseW = W * 0.19f;
  ballR = W * 0.013f;
}

static float
baseSpeed(void)
{
  float s = W * (0.85f + 0.05f * level);
  if (s > W * 1.5f) s = W * 1.5f;
  return s;
}

static void
loadLevel(int n)
{
  const char **lv = LEVELS[n % NLEVELS];
  int r, c;

  memset(bricks, 0, sizeof bricks);
  memset(hits, 0, sizeof hits);
  showLevel = 1;
  for (r = 0; r < MAXROWS && lv[r]; r++)
    for (c = 0; c < COLS; c++) {
      char ch = lv[r][c];
      if (ch >= '1' && ch <= '6') bricks[r][c] = B_C1 + (ch - '1');
      else if (ch == 'H') { bricks[r][c] = B_HARD; hits[r][c] = 2; }
      else if (ch == 'X') bricks[r][c] = B_STEEL;
    }
}

static int
bricksLeft(void)
{
  int r, c, n = 0;

  for (r = 0; r < MAXROWS; r++)
    for (c = 0; c < COLS; c++)
      if (bricks[r][c] && bricks[r][c] != B_STEEL) n++;
  return n;
}

static void
serve(void)
{
  memset(balls, 0, sizeof balls);
  memset(drops, 0, sizeof drops);
  balls[0].alive = 1;
  padW = padBaseW;
  balls[0].x = padX + padW * 0.15f;
  balls[0].y = padY - ballR;
  wideTime = slowTime = 0;
  speed = baseSpeed();
  serveTime = 0;
  state = S_SERVE;
}

static void
newGame(void)
{
  level = 0;
  lives = 3;
  score = 0;
  bricksHit = 0;
  padX = W / 2.0f;
  loadLevel(level);
  serve();
}

static void
launch(void)
{
  float a = (padV > 0 ? 1 : padV < 0 ? -1 : (rand() % 2 ? 1 : -1)) * 0.35f;
  balls[0].vx = speed * sinf(a);
  balls[0].vy = -speed * cosf(a);
  state = S_PLAY;
  showLevel = 0;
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
dropBonus(float x, float y)
{
  int i, t, roll = rand() % 100;

  if (roll >= 14) return;
  t = roll < 1 ? P_LIFE : roll < 6 ? P_WIDE : roll < 11 ? P_MULTI : P_SLOW;
  for (i = 0; i < MAXDROPS; i++)
    if (!drops[i].alive) {
      drops[i].x = x;
      drops[i].y = y;
      drops[i].type = t;
      drops[i].alive = 1;
      return;
    }
}

/* the ball touched brick (r,c) */
static void
hitBrick(int r, int c)
{
  int b = bricks[r][c];
  float x = gridX + (c + 0.5f) * brickW, y = gridY + (r + 0.5f) * brickH;

  if (b == B_STEEL) { sndSteel(); return; }
  if (b == B_HARD && --hits[r][c] > 0) {
    sndHard();
    burst(x, y, BRICKCOL[b], 4);
    return;
  }
  bricks[r][c] = B_NONE;
  score += b == B_HARD ? 30 : 10 + level;
  bricksHit++;
  if (bricksHit % 8 == 0 && speed < W * 1.6f) speed *= 1.02f;
  sndBrick(r);
  burst(x, y, BRICKCOL[b], 10);
  dropBonus(x, y);
}

/* first brick overlapping the ball's box, or -1 */
static int
brickAt(float x, float y, int *rr, int *cc)
{
  int c0 = (int)floorf((x - ballR - gridX) / brickW);
  int c1 = (int)floorf((x + ballR - gridX) / brickW);
  int r0 = (int)floorf((y - ballR - gridY) / brickH);
  int r1 = (int)floorf((y + ballR - gridY) / brickH);
  int r, c;

  for (r = r0; r <= r1; r++)
    for (c = c0; c <= c1; c++)
      if (r >= 0 && r < MAXROWS && c >= 0 && c < COLS && bricks[r][c]) {
	*rr = r;
	*cc = c;
	return 1;
      }
  return 0;
}

static void
keepAngle(ball_t *b)
{
  /* never let the ball go almost horizontal */
  float s = sqrtf(b->vx * b->vx + b->vy * b->vy);
  if (fabsf(b->vy) < s * 0.3f) {
    b->vy = (b->vy < 0 ? -1 : 1) * s * 0.3f;
    b->vx = (b->vx < 0 ? -1 : 1) * s * 0.954f;
  }
}

static void
moveBall(ball_t *b, float dt)
{
  float cur = sqrtf(b->vx * b->vx + b->vy * b->vy);
  float target = speed * (slowTime > 0 ? 0.65f : 1.0f);
  int steps, i, r, c;

  /* ease the speed toward its target */
  if (cur > 0) {
    float k = (cur + (target - cur) * 0.05f) / cur;
    b->vx *= k;
    b->vy *= k;
  }
  steps = (int)ceilf(target * dt / (ballR * 0.5f));
  if (steps < 1) steps = 1;
  dt /= steps;

  for (i = 0; i < steps && b->alive; i++) {
    float px = b->x, py = b->y;

    /* horizontal move */
    b->x += b->vx * dt;
    if (b->x - ballR < fieldL) { b->x = fieldL + ballR; b->vx = fabsf(b->vx); sndWall(); }
    if (b->x + ballR > fieldR) { b->x = fieldR - ballR; b->vx = -fabsf(b->vx); sndWall(); }
    if (brickAt(b->x, b->y, &r, &c)) {
      b->x = px;
      b->vx = -b->vx;
      hitBrick(r, c);
    }

    /* vertical move */
    b->y += b->vy * dt;
    if (b->y - ballR < fieldT) { b->y = fieldT + ballR; b->vy = fabsf(b->vy); sndWall(); }
    if (brickAt(b->x, b->y, &r, &c)) {
      b->y = py;
      b->vy = -b->vy;
      hitBrick(r, c);
      keepAngle(b);
    }

    /* paddle */
    if (b->vy > 0 && b->y + ballR >= padY && py + ballR <= padY + padH &&
	b->x >= padX - padW / 2 - ballR && b->x <= padX + padW / 2 + ballR) {
      float rel = (b->x - padX) / (padW / 2), a, s;
      if (rel < -1) rel = -1;
      if (rel > 1) rel = 1;
      a = rel * 1.05f;  /* up to 60 degrees */
      s = sqrtf(b->vx * b->vx + b->vy * b->vy);
      b->vx = s * sinf(a);
      b->vy = -s * cosf(a);
      b->y = padY - ballR;
      sndPaddle();
    }

    if (b->y - ballR > fieldB)
      b->alive = 0;
  }
}

static void
catchBonus(int t)
{
  int i, j, n;

  sndBonus();
  score += 50;
  switch (t) {
  case P_WIDE: wideTime = 15; break;
  case P_SLOW: slowTime = 10; break;
  case P_LIFE: if (lives < 9) lives++; break;
  case P_MULTI:
    for (i = 0; i < MAXBALLS; i++) {
      if (!balls[i].alive) continue;
      for (n = 0, j = 0; j < MAXBALLS && n < 2; j++) {
	if (balls[j].alive) continue;
	float a = atan2f(balls[i].vx, -balls[i].vy) + (n ? 0.45f : -0.45f);
	float s = sqrtf(balls[i].vx * balls[i].vx + balls[i].vy * balls[i].vy);
	balls[j].x = balls[i].x;
	balls[j].y = balls[i].y;
	balls[j].vx = s * sinf(a);
	balls[j].vy = -s * cosf(a);
	if (balls[j].vy > -s * 0.3f) balls[j].vy = -s * 0.3f;
	balls[j].alive = 1;
	n++;
      }
      break;
    }
    break;
  }
}

static void
update(float dt)
{
  int i, alive;
  float acc, maxV, target;

  stateTime += dt;
  for (i = 0; i < MAXPARTS; i++)
    if (parts[i].life > 0) {
      parts[i].life -= dt;
      parts[i].x += parts[i].vx * dt;
      parts[i].y += parts[i].vy * dt;
      parts[i].vy += W * 2.0f * dt;
    }

  if (state != S_SERVE && state != S_PLAY)
    return;

  /* paddle: quick acceleration, then full speed */
  maxV = W * 1.5f;
  acc = maxV / 0.12f;
  target = (rightHeld - leftHeld) * maxV;
  if (padV < target) { padV += acc * dt; if (padV > target) padV = target; }
  if (padV > target) { padV -= acc * dt; if (padV < target) padV = target; }
  if (!leftHeld && !rightHeld) padV = 0;
  padX += padV * dt;

  if (wideTime > 0) wideTime -= dt;
  if (slowTime > 0) slowTime -= dt;
  target = padBaseW * (wideTime > 0 ? 1.5f : 1.0f);
  padW += (target - padW) * 0.1f;
  if (padX < fieldL + padW / 2) { padX = fieldL + padW / 2; padV = 0; }
  if (padX > fieldR - padW / 2) { padX = fieldR - padW / 2; padV = 0; }

  if (state == S_SERVE) {
    balls[0].x = padX + padW * 0.15f;
    balls[0].y = padY - ballR;
    serveTime += dt;
    if (serveTime > 2.0f || (leftHeld && rightHeld && serveTime > 0.3f))
      launch();
    return;
  }

  for (i = 0, alive = 0; i < MAXBALLS; i++)
    if (balls[i].alive) {
      moveBall(&balls[i], dt);
      if (balls[i].alive) alive++;
    }

  for (i = 0; i < MAXDROPS; i++) {
    drop_t *d = &drops[i];
    if (!d->alive) continue;
    d->y += W * 0.35f * dt;
    if (d->y > padY - brickH * 0.4f && d->y < padY + padH &&
	fabsf(d->x - padX) < padW / 2 + brickW * 0.4f) {
      d->alive = 0;
      catchBonus(d->type);
    }
    else if (d->y > fieldB)
      d->alive = 0;
  }

  if (!alive) {
    sndLose();
    lives--;
    if (lives <= 0) {
      if (score > best) { best = score; saveBest(); }
      state = S_OVER;
      stateTime = 0;
    }
    else
      serve();
    return;
  }

  if (bricksLeft() == 0) {
    sndClear();
    state = S_CLEAR;
    stateTime = 0;
  }
}

/* ------------------------------------------------------------------ */
/* rendering                                                           */

static void
drawBrick(int r, int c)
{
  int b = bricks[r][c];
  SDL_Color col = BRICKCOL[b];
  float x = gridX + c * brickW, y = gridY + r * brickH;
  float g = brickW * 0.04f;   /* gap */
  float e = brickH * 0.16f;   /* bevel */

  if (b == B_HARD && hits[r][c] == 1) {
    col.r = col.r * 6 / 10; col.g = col.g * 6 / 10; col.b = col.b * 6 / 10;
  }
  color(col, 255);
  rect(x + g, y + g, brickW - 2 * g, brickH - 2 * g);
  SDL_SetRenderDrawColor(ren, 255, 255, 255, 70);
  rect(x + g, y + g, brickW - 2 * g, e);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 80);
  rect(x + g, y + brickH - g - e, brickW - 2 * g, e);
  if (b == B_STEEL) {
    SDL_SetRenderDrawColor(ren, 255, 230, 170, 140);
    circle(x + brickW * 0.25f, y + brickH / 2, brickH * 0.12f);
    circle(x + brickW * 0.75f, y + brickH / 2, brickH * 0.12f);
  }
}

static void
drawDrop(drop_t *d)
{
  float w = brickW * 0.8f, h = brickH * 0.75f, x = d->x - w / 2, y = d->y - h / 2;
  float u = h / 7;

  color(DROPCOL[d->type], 255);
  rect(x + h / 2, y, w - h, h);
  circle(x + h / 2, d->y, h / 2);
  circle(x + w - h / 2, d->y, h / 2);
  SDL_SetRenderDrawColor(ren, 20, 22, 40, 255);
  switch (d->type) {
  case P_WIDE:   /* <--> */
    rect(d->x - w * 0.28f, d->y - u / 2, w * 0.56f, u);
    rect(d->x - w * 0.28f, d->y - u * 1.5f, u, u * 3);
    rect(d->x + w * 0.28f - u, d->y - u * 1.5f, u, u * 3);
    break;
  case P_MULTI:  /* three dots */
    circle(d->x - w * 0.2f, d->y, u);
    circle(d->x, d->y, u);
    circle(d->x + w * 0.2f, d->y, u);
    break;
  case P_SLOW:   /* two bars */
    rect(d->x - w * 0.22f, d->y - u * 1.5f, w * 0.44f, u);
    rect(d->x - w * 0.22f, d->y + u * 0.5f, w * 0.44f, u);
    break;
  case P_LIFE:   /* plus */
    rect(d->x - u * 2, d->y - u / 2, u * 4, u);
    rect(d->x - u / 2, d->y - u * 2, u, u * 4);
    break;
  }
}

static void
drawArrow(float cx, float cy, float s, int dir, int held)
{
  int i;

  SDL_SetRenderDrawColor(ren, 255, 255, 255, held ? 150 : 45);
  for (i = 0; i < (int)s; i++) {
    float h = s - i;   /* triangle pointing toward dir */
    rect(cx + dir * (i - s / 2) - 0.5f, cy - h / 2, 1.5f, h);
  }
}

static void
render(void)
{
  int r, c, i;
  char buf[64];
  SDL_Color white = { 240, 240, 245, 255 };

  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  /* background: vertical gradient */
  for (i = 0; i < 32; i++) {
    SDL_SetRenderDrawColor(ren, 13 + i / 3, 16 + i / 3, 32 + i * 3 / 4, 255);
    rect(0, H * i / 32.0f, W, H / 32.0f + 1);
  }

  /* walls */
  SDL_SetRenderDrawColor(ren, 90, 100, 140, 255);
  rect(0, fieldT - W * 0.01f, W, W * 0.01f);
  rect(0, fieldT, fieldL, fieldB - fieldT);
  rect(fieldR, fieldT, W - fieldR, fieldB - fieldT);

  /* HUD */
  color(white, 255);
  if (state != S_TITLE) {
  snprintf(buf, sizeof buf, "%d", score);
  text(buf, fieldL, hudY, hudScale);
  snprintf(buf, sizeof buf, "NIVEAU %d", level + 1);
  textC(buf, hudY, hudScale);
  for (i = 0; i < lives && i < 9; i++) {
    SDL_SetRenderDrawColor(ren, 229, 72, 77, 255);
    rect(fieldR - (i + 1) * hudScale * 7, hudY + hudScale * 2, hudScale * 5, hudScale * 3);
  }
  }

  if (state == S_TITLE) {
    color(white, 255);
    textC("FRACAS", H * 0.25f, floorf(W / 40.0f));
    snprintf(buf, sizeof buf, "RECORD %d", best);
    textC(buf, H * 0.40f, hudScale * 1.5f);
    if (fmodf(stateTime, 1.2f) < 0.8f)
      textC("TOUCHE POUR JOUER", H * 0.55f, hudScale * 1.5f);
    textC("GAUCHE: MOITIE GAUCHE", H * 0.66f, hudScale);
    textC("DROITE: MOITIE DROITE", H * 0.66f + hudScale * 12, hudScale);
    textC("LES DEUX: LANCER", H * 0.66f + hudScale * 24, hudScale);
  }
  else {
    for (r = 0; r < MAXROWS; r++)
      for (c = 0; c < COLS; c++)
	if (bricks[r][c]) drawBrick(r, c);

    for (i = 0; i < MAXDROPS; i++)
      if (drops[i].alive) drawDrop(&drops[i]);

    /* paddle */
    SDL_SetRenderDrawColor(ren, 63, 184, 201, 255);
    rect(padX - padW / 2 + padH / 2, padY, padW - padH, padH);
    circle(padX - padW / 2 + padH / 2, padY + padH / 2, padH / 2);
    circle(padX + padW / 2 - padH / 2, padY + padH / 2, padH / 2);
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 120);
    rect(padX - padW / 2 + padH / 2, padY + padH * 0.15f, padW - padH, padH * 0.2f);

    /* balls */
    SDL_SetRenderDrawColor(ren, 250, 250, 255, 255);
    for (i = 0; i < MAXBALLS; i++)
      if (balls[i].alive) circle(balls[i].x, balls[i].y, ballR);
  }

  for (i = 0; i < MAXPARTS; i++)
    if (parts[i].life > 0) {
      color(parts[i].c, (int)(255 * (parts[i].life > 0.5f ? 1 : parts[i].life * 2)));
      rect(parts[i].x, parts[i].y, W * 0.008f, W * 0.008f);
    }

  /* bottom: the two touch zones */
  SDL_SetRenderDrawColor(ren, 255, 255, 255, 25);
  rect(W / 2.0f - 1, fieldB + H * 0.02f, 2, H - fieldB - H * 0.04f);
  drawArrow(W * 0.25f, (fieldB + H) / 2, W * 0.09f, -1, leftHeld);
  drawArrow(W * 0.75f, (fieldB + H) / 2, W * 0.09f, 1, rightHeld);

  color(white, 255);
  if (state == S_SERVE && showLevel) {
    snprintf(buf, sizeof buf, "NIVEAU %d", level + 1);
    textC(buf, H * 0.55f, hudScale * 2.5f);
  }
  if (state == S_CLEAR) {
    textC("BRAVO !", H * 0.45f, hudScale * 3);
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
    if (e->type == SDL_KEYDOWN) tap();
    break;
  case SDL_WINDOWEVENT:
    if (e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) layout();
    if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST &&
	(state == S_PLAY || state == S_SERVE)) {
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
  int running = 1;

  (void)argc; (void)argv;
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) < 0) {
    fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  win = SDL_CreateWindow("Fracas", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
			 540, 1170, SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_RESIZABLE);
  if (!win) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
  ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
  if (!ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
  SDL_ShowCursor(SDL_DISABLE);

  srand((unsigned)SDL_GetTicks() ^ 0x5eed);
  initAudio();
  loadBest();
  layout();
  padX = W / 2.0f;
  padW = padBaseW;
  loadLevel(0);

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
      loadLevel(level);
      serve();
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
