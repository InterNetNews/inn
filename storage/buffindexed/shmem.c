/* Shared memory control utility. */

#include "portable/system.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ipc.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/stat.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/newsuser.h"
#include "shmem.h"

#ifdef _TEST_
#    include <sys/file.h> /* for flock */
#    include <syslog.h>   /* for openlog */
#endif

#ifndef MAP_FAILED
#    define MAP_FAILED ((caddr_t) - 1)
#endif

/* System V IPC ignores the process umask.  The group only needs read
   access to the segment.  Altering a semaphore requires write access. */
#define SEM_PERMS (0660 & ~NEWSUMASK)
#define SHM_PERMS 0640

/*
** Return true if uid is a user allowed to create or own the IPC objects
** used by buffindexed: ourselves, the news user or root.  The key of these
** objects is known to every local user, who could otherwise create them
** beforehand, and then read or modify the shared data and the locks.
*/
static bool
smcTrustedUser(uid_t uid)
{
    uid_t news_uid;

    if (uid == geteuid() || uid == 0)
        return true;
    return (get_news_uid_gid(&news_uid, NULL, false) == 0 && uid == news_uid);
}

/* Validate both objects before changing permissions on either one. */
static caddr_t
smcAttach(const char *name, int size, int shmid, int semap)
{
    struct shmid_ds shm = {0};
    struct semid_ds sem = {0};
    union semun arg;
    caddr_t addr;

    if (shmctl(shmid, IPC_STAT, &shm) < 0) {
        syswarn("cannot stat shared memory segment %d for %s", shmid, name);
        return MAP_FAILED;
    }
    if (!smcTrustedUser(shm.shm_perm.cuid)
        || !smcTrustedUser(shm.shm_perm.uid)) {
        warn("refusing shared memory segment %d for %s (creator UID %lu,"
             " owner UID %lu)",
             shmid, name, (unsigned long) shm.shm_perm.cuid,
             (unsigned long) shm.shm_perm.uid);
        return MAP_FAILED;
    }
    if ((size_t) shm.shm_segsz != (size_t) size) {
        warn("shared memory segment %d for %s has size %ju, expected %d",
             shmid, name, (uintmax_t) shm.shm_segsz, size);
        return MAP_FAILED;
    }

    arg.buf = &sem;
    if (semctl(semap, 0, IPC_STAT, arg) < 0) {
        syswarn("cannot stat semaphore set %d for %s", semap, name);
        return MAP_FAILED;
    }
    if (!smcTrustedUser(sem.sem_perm.cuid)
        || !smcTrustedUser(sem.sem_perm.uid)) {
        warn("refusing semaphore set %d for %s (creator UID %lu, owner UID "
             "%lu)",
             semap, name, (unsigned long) sem.sem_perm.cuid,
             (unsigned long) sem.sem_perm.uid);
        return MAP_FAILED;
    }
    if (sem.sem_nsems != 2) {
        warn("semaphore set %d for %s has %ju semaphores, expected 2", semap,
             name, (uintmax_t) sem.sem_nsems);
        return MAP_FAILED;
    }

    /* Some systems only check write access at attach time. */
    addr = (caddr_t) shmat(shmid, NULL, 0);
    if (addr == MAP_FAILED) {
        syswarn("cannot attach shared memory segment %d for %s", shmid, name);
        return MAP_FAILED;
    }

    /* Never grant permissions that were previously absent. */
    if ((shm.shm_perm.mode & 0777 & ~SHM_PERMS) != 0) {
        shm.shm_perm.mode &= ~(0777 & ~SHM_PERMS);
        if (shmctl(shmid, IPC_SET, &shm) < 0) {
            syswarn("cannot restrict shared memory segment %d for %s", shmid,
                    name);
            goto fail;
        }
    }
    if ((sem.sem_perm.mode & 0777 & ~SEM_PERMS) != 0) {
        sem.sem_perm.mode &= ~(0777 & ~SEM_PERMS);
        if (semctl(semap, 0, IPC_SET, arg) < 0) {
            syswarn("cannot restrict semaphore set %d for %s", semap, name);
            goto fail;
        }
    }
    return addr;

fail:
    if (shmdt(addr) < 0)
        syswarn("cannot detach shared memory segment %d", shmid);
    return MAP_FAILED;
}

static void
smcRemoveSemaphore(int semap)
{
    union semun arg = {0};

    if (semctl(semap, 0, IPC_RMID, arg) < 0)
        syswarn("cannot remove semaphore set %d", semap);
}

int
smcGetExclusiveLock(smcd_t *this)
{
    struct sembuf sops[3] = {
        {0, 0, SEM_UNDO}, /* wait for exclusive lock. */
        {0, 1, SEM_UNDO}, /* lock */
        {1, 0, SEM_UNDO}  /* wait for shared lock */
    };

    /* Get a lock for the buffer. Try again if it fails because our
       SIGHUP may interrupt this semop() call */
    if (semop(this->semap, sops, 3) < 0 && semop(this->semap, sops, 3) < 0) {
        syswarn("semop failed to getExclusiveLock");
        return (-1);
    }
    return (0);
}

