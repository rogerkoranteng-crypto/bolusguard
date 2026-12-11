// Archived: produced the logs under results/qemu/ for the image of its day (HAM, older policy names).
// Kept so those logs can be traced; the current image is driven by tools/demo_all_host.sh.
/* uid-1000 probe: can a login reach HAM? ham_connect, ham_detach_name, ham_attach. */
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <ha/ham.h>
int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "dosectl";
    int rc = ham_connect(0);
    printf("ham_connect -> %d (%s)\n", rc, rc == -1 ? strerror(errno) : "ok");
    rc = ham_detach_name(0, name, 0);
    printf("ham_detach_name(%s) -> %d (%s)\n", name, rc, rc == -1 ? strerror(errno) : "ok");
    ham_entity_t *e = ham_attach("probe", 0, -1, "/bin/true", 0);
    printf("ham_attach -> %s (%s)\n", e ? "ok" : "NULL", e ? "" : strerror(errno));
    return 0;
}
