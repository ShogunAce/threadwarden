/* Phase 0 smoke test: proves a qcc-built binary runs on the QNX 8.0 target. */
#include <stdio.h>
#include <sys/utsname.h>
#include <sys/syspage.h>
#include <time.h>

int main(void)
{
    struct utsname u;
    struct timespec res;

    uname(&u);
    clock_getres(CLOCK_MONOTONIC, &res);
    printf("hello from %s %s %s %s\n", u.sysname, u.release, u.version, u.machine);
    printf("num_cpu=%u clock_res_ns=%ld\n", (unsigned)_syspage_ptr->num_cpu, res.tv_nsec);
    return 0;
}
