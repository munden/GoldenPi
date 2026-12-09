#ifndef PORT_NETMENU_H
#define PORT_NETMENU_H
/* Online lobby front-end screens (state machine only; drawn by src/game/front.c). */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define NETMENU_BACK  1   /* leave to the mode select */
#define NETMENU_START 2   /* match launched: run the stage */

typedef struct NetMenuLine {
    char    text[64];
    int16_t x, y;         /* 440x330 front-end coordinates */
    uint8_t alpha;        /* 255 normal, lower = dimmed */
    uint8_t hi;           /* highlighted row */
} NetMenuLine;

void portNetMenuEnter(int resumeFromMatch);
int  portNetMenuUpdate(void);                       /* 0, NETMENU_BACK or NETMENU_START */
int  portNetMenuLines(NetMenuLine *out, int max);   /* returns count */
int  portNetMenuWantsReturn(void);                  /* a lobby session is live: after a match go back to it */

#ifdef __cplusplus
}
#endif
#endif
