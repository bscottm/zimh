/* main.c: simulator process entrypoint */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include "sim_defs.h"
#include "scp.h"
#include "sim_video.h"

/* Keep the actual process entrypoint out of scp.c so shared control
   code can be linked into host-side tests without a duplicate main().
   Video builds that run SDL's event loop on the process main thread hand
   control to vid_main(), which runs SCP in its own thread. */
int main(int argc, char *argv[])
{
#if defined(USE_SIM_VIDEO) && defined(HAVE_LIBSDL) && \
    defined(SIM_VIDEO_MAIN_LOOP)
    return vid_main(argc, argv, scp_main);
#else
    return scp_main(argc, argv);
#endif
}