int
smcGetSharedLock(smcd_t *this)
{
    struct sembuf sops[2] = {
        {0, 0, SEM_UNDO}, /* wait for exclusive lock. */
        {1, 1, SEM_UNDO}  /* increase access count */
    };

    /* Get a lock for the buffer. Try again if it fails because our
       SIGHUP may interrupt this semop() call */
    if (semop(this->semap, sops, 2) < 0 && semop(this->semap, sops, 2) < 0) {
        syswarn("semop failed to getSharedLock");
        return (-1);
    }
    return (0);
}

int
smcReleaseSharedLock(smcd_t *this)
{
    struct sembuf sops = {1, -1, SEM_UNDO | IPC_NOWAIT};

    /* Release the lock */
    if (semop(this->semap, &sops, 1) < 0) {
        syswarn("semop failed to release shared lock");
        return (-1);
    }
    return (0);
}

int
smcReleaseExclusiveLock(smcd_t *this)
{
    struct sembuf sops = {0, -1, SEM_UNDO | IPC_NOWAIT};

    /* Release the lock */
    if (semop(this->semap, &sops, 1) < 0) {
        syswarn("semop failed to release exclusive lock");
        return (-1);
    }
    return (0);
}

/*
** A program such as inndf may run as root before the server starts.
** Give the news user ownership before publishing the lock file.  mkstemp
** creates a private file exclusively, and link never replaces a lock file
** installed by a concurrent opener.
*/
static bool
smcCreateLock(const char *path)
{
    char *tmp;
    uid_t uid = geteuid();
    int fd;
    bool success = false;

    if (uid == 0 && get_news_uid_gid(&uid, NULL, false) != 0) {
        warn("cannot resolve runasuser for %s", path);
        return false;
    }
    tmp = concat(path, ".XXXXXX", (char *) NULL);
    fd = mkstemp(tmp);
    if (fd < 0) {
        syswarn("cannot create temporary file for %s", path);
        free(tmp);
        return false;
    }

    if (fchmod(fd, 0600) < 0)
        syswarn("cannot set permissions of %s", tmp);
    else if (uid != geteuid() && fchown(fd, uid, (gid_t) -1) < 0)
        syswarn("cannot set owner of %s", tmp);
    else if (link(tmp, path) < 0 && errno != EEXIST)
        syswarn("cannot create %s", path);
    else
        success = true;
    if (unlink(tmp) < 0)
        syswarn("cannot remove %s", tmp);
    close(fd);
    free(tmp);
    return success;
}

/*
** Serialize opening the pair with removing it on last close.  The semaphore
** set itself can disappear between lookup and use, and even readers need an
** exclusive lock while opening the pair.  Keep the lock file in pathrun so
** readers can still open the buffer file read-only.  Closing the descriptor
** releases the lock.  Never unlink the file, since waiters may have it open.
*/
static int
smcLockIPC(void)
{
    char *path = concatpath(innconf->pathrun, "buffindexed.lock");
    struct stat st;
    int fd;
#ifdef O_NOFOLLOW
    const int flags = O_RDWR | O_NOFOLLOW;
#else
    const int flags = O_RDWR;
    struct stat lst;
#endif

    /* Never pass O_CREAT when opening the published name. */
    fd = open(path, flags);
    if (fd < 0 && errno == ENOENT) {
        if (!smcCreateLock(path))
            goto fail;
        fd = open(path, flags);
    }
    if (fd < 0) {
        syswarn("cannot open %s", path);
    } else if (fstat(fd, &st) < 0) {
        syswarn("cannot stat %s", path);
#ifndef O_NOFOLLOW
    } else if (lstat(path, &lst) < 0 || st.st_dev != lst.st_dev
               || st.st_ino != lst.st_ino) {
        warn("cannot verify lock file %s", path);
#endif
    } else if (!S_ISREG(st.st_mode)) {
        warn("%s is not a regular file", path);
    } else if (!inn_lock_file(fd, INN_LOCK_WRITE, true)) {
        syswarn("cannot lock %s", path);
    } else {
        free(path);
        return fd;
    }

fail:
    if (fd >= 0)
        close(fd);
    free(path);
    return -1;
}

