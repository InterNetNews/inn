/*
** Shared memory control utility.
*/

#ifndef SHMEM_H
#define SHMEM_H

#include <sys/types.h>

/* Some systems leave the fourth argument of semctl() to the caller. */
#ifndef HAVE_UNION_SEMUN
union semun {
    int val;
    struct semid_ds *buf;
    unsigned short *array;
};
#endif

typedef struct {
    caddr_t addr; /* attached shared memory address */
    size_t size;  /* size of the shared memory */
    int shmid;    /* shared memory segment id */
    int semap;    /* semaphore id */
    int locktype; /* current lock type */
} smcd_t;

int smcGetExclusiveLock(smcd_t *this);
int smcGetSharedLock(smcd_t *this);
int smcReleaseSharedLock(smcd_t *this);
int smcReleaseExclusiveLock(smcd_t *this);
/* Get requires both objects to exist.  Create opens or creates each. */
smcd_t *smcGetShmemBuffer(const char *name, int mapSize);
smcd_t *smcCreateShmemBuffer(const char *name, int mapSize);
void smcClose(smcd_t *this);

#endif /* SHMEM_H */
