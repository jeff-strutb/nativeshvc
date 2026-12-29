/* steady.h: for tests that compare the display filter's pictures to a hair: a supply without fault (rr.h RR_STEADY).
   Call it before nshvc_run. crt_surge looks at the fault itself. */
#include <stdlib.h>
static void steady(int on)
{
#ifdef _WIN32
    _putenv_s("RR_STEADY", on ? "1" : "");
#else
    if (on)
        setenv("RR_STEADY", "1", 1);
    else
        unsetenv("RR_STEADY");
#endif
}
