/* Tests for the System V IPC objects used by buffindexed. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <sys/ipc.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/newsuser.h"
#include "tap/basic.h"
#include "tap/messages.h"

#include "../../storage/buffindexed/shmem.h"

/* The file whose path gives the key of the IPC objects with ftok(). */
static char keyfile[] = "shmem-XXXXXX";
static char rundir[] = "run-XXXXXX";
static char *lockfile;
static key_t key;
static int shmid = -1, semid = -1;

/* The size of the shared memory segment. */
#define SIZE 4096


/* Return the permissions of the shared memory segment id, or -1. */
static int
shm_mode(int id)
{
    struct shmid_ds ds = {0};

    if (shmctl(id, IPC_STAT, &ds) < 0)
        return -1;
    return ds.shm_perm.mode & 0777;
}


/* Return the permissions of the semaphore set id, or -1. */
static int
sem_mode(int id)
{
    struct semid_ds ds = {0};
    union semun arg;

    arg.buf = &ds;
    if (semctl(id, 0, IPC_STAT, arg) < 0)
        return -1;
    return ds.sem_perm.mode & 0777;
}


/* Reserve only unused keys when setting up an existing buffer. */
static void
create_objects(int shm_perms, int nsems, int sem_perms)
{
    if (shm_perms != 0) {
        shmid = shmget(key, SIZE, IPC_CREAT | IPC_EXCL | shm_perms);
        if (shmid < 0)
            sysbail("cannot create test segment");
    }
    if (nsems != 0) {
        semid = semget(key, nsems, IPC_CREAT | IPC_EXCL | sem_perms);
        if (semid < 0)
            sysbail("cannot create test semaphore set");
    }
}


/* Only remove IDs that the test created, even if the key has been reused. */
static void
remove_objects(smcd_t *smc)
{
    union semun arg = {0};

    if (smc != NULL)
        smcClose(smc);
    if (shmid >= 0 && shmctl(shmid, IPC_RMID, NULL) < 0 && errno != EINVAL)
        sysdiag("cannot remove test segment %d", shmid);
    if (semid >= 0 && semctl(semid, 0, IPC_RMID, arg) < 0 && errno != EINVAL)
        sysdiag("cannot remove test semaphore set %d", semid);
    shmid = semid = -1;
}

static void
cleanup(void)
{
    remove_objects(NULL);
    unlink(keyfile);
    if (lockfile != NULL) {
        unlink(lockfile);
        free(lockfile);
        rmdir(rundir);
    }
}


/* Check the same open path as ovbuffinit_disks(), including the case
   where a second opener finds an existing buffer. */
static void
test_permissions(void)
{
    const int expected = (NEWSUMASK == 022) ? 0640 : 0660;
    smcd_t *smc, *other;

    smc = smcCreateShmemBuffer(keyfile, SIZE);
    if (smc == NULL)
        bail("cannot create shared memory buffer");
    shmid = smc->shmid;
    semid = smc->semap;
    is_int(0640, shm_mode(shmid), "new segment mode");
    is_int(expected, sem_mode(semid), "new semaphore mode");

    smc->addr[0] = 'x';
    other = smcCreateShmemBuffer(keyfile, SIZE);
    ok(other != NULL && other->shmid == shmid && other->semap == semid
           && other->addr[0] == 'x',
       "reopening reuses both objects and preserves the buffer");
    if (other != NULL)
        smcClose(other);
    smcClose(smc);
    ok(shmget(key, 1, 0) < 0 && errno == ENOENT && semget(key, 0, 0) < 0
           && errno == ENOENT,
       "last close removes both objects");
    remove_objects(NULL);

    create_objects(0666, 2, 0666);
    smc = smcCreateShmemBuffer(keyfile, SIZE);
    ok(smc != NULL, "open objects left by an earlier version");
    is_int(0640, shm_mode(shmid), "restrict existing segment");
    is_int(expected, sem_mode(semid), "restrict existing semaphore set");
    remove_objects(smc);

    create_objects(0604, 2, 0644);
    smc = smcGetShmemBuffer(keyfile, SIZE);
    ok(smc != NULL, "open existing objects without creating them");
    is_int(0600, shm_mode(shmid), "do not add group read permission");
    is_int(0640, sem_mode(semid), "do not add group write permission");
    remove_objects(smc);
}


