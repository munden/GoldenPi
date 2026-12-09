/*
 * In-game online lobby screens (front-end MENU_ONLINE), controller only.
 *
 * This file holds the state machine and produces a list of text lines; the
 * drawing (wallet background, game font, highlight bar) is done by
 * src/game/front.c under #ifdef PORT, so the screens look like the rest of
 * the front end. See docs/online.md.
 */
#include "port_math.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "platform.h"
#include "system.h"
#include "config.h"
#include "net.h"
#include "netplay.h"
#include "netmenu.h"

/* game (src/joy.c, src/game/front.c) */
extern uint16_t joyGetButtonsPressedThisFrame(int8_t contpadnum, uint16_t mask);
extern int8_t joyGetStickX(int32_t);
extern int8_t joyGetStickY(int32_t);
extern const char *portFrontLabel(int kind, int idx);
extern void netplaySetName(const char *name);
extern void portNetSetLocalChar(int c);

#define BTN_A     0x8000
#define BTN_B     0x4000
#define BTN_START 0x1000
#define BTN_UP    0x0800
#define BTN_DOWN  0x0400
#define BTN_LEFT  0x0200
#define BTN_RIGHT 0x0100
#define BTN_Z     0x2000
#define BTN_L     0x0020
#define BTN_R     0x0010

#define NAME_MAX_CH 12
#define N_STAGES 6        /* settings.stage 1..6 */

enum { S_NAME, S_CONNECTING, S_ERROR, S_LIST, S_LOBBY };
enum { K_STAGE, K_LENGTH, K_WEAPON, K_SCENARIO, K_CHAR };       /* portFrontLabel kinds */

static struct {
    int      state;
    char     name[NAME_MAX_CH + 1];
    int      sel;                 /* highlighted row */
    uint64_t tList;               /* next automatic list refresh */
    uint64_t tWait;               /* waiting for CREATE/JOIN answer */
    int      waiting;
    char     msg[64];             /* short status / error line */
    int      myChar;
    int      lastStick;           /* -1 / 0 / 1 per axis for edge detection */
    int      stickX, stickY;
    uint32_t lobbySer;
    int      hostSent;
    NetSettings set;              /* what the host is editing */
    int      inited;
    int      resume;              /* came back from a match */
} G;

extern int portNetMatchEndedTake(void);

/* An online match ran and its stage has been left since the last call. */
int portNetMenuWantsReturn(void)
{
    return portNetMatchEndedTake();
}

