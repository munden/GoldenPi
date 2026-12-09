/*
 * Online deathmatch: settings, test-mode lobby walker, match launch.
 * See docs/online.md.
 */
#include "port_math.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "platform.h"
#include "system.h"
#include "config.h"
#include "net.h"
#include "netplay.h"
#include <SDL.h>
#include "input.h"
/* game state read for the desync hash (read-only) */
#include "player.h"
#include "stan.h"
#include "gun.h"
#include "bondinv.h"
extern void stanResetHits(void);

/* game globals (src/game/front.c, mp_weapon.c, boss.c); int-sized enums. */
extern int32_t selected_num_players, MP_stage_selected, selected_stage, game_length,
               aim_sight_adjustment, scenario, gamemode, selected_difficulty;
extern int32_t player_char[], player_handicap[], controlstyle_player[];
extern void reset_mp_options_for_scenario(int);
extern void setMPWeaponSet(int32_t);
extern void bossSetLoadedStage(int);
extern void lvlSetSelectedDifficulty(int);
extern struct mp_stage_setup { uint16_t folder_text_preset, select_screen_text_preset; int32_t photo, stage_id, unlock_after, min_player, max_player; } multi_stage_setups[];   /* = src/game/front.h */

#define GAMEMODE_MULTI_ 1
#define DIFFICULTY_MULTI_ 4

static char cfgName[NET_NAME_LEN + 1];
static char cfgServer[128] = "pi.munden.org";
static int  cfgPort = 27007;

PD_CONSTRUCTOR static void netplayConfigInit(void)
{
    configRegisterString("Net.Name", cfgName, sizeof cfgName);
    configRegisterString("Net.Server", cfgServer, sizeof cfgServer);
    configRegisterInt("Net.Port", &cfgPort, 1, 65535);
}

const char *netplayName(void)
{
    static char def[NET_NAME_LEN + 1];
    if (cfgName[0]) return cfgName;
    if (!def[0]) {
        char host[64] = "";
        int i, n = 0;
#ifndef _WIN32
        gethostname(host, sizeof host - 1);
#endif
        for (i = 0; host[i] && host[i] != '.' && n < NET_NAME_LEN - 1; i++)
            if (isalnum((unsigned char)host[i]) || host[i] == '-')
                def[n++] = (char)toupper((unsigned char)host[i]);
        def[n] = 0;
        if (!def[0]) strcpy(def, "PLAYER");
    }
    return def;
}
void netplaySetName(const char *name)
{
    snprintf(cfgName, sizeof cfgName, "%s", name);
    configSave();
}
static int prefChar = -1;     /* character chosen in the lobby menu, -1 = by slot */
void portNetSetLocalChar(int c) { prefChar = c; }
const char *netplayServer(void) { return cfgServer[0] ? cfgServer : "pi.munden.org"; }
int netplayPort(void) { return cfgPort; }

/* ---- settings ---------------------------------------------------------- */

void netSettingsDefault(NetSettings *s)
{
    memset(s, 0, sizeof *s);
    s->version = NETPLAY_SETTINGS_VERSION;
    s->scenario = 0;
    s->stage = 0;
    s->length = 2;
    s->weapons = 0;
    s->frameDelta = 2;
    s->inputDelay = 3;
    s->aimSight = 3;
}

int netSettingsPack(const NetSettings *s, uint8_t *out)
{
    memcpy(out, s, sizeof *s);   /* all uint8_t: no padding, no endianness */
    return (int)sizeof *s;
}

int netSettingsUnpack(NetSettings *s, const uint8_t *in, int len)
{
    if (len < (int)sizeof *s || in[0] != NETPLAY_SETTINGS_VERSION) return -1;
    memcpy(s, in, sizeof *s);
    if (s->scenario != 0 && s->scenario != 3 && s->scenario != 4) return -1;
    if (s->stage > 6 || s->length > 6 || s->weapons > 13 || s->aimSight > 3) return -1;
    if (s->frameDelta < 1 || s->frameDelta > 3 || s->inputDelay < 1 || s->inputDelay > 8) return -1;
    return 0;
}


extern int atoi(const char *);
static int envInt(const char *k, int d) { const char *v = getenv(k); return v && *v ? atoi(v) : d; }

/* ---- match state ------------------------------------------------------- */

#define RING 256
#define FT_DELTA_US 16667

typedef struct Pad { int8_t sx, sy; uint16_t btn; } Pad;

static struct Match {
    int      pending;           /* START seen, stage not loaded yet */
    int      offline;           /* GE_MPTEST: local scripted pads, no network (dev/regression) */
    uint32_t offF;             /* offline: game frames fed so far */
    int      active;            /* lockstep running (pads + frame loop owned) */
    int      started;           /* first net frame done */
    NetStart start;
    NetSettings set;
    int      n, you, delta, delay;
    uint32_t F;                 /* frame being executed */
    Pad      in[NET_MAX_PLAYERS][RING];
    uint32_t recvNext[NET_MAX_PLAYERS];   /* next frame expected from player p */
    int      dropped[NET_MAX_PLAYERS];
    int      left[NET_MAX_PLAYERS];       /* dropped[] set because the player finished normally (BYE) */
    int      aborting;
    uint32_t peerHash[NET_MAX_PLAYERS][RING];
    uint8_t  peerHashOk[NET_MAX_PLAYERS][RING];
    uint32_t localHash[RING];
    int      cfgGot[NET_MAX_PLAYERS], cfgChar[NET_MAX_PLAYERS], cfgStyle[NET_MAX_PLAYERS];
    uint64_t t0;
    int      desync;
    int      maxFrames;
    int      fast, bot;
    uint32_t botSeed;
    int      localChar, localStyle;
    uint32_t savedOpts[8];
    int      optsSaved;
} M;

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = v & 255; p[1] = (v >> 8) & 255; p[2] = (v >> 16) & 255; p[3] = v >> 24; }