/* A refused open must leave existing objects alone and remove any
   objects it created before discovering the problem. */
static smcd_t *
check_refusal(int size, const char *message, const char *description)
{
    smcd_t *smc;

    errors_capture();
    smc = smcCreateShmemBuffer(keyfile, size);
    errors_uncapture();
    ok(smc == NULL, "%s", description);
    ok(errors != NULL && strstr(errors, message) != NULL, "reported %s",
       message);
    free(errors);
    errors = NULL;
    return smc;
}


static void
test_sizes(void)
{
    smcd_t *smc;
    char *addr;

    create_objects(0666, 0, 0);
    smc = check_refusal(2 * SIZE, "has size",
                        "refuse a segment of the wrong size");
    ok(shmget(key, 1, 0) == shmid && shm_mode(shmid) == 0666,
       "keep the original segment and its permissions");
    ok(semget(key, 0, 0) < 0 && errno == ENOENT,
       "no semaphore set left after a segment size mismatch");
    remove_objects(smc);

    create_objects(0, 1, 0666);
    smc = check_refusal(SIZE, "expected 2", "refuse a short semaphore set");
    ok(semget(key, 0, 0) == semid && sem_mode(semid) == 0666,
       "keep the original semaphore set and its permissions");
    ok(shmget(key, 1, 0) < 0 && errno == ENOENT,
       "remove a new segment after a semaphore count mismatch");
    remove_objects(smc);

    create_objects(0666, 1, 0666);
    addr = shmat(shmid, NULL, 0);
    if (addr == (void *) -1)
        sysbail("cannot attach test segment");
    addr[0] = 'x';
    smc = check_refusal(SIZE, "expected 2",
                        "refuse a short set with a live segment");
    ok(shmget(key, 1, 0) == shmid && shm_mode(shmid) == 0666 && addr[0] == 'x',
       "leave a live segment intact when refusing its semaphore set");
    shmdt(addr);
    remove_objects(smc);
}


/* A diagnostic run as root may be the first user of the lock file.
   Use nobody as the configured account so the test needs no news user. */
static void
test_lock_owner(void)
{
    struct passwd *pwd;
    struct stat st;
    char *saved = innconf->runasuser;
    smcd_t *smc;
    uid_t uid;
    mode_t mask;
    int fd;

    pwd = getpwnam("nobody");
    if (geteuid() != 0 || pwd == NULL || pwd->pw_uid == 0) {
        skip_block(2, "lock ownership needs root and nobody");
        return;
    }
    uid = pwd->pw_uid;
    innconf->runasuser = xstrdup(pwd->pw_name);
    mask = umask(022);
    smc = smcCreateShmemBuffer(keyfile, SIZE);
    umask(mask);
    if (smc == NULL)
        bail("cannot create buffer as root");
    smcClose(smc);
    free(innconf->runasuser);
    innconf->runasuser = saved;
    ok(stat(lockfile, &st) == 0 && st.st_uid == uid,
       "root creates the lock file for the configured news user");

    if (chdir(rundir) < 0 || chmod(".", 0711) < 0 || seteuid(uid) < 0)
        sysbail("cannot switch to the news user");
    fd = open("buffindexed.lock", O_RDWR);
    if (seteuid(0) < 0 || chmod(".", 0700) < 0 || chdir("..") < 0)
        sysbail("cannot restore root privileges");
    ok(fd >= 0, "news user can open the lock file after root");
    if (fd >= 0)
        close(fd);
    if (unlink(lockfile) < 0 && errno != ENOENT)
        sysbail("cannot remove test lock file");
}