static const char NAMECH[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-";

/* ---- input helpers --------------------------------------------------- */

static int stickEdge(int8_t v, int *prev)
{
    int cur = v > 45 ? 1 : v < -45 ? -1 : 0, r = 0;
    if (cur != 0 && cur != *prev) r = cur;
    *prev = cur;
    return r;
}

typedef struct In { int up, down, left, right, a, b; } In;
static In readInput(void)
{
    In in;
    uint16_t p = joyGetButtonsPressedThisFrame(0, BTN_A | BTN_B | BTN_START | BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT | BTN_Z);
    int sx = stickEdge(joyGetStickX(0), &G.stickX);
    int sy = stickEdge(joyGetStickY(0), &G.stickY);
    in.up = (p & BTN_UP) || sy > 0;
    in.down = (p & BTN_DOWN) || sy < 0;
    in.left = (p & BTN_LEFT) || sx < 0;
    in.right = (p & BTN_RIGHT) || sx > 0;
    in.a = (p & (BTN_A | BTN_START | BTN_Z)) != 0;
    in.b = (p & BTN_B) != 0;
    return in;
}

static void setMsg(const char *s) { snprintf(G.msg, sizeof G.msg, "%s", s); }

/* ---- connection -------------------------------------------------------- */

static void connectNow(void)
{
    netStop();
    if (netStart(netplayServer(), netplayPort(), G.name, netBuildId()) != 0) {
        setMsg(netErrorText()[0] ? netErrorText() : "CANNOT CONNECT");
        G.state = S_ERROR;
        return;
    }
    G.state = S_CONNECTING;
    G.msg[0] = 0;
}

void portNetMenuEnter(int resumeFromMatch)
{
    NetStart junk;
    memset(&G, 0, sizeof G);
    G.inited = 1;
    G.myChar = 0;
    netTakeStart(&junk);
    {
        const char *n = netplayName();
        snprintf(G.name, sizeof G.name, "%s", n);
    }
    netSettingsDefault(&G.set);
    G.set.stage = 1;
    G.set.weapons = 1;        /* pistols (weapons lie around the map; slappers only is dull) */
    if (resumeFromMatch) {
        const char *why = portNetTakeEndMessage();
        if (why[0]) {
            setMsg(why);
            if (netState() == NETC_ONLINE) { G.state = S_LIST; netSendList(); G.tList = sysGetMicroseconds() + 2000000; }
            else G.state = S_ERROR;
            portNetSetLocalChar(G.myChar);
            return;
        }
    }
    if (resumeFromMatch && netState() == NETC_ONLINE) {
        G.resume = 1;
        netTakeEnded();
        if (netLobby()->valid && netLobby()->yourSlot == netLobby()->hostSlot) netSendEnd();
        G.state = netLobby()->valid ? S_LOBBY : S_LIST;
        if (G.state == S_LIST) netSendList();
        G.lobbySer = netLobbySerial();
        setMsg("MATCH OVER");
    } else if (resumeFromMatch) {
        G.state = S_ERROR;
        setMsg("CONNECTION LOST");
    } else {
        G.state = S_NAME;
    }
    portNetSetLocalChar(G.myChar);
}

static int lobbyIsHost(const NetLobby *L) { return L->valid && L->yourSlot == L->hostSlot; }

static void sendSettings(void)
{
    uint8_t b[16];
    int n = netSettingsPack(&G.set, b);
    netSendSettings(b, n);
}

/* ---- the update --------------------------------------------------------- */

static int cyc(int v, int d, int lo, int hi) { v += d; if (v > hi) v = lo; if (v < lo) v = hi; return v; }
static const uint8_t SCEN[3] = { 0, 3, 4 };
static int scenIdx(int s) { return s == 3 ? 1 : s == 4 ? 2 : 0; }

static int rowsInList(void) { int n = 0; netLobbies(&n); return n + 2; }

/* Returns 0 normally, NETMENU_BACK to leave to the mode select, NETMENU_START when
 * the match was launched (portNetBeginMatch done; caller starts the stage). */
int portNetMenuUpdate(void)
{
    In in = readInput();
    uint64_t now = sysGetMicroseconds();
    int code; char text[64];
    NetStart st;
    const NetLobby *L;

    if (netState() != NETC_OFF) netPump();
    {
        static int lastState = -1, lastSel = -1;
        if (G.state != lastState || G.sel != lastSel) {
            sysLogPrintf(LOG_NOTE, "netmenu: state=%d sel=%d", G.state, G.sel);
            lastState = G.state; lastSel = G.sel;
        }
    }

    if (netTakeServerError(&code, text, sizeof text)) {
        setMsg(text[0] ? text : "SERVER ERROR");
        G.waiting = 0;
    }
    if (G.state >= S_LIST && (netState() == NETC_ERROR || netState() == NETC_OFF)) {
        setMsg(netErrorText()[0] ? netErrorText() : "CONNECTION LOST");
        G.state = S_ERROR;
    }

    switch (G.state) {
    case S_NAME: {
        int n = (int)strlen(G.name);
        if (in.up || in.down) {
            if (n == 0) { G.name[0] = 'A'; G.name[1] = 0; }
            else {
                const char *p = strchr(NAMECH, G.name[n - 1]);
                int i = p ? (int)(p - NAMECH) : 0;
                i = cyc(i, in.up ? 1 : -1, 0, (int)sizeof NAMECH - 2);
                G.name[n - 1] = NAMECH[i];
            }
        } else if (in.right) {
            if (n < NAME_MAX_CH) { G.name[n] = 'A'; G.name[n + 1] = 0; }
        } else if (in.left) {
            if (n > 0) G.name[n - 1] = 0;
        } else if (in.a && n > 0) {
            netplaySetName(G.name);
            connectNow();
        } else if (in.b) {
            return NETMENU_BACK;
        }
        break;
    }
    case S_CONNECTING:
        if (netState() == NETC_ONLINE) {
            G.state = S_LIST; G.sel = 0; netSendList(); G.tList = now + 2000000;
            G.msg[0] = 0;
        } else if (netState() == NETC_ERROR) {
            setMsg(netErrorText()[0] ? netErrorText() : "CANNOT CONNECT");
            G.state = S_ERROR;
        } else if (in.b) {
            netStop(); G.state = S_NAME;
        }
        break;
    case S_ERROR:
        if (in.a) connectNow();
        else if (in.b) { netStop(); G.state = S_NAME; G.msg[0] = 0; }
        break;
    case S_LIST: {
        int n, rows = rowsInList();
        const NetLobbyInfo *li = netLobbies(&n);
        L = netLobby();
        if (L->valid) { G.state = S_LOBBY; G.sel = 0; G.lobbySer = 0; G.hostSent = 0; G.waiting = 0; G.msg[0] = 0; break; }
        if (in.up) G.sel = cyc(G.sel, -1, 0, rows - 1);
        if (in.down) G.sel = cyc(G.sel, 1, 0, rows - 1);
        if (G.sel >= rows) G.sel = rows - 1;
        if (now >= G.tList) { netSendList(); G.tList = now + 2000000; }
        if (G.waiting && now > G.tWait) { G.waiting = 0; setMsg("NO ANSWER"); }
        if (in.a && !G.waiting) {
            if (G.sel == 0) {
                char title[NET_TITLE_LEN + 1];
                snprintf(title, sizeof title, "%s", G.name);
                netSendCreate(NET_MAX_PLAYERS, title);
                G.waiting = 1; G.tWait = now + 5000000; setMsg("");
            } else if (G.sel == 1) {
                netSendList(); G.tList = now + 2000000;
            } else if (G.sel - 2 < n) {
                const NetLobbyInfo *x = &li[G.sel - 2];
                if (x->state == 0 && x->players < x->max) {
                    netSendJoin(x->id);
                    G.waiting = 1; G.tWait = now + 5000000; setMsg("");
                } else setMsg(x->state ? "MATCH RUNNING" : "LOBBY FULL");
            }
        }
        if (in.b) { netStop(); G.state = S_NAME; G.msg[0] = 0; }
        break;
    }
    case S_LOBBY: {
        int host, rows, i, allReady = 1;
        L = netLobby();
        if (!L->valid) { G.state = S_LIST; G.sel = 0; netSendList(); G.tList = now + 2000000; setMsg("LOBBY CLOSED"); break; }
        host = lobbyIsHost(L);
        if (in.up || in.down || in.left || in.right || in.a) G.msg[0] = 0;
        /* rows: host: LEVEL LENGTH WEAPONS MODE CHARACTER START ; guest: CHARACTER READY */
        rows = host ? 6 : 2;
        if (netTakeStart(&st)) {
            portNetSetLocalChar(G.myChar);
            portNetBeginMatch(&st);
            return NETMENU_START;
        }
        if (host && !G.hostSent && L->settingsLen == 0) { sendSettings(); G.hostSent = 1; }
        if (host && L->settingsLen) {          /* adopt what the server holds (e.g. after a match) */
            NetSettings s;
            if (netSettingsUnpack(&s, L->settings, L->settingsLen) == 0) G.set = s;
        }
        if (G.lobbySer != netLobbySerial()) G.lobbySer = netLobbySerial();
        if (in.up) G.sel = cyc(G.sel, -1, 0, rows - 1);
        if (in.down) G.sel = cyc(G.sel, 1, 0, rows - 1);
        if (G.sel >= rows) G.sel = rows - 1;
        for (i = 0; i < L->n; i++) if (L->m[i].slot != L->hostSlot && !L->m[i].ready) allReady = 0;
        {
            int d = in.right ? 1 : in.left ? -1 : 0;
            int act = in.a;
            if (host) {
                if (G.sel == 0 && (d || act)) { G.set.stage = (uint8_t)cyc(G.set.stage, d ? d : 1, 1, N_STAGES); sendSettings(); }
                else if (G.sel == 1 && (d || act)) { G.set.length = (uint8_t)cyc(G.set.length, d ? d : 1, 0, 6); sendSettings(); }
                else if (G.sel == 2 && (d || act)) { G.set.weapons = (uint8_t)cyc(G.set.weapons, d ? d : 1, 0, 13); sendSettings(); }
                else if (G.sel == 3 && (d || act)) { G.set.scenario = SCEN[cyc(scenIdx(G.set.scenario), d ? d : 1, 0, 2)]; sendSettings(); }
                else if (G.sel == 4 && (d || act)) { G.myChar = cyc(G.myChar, d ? d : 1, 0, 7); portNetSetLocalChar(G.myChar); }
                else if (G.sel == 5 && act) {
                    if (L->n < 2) setMsg("NEED ANOTHER PLAYER");
                    else if (!allReady) setMsg("WAITING FOR READY");
                    else if (!L->settingsLen) sendSettings();
                    else { portNetSetLocalChar(G.myChar); netSendStart(); setMsg("STARTING"); }
                }
            } else {
                if (G.sel == 0 && (d || act)) { G.myChar = cyc(G.myChar, d ? d : 1, 0, 7); portNetSetLocalChar(G.myChar); }
                else if (G.sel == 1 && act) {
                    int me = 0;
                    for (i = 0; i < L->n; i++) if (L->m[i].slot == L->yourSlot) me = L->m[i].ready;
                    netSendReady(!me);
                }
            }
        }
        if (in.b) { netSendLeave(); G.state = S_LIST; G.sel = 0; netSendList(); G.tList = now + 2000000; G.msg[0] = 0; }
        break;
    }
    }
    return 0;
}

/* ---- the lines to draw -------------------------------------------------- */

static NetMenuLine *Lw; static int Ln, Lmax;

static void line(int x, int y, int alpha, int hi, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
#include <stdarg.h>
static void line(int x, int y, int alpha, int hi, const char *fmt, ...)
{
    va_list ap;
    NetMenuLine *l;
    if (Ln >= Lmax) return;
    l = &Lw[Ln++];
    va_start(ap, fmt);
    vsnprintf(l->text, sizeof l->text, fmt, ap);
    va_end(ap);
    l->x = (int16_t)x; l->y = (int16_t)y; l->alpha = (uint8_t)alpha; l->hi = (uint8_t)hi;
}

#define X0 0xa0
#define Y0 0x52
#define DY 0x11

int portNetMenuLines(NetMenuLine *out, int max)
{
    int i, n, y;
    const NetLobby *L;
    const NetLobbyInfo *li;
    Lw = out; Ln = 0; Lmax = max;

    switch (G.state) {
    case S_NAME:
        line(X0, Y0, 255, 0, "ONLINE");
        line(X0, Y0 + 2 * DY, 255, 0, "YOUR NAME");
        line(X0, Y0 + 3 * DY, 255, 1, "%s_", G.name);
        line(X0, Y0 + 5 * DY, 160, 0, "UP DOWN  CHANGE LETTER");
        line(X0, Y0 + 6 * DY, 160, 0, "RIGHT  NEXT   LEFT  DELETE");
        line(X0, Y0 + 7 * DY, 160, 0, "A  CONNECT   B  BACK");
        line(X0, Y0 + 9 * DY, 120, 0, "%s", netplayServer());
        break;
    case S_CONNECTING:
        line(X0, Y0, 255, 0, "ONLINE");
        line(X0, Y0 + 3 * DY, 255, 1, "CONNECTING...");
        line(X0, Y0 + 5 * DY, 160, 0, "%s", netplayServer());
        line(X0, Y0 + 7 * DY, 160, 0, "B  CANCEL");
        break;
    case S_ERROR:
        line(X0, Y0, 255, 0, "ONLINE");
        line(X0, Y0 + 2 * DY, 255, 0, "NO CONNECTION");
        line(X0, Y0 + 4 * DY, 200, 0, "%s", G.msg);
        line(X0, Y0 + 7 * DY, 255, 1, "A  TRY AGAIN");
        line(X0, Y0 + 8 * DY, 160, 0, "B  BACK");
        break;
    case S_LIST:
        li = netLobbies(&n);
        line(X0, Y0 - DY, 255, 0, "LOBBIES");
        line(X0, Y0 + DY, 255, G.sel == 0, "CREATE A LOBBY");
        line(X0, Y0 + 2 * DY, 255, G.sel == 1, "REFRESH");
        y = Y0 + 3 * DY + 6;
        for (i = 0; i < n && i < 7; i++, y += DY)
            line(X0, y, li[i].state ? 120 : 255, G.sel == i + 2, "%-12.12s %d/%d %s", li[i].host, li[i].players, li[i].max,
                 li[i].state ? "PLAYING" : "OPEN");
        if (n == 0) line(X0, y, 130, 0, "NO LOBBIES YET");
        if (G.msg[0]) line(X0, Y0 + 12 * DY, 255, 0, "%s", G.msg);
        else if (G.waiting) line(X0, Y0 + 12 * DY, 200, 0, "...");
        line(X0, Y0 + 13 * DY, 140, 0, "A  SELECT   B  BACK");
        break;
    case S_LOBBY: {
        int host;
        L = netLobby();
        host = lobbyIsHost(L);
        line(X0, Y0 - DY, 255, 0, "LOBBY");
        for (i = 0; i < L->n; i++) {
            const char *tag = L->m[i].slot == L->hostSlot ? "HOST" : L->m[i].ready ? "READY" : "...";
            line(X0, Y0 + i * DY, 255, 0, "%-12.12s %s%s", L->m[i].name, tag, L->m[i].slot == L->yourSlot ? "  YOU" : "");
        }
        y = Y0 + 4 * DY + 10;
        {
            NetSettings s;
            int ok = netSettingsUnpack(&s, L->settings, L->settingsLen) == 0;
            if (!ok) s = G.set;
            if (host) s = G.set;
            line(X0, y, 255, host && G.sel == 0, "LEVEL     %s", portFrontLabel(K_STAGE, s.stage));
            line(X0, y + DY, 255, host && G.sel == 1, "LENGTH    %s", portFrontLabel(K_LENGTH, s.length));
            line(X0, y + 2 * DY, 255, host && G.sel == 2, "WEAPONS   %s", portFrontLabel(K_WEAPON, s.weapons));
            line(X0, y + 3 * DY, 255, host && G.sel == 3, "MODE      %s", portFrontLabel(K_SCENARIO, s.scenario));
        }
        line(X0, y + 4 * DY, 255, host ? G.sel == 4 : G.sel == 0, "CHARACTER %s", portFrontLabel(K_CHAR, G.myChar));
        if (host) line(X0, y + 5 * DY + 6, 255, G.sel == 5, "START");
        else {
            int me = 0;
            for (i = 0; i < L->n; i++) if (L->m[i].slot == L->yourSlot) me = L->m[i].ready;
            line(X0, y + 5 * DY + 6, 255, G.sel == 1, me ? "READY  (A TO UNREADY)" : "PRESS A WHEN READY");
        }
        if (G.msg[0]) line(X0, y + 7 * DY, 255, 0, "%s", G.msg);
        line(X0, y + 8 * DY + 4, 140, 0, "B  LEAVE");
        break;
    }
    }
    return Ln;
}