int portNetActive(void) { return M.active; }

static void sinkStart(const NetStart *st)
{
    memset(&M, 0, sizeof M);
    M.start = *st;
    M.n = st->players;
    M.you = st->yourPlayer;
}

static void sinkInput(int player, const uint8_t *d, int len)
{
    if (player < 0 || player >= NET_MAX_PLAYERS || len < 1) return;
    if (d[0] == 1 && len >= 3) {                 /* CONFIG: char, control style */
        M.cfgGot[player] = 1; M.cfgChar[player] = d[1]; M.cfgStyle[player] = d[2];
    } else if (d[0] == 3) {                      /* BYE: that player left the stage normally */
        M.left[player] = 1; M.dropped[player] = 1;
    } else if (d[0] == 2 && len >= 13) {         /* FRAME */
        uint32_t f = rd32(d + 1);
        Pad *p;
        if (f != M.recvNext[player]) {
            sysLogPrintf(LOG_WARNING, "net: player %d sent frame %u, expected %u", player, f, M.recvNext[player]);
            return;
        }
        p = &M.in[player][f & (RING - 1)];
        p->sx = (int8_t)d[5]; p->sy = (int8_t)d[6]; p->btn = (uint16_t)(d[7] | (d[8] << 8));
        M.peerHash[player][f & (RING - 1)] = rd32(d + 9);
        M.peerHashOk[player][f & (RING - 1)] = 1;
        M.recvNext[player] = f + 1;
    }
}

static void sinkDrop(int player)
{
    if (player < 0 || player >= NET_MAX_PLAYERS) return;
    M.dropped[player] = 1;
    sysLogPrintf(LOG_NOTE, "net: player %d dropped (had sent %u frames)", player, M.recvNext[player]);
}

PD_CONSTRUCTOR static void netplaySinkInit(void)
{
    static const NetMatchSink sink = { sinkStart, sinkInput, sinkDrop };
    netSetMatchSink(&sink);
}

/* ---- determinism helpers ----------------------------------------------- */

extern uint64_t g_randomSeed, g_chrObjRandomSeed;
extern int32_t g_GlobalTimer;
extern int32_t get_points_for_mp_player(int32_t);
extern PropRecord *chrpropGetActiveTail(void);
extern float portScreenShakeScale;
extern void updateFrameCounters(int32_t);
extern int32_t currentFrameCounter, lastFrameCounter, previousFrameCounter, halfFrameCounter, isFrameCounterOdd;
extern int32_t g_StageNum;
extern void portQuit(int);
extern void portNetJoyEnable(int32_t players);
extern void portNetJoyDisable(void);
extern void portNetPeekLocalPad(int8_t *sx, int8_t *sy, uint16_t *btn);

extern void gfx_set_present_pane(int x, int y, int w, int h);

static uint32_t hMix(uint32_t h, uint32_t v)
{
    h ^= v; h *= 16777619u; h ^= h >> 15;
    return h;
}
static uint32_t hF(uint32_t h, float f) { uint32_t b; memcpy(&b, &f, 4); return hMix(h, b); }
static uint32_t hU64(uint32_t h, uint64_t v) { return hMix(hMix(h, (uint32_t)v), (uint32_t)(v >> 32)); }

static uint32_t stateHash(int deep)
{
    uint32_t h = 2166136261u;
    int i;
    h = hU64(h, g_randomSeed);
    h = hU64(h, g_chrObjRandomSeed);
    h = hMix(h, (uint32_t)g_GlobalTimer);
    for (i = 0; i < M.n; i++) {
        struct player *pl = g_playerPointers[i];
        if (!pl) continue;
        if (pl->prop) { h = hF(h, pl->prop->pos.x); h = hF(h, pl->prop->pos.y); h = hF(h, pl->prop->pos.z); }
        h = hF(h, pl->bondhealth);
        h = hF(h, pl->bondarmour);
        h = hF(h, pl->vv_theta);
        h = hF(h, pl->vv_verta);
        h = hMix(h, (uint32_t)get_points_for_mp_player(i));
    }
    if (deep) {
        PropRecord *pr;
        int guard = 0;
        for (pr = chrpropGetActiveTail(); pr && guard < 5000; pr = pr->prev, guard++) {
            h = hMix(h, (uint32_t)pr->type | ((uint32_t)pr->flags << 8) | ((uint32_t)(uint16_t)pr->timetoregen << 16));
            h = hF(h, pr->pos.x); h = hF(h, pr->pos.y); h = hF(h, pr->pos.z);
        }
        h = hMix(h, (uint32_t)guard);
    }
    return h;
}

/* ---- bot / local pad --------------------------------------------------- */

static uint32_t mix32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }

static void botPad(int slot, uint32_t frame, Pad *p)
{
    uint32_t seg = frame / 24, r = mix32(M.botSeed * 131u + (uint32_t)slot * 7919u + seg * 104729u + 17u);
    uint32_t b = 0;
    p->sx = (int8_t)((int)(r & 0xFF) % 121 - 60);
    p->sy = (int8_t)((int)((r >> 8) & 0xFF) % 61 - 30);
    if (r & 0x10000)  b |= 0x0008;            /* C-up: forward (SOLITARE) */
    if (r & 0x20000)  b |= 0x0004;            /* C-down: back */
    if (r & 0x40000)  b |= 0x0002;            /* C-left: strafe */
    if (r & 0x80000)  b |= 0x0001;            /* C-right: strafe */
    if ((r >> 20) & 3) b |= (frame % 6) < 3 ? 0x2000 : 0;  /* Z: fire, in bursts */
    if ((r >> 22) & 1) b |= 0x0010;           /* R */
    if ((frame % 90) < 2) b |= 0x8000;        /* A: use / reload / menu confirm */
    if ((frame % 400) < 2) b |= 0x4000;       /* B */
    p->btn = (uint16_t)b;
}