/*
** Open the segment and semaphore set as a pair.  Use IPC_EXCL to distinguish
** objects we create from objects another process may already be using.
** The kernel zeroes a new segment.  Never clear an existing buffer.
*/
static smcd_t *
smcOpenBuffer(const char *name, int size, bool create)
{
    key_t key = ftok((char *) name, 0);
    bool new_shm = false, new_sem = false;
    int fd, shmid, semap = -1;
    caddr_t addr;
    smcd_t *this;

    if (key == (key_t) -1) {
        syswarn("cannot get IPC key for %s", name);
        return NULL;
    }
    if (key == IPC_PRIVATE) {
        warn("invalid IPC key for %s", name);
        return NULL;
    }

    fd = smcLockIPC();
    if (fd < 0)
        return NULL;

    /* Even a reader attaches read-write and updates the lock count.
       Check access before changing permissions on either object. */
    shmid = shmget(key, 1, 0);
    if (shmid < 0 && errno == ENOENT && create) {
        shmid = shmget(key, size, IPC_CREAT | IPC_EXCL | SHM_PERMS);
        if (shmid >= 0)
            new_shm = true;
        else if (errno == EEXIST)
            shmid = shmget(key, 1, 0);
    }
    if (shmid < 0) {
        if (create || errno != ENOENT)
            syswarn("cannot open shared memory for %s (key %jd)", name,
                    (intmax_t) key);
        goto fail;
    }

    semap = semget(key, 0, 0600);
    if (semap < 0 && errno == ENOENT && create) {
        semap = semget(key, 2, IPC_CREAT | IPC_EXCL | SEM_PERMS);
        if (semap >= 0)
            new_sem = true;
        else if (errno == EEXIST)
            semap = semget(key, 0, 0600);
    }
    if (semap < 0) {
        if (create || errno != ENOENT)
            syswarn("cannot open semaphore set for %s (key %jd)", name,
                    (intmax_t) key);
        goto fail;
    }
    addr = smcAttach(name, size, shmid, semap);
    if (addr == MAP_FAILED)
        goto fail;

    close(fd);
    this = xmalloc(sizeof(smcd_t));
    this->addr = addr;
    this->size = size;
    this->shmid = shmid;
    this->semap = semap;
    return this;

fail:
    if (new_sem)
        smcRemoveSemaphore(semap);
    if (new_shm && shmctl(shmid, IPC_RMID, NULL) < 0)
        syswarn("cannot remove shared memory segment %d", shmid);
    close(fd);
    return NULL;
}

smcd_t *
smcGetShmemBuffer(const char *name, int size)
{
    return smcOpenBuffer(name, size, false);
}

smcd_t *
smcCreateShmemBuffer(const char *name, int size)
{
    return smcOpenBuffer(name, size, true);
}

void
smcClose(smcd_t *this)
{
    struct shmid_ds buf = {0};
    int fd = smcLockIPC();

    if (this->addr != MAP_FAILED) {
        /* detach shared memory segment */
        if (shmdt(this->addr) < 0)
            syswarn("cant detach shared memory segment");
        this->addr = MAP_FAILED;
    }

    /* Without the lock we can detach but cannot safely remove either
       object.  Leave them for the next opener. */
    if (fd < 0) {
        free(this);
        return;
    }

    /* delete shm if no one has attached it */
    if (shmctl(this->shmid, IPC_STAT, &buf) < 0) {
        syswarn("cant stat shmid %d", this->shmid);
    } else if (buf.shm_nattch == 0) {
        if (shmctl(this->shmid, IPC_RMID, 0) < 0)
            syswarn("cant delete shmid %d", this->shmid);
        else
            debug("shmid %d deleted", this->shmid);
        smcRemoveSemaphore(this->semap);
    }
    close(fd);
    free(this);
}

#ifdef _TEST_

/* Check if the testfile exists.
** If the file is absent, create one with size 1M, and fill the contents
** with all zero.
** for (i=0; i<100; i++)
**   add 1 to the content;
*/
static const char *testfile = "testfile";
#    define TESTSIZE (1024 * 1024)
#    define MAXCOUNT 100

static smcd_t *this;
static void
myexit(void)
{
    if (this) {
        smcClose(this);
    }
}

int
main(int argc UNUSED, char **argv UNUSED)
{
    static struct innconf config;
    static char pathrun[] = ".";
    static char runasuser[] = RUNASUSER;
    int fd, i, k;
    int *x;
    int len, xmin, xmax;

    config.pathrun = pathrun;
    config.runasuser = runasuser;
    innconf = &config;
    atexit(myexit);
    openlog("shmemtest", LOG_PID, LOG_DAEMON);

    /* open the testfile */
    fd = creat(testfile, 0660);
    if (fd < 0) {
        printf("cant open %s", testfile);
        exit(1);
    }

    /* lock the file */
    if (flock(fd, LOCK_EX) < 0) {
        printf("cant get flock");
        exit(1);
    }

    this = smcCreateShmemBuffer(testfile, TESTSIZE);
    if (!this) {
        printf("cant open shmem buffer");
        exit(1);
    }

    /* unlock the file */
    if (flock(fd, LOCK_UN) < 0) {
        printf("cant unflock %s", testfile);
        exit(1);
    }

    x = (int *) this->addr;
    len = this->size / sizeof(int);
    for (k = 0; k < MAXCOUNT; k++) {
        if (smcGetExclusiveLock(this) < 0) {
            printf("cant get exclusive lock");
            exit(1);
        }
        for (i = 0; i < len; i++)
            x[i] += 1;
        if (write(fd, this->addr, this->size) != (signed int) this->size) {
            printf("cant write");
            exit(1);
        }
        if (smcReleaseExclusiveLock(this)) {
            printf("cant release exclusive lock");
            exit(1);
        }
    }
    /* write the minimum and maximum */
    xmin = xmax = x[0];
    for (i = 1; i < len; i++) {
        if (x[i] < xmin)
            xmin = x[i];
        if (x[i] > xmax)
            xmax = x[i];
    }
    printf("min %d max %d\n", xmin, xmax);

    return (0);
}
#endif /* _TEST_ */
