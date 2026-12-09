/* portenv.h - cached getenv for the dev/diagnostic probes (force-included into every C file).
 *
 * The decomp and port code is full of `if (getenv("GE_xxx"))` probe gates, many on per-node,
 * per-sound or per-sample paths. libc getenv() scans the whole environment with strncmp on every
 * call; profiled with callgrind this was ~48% of the game thread (modelGetNodeRwData, 500 calls
 * per frame on Dam) and ~35% of the audio thread. PORT_GETENV("NAME") looks the variable up once
 * per call site and returns the same pointer afterwards. The environment is never modified at
 * run time (no setenv/putenv anywhere), so the result is identical to a fresh getenv().
 * Only literal names are used with it; dynamic names keep calling getenv() directly. */
#ifndef PORTENV_H
#define PORTENV_H
#ifndef __cplusplus
extern char *getenv();
#define PORT_GETENV(name)                                                           \
    ({                                                                              \
        static const char *pe_val_;                                                 \
        static char pe_done_;                                                       \
        if (!__atomic_load_n(&pe_done_, __ATOMIC_ACQUIRE)) {                        \
            pe_val_ = getenv(name);                                                 \
            __atomic_store_n(&pe_done_, 1, __ATOMIC_RELEASE);                       \
        }                                                                           \
        pe_val_;                                                                    \
    })
#endif
#endif