static int duelAt(void)    /* dev: GE_NETDUEL=<net frame> face everybody at player 0 and hold fire from there on */
{
    static int v = -1;
    if (v < 0) v = envInt("GE_NETDUEL", 0);
    return v;
}

static void localPad(uint32_t frame, Pad *p)
{
    if (duelAt() && frame >= (uint32_t)duelAt()) { p->sx = 0; p->sy = 0; p->btn = (uint16_t)((envInt("GE_NETDUELLINE", 0) ? 0 : 0x0008) | ((frame % 12) < 4 ? 0x2000 : 0)); return; }
    if (M.bot) { botPad(M.you, frame, p); }
    else {
        int8_t sx, sy; uint16_t b;
        portNetPeekLocalPad(&sx, &sy, &b);
        p->sx = sx; p->sy = sy; p->btn = b;
    }
    p->btn &= (uint16_t)~0x1000;               /* START: no pause online */
}

/* Dev only (GE_MPTEST): steer towards the nearest other player and shoot, so a scripted
 * offline match produces kills. Reads live game state; never used online. */
static uint32_t huntLos[4], huntFrames[4];
static void huntPad(int slot, uint32_t frame, Pad *p)
{
    struct player *me = g_playerPointers[slot], *t = 0;
    float best = 1e30f, dx = 0, dz = 0, want, err;
    int los = 0;
    int i, sgn = envInt("GE_MPSIGN", 1);
    (void)frame;
    if (!me || !me->prop) return;
    {   /* stuck against a wall: back off and turn for a while */
        static float lx[4], lz[4]; static uint32_t chk[4], esc[4]; static int dir[4];
        uint32_t f = frame;
        if (f >= chk[slot] + 30) {
            float mx = me->prop->pos.x - lx[slot], mz = me->prop->pos.z - lz[slot];
            if (mx * mx + mz * mz < 30.f * 30.f && esc[slot] < f) {
                esc[slot] = f + 45; dir[slot] = (mix32(f * 31u + (uint32_t)slot) & 1) ? 1 : -1;
            }
            lx[slot] = me->prop->pos.x; lz[slot] = me->prop->pos.z; chk[slot] = f;
        }
        if (esc[slot] > f) {
            p->sx = (int8_t)(dir[slot] * 60); p->sy = 0;
            p->btn &= (uint16_t)~(0x0008 | 0x0004 | 0x2000);
            p->btn |= (esc[slot] - f > 25) ? 0x0004 : 0x0008;
            return;
        }
    }
    for (i = 0; i < M.n; i++) {          /* nearest player that is in line of sight */
        struct player *o = g_playerPointers[i];
        StandTile *stn;
        float x, z, d, y, ty;
        if (i == slot || !o || !o->prop || o->bonddead) continue;
        x = o->prop->pos.x - me->prop->pos.x; z = o->prop->pos.z - me->prop->pos.z;
        d = x * x + z * z;
        if (d >= best) continue;
        stn = me->prop->stan; y = me->prop->pos.y; ty = o->prop->pos.y;
        stanResetHits();
        if (stanTestLineUnobstructed(&stn, me->prop->pos.x, me->prop->pos.z, o->prop->pos.x, o->prop->pos.z,
                CDTYPE_OBJS | CDTYPE_DOORS | CDTYPE_PATHBLOCKER | CDTYPE_AIOPAQUE, y, y, ty, ty) != 0) {
            best = d; t = o; dx = x; dz = z; los = 1;
        }
    }
    huntFrames[slot & 3]++; if (los) huntLos[slot & 3]++;
    /* alternate: 100 frames of exploring (random walk from botPad), 100 of hunting */
    p->btn &= (uint16_t)~(0x4000 | 0x0010);     /* no weapon switching / R-aim in the offline test */
    if (!t || !los) {
        p->btn |= 0x0008;                                   /* wander: mostly forward */
        return;
    }
    want = atan2f(dx, dz) * 57.2957795f;
    err = want - me->vv_theta;
    while (err > 180.f) err -= 360.f;
    while (err < -180.f) err += 360.f;
    {
        float st = err * 1.2f * (float)sgn;
        if (st > 70.f) st = 70.f; if (st < -70.f) st = -70.f;
        p->sx = (int8_t)st;
    }
    p->btn &= (uint16_t)~(0x0008 | 0x0004 | 0x2000);
    if (err < 20.f && err > -20.f) {                       /* forward when roughly aligned, fire in bursts */
        if (best > 250.f * 250.f) p->btn |= 0x0008;
        if ((frame % 6) < 3 && err < 8.f && err > -8.f) p->btn |= 0x2000;
    }
    p->sy = 0;
    if (frame % 60 == 0 && slot == 0 && M.offline) sysLogPrintf(LOG_NOTE, "hunt err=%.1f", (double)err);
}

