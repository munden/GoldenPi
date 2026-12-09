#ifndef PORT_NETPLAY_H
#define PORT_NETPLAY_H

/*
 * Online deathmatch glue (see docs/online.md): match settings blob, lobby
 * state machine used by the headless test mode, match setup and (later) the
 * lockstep frame loop.
 */

#include <stdint.h>
#include "net.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Match settings, carried verbatim in the lobby SETTINGS blob (<= 64 bytes).
 * Little-endian bytes, versioned: a different version is rejected. */
#define NETPLAY_SETTINGS_VERSION 1
typedef struct NetSettings {
    uint8_t version;
    uint8_t scenario;     /* SCENARIO_NORMAL / MWTGG / LTK */
    uint8_t stage;        /* index into multi_stage_setups: 0 = random, 1..6 */
    uint8_t length;       /* game_length index 0..6 */
    uint8_t weapons;      /* MP weapon set 0..13 */
    uint8_t frameDelta;   /* simulated game frames per net frame, 1..3 */
    uint8_t inputDelay;   /* net frames of input delay, 1..8 */
    uint8_t aimSight;     /* aim_sight_adjustment 0..3 */
} NetSettings;

void netSettingsDefault(NetSettings *s);
int  netSettingsPack(const NetSettings *s, uint8_t *out);          /* returns length */
int  netSettingsUnpack(NetSettings *s, const uint8_t *in, int len); /* 0 ok, -1 bad */

/* Configured values (ini [Net]). */
const char *netplayName(void);
const char *netplayServer(void);
int         netplayPort(void);

/* "" or a short reason if the last match ended abnormally (desync, player left, connection lost). */
const char *portNetTakeEndMessage(void);

/* Called once per frame from the main loop while no match is running. */
void portNetIdleTick(int atTitle);

/* Set every global a deathmatch needs from a START message and launch the
 * stage. Used by both the lobby menu and the test mode. */
void portNetBeginMatch(const NetStart *st);

#ifdef __cplusplus
}
#endif

#endif
