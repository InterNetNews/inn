/*
**  Variable definitions, miscellany, and main().
*/

#include "portable/system.h"

/* Needed on AIX 4.1 to get fd_set and friends. */
#ifdef HAVE_SYS_SELECT_H
#    include <sys/select.h>
#endif

#include "inn/innconf.h"
#include "inn/messages.h"
#include "inn/newsuser.h"
#include "innperl.h"

/* Silent this warning because of the way we deal with EXTERN. */
#if defined(__llvm__) || defined(__clang__)
#    pragma GCC diagnostic ignored "-Wmissing-variable-declarations"
#endif

#define DEFINE_DATA
#include "inn/ov.h"
#include "innd.h"
#include "ovinterface.h"

bool Debug = false;
bool NNRPTracing = false;
bool StreamingOff = false; /* default is we can stream */
bool Tracing = false;
char LogName[] = "SERVER";
int ErrorCount = IO_ERROR_COUNT;
OPERATINGMODE Mode = OMrunning;
int RemoteLimit = REMOTELIMIT;
time_t RemoteTimer = REMOTETIMER;
int RemoteTotal = REMOTETOTAL;
bool ThrottledbyIOError = false;

static char *PID = NULL;

/* Default values for the syntaxchecks parameter in inn.conf. */
bool laxmid = false;

/* Signal handling.  If we receive a signal that should kill the server,
   killer_signal is set to the signal number that we received.  This isn't
   what indicates that we should terminate; that's the separate global
   variable GotTerminate, used in CHANreadloop. */
static volatile sig_atomic_t killer_signal = 0;

/* Whether our self-maintained logs (stdout and stderr) are buffered, used
   to determine whether fflush is needed.  Should be static. */
bool BufferedLogs = true;

/* FILEs for logs and error logs.  Everything should just use stdout and
   stderr. */
FILE *Log = NULL;
FILE *Errlog = NULL;

/* Some very old systems have a completely inadequate BUFSIZ buffer size, at
   least for our logging purposes. */
#if BUFSIZ < 4096
#    define LOG_BUFSIZ 4096
#else
#    define LOG_BUFSIZ BUFSIZ
#endif

/* Internal prototypes. */
static void catch_terminate(int sig);
static void xmalloc_abort(const char *what, size_t size, const char *file,
                          int line) __attribute__((__noreturn__));
static void Usage(void) __attribute__((__noreturn__));


/*
**  Signal handler to catch SIGTERM and similar signals and queue a clean
**  shutdown.
*/
static void
catch_terminate(int sig)
{
    GotTerminate = true;
    killer_signal = sig;

#ifndef HAVE_SIGACTION
    xsignal(sig, catch_terminate);
#endif
}


/*
**  Memory allocation failure handler.  Instead of the default behavior of
**  just exiting, call abort to generate a core dump.
*/
static void
xmalloc_abort(const char *what, size_t size, const char *file, int line)
{
    fprintf(stderr, "SERVER cant %s %lu bytes at %s line %d: %s", what,
            (unsigned long) size, file, line, strerror(errno));
    syslog(LOG_CRIT, "SERVER cant %s %lu bytes at %s line %d: %m", what,
           (unsigned long) size, file, line);
    abort();
}


/*
**  The name is self-explanatory.
*/
void
CleanupAndExit(int status, const char *why)
{
    int result;

    result = sd_notify(false, "STOPPING=1");
    if (result < 0)
        warn("cannot notify systemd of stopping: %s", strerror(-result));

    JustCleanup();
    if (why)
        syslog(LOG_WARNING, "SERVER shutdown %s", why);
    else
        syslog(LOG_WARNING, "SERVER shutdown received signal %lu",
               (unsigned long) killer_signal);

    exit(status);
}


/*
**  Close down all parts of the system (e.g., before calling exit or exec).
*/
void
JustCleanup(void)
{
    SITEflushall(false);
    CCclose();
    LCclose();
    NCclose();
    RCclose();
    ICDclose();
    InndHisClose();
    ARTclose();
    if (innconf->enableoverview)
        OVclose();
    NGclose();
    SMshutdown();

#if DO_PERL
    PerlFilter(false);
    PerlClose();
#endif

#if DO_PYTHON
    PYclose();
#endif

    CHANshutdown();
    innconf_free(innconf);
    innconf = NULL;

    sleep(1);

    if (unlink(PID) < 0 && errno != ENOENT)
        syslog(LOG_ERR, "SERVER cant unlink %s: %m", PID);
}