/* Called by joy.c once per game frame. */
int portNetPadGet(int player, int8_t *sx, int8_t *sy, uint16_t *btn)
{
    Pad *p;
    *sx = 0; *sy = 0; *btn = 0;
    if (M.offline && !M.active) {              /* scripted local pads for every player */
        Pad b;
        if (player < 0 || player >= M.n) return 0;
        if (player == 0) M.offF++;
        botPad(player, M.offF, &b);
        if (envInt("GE_MPHUNT", 1)) huntPad(player, M.offF, &b);
        *sx = b.sx; *sy = b.sy; *btn = b.btn & (uint16_t)~0x1000;
        return 1;
    }
    if (!M.active || player < 0 || player >= M.n || M.F < (uint32_t)M.delay) return 0;
    if (player != M.you && M.F >= M.recvNext[player]) return 0;     /* dropped: neutral */
    p = &M.in[player][M.F & (RING - 1)];
    *sx = p->sx; *sy = p->sy; *btn = p->btn;
    return 1;
}

/* ---- match launch ------------------------------------------------------ */

static void pinOptions(int on)
{
    int i;
    static const uint32_t canon[8] = { 0, 1, 0, 1, 1, 1, 0, 0 };   /* look, autoaim, aim, sight, lookahead, ammo, screen, ratio */
    if (on && !M.optsSaved) {
        for (i = 0; i < 8; i++) { M.savedOpts[i] = game_options_entries[i].current_value; game_options_entries[i].current_value = canon[i]; }
        M.optsSaved = 1;
    } else if (!on && M.optsSaved) {
        for (i = 0; i < 8; i++) game_options_entries[i].current_value = M.savedOpts[i];
        M.optsSaved = 0;
    }
}

void portNetBeginMatch(const NetStart *st)
{
    NetSettings s;
    int i;
    if (netSettingsUnpack(&s, st->settings, st->settingsLen) != 0) {
        sysLogPrintf(LOG_ERROR, "net: bad match settings");
        return;
    }
    sysLogPrintf(LOG_NOTE, "net: START seed=%08x players=%d you=%d scen=%d stage=%d len=%d wpn=%d delta=%d delay=%d",
                 st->seed, st->players, st->yourPlayer, s.scenario, s.stage, s.length, s.weapons,
                 s.frameDelta, s.inputDelay);
    M.set = s;
    M.delta = s.frameDelta; M.delay = s.inputDelay;
    /* frames below `delay` are neutral and never sent: the first FRAME is `delay` */
    for (i = 0; i < NET_MAX_PLAYERS; i++) M.recvNext[i] = (uint32_t)M.delay;
    M.n = st->players; M.you = st->yourPlayer;
    M.fast = envInt("GE_NETFAST", 0);
    M.bot = envInt("GE_NETBOT", 0);
    M.botSeed = (uint32_t)envInt("GE_NETBOTSEED", 1);
    M.maxFrames = envInt("GE_NETMAXFRAMES", 0);
    M.localChar = envInt("GE_NETCHAR", prefChar >= 0 ? prefChar : st->yourPlayer);
    M.localStyle = inputNetControlStyle();
    gamemode = GAMEMODE_MULTI_;
    selected_difficulty = DIFFICULTY_MULTI_;
    selected_num_players = st->players;
    for (i = 0; i < NET_MAX_PLAYERS; i++) { player_char[i] = i; player_handicap[i] = 5; controlstyle_player[i] = 0; }
    reset_mp_options_for_scenario(s.scenario);
    scenario = s.scenario;
    game_length = s.length;
    if (s.scenario == 0) setMPWeaponSet(s.weapons);
    aim_sight_adjustment = s.aimSight;
    MP_stage_selected = s.stage;
    selected_stage = multi_stage_setups[s.stage ? s.stage : 1].stage_id;
    lvlSetSelectedDifficulty(DIFFICULTY_MULTI_);
    M.pending = 1;
    bossSetLoadedStage(selected_stage);
}