/* Both a dangling link and a link to a regular file must be refused. */
static void
test_lock_symlink(void)
{
    char *target = concatpath(rundir, "target");
    smcd_t *smc;
    int fd;

    if (symlink("target", lockfile) < 0)
        sysbail("cannot create test symlink");
    smc = check_refusal(SIZE, "buffindexed.lock", "refuse a dangling symlink");
    remove_objects(smc);
    ok(access(target, F_OK) < 0 && errno == ENOENT, "leave the target absent");
    fd = open(target, O_CREAT | O_RDWR, 0600);
    if (fd < 0)
        sysbail("cannot create test target");
    close(fd);
    smc =
        check_refusal(SIZE, "buffindexed.lock", "refuse a symlink to a file");
    remove_objects(smc);
    unlink(lockfile);
    unlink(target);
    free(target);
}


/* Simulate the interval in the last close between removing the segment
   and removing the semaphore set.  The opener must wait for both removals
   before creating a new pair. */
static void
test_last_close(void)
{
    struct pollfd pfd;
    int fd, notify[2], status;
    pid_t child;
    char c;

    create_objects(0, 2, 0600);
    fd = open(lockfile, O_RDWR | O_CREAT, 0600);
    if (fd < 0 || !inn_lock_file(fd, INN_LOCK_WRITE, true))
        sysbail("cannot lock %s", lockfile);
    if (pipe(notify) < 0)
        sysbail("cannot create notification pipe");
    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0) {
        smcd_t *smc;
        bool valid;

        alarm(10);
        close(fd);
        close(notify[0]);
        if (write(notify[1], "x", 1) != 1)
            _exit(1);
        smc = smcCreateShmemBuffer(keyfile, SIZE);
        if (smc == NULL)
            _exit(1);
        valid = smc->semap != semid && smcGetSharedLock(smc) == 0
                && smcReleaseSharedLock(smc) == 0;
        smcClose(smc);
        _exit(valid ? 0 : 1);
    }

    /* Give the opener a chance to finish while we still hold the lock.
       The pipe closes when the child exits. */
    close(notify[1]);
    if (read(notify[0], &c, 1) != 1)
        bail("opener did not start");
    pfd.fd = notify[0];
    pfd.events = POLLIN;
    is_int(0, poll(&pfd, 1, 250), "open waits for last close");
    close(notify[0]);
    remove_objects(NULL);
    close(fd);
    if (waitpid(child, &status, 0) < 0)
        sysbail("cannot wait for opener");
    ok(WIFEXITED(status) && WEXITSTATUS(status) == 0,
       "opener gets a new, usable semaphore set");
}


/* Make pathrun inaccessible even to root by pointing it at a regular file. */
static void
test_lock_failure(void)
{
    struct shmid_ds ds = {0};
    smcd_t *smc, *other;

    smc = smcCreateShmemBuffer(keyfile, SIZE);
    if (smc == NULL)
        bail("cannot create shared memory buffer");
    shmid = smc->shmid;
    semid = smc->semap;
    innconf->pathrun = keyfile;
    other = check_refusal(SIZE, "buffindexed.lock", "refuse an unlocked open");
    if (other != NULL)
        smcClose(other);
    errors_capture();
    smcClose(smc);
    errors_uncapture();
    free(errors);
    errors = NULL;
    innconf->pathrun = rundir;
    ok(shmctl(shmid, IPC_STAT, &ds) == 0 && ds.shm_nattch == 0
           && semget(key, 0, 0) == semid,
       "detach without removing either object if locking fails");
    remove_objects(NULL);
}


/* Root may be able to open read-only objects for writing. */
static void
test_access(void)
{
    smcd_t *smc;

    if (geteuid() == 0) {
        skip_block(6, "permission checks require an unprivileged user");
        return;
    }
    create_objects(0400, 2, 0666);
    smc = check_refusal(SIZE, "shared memory", "refuse a read-only segment");
    ok(shm_mode(shmid) == 0400 && sem_mode(semid) == 0666,
       "leave both objects unchanged after segment access failure");
    remove_objects(smc);

    create_objects(0666, 2, 0400);
    smc = check_refusal(SIZE, "semaphore set",
                        "refuse a read-only semaphore set");
    ok(shm_mode(shmid) == 0666 && sem_mode(semid) == 0400,
       "leave both objects unchanged after semaphore access failure");
    remove_objects(smc);
}


