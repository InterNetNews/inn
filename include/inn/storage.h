/*
**  Here be declarations related to the storage subsystem.
**
**  New storage API written by Clayton O'Neill in 1997.
**
**  Various bug fixes, code and documentation improvements since then
**  in 1997-2003, 2005, 2006, 2008, 2009, 2015, 2021, 2022, 2024, 2026.
*/

#ifndef INN_STORAGE_H
#define INN_STORAGE_H

#include "inn/macros.h"
#include "inn/options.h"
#include "inn/portable-stdbool.h"
#include <stdio.h>
#include <sys/types.h>

#define STORAGE_TOKEN_LENGTH 16

/* This is the type of an empty token.  Tokens with this type will be
   returned when errors occur */
#define TOKEN_EMPTY          255

typedef enum {
    RETR_ALL,
    RETR_HEAD,
    RETR_BODY,
    RETR_STAT
} RETRTYPE;

typedef enum {
    SM_RDWR,
    SM_PREOPEN,
    /* The process maintaining the CNFS write position, normally innd. */
    SM_PRIMARY_WRITER
} SMSETUP;

#define NUM_STORAGE_CLASSES 256
typedef unsigned char STORAGECLASS;
typedef unsigned char STORAGETYPE;

typedef struct token {
    STORAGETYPE type;
    STORAGECLASS class;
    char token[STORAGE_TOKEN_LENGTH];
} TOKEN;

typedef struct {
    unsigned char type;       /* Method that retrieved the article */
    const char *data;         /* Where the requested data starts */
    struct iovec *iov;        /* writev() style vector */
    int iovcnt;               /* writev() style count */
    size_t len;               /* Length of the requested data */
    unsigned char nextmethod; /* Next method to try when iterating over the
                                 spool */
    void *private;            /* A pointer to method specific data */
    time_t arrived;           /* The time when the article arrived */
    time_t expires;           /* The time when the article will be expired */
    bool filtered;            /* Article was marked by a filter */
    char *groups;             /* Where Newsgroups header field body starts */
    int groupslen;            /* Length of Newsgroups header field body */
    char *path;               /* Where Path header field body starts */
    int pathlen;              /* Length of Path header field body */
    TOKEN *token;             /* A pointer to the article's TOKEN */
} ARTHANDLE;

/* Initializer for the ARTHANDLE structure. */
#define ARTHANDLE_INITIALIZER {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}

#define SMERR_NOERROR         0
#define SMERR_INTERNAL        1
#define SMERR_UNDEFINED       2
#define SMERR_NOENT           3
#define SMERR_TOKENSHORT      4
#define SMERR_NOBODY          5
#define SMERR_UNINIT          6
#define SMERR_CONFIG          7
#define SMERR_BADHANDLE       8
#define SMERR_BADTOKEN        9
#define SMERR_NOMATCH         10

extern int SMerrno;
extern char *SMerrorstr;

typedef enum {
    SELFEXPIRE,
    SMARTNGNUM,
    EXPENSIVESTAT
} PROBETYPE;

typedef enum {
    SM_ALL,
    SM_HEAD,
    SM_CANCELLEDART
} FLUSHTYPE;

struct artngnum {
    char *groupname;
    ARTNUM artnum;
};

BEGIN_DECLS

char *TokenToText(const TOKEN token);
TOKEN TextToToken(const char *text);
bool IsToken(const char *text);

bool SMsetup(SMSETUP type, void *value);
bool SMinit(void);
TOKEN SMstore(const ARTHANDLE article);
ARTHANDLE *SMretrieve(const TOKEN token, const RETRTYPE amount);
ARTHANDLE *SMnext(ARTHANDLE *article, const RETRTYPE amount);
void SMfreearticle(ARTHANDLE *article);
bool SMcancel(TOKEN token);

/*
 * Best-effort: append a token to the out-of-band cancel tombstone log
 * (${pathdb}/cancels.tombstone) so a later expire run can drop the
 * matching history entry without an SMretrieve(RETR_STAT).  Intended
 * for callers that cancel articles outside the expireover/expirerm
 * pipeline (innd's ARTcancel and sm -r).  No-op when
 * innconf->expiretombstone is false or token has type TOKEN_EMPTY.
 *
 * Concurrency: appenders take a non-blocking shared (F_RDLCK) fcntl
 * lock; expire's consumer takes an exclusive lock briefly during
 * snapshot/rename.  POSIX O_APPEND atomicity for sub-PIPE_BUF
 * writes keeps single-line tokens from interleaving across
 * concurrent appenders.
 *
 * Returns true on success (token appended, flushed, file closed),
 * false on any failure path.  Failures are logged via syswarn;
 * callers can ignore the return value (the cancel itself has
 * already succeeded by the time this is called).
 */
bool SMcanceltombstone(TOKEN token);

bool SMprobe(PROBETYPE type, TOKEN *token, void *value);
bool SMflushcacheddata(FLUSHTYPE type);
void SMprintfiles(FILE *file, TOKEN token, char **xref, int ngroups);
char *SMexplaintoken(const TOKEN token);
void SMshutdown(void);

END_DECLS

#endif /* !INN_STORAGE_H */
