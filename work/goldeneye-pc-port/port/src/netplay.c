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
    int      active;            /* lockstep running (pads + frame loop owned) */
    int      started;           /* first net frame done */
    NetStart start;
    NetSettings set;
    int      n, you, delta, delay;
    uint32_t F;                 /* frame being executed */
    Pad      in[NET_MAX_PLAYERS][RING];
    uint32_t recvNext[NET_MAX_PLAYERS];   /* next frame expected from player p */
    int      dropped[NET_MAX_PLAYERS];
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

static void localPad(uint32_t frame, Pad *p)
{
    if (M.bot) { botPad(M.you, frame, p); }
    else {
        int8_t sx, sy; uint16_t b;
        portNetPeekLocalPad(&sx, &sy, &b);
        p->sx = sx; p->sy = sy; p->btn = b;
    }
    p->btn &= (uint16_t)~0x1000;               /* START: no pause online */
}

/* Called by joy.c once per game frame. */
int portNetPadGet(int player, int8_t *sx, int8_t *sy, uint16_t *btn)
{
    Pad *p;
    *sx = 0; *sy = 0; *btn = 0;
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
    M.localChar = envInt("GE_NETCHAR", st->yourPlayer);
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

/* Stage-exit hook. */
void portNetStageEnd(void)
{
    /* a pending match survives the title screen's own demo stop */
    if (!M.active) return;
    portNetJoyDisable();
    inputNetLock(0);
    pinOptions(0);
    M.active = 0;
    M.pending = 0;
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

    /* inputs for F from everyone (our own were produced `delay` frames ago) */
    waitStart = sysGetMicroseconds();
    for (;;) {
        netPump();
        if (haveInputs(F)) break;
        if (netState() != NETC_ONLINE || sysGetMicroseconds() - waitStart > 20000000ull) {
            sysLogPrintf(LOG_ERROR, "net: lost the match (%s)", netState() != NETC_ONLINE ? netErrorText() : "peer silent for 20 s");
            M.desync = 2;
            finalReport();
            if (M.maxFrames) portQuit(2);
            break;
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


void portNetIdleTick(int atTitle)
{
    static int mode = -1;          /* 0 off, 1 host, 2 join */
    static int frames, phase;
    static uint64_t nextAct;
    static int want;
    static uint32_t lobbySer;
    NetStart st;
    const NetLobby *L;
    uint64_t now;

    if (mode < 0) {
        const char *e = getenv("GE_NETTEST");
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