/* Exercise the owner and creator checks separately.  A container's root
   user may lack permission to remove another user's IPC objects, so remove
   each as its creator. */
static void
test_foreign_objects(void)
{
    struct passwd *pwd;
    struct shmid_ds ds = {0};
    smcd_t *smc;
    uid_t uid, news_uid;
    char message[128];

    pwd = getpwnam("nobody");
    if (geteuid() != 0 || pwd == NULL || pwd->pw_uid == 0) {
        skip_block(4, "objects of another user need root and nobody");
        return;
    }

    /* Looking up the news user can overwrite the passwd entry. */
    uid = pwd->pw_uid;
    if (get_news_uid_gid(&news_uid, NULL, false) == 0 && uid == news_uid) {
        skip_block(4, "nobody is the news user");
        return;
    }

    create_objects(0666, 0, 0);
    if (shmctl(shmid, IPC_STAT, &ds) < 0)
        sysbail("cannot stat test segment");
    ds.shm_perm.uid = uid;
    if (shmctl(shmid, IPC_SET, &ds) < 0)
        sysbail("cannot change the owner of the test segment");
    snprintf(message, sizeof(message), "creator UID 0, owner UID %lu",
             (unsigned long) uid);
    smc = check_refusal(SIZE, message, "refuse another user's segment");
    remove_objects(smc);

    if (seteuid(uid) < 0)
        sysbail("cannot switch to nobody");
    create_objects(0, 2, 0666);
    if (seteuid(0) < 0)
        sysbail("cannot restore root privileges");
    snprintf(message, sizeof(message), "creator UID %lu, owner UID %lu",
             (unsigned long) uid, (unsigned long) uid);
    smc = check_refusal(SIZE, message, "refuse another user's semaphore set");
    if (smc != NULL)
        smcClose(smc);
    if (seteuid(uid) < 0)
        sysbail("cannot switch to nobody");
    remove_objects(NULL);
    if (seteuid(0) < 0)
        sysbail("cannot restore root privileges");
}


int
main(void)
{
    static struct innconf config;
    static char runasuser[] = "root";
    int fd;

    fd = mkstemp(keyfile);
    if (fd < 0)
        sysbail("cannot create key file");
    close(fd);
    if (atexit(cleanup) != 0)
        bail("cannot register cleanup");
    if (mkdtemp(rundir) == NULL)
        sysbail("cannot create run directory");
    lockfile = concatpath(rundir, "buffindexed.lock");
    config.pathrun = rundir;
    config.runasuser = runasuser;
    innconf = &config;
    key = ftok(keyfile, 0);
    if (key == (key_t) -1)
        sysbail("cannot get key for %s", keyfile);
    if (key == IPC_PRIVATE || shmget(key, 1, 0) >= 0 || errno != ENOENT
        || semget(key, 0, 0) >= 0 || errno != ENOENT)
        skip_all("System V IPC key unavailable");

    /* Check whether this system allows us to allocate both objects. */
    shmid = shmget(IPC_PRIVATE, SIZE, IPC_CREAT | 0600);
    if (shmid < 0)
        skip_all("System V shared memory not available");
    semid = semget(IPC_PRIVATE, 2, IPC_CREAT | 0600);
    if (semid < 0)
        skip_all("System V semaphores not available");
    remove_objects(NULL);

    plan(10 + 11 + 2 + 3 + 6 + 4 + 2 + 5);
    test_permissions();
    test_sizes();
    test_last_close();
    test_lock_failure();
    test_access();
    test_foreign_objects();
    if (unlink(lockfile) < 0 && errno != ENOENT)
        sysbail("cannot remove test lock file");
    test_lock_owner();
    test_lock_symlink();
    return 0;
}
