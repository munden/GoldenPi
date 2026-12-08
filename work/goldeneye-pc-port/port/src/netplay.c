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

/* game globals (src/game/front.c, mp_weapon.c, boss.c); int-sized enums. */
extern int32_t selected_num_players, MP_stage_selected, selected_stage, game_length,
               aim_sight_adjustment, scenario, gamemode, selected_difficulty;
extern int32_t player_char[], player_handicap[], controlstyle_player[];
extern void reset_mp_options_for_scenario(int);
extern void setMPWeaponSet(int32_t);
extern void bossSetLoadedStage(int);
extern void lvlSetSelectedDifficulty(int);
extern struct mp_stage_setup { int32_t a, b, c; int32_t stage_id; int32_t d; int32_t min_player, max_player; } multi_stage_setups[];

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

/* ---- match launch ------------------------------------------------------ */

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
    bossSetLoadedStage(selected_stage);
}

/* ---- headless test walker (GE_NETTEST=host|join) ----------------------- */

extern int atoi(const char *);
static int envInt(const char *k, int d) { const char *v = getenv(k); return v && *v ? atoi(v) : d; }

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
