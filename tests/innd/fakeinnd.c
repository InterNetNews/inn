/*
**  Global symbols and tables required for innd-related files to link.
**
**  Written by Russ Allbery in 2004.
**
**  Various bug fixes, code and documentation improvements since then
**  in 2008, 2009, 2011, 2017, 2018, 2021-2023, 2026.
**
**  This file is required in order to test various portions of innd from
**  outside of innd itself.  We have to omit innd.c since it defines main, so
**  we have to provide everything that innd.c provides.  This is also a good
**  list of globals in innd that need to be dealt with in some other way.
*/

/* Silence this warning because of the way we deal with EXTERN. */
#if defined(__llvm__) || defined(__clang__)
#    pragma GCC diagnostic ignored "-Wmissing-variable-declarations"
#endif

#define DEFINE_DATA 1
#include "portable/system.h"

#include "../../innd/innd.h"

/* Global variables defined in innd.c. */
bool Debug = false;
bool NNRPTracing = false;
bool StreamingOff = false;
bool Tracing = false;
char LogName[] = "SERVER";
int ErrorCount = IO_ERROR_COUNT;
OPERATINGMODE Mode = OMrunning;
int RemoteLimit = REMOTELIMIT;
time_t RemoteTimer = REMOTETIMER;
int RemoteTotal = REMOTETOTAL;
bool ThrottledbyIOError = false;
bool BufferedLogs = true;
FILE *Log = NULL;
FILE *Errlog = NULL;
bool laxmid = false;

/* Dummy functions that innd.c provides. */
void
CleanupAndExit(int status, const char *why UNUSED)
{
    exit(status);
}

void
JustCleanup(void)
{
}

void
ReopenLog(FILE *F UNUSED)
{
}
