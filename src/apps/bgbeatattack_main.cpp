// bgbeatattack: what an unprivileged login can try against bgwatch's beat channel (QNX only).
//   bgbeatattack squat NAME   name_attach NAME first (would shadow bgwatch's channel)
//   bgbeatattack send NAME N  name_open NAME and send N fake beats claiming --claim PID
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <unistd.h>

struct BeatMsg { uint16_t type; uint16_t sub; int32_t pid_claim; int64_t seq; };

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: bgbeatattack squat|send NAME [N] [CLAIM_PID]\n"); return 2; }
    const char* name = argv[2];
    if (!strcmp(argv[1], "squat")) {
        name_attach_t* a = name_attach(nullptr, name, 0);
        printf("bgbeatattack: uid %d name_attach(%s): %s\n", (int)getuid(), name, a ? "ATTACHED" : strerror(errno));
        if (a) sleep(5);
        return a ? 0 : 1;
    }
    const int n = argc > 3 ? atoi(argv[3]) : 10;
    const int claim = argc > 4 ? atoi(argv[4]) : 0;
    const int coid = name_open(name, 0);
    printf("bgbeatattack: uid %d name_open(%s): %s\n", (int)getuid(), name, coid >= 0 ? "connected" : strerror(errno));
    if (coid < 0) return 1;
    int ok = 0, bad = 0, first_err = 0;
    for (int i = 0; i < n; ++i) {
        BeatMsg b{0x4247, 0, claim, i + 1};
        if (MsgSend(coid, &b, sizeof b, nullptr, 0) == -1) { ++bad; if (!first_err) first_err = errno; } else ++ok;
        usleep(20000);
    }
    printf("bgbeatattack: %d fake beats accepted, %d refused (%s)\n", ok, bad, first_err ? strerror(first_err) : "-");
    return 0;
}