/*
**  Flush one log file, re-establishing buffering if necessary.  stdout is
**  block-buffered, stderr is line-buffered.
*/
void
ReopenLog(FILE *F)
{
    char *path, *oldpath;
    int mask;

    if (Debug)
        return;

    path = concatpath(innconf->pathlog,
                      (F == stdout) ? INN_PATH_LOGFILE : INN_PATH_ERRLOG);
    oldpath = concat(path, ".old", (char *) 0);
    if (rename(path, oldpath) < 0)
        syswarn("SERVER cant rename %s to %s", path, oldpath);
    free(oldpath);
    mask = umask(033);
    if (freopen(path, "a", F) != F)
        sysdie("SERVER cant freopen %s", path);
    free(path);
    umask(mask);
    if (BufferedLogs)
        setvbuf(F, NULL, (F == stdout) ? _IOFBF : _IOLBF, LOG_BUFSIZ);
}


/*
**  Print a usage message and exit.
*/
static void
Usage(void)
{
    fprintf(stderr, "Usage error.\n");
    exit(1);
}


int
main(int ac, char *av[])
{
    const char *name, *p;
    char *path;
    bool flag;
    static char WHEN[] = "PID file";
    int fdlimit, i, tablesize;
#ifdef FD_SETSIZE
    const int selectlimit = FD_SETSIZE;
#else
    const int selectlimit = sizeof(fd_set) * CHAR_BIT;
#endif
    size_t j;
    char buff[SMBUF];
    FILE *F;
    bool ShouldFork;
    bool ShouldRenumber;
    bool ShouldSyntaxCheck;
    pid_t pid;
    int status;
#if defined(_DEBUG_MALLOC_INC)
    union malloptarg m;
#endif /* defined(_DEBUG_MALLOC_INC) */
#if DO_PERL
    char *path1, *path2;
#endif
#if defined(DO_PERL) || defined(DO_PYTHON)
    bool filter = true;
#endif

    /* Set up the pathname, first thing, and teach our error handlers about
       the name of the program. */
    name = av[0];
    if (name == NULL || *name == '\0')
        name = "innd";
    else {
        p = strrchr(name, '/');
        if (p != NULL)
            name = p + 1;
    }
    message_program_name = name;
    openlog(name, LOG_CONS | LOG_NDELAY, LOG_INN_SERVER);
    message_handlers_die(2, message_log_stderr, message_log_syslog_crit);
    message_handlers_warn(2, message_log_stderr, message_log_syslog_err);
    message_handlers_notice(1, message_log_syslog_notice);

    /* Make sure innd is running as the correct user.  If it is started as
       root, switch to running as the news user. */
    ensure_news_user_grp(true, true);

    xsignal_enable_masking();

    /* Handle malloc debugging. */
#if defined(_DEBUG_MALLOC_INC)
    m.i = M_HANDLE_ABORT;
    dbmallopt(MALLOC_WARN, &m);
    dbmallopt(MALLOC_FATAL, &m);
    m.i = 3;
    dbmallopt(MALLOC_FILLAREA, &m);
    m.i = 0;
    dbmallopt(MALLOC_CKCHAIN, &m);
    dbmallopt(MALLOC_CKDATA, &m);
#endif /* defined(_DEBUG_MALLOC_INC) */

    /* Set defaults. */
    TimeOut.tv_sec = DEFAULT_TIMEOUT;
    TimeOut.tv_usec = 0;
    ShouldFork = true;
    ShouldRenumber = false;
    ShouldSyntaxCheck = false;

    /* Set some options from inn.conf that can be overridden with
       command-line options if they exist, so read inn.conf first. */
    if (!innconf_read(NULL))
        exit(1);

    /* Parse JCL. */
    CCcopyargv(av);
    while ((i = getopt(ac, av, "4:6:ac:dfH:i:l:m:n:No:P:rsSt:T:uX:")) != EOF)
        switch (i) {
        default:
            Usage();
            /* NOTREACHED */
        case '4':
            if (innconf->bindaddress)
                free(innconf->bindaddress);
            innconf->bindaddress = xstrdup(optarg);
            break;
        case '6':
            if (innconf->bindaddress6)
                free(innconf->bindaddress6);
            innconf->bindaddress6 = xstrdup(optarg);
            break;
        case 'a':
            AnyIncoming = true;
            break;
        case 'c':
            innconf->artcutoff = strtoul(optarg, NULL, 10);
            break;
        case 'd':
            Debug = true;
            break;
        case 'f':
            ShouldFork = false;
            break;
        case 'H':
            RemoteLimit = atoi(optarg);
            break;
        case 'i':
            innconf->maxconnections = strtoul(optarg, NULL, 10);
            break;
        case 'l':
            innconf->maxartsize = strtoul(optarg, NULL, 10);
            break;
        case 'm':
            if (ModeReason) {
                free(ModeReason);
                ModeReason = NULL;
            }
            switch (*optarg) {
            default:
                Usage();
                /* NOTREACHED */
            case 'g':
                Mode = OMrunning;
                break;
            case 'p':
                Mode = OMpaused;
                break;
            case 't':
                Mode = OMthrottled;
                break;
            }
            if (Mode != OMrunning)
                ModeReason = concat(Mode == OMpaused ? "Paus" : "Throttl",
                                    "ed from the command line", (char *) 0);
            break;
        case 'N':
#if defined(DO_PERL) || defined(DO_PYTHON)
            filter = false;
#endif
            break;
        case 'n':
            switch (*optarg) {
            default:
                Usage();
                /* NOTREACHED */
            case 'n':
                innconf->readerswhenstopped = false;
                break;
            case 'y':
                innconf->readerswhenstopped = true;
                break;
            }
            break;
        case 'o':
            MaxOutgoing = SITEparsefilelimit(optarg);
            if (MaxOutgoing < 0)
                die("invalid value for -o: %s", optarg);
            break;
        case 'P':
            innconf->port = strtoul(optarg, NULL, 10);
            break;
        case 'r':
            ShouldRenumber = true;
            break;
        case 's':
            ShouldSyntaxCheck = true;
            break;
        case 'S':
            RCreadlist();
            exit(0);
            /* NOTREACHED */
        case 't':
            TimeOut.tv_sec = atoll(optarg);
            break;
        case 'T':
            RemoteTotal = atoi(optarg);
            break;
        case 'u':
            BufferedLogs = false;
            break;
        case 'X':
            RemoteTimer = atoll(optarg);
            break;
        case 'Z':
            StreamingOff = true;
            break;
        }
    ac -= optind;
    if (ac != 0)
        Usage();
    if (ModeReason != NULL && !innconf->readerswhenstopped)
        NNRPReason = xstrdup(ModeReason);

    if (ShouldSyntaxCheck) {
        if ((p = CCcheckfile((char **) NULL)) == NULL)
            exit(0);
        fprintf(stderr, "%s\n", p + 2);
        exit(1);
    }

    /* Initialize the checks to perform or not on article syntax. */
    if ((innconf->syntaxchecks != NULL)
        && (innconf->syntaxchecks->count > 0)) {
        for (j = 0; j < innconf->syntaxchecks->count; j++) {
            if (innconf->syntaxchecks->strings[j] != NULL) {
                if (strcmp(innconf->syntaxchecks->strings[j], "laxmid") == 0) {
                    laxmid = true;
                } else if (strcmp(innconf->syntaxchecks->strings[j],
                                  "no-laxmid")
                           == 0) {
                    laxmid = false;
                } else {
                    syslog(L_NOTICE,
                           "Unknown \"%s\" value in syntaxchecks "
                           "parameter in inn.conf",
                           innconf->syntaxchecks->strings[j]);
                }
            }
        }
    }

    /* Get the Path entry. */
    if (innconf->pathhost == NULL) {
        syslog(L_FATAL, "%s No pathhost set", LogName);
        exit(1);
    }
    Path.used = strlen(innconf->pathhost) + 1;
    Path.size = Path.used + 1;
    Path.data = xmalloc(Path.size);
    snprintf(Path.data, Path.size, "%s!", innconf->pathhost);
    if (innconf->pathalias == NULL) {
        Pathalias.used = 0;
        Pathalias.data = NULL;
    } else {
        Pathalias.used = strlen(innconf->pathalias) + 1;
        Pathalias.size = Pathalias.used + 1;
        Pathalias.data = xmalloc(Pathalias.size);
        snprintf(Pathalias.data, Pathalias.size, "%s!", innconf->pathalias);
    }
    if (innconf->pathcluster == NULL) {
        Pathcluster.used = 0;
        Pathcluster.data = NULL;
    } else {
        Pathcluster.used = strlen(innconf->pathcluster) + 1;
        Pathcluster.size = Pathcluster.used + 1;
        Pathcluster.data = xmalloc(Pathcluster.size);
        snprintf(Pathcluster.data, Pathcluster.size, "%s!",
                 innconf->pathcluster);
    }
    /* Trace history ? */
    if (innconf->stathist != NULL) {
        syslog(L_NOTICE, "logging hist stats to %s", innconf->stathist);
        HISlogto(innconf->stathist);
    }

    i = dbzneedfilecount();
    if (!fdreserve(
            3 + i)) { /* TEMPORARYOPEN, history stats, INND_HISTORY and i */
        syslog(L_FATAL, "%s cant reserve file descriptors %m", LogName);
        exit(1);
    }

    /* Set up our permissions. */
    umask(NEWSUMASK);

    /* Become a daemon and initialize our log files. */
    if (Debug) {
        xsignal(SIGINT, catch_terminate);
        if (chdir(innconf->patharticles) < 0)
            sysdie("SERVER cant chdir to %s", innconf->patharticles);
    } else {
        if (ShouldFork) {
            if (daemon(1, 0) < 0) {
                sysdie("cannot fork: %s", strerror(errno));
            }
            if (chdir(innconf->patharticles) < 0) {
                syswarn("cannot chdir to %s", innconf->patharticles);
            }
        }
        /* Open the logs.  stdout is used to log information about incoming
           articles and stderr is used to log serious error conditions (as
           well as to capture stderr from embedded filters).  Both are
           normally fully buffered. */
        path = concatpath(innconf->pathlog, INN_PATH_LOGFILE);
        if (freopen(path, "a", stdout) == NULL)
            sysdie("SERVER cant freopen stdout to %s", path);
        setvbuf(stdout, NULL, _IOFBF, LOG_BUFSIZ);
        free(path);
        path = concatpath(innconf->pathlog, INN_PATH_ERRLOG);
        if (freopen(path, "a", stderr) == NULL)
            sysdie("SERVER cant freopen stderr to %s", path);
        setvbuf(stderr, NULL, _IOLBF, BUFSIZ);
        free(path);
    }
    Log = stdout;
    Errlog = stderr;

    /* rlimitnofile is a count, so it may equal the select limit. */
    if (innconf->rlimitnofile > selectlimit) {
        syslog(
            LOG_WARNING,
            "%s rlimitnofile %ld in inn.conf exceeds the select limit of %d",
            LogName, innconf->rlimitnofile, selectlimit);
    } else if (innconf->rlimitnofile > 0) {
        if (setfdlimit(innconf->rlimitnofile) < 0)
            syswarn("SERVER cant set file descriptor limit");
    }

    fdlimit = getfdlimit();
    if (fdlimit < 0)
        sysdie("SERVER cant get file descriptor limit");
    tablesize = CHANtablesize(fdlimit, selectlimit);

    /* Overview files can occupy descriptors needed by select. */
    if (innconf->enableoverview && !OVopen_with_fdlimit(OV_WRITE, tablesize))
        die("SERVER cant open overview method");

    syslog(L_NOTICE, "%s descriptors %d", LogName, tablesize);
    if (MaxOutgoing == 0) {
        /* Reserve descriptors for stdio, dbz, cc, lc, rc, art and overhead. */
        MaxOutgoing = tablesize - (3 + 3 + 2 + 1 + 1 + 1 + 2);
        if (MaxOutgoing < 1)
            die("SERVER too few file descriptors (%d) for outgoing file feeds",
                tablesize);
        syslog(L_NOTICE, "%s outgoing %d", LogName, MaxOutgoing);
    }

    /* See if another instance is alive. */
    if (PID == NULL)
        PID = concatpath(innconf->pathrun, INN_PATH_SERVERPID);
    if ((F = fopen(PID, "r")) != NULL) {
        if (fgets(buff, sizeof buff, F) != NULL
            && ((pid = (pid_t) atol(buff)) > 0)
            && (kill(pid, 0) == 0 || errno != ESRCH)) {
            syslog(L_FATAL, "%s already_running pid %ld", LogName, (long) pid);
            exit(1);
        }
        fclose(F);
    }

    if (gettimeofday(&Now, NULL) < 0)
        syslog(L_ERROR, "%s cant gettimeofday %m", LogName);

    /* Set up signal and error handlers. */
    xmalloc_error_handler = xmalloc_abort;
    xsignal(SIGHUP, catch_terminate);
    xsignal(SIGTERM, catch_terminate);

    /* Set up the various parts of the system.  Channel feeds start processes
       so call PROCsetup before ICDsetup.  NNTP needs to know if it's a slave,
       so call RCsetup before NCsetup.  RCsetup calls innbind and waits for
       it, so call PROCsetup after RCsetup to not interpose a signal
       handler. */
    CHANsetup(tablesize);
    if (Mode == OMrunning)
        InndHisOpen();
    CCsetup();
    LCsetup();
    RCsetup();
    PROCsetup(10);
    WIPsetup();
    NCsetup();
    ARTsetup();
    ICDsetup(true);
    if (innconf->timer != 0)
        TMRinit(TMR_MAX);

    /* Initialize the storage subsystem. */
    flag = true;
    if (!SMsetup(SM_RDWR, &flag) || !SMsetup(SM_PREOPEN, &flag))
        die("SERVER cant set up storage manager");
    if (!SMinit())
        die("SERVER cant initialize storage manager: %s", SMerrorstr);

#if defined(_DEBUG_MALLOC_INC)
    m.i = 1;
    dbmallopt(MALLOC_CKCHAIN, &m);
    dbmallopt(MALLOC_CKDATA, &m);
#endif /* defined(_DEBUG_MALLOC_INC) */

    /* Record our PID. */
    pid = getpid();
    if ((F = fopen(PID, "w")) == NULL) {
        i = errno;
        syslog(L_ERROR, "%s cant fopen %s %m", LogName, PID);
        IOError(WHEN, i);
    } else {
        if (fprintf(F, "%ld\n", (long) pid) == EOF || ferror(F)) {
            i = errno;
            syslog(L_ERROR, "%s cant fprintf %s %m", LogName, PID);
            IOError(WHEN, i);
        }
        if (fclose(F) == EOF) {
            i = errno;
            syslog(L_ERROR, "%s cant fclose %s %m", LogName, PID);
            IOError(WHEN, i);
        }
        if (chmod(PID, 0664) < 0) {
            i = errno;
            syslog(L_ERROR, "%s cant chmod %s %m", LogName, PID);
            IOError(WHEN, i);
        }
    }

#if DO_PERL
    /* Load the Perl code */
    path1 = concatpath(innconf->pathfilter, INN_PATH_PERL_STARTUP_INND);
    path2 = concatpath(innconf->pathfilter, INN_PATH_PERL_FILTER_INND);
    PERLsetup(path1, path2, "filter_art");
    free(path1);
    free(path2);
    PLxsinit();
    if (filter)
        PerlFilter(true);
#endif /* DO_PERL */

#if DO_PYTHON
    PYsetup();
    if (!filter)
        PYfilter(false);
#endif /* DO_PYTHON */

    /* And away we go... */
    if (ShouldRenumber) {
        syslog(LOG_NOTICE, "SERVER renumbering");
        if (!ICDrenumberactive())
            die("SERVER cant renumber");
    }

    syslog(LOG_NOTICE, "SERVER starting");
    status = sd_notify(false, "READY=1");
    if (status < 0)
        warn("cannot notify systemd of startup: %s", strerror(-status));

    CHANreadloop();

    /* NOTREACHED */
    /* CHANreadloop should never return. */
    return 1;
}