static uint64_t seedMix(uint64_t x)
{
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

/* Stage-load hook (src/game/ramromreplay.c), before lvlStageLoad. */
void portNetStageLoad(int stage)
{
    uint8_t msg[3];
    uint64_t t0;
    int i, j, used[16];
    (void)stage;
    if (!M.pending) return;
    M.pending = 0;
    if (M.offline) {                      /* local scripted match: just feed pads */
        M.offF = 0;
        portNetJoyEnable(M.n);
        sysLogPrintf(LOG_NOTE, "mptest: stage loaded (stage=%d players=%d)", stage, M.n);
        return;
    }

    /* per-player choices: exchange, wait for everyone */
    msg[0] = 1; msg[1] = (uint8_t)M.localChar; msg[2] = (uint8_t)M.localStyle;
    M.cfgGot[M.you] = 1; M.cfgChar[M.you] = M.localChar; M.cfgStyle[M.you] = M.localStyle;
    netSendInput(msg, 3);
    t0 = sysGetMicroseconds();
    for (;;) {
        int all = 1;
        netPump();
        for (i = 0; i < M.n; i++) if (!M.cfgGot[i] && !M.dropped[i]) all = 0;
        if (all) break;
        if (netState() != NETC_ONLINE || sysGetMicroseconds() - t0 > 20000000ull) {
            sysLogPrintf(LOG_ERROR, "net: match setup failed (no config from all players)");
            g_StageNum = 0x5A;   /* LEVELID_TITLE */
            return;
        }
        sysSleep(1000);
    }
    /* characters: first free choice in player order (8 selectable by default) */
    memset(used, 0, sizeof used);
    for (i = 0; i < M.n; i++) {
        int c = M.cfgChar[i] & 7;
        for (j = 0; j < 8 && used[c]; j++) c = (c + 1) & 7;
        used[c] = 1;
        player_char[i] = c;
        controlstyle_player[i] = M.cfgStyle[i] ? 1 : 0;
        player_handicap[i] = 5;
    }
    /* RNG: both generators start from the lobby seed */
    g_randomSeed = seedMix(M.start.seed);
    g_chrObjRandomSeed = seedMix((uint64_t)M.start.seed ^ 0xC0FFEE1234567ull);
    pinOptions(1);
    inputNetLock(1);
    portScreenShakeScale = 1.0f;
    portNetJoyEnable(M.n);
    M.active = 1;
    M.started = 0;
    M.F = 0;
    sysLogPrintf(LOG_NOTE, "net: match loaded (players=%d you=%d chars=%d,%d,%d,%d)", M.n, M.you,
                 player_char[0], player_char[1], player_char[2], player_char[3]);
}

static int matchEnded;
int portNetMatchEndedTake(void) { int r = matchEnded; matchEnded = 0; return r; }

/* Stage-exit hook. */
void portNetStageEnd(void)
{
    /* a pending match survives the title screen's own demo stop */
    if (M.offline && !M.active) {
        portNetJoyDisable();
        sysLogPrintf(LOG_NOTE, "mptest: stage left");
        return;
    }
    if (!M.active) return;
    if (!M.aborting && netState() == NETC_ONLINE) { uint8_t bye = 3; netSendInput(&bye, 1); }
    portNetJoyDisable();
    gfx_set_present_pane(0, 0, 0, 0);
    inputNetLock(0);
    pinOptions(0);
    M.active = 0;
    M.pending = 0;
    matchEnded = 1;
    sysLogPrintf(LOG_NOTE, "net: match left");
}

/* ---- the lockstep frame ------------------------------------------------- */

static int haveInputs(uint32_t F)
{
    int p;
    for (p = 0; p < M.n; p++) {
        if (p == M.you) continue;
        if (F < (uint32_t)M.delay) continue;
        if (F < M.recvNext[p] || M.dropped[p]) continue;
        return 0;
    }
    return 1;
}

static void finalReport(void)
{
    int i;
    sysLogPrintf(LOG_NOTE, "NETFINAL frame=%u hash=%08x deep=%08x timer=%d", M.F, stateHash(0), stateHash(1), (int)g_GlobalTimer);
    for (i = 0; i < M.n; i++)
        sysLogPrintf(LOG_NOTE, "NETFINAL player=%d points=%d health=%.3f", i, (int)get_points_for_mp_player(i),
                     g_playerPointers[i] ? (double)g_playerPointers[i]->bondhealth : -1.0);
}

extern void bossRunTitleStage(void);
static char endMsg[48];

/* Short reason for the lobby screen after a match ended abnormally ("" = normal end). */
const char *portNetTakeEndMessage(void)
{
    static char out[48];
    snprintf(out, sizeof out, "%s", endMsg);
    endMsg[0] = 0;
    return out;
}

/* End the match on this machine: back to the front end, out of the lobby, with a message. */
static void abortMatch(const char *why)
{
    if (M.aborting) return;
    M.aborting = 1;
    sysLogPrintf(LOG_ERROR, "net: match ended: %s", why);
    snprintf(endMsg, sizeof endMsg, "%s", why);
    finalReport();
    if (M.maxFrames) portQuit(2);
    netSendLeave();
    bossRunTitleStage();
}

extern int32_t D_80048394, g_MpTime;   /* match clock and time limit (lv.c) */
static void mpMeet(void);

void portNetFrame(void)
{
    uint64_t now, target, waitStart;
    uint32_t F, H;
    Pad mine;
    uint8_t msg[13];
    int p;

    if (!M.started) {
        /* canonical frame counters: identical on every machine */
        M.started = 1;
        M.F = 0;
        currentFrameCounter = 0; lastFrameCounter = -1; previousFrameCounter = -1; halfFrameCounter = 0;
        isFrameCounterOdd = 0;
        M.t0 = sysGetMicroseconds();
    } else {
        M.F++;
    }
    F = M.F;
    {   /* presentation only: the local pane fills the screen, state keeps the split layout everywhere */
        struct player *lp = g_playerPointers[M.you];
        if (lp && lp->viewx > 0 && lp->viewy > 0 && !envInt("GE_NETSPLIT", 0))
            gfx_set_present_pane((int)lp->viewleft, (int)lp->viewtop, (int)lp->viewx, (int)lp->viewy);
    }

    for (p = 0; p < M.n; p++)
        if (p != M.you && M.dropped[p] && !M.left[p] && !M.aborting && !(M.maxFrames && F + 30 >= (uint32_t)M.maxFrames)) {   /* neutral pads until we leave */
            abortMatch("A PLAYER LEFT");
            return;
        }
    if (M.aborting) return;

    /* inputs for F from everyone (our own were produced `delay` frames ago) */
    waitStart = sysGetMicroseconds();
    for (;;) {
        netPump();
        if (haveInputs(F)) break;
        if (netState() != NETC_ONLINE || sysGetMicroseconds() - waitStart > 20000000ull) {
            M.desync = 2;
            abortMatch(netState() != NETC_ONLINE ? "CONNECTION LOST" : "A PLAYER STOPPED ANSWERING");
            return;
        }
        sysSleep(500);
    }

    /* state hash before executing frame F; compare with what peers sent */
    H = stateHash((F & 15) == 0);
    M.localHash[F & (RING - 1)] = H;
    if (F >= (uint32_t)M.delay) {
        uint32_t hf = F - (uint32_t)M.delay;
        for (p = 0; p < M.n; p++) {
            if (p == M.you || !M.peerHashOk[p][F & (RING - 1)]) continue;
            if (M.peerHash[p][F & (RING - 1)] != M.localHash[hf & (RING - 1)]) {
                if (!M.desync) {
                    sysLogPrintf(LOG_ERROR, "NETDESYNC at frame %u (state before frame %u): local=%08x player%d=%08x",
                                 F, hf, M.localHash[hf & (RING - 1)], p, M.peerHash[p][F & (RING - 1)]);
                    M.desync = 1;
                    abortMatch("OUT OF SYNC");
                    return;
                }
            }
        }
    }
    if ((F % 60) == 0) sysLogPrintf(LOG_NOTE, "NETHASH frame=%u hash=%08x", F, H);

    /* our input for frame F+delay */
    localPad(F + (uint32_t)M.delay, &mine);
    M.in[M.you][(F + (uint32_t)M.delay) & (RING - 1)] = mine;
    msg[0] = 2; wr32(msg + 1, F + (uint32_t)M.delay);
    msg[5] = (uint8_t)mine.sx; msg[6] = (uint8_t)mine.sy; msg[7] = mine.btn & 255; msg[8] = mine.btn >> 8;
    wr32(msg + 9, H);
    netSendInput(msg, 13);
    M.recvNext[M.you] = F + (uint32_t)M.delay + 1;

    if (M.maxFrames && (int)F >= M.maxFrames) {
        finalReport();
        portQuit(0);
    }

    if (duelAt() && F >= (uint32_t)duelAt() && ((F - (uint32_t)duelAt()) % 60) == 0 && (F - (uint32_t)duelAt()) < 600) {
        int i;
        for (i = 0; i < M.n; i++)
            if (g_playerPointers[i] && g_playerPointers[i]->prop)
                sysLogPrintf(LOG_NOTE, "duel: F=%u p%d pos %.0f,%.0f,%.0f item=%d/%d hp=%.2f dead=%d pts=%d", F, i,
                             (double)g_playerPointers[i]->prop->pos.x, (double)g_playerPointers[i]->prop->pos.y,
                             (double)g_playerPointers[i]->prop->pos.z, (int)g_playerPointers[i]->hand_item[0], (int)g_playerPointers[i]->hand_item[1],
                             (double)g_playerPointers[i]->bondhealth, (int)g_playerPointers[i]->bonddead,
                             (int)get_points_for_mp_player(i));
    }
    if (duelAt() && F == (uint32_t)duelAt()) mpMeet();   /* dev: scripted face-to-face engagement */
    {   /* dev: GE_NETCORRUPT=<net frame> flips one RNG bit on THIS machine only (provokes a desync) */
        static int corruptAt = -1;
        if (corruptAt < 0) corruptAt = envInt("GE_NETCORRUPT", 0);
        if (corruptAt && F == (uint32_t)corruptAt) g_randomSeed ^= 1;
    }
    {   /* dev: GE_NETSKIP=<net frame> jumps the match clock to 6 s before the time limit (same frame on every machine) */
        static int skipAt = -1;
        if (skipAt < 0) skipAt = envInt("GE_NETSKIP", 0);
        if (skipAt && F == (uint32_t)skipAt && g_MpTime > 0) D_80048394 = g_MpTime - 400;
    }

    /* fixed simulation step */
    updateFrameCounters(M.delta);

    /* pace to the nominal frame rate */
    if (!M.fast) {
        now = sysGetMicroseconds();
        target = M.t0 + (uint64_t)F * (uint64_t)M.delta * FT_DELTA_US;
        while (now < target) {
            uint64_t left = target - now;
            netPump();
            sysSleep(left > 2000 ? 2000 : (uint32_t)left);
            now = sysGetMicroseconds();
        }
        if (now > target + 250000) M.t0 += now - target;   /* fell behind: do not burst to catch up */
    }
}

/* ---- headless test walker (GE_NETTEST=host|join) ----------------------- */


/* GE_MPTEST=<players 2..4>: offline split-screen with scripted pads (dev regression).
 * GE_MPSTAGE = index into multi_stage_setups (1..), GE_MPLEN = game length index,
 * GE_MPSCEN, GE_MPWPN, GE_NETBOTSEED. Logs scores every 120 frames. */
/* Dev scaffolding (GE_MPMEET=<frame>): MP spawn pads are >= 1000 units apart and blind scripted
 * pads rarely meet in the time a headless run has, so at that feed frame every other player is
 * moved next to player 0 with the same steps a (re)spawn takes (bondview2.c). Combat, hits,
 * kills and scoring then run through the real game code. Never used online. */
static void mpMeet(void)
{
    struct player *p0 = g_playerPointers[0];
    int k;
    float meetDist = (float)envInt("GE_NETDUELDIST", 170);
    int line = envInt("GE_NETDUELLINE", 0);   /* players in a row along p0's view instead of around it */
    if (!p0 || !p0->prop) return;
    if (line) {   /* turn player 0 towards open space so everybody stands in clear view */
        int ang, bestAng = -1;
        float need = meetDist * (float)(M.n - 1) + 60.0f;
        for (ang = 0; ang < 360 && bestAng < 0; ang += 15) {
            float r = ((float)ang) * 0.01745329252f;
            float ex = p0->prop->pos.x - need * sinf(r), ez = p0->prop->pos.z + need * cosf(r), y = p0->prop->pos.y;
            StandTile *stn = p0->prop->stan;
            stanResetHits();
            if (stanTestLineUnobstructed(&stn, p0->prop->pos.x, p0->prop->pos.z, ex, ez,
                    CDTYPE_OBJS | CDTYPE_DOORS | CDTYPE_PATHBLOCKER | CDTYPE_AIOPAQUE, y, y, y, y) != 0) bestAng = ang;
        }
        if (bestAng >= 0) {
            float rad = ((float)bestAng) * 0.01745329252f;
            p0->vv_theta = (float)bestAng;
            p0->field_488.theta_transform.x = -sinf(rad); p0->field_488.theta_transform.y = 0.0f; p0->field_488.theta_transform.z = cosf(rad);
        }
        sysLogPrintf(LOG_NOTE, "duel: p0 turned to %d deg (clear line of %.0f)", bestAng, (double)need);
    }
    for (k = 1; k < M.n; k++) {
        struct player *pk = g_playerPointers[k];
        coord3d pos;
        if (!pk || !pk->prop) continue;
        set_cur_player(k);
        {
            float th = p0->vv_theta * 0.01745329252f, a = line ? th : th + 1.5707963f * (float)(k - 1);
            float dd = line ? meetDist * (float)k : meetDist;
            pos.x = p0->prop->pos.x - dd * sinf(a); pos.z = p0->prop->pos.z + dd * cosf(a);
            pk->vv_theta = p0->vv_theta + 180.0f + (line ? 0.0f : 90.0f * (float)(k - 1));   /* face p0 */
            if (pk->vv_theta >= 360.f) pk->vv_theta -= 360.f;
        }
        pos.y = p0->prop->pos.y;
        change_player_pos_to_target(&pk->field_488, &pos, p0->prop->stan);
        pk->prop->pos = pos; pk->bondprevpos = pos;
        pk->prop->stan = p0->prop->stan;
        {
            float rad = pk->vv_theta * 0.01745329252f;
            pk->field_488.theta_transform.x = -sinf(rad); pk->field_488.theta_transform.y = 0.0f; pk->field_488.theta_transform.z = cosf(rad);
            pk->field_3B8.x = pk->field_488.pos.x / 0.100000024f;
            pk->field_3B8.y = pk->field_488.pos.y / 0.100000024f;
            pk->field_3B8.z = pk->field_488.pos.z / 0.100000024f;
        }
        pk->stanHeight = p0->stanHeight; pk->field_70 = p0->field_70; pk->field_6C = p0->field_6C;
    }
    if (envInt("GE_NETDUELGUN", 0)) {        /* dev: arm everybody (players start with fists) */
        for (k = 0; k < M.n; k++) {
            if (!g_playerPointers[k]) continue;
            set_cur_player(k);
            bondinvAddInvItem(ITEM_AK47);
            add_ammo_to_weapon(ITEM_AK47, 200);
            currentPlayerEquipWeaponWrapper(GUNRIGHT, ITEM_AK47);
        }
    }
    set_cur_player(0);
    sysLogPrintf(LOG_NOTE, "mptest: meet (dev assist) at p0=%.0f,%.0f,%.0f", (double)p0->prop->pos.x, (double)p0->prop->pos.y, (double)p0->prop->pos.z);
}


static int mpTestTick(int atTitle)
{
    static int mode = -1, frames, started, tick;
    int i;
    if (mode < 0) mode = envInt("GE_MPTEST", 0);
    if (!mode) return 0;
    tick++;
    if (started && envInt("GE_MPMEET", 0) && M.offF > 200 && (M.offF % (uint32_t)envInt("GE_MPMEET", 600)) == 0) mpMeet();
    if (started && envInt("GE_MPSKIP", 0) && M.offF == (uint32_t)envInt("GE_MPSKIP", 0) && g_MpTime > 0) {
        D_80048394 = g_MpTime - 400;   /* dev: jump the match clock to 6 s before the time limit */
        sysLogPrintf(LOG_NOTE, "mptest: clock skipped to limit-400 (limit %d)", (int)g_MpTime);
    }
    if (started && tick % 120 == 0) {
        float d01 = (g_playerPointers[0] && g_playerPointers[1] && g_playerPointers[0]->prop && g_playerPointers[1]->prop)
            ? hypotf(g_playerPointers[0]->prop->pos.x - g_playerPointers[1]->prop->pos.x, g_playerPointers[0]->prop->pos.z - g_playerPointers[1]->prop->pos.z) : -1.f;
        sysLogPrintf(LOG_NOTE, "mptest: los=%u/%u,%u/%u", huntLos[0], huntFrames[0], huntLos[1], huntFrames[1]);
        sysLogPrintf(LOG_NOTE, "mptest: t=%d d01=%.0f stage=%d feed=%u pts=%d,%d,%d,%d hp=%.2f,%.2f", tick, (double)d01, (int)g_StageNum, M.offF,
                     (int)get_points_for_mp_player(0), (int)get_points_for_mp_player(1),
                     M.n > 2 ? (int)get_points_for_mp_player(2) : 0, M.n > 3 ? (int)get_points_for_mp_player(3) : 0,
                     g_playerPointers[0] ? (double)g_playerPointers[0]->bondhealth : -1.0,
                     g_playerPointers[1] ? (double)g_playerPointers[1]->bondhealth : -1.0);
        if (tick % 300 == 0)
            for (i = 0; i < M.n; i++)
                if (g_playerPointers[i])
                    sysLogPrintf(LOG_NOTE, "mptest: player %d pos %.0f,%.0f,%.0f theta=%.0f item=%d view %dx%d at %d,%d dead=%d", i,
                                 g_playerPointers[i]->prop ? (double)g_playerPointers[i]->prop->pos.x : 0.0,
                                 g_playerPointers[i]->prop ? (double)g_playerPointers[i]->prop->pos.y : 0.0,
                                 g_playerPointers[i]->prop ? (double)g_playerPointers[i]->prop->pos.z : 0.0,
                                 (double)g_playerPointers[i]->vv_theta, (int)g_playerPointers[i]->hand_item[0], (int)g_playerPointers[i]->viewx,
                                 (int)g_playerPointers[i]->viewy, (int)g_playerPointers[i]->viewleft,
                                 (int)g_playerPointers[i]->viewtop, (int)g_playerPointers[i]->bonddead);
    }
    if (!atTitle || started) return 1;
    if (++frames < 90) return 1;
    started = 1;
    memset(&M, 0, sizeof M);
    M.offline = 1;
    M.n = mode < 2 ? 2 : mode > 4 ? 4 : mode;
    M.botSeed = (uint32_t)envInt("GE_NETBOTSEED", 1);
    gamemode = GAMEMODE_MULTI_;
    selected_difficulty = DIFFICULTY_MULTI_;
    selected_num_players = M.n;
    for (i = 0; i < NET_MAX_PLAYERS; i++) { player_char[i] = i; player_handicap[i] = 5; controlstyle_player[i] = 0; }
    reset_mp_options_for_scenario(envInt("GE_MPSCEN", 0));
    scenario = envInt("GE_MPSCEN", 0);
    game_length = envInt("GE_MPLEN", 4);
    if (scenario == 0) setMPWeaponSet(envInt("GE_MPWPN", 0));
    MP_stage_selected = envInt("GE_MPSTAGE", 1);
    selected_stage = multi_stage_setups[MP_stage_selected].stage_id;
    lvlSetSelectedDifficulty(DIFFICULTY_MULTI_);
    M.pending = 1;
    bossSetLoadedStage(selected_stage);
    sysLogPrintf(LOG_NOTE, "mptest: start players=%d mpstage=%d stage=%d len=%d", M.n, MP_stage_selected, selected_stage, game_length);
    return 1;
}

extern void portFrontGoOnline(void);
extern void portFrontGoMode(void);
void portNetIdleTick(int atTitle)
{
    static int jump = -1, jf;
    if (jump < 0) jump = envInt("GE_NETMENU", 0);
    if (jump && atTitle && ++jf == 150) { if (jump == 2) portFrontGoMode(); else portFrontGoOnline(); }     /* dev: straight to the lobby screens */
    if (jump) return;
    if (mpTestTick(atTitle)) return;
    static int mode = -1;          /* 0 off, 1 host, 2 join */
    static int frames, phase;
    static uint64_t nextAct;
    static int want;
    static uint32_t lobbySer;
    NetStart st;
    const NetLobby *L;
    uint64_t now;

    if (mode < 0) {
        const char *e = PORT_GETENV("GE_NETTEST");
        mode = e ? (strcmp(e, "host") == 0 ? 1 : strcmp(e, "join") == 0 ? 2 : 0) : 0;
        want = envInt("GE_NETPLAYERS", 2);
    }
    if (!mode) return;
    if (netState() != NETC_OFF) netPump();
    if (!atTitle) return;
    if (++frames < 90) return;     /* let the title screen settle */
    now = sysGetMicroseconds();

    if (netTakeStart(&st)) { portNetBeginMatch(&st); mode = 0; return; }

    switch (phase) {
    case 0:
        netStart(netplayServer(), netplayPort(), netplayName(), netBuildId());
        phase = 1;
        break;
    case 1:
        if (netState() == NETC_ERROR) { sysLogPrintf(LOG_ERROR, "net test: %s", netErrorText()); mode = 0; }
        if (netState() != NETC_ONLINE) break;
        if (mode == 1) {
            char title[24];
            snprintf(title, sizeof title, "TEST%d", envInt("GE_NETTAG", 0));
            netSendCreate(want, title);
        } else netSendList();
        phase = 2; nextAct = now + 300000;
        break;
    case 2:
        L = netLobby();
        if (netState() == NETC_ERROR) { sysLogPrintf(LOG_ERROR, "net test: %s", netErrorText()); mode = 0; break; }
        if (mode == 2 && !L->valid && now >= nextAct) {
            int n, i;
            const NetLobbyInfo *li = netLobbies(&n);
            char title[24];
            snprintf(title, sizeof title, "TEST%d", envInt("GE_NETTAG", 0));
            for (i = 0; i < n; i++)
                if (li[i].state == 0 && strcmp(li[i].title, title) == 0) { netSendJoin(li[i].id); break; }
            if (i == n) netSendList();
            nextAct = now + 300000;
        }
        if (L->valid && netLobbySerial() != lobbySer) {
            lobbySer = netLobbySerial();
            if (mode == 1) {
                NetSettings s; uint8_t b[16];
                netSettingsDefault(&s);
                s.scenario = (uint8_t)envInt("GE_NETSCEN", 0);
                s.stage = (uint8_t)envInt("GE_NETSTAGE", 1);
                s.length = (uint8_t)envInt("GE_NETLEN", 2);
                s.weapons = (uint8_t)envInt("GE_NETWPN", 0);
                s.frameDelta = (uint8_t)envInt("GE_NETDELTA", 2);
                s.inputDelay = (uint8_t)envInt("GE_NETDELAY", 3);
                netSendSettings(b, netSettingsPack(&s, b));
            } else netSendReady(1);
        }
        if (mode == 1 && L->valid && L->n >= want && now >= nextAct) {
            int i, all = 1;
            for (i = 0; i < L->n; i++) if (L->m[i].slot != L->yourSlot && !L->m[i].ready) all = 0;
            if (all && L->settingsLen) { netSendStart(); nextAct = now + 1000000; }
        }
        break;
    }
}
