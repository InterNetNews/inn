#include "sqlite-helper.h"

#ifdef HAVE_SQLITE3

#    include <stdio.h>
#    include <stdlib.h>
#    include <string.h>
#    include <unistd.h>

#    include "inn/concat.h"
#    include "inn/xmalloc.h"

#    define PROBE_BUSY_TIMEOUT_MS 10000

/* sqlite3_prepare_v3() is defined in SQLite 3.20.0 and above. */
#    if SQLITE_VERSION_NUMBER >= 3020000
#        define UNUSED_BEFORE_SQLITE_3_20
#    else
#        define UNUSED_BEFORE_SQLITE_3_20 UNUSED
#        define sqlite3_prepare_v3(db, zSql, nByte, prepFlags, ppStmt, \
                                   pzTail)                             \
            sqlite3_prepare_v2(db, zSql, nByte, ppStmt, pzTail)
#    endif

int
sqlite_helper_init(sqlite_helper_t const *helper, sqlite3_stmt **stmts,
                   sqlite3 *connection,
                   unsigned int prepare_flags UNUSED_BEFORE_SQLITE_3_20,
                   char **errmsg)
{
    int result;
    size_t ix, count;
    char const *text, *textend;
    char const *name, *nameend;

    text = helper->text;
    result = sqlite3_exec(connection, text, 0, NULL, errmsg);
    if (result != SQLITE_OK)
        return result;
    name = strchr(text, 0) + 1;
    count = helper->stmt_count;
    for (ix = 0; ix < count; ix++) {
        nameend = strchr(name, 0);
        text = nameend + 1;
        textend = strchr(text, 0);
        result = sqlite3_prepare_v3(connection, text, textend - text,
                                    prepare_flags, stmts + ix, NULL);
        if (result != SQLITE_OK)
            goto oops;
        name = textend + 1;
    }
    return SQLITE_OK;

oops:
    if (errmsg) {
        size_t namelen;
        char const *err;
        char *errcopy;

        namelen = nameend - name;
        err = sqlite3_errmsg(connection);
        if (err) {
            size_t errlen;

            errlen = strlen(err);
            errcopy = sqlite3_malloc(namelen + errlen + 3);
            if (errcopy) {
                memcpy(errcopy, name, namelen);
                errcopy[namelen] = ':';
                errcopy[namelen + 1] = ' ';
                memcpy(errcopy + namelen + 2, err, errlen + 1);
            }
        } else {
            errcopy = sqlite3_malloc(namelen + 1);
            if (errcopy)
                memcpy(errcopy, name, namelen + 1);
        }
        *errmsg = errcopy;
    }
    while (ix-- > 0) {
        sqlite3_finalize(stmts[ix]);
        stmts[ix] = NULL;
    }
    return result;
}

void
sqlite_helper_term(sqlite_helper_t const *helper, sqlite3_stmt **stmts)
{
    size_t ix, count;

    count = helper->stmt_count;
    for (ix = 0; ix < count; ix++) {
        sqlite3_finalize(stmts[ix]);
        stmts[ix] = NULL;
    }
}

/* Remove the scratch database of sqlite_helper_wal_probe() and the files
   SQLite keeps beside it.  Errors are ignored here; the probe checks that
   its scratch database is gone before it starts.  A probe that does not
   finish leaves these files behind until a later probe with the same
   process ID removes them, or they are removed by hand. */
static void
remove_wal_probe(const char *path)
{
    static const char *const suffixes[] = {"", "-wal", "-shm", "-journal",
                                           NULL};
    const char *const *suffix;
    char *name;

    for (suffix = suffixes; *suffix != NULL; suffix++) {
        name = concat(path, *suffix, (char *) 0);
        unlink(name);
        free(name);
    }
}

bool
sqlite_helper_in_wal(sqlite3 *db)
{
    sqlite3_stmt *stmt;
    const char *text;
    bool wal = false;

    if (sqlite3_prepare_v2(db, "pragma journal_mode;", -1, &stmt, NULL)
        != SQLITE_OK)
        return false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        text = (const char *) sqlite3_column_text(stmt, 0);
        wal = text != NULL && strcmp(text, "wal") == 0;
    }
    sqlite3_finalize(stmt);
    return wal;
}

/* Return the longest file name the directory of dbname, its first dirlen
   bytes, allows, or 255 if the system does not say. */
static size_t
probe_name_max(const char *dbname, size_t dirlen)
{
    char *dir;
    long max;

    dir = (dirlen == 0) ? xstrdup(".") : xstrndup(dbname, dirlen);
    max = pathconf(dir, _PC_NAME_MAX);
    free(dir);
    return (max > 0) ? (size_t) max : 255;
}

bool
sqlite_helper_wal_probe(sqlite3 *db, char *reason, size_t size)
{
    sqlite3 *probe = NULL;
    sqlite3_stmt *stmt = NULL;
    const char *dbname, *text;
    char *errmsg = NULL;
    char *path;
    char suffix[32];
    sqlite3_vfs *vfs;
    const char *slash;
    size_t dirlen;
    bool ok = false;
    int status;

    /* SQLite versions that resolve symbolic links report the target here,
       which is where they put the shared-memory file of the real database. */
    dbname = sqlite3_db_filename(db, "main");
    if (dbname == NULL || dbname[0] == '\0') {
        snprintf(reason, size, "the database has no file name");
        return false;
    }

    /* A name per process, so that writers opening the database at the same
       time do not remove each other's scratch database. */
    snprintf(suffix, sizeof(suffix), "-probe-%lu", (unsigned long) getpid());
    path = concat(dbname, suffix, (char *) 0);

    /* SQLite opens a database only if its name followed by "-journal" fits
       within its limit for path names, and SQLite creates that journal
       beside it.  Where the long name does not fit either limit, use the
       short hidden name ".p" followed by the process ID in hexadecimal in the
       same directory.  For process IDs below 16777216 (Linux keeps them
       below 4194304), that name is no longer than the shortest database
       name, "<name>.sqlite" with a one-letter name, so it fits wherever the
       database does. */
    vfs = sqlite3_vfs_find(NULL);
    slash = strrchr(dbname, '/');
    dirlen = (slash == NULL) ? 0 : (size_t) (slash - dbname) + 1;
    if ((vfs != NULL
         && strlen(path) + strlen("-journal") > (size_t) vfs->mxPathname)
        || strlen(path) - dirlen + strlen("-journal")
               > probe_name_max(dbname, dirlen)) {
        free(path);
        snprintf(suffix, sizeof(suffix), ".p%lx", (unsigned long) getpid());
        path = xmalloc(dirlen + strlen(suffix) + 1);
        memcpy(path, dbname, dirlen);
        memcpy(path + dirlen, suffix, strlen(suffix) + 1);
    }
    remove_wal_probe(path);
    if (access(path, F_OK) == 0) {
        snprintf(reason, size, "cannot remove the leftover %s", path);
        goto done;
    }
    status = sqlite3_open_v2(path, &probe,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (status != SQLITE_OK) {
        snprintf(reason, size, "cannot create %s: %s", path,
                 probe ? sqlite3_errmsg(probe) : sqlite3_errstr(status));
        goto done;
    }
    sqlite3_busy_timeout(probe, PROBE_BUSY_TIMEOUT_MS);
    status = sqlite3_prepare_v2(probe, "pragma journal_mode = 'WAL';", -1,
                                &stmt, NULL);
    if (status == SQLITE_OK)
        status = sqlite3_step(stmt);
    if (status != SQLITE_ROW) {
        snprintf(reason, size, "journal mode pragma failed: %s",
                 sqlite3_errmsg(probe));
        goto done;
    }
    text = (const char *) sqlite3_column_text(stmt, 0);
    if (text == NULL || strcmp(text, "wal") != 0) {
        snprintf(reason, size, "journal mode is %s",
                 text != NULL ? text : "unknown");
        goto done;
    }
    /* The statement is complete only after its single row. */
    status = sqlite3_step(stmt);
    if (status == SQLITE_DONE) {
        status = sqlite3_finalize(stmt);
        stmt = NULL;
    }
    if (status != SQLITE_OK) {
        snprintf(reason, size, "journal mode pragma failed: %s",
                 sqlite3_errmsg(probe));
        goto done;
    }
    status = sqlite3_exec(probe,
                          "create table probe (x integer);"
                          " insert into probe values (1);",
                          NULL, NULL, &errmsg);
    if (status != SQLITE_OK) {
        snprintf(reason, size, "write failed: %s",
                 errmsg != NULL ? errmsg : sqlite3_errstr(status));
        goto done;
    }
    sqlite3_close_v2(probe);
    probe = NULL;

    /* The header now says WAL; a new connection has to map the shared
       memory again to read it. */
    status = sqlite3_open_v2(path, &probe, SQLITE_OPEN_READWRITE, NULL);
    if (status == SQLITE_OK) {
        sqlite3_busy_timeout(probe, PROBE_BUSY_TIMEOUT_MS);
        status =
            sqlite3_prepare_v2(probe, "select x from probe;", -1, &stmt, NULL);
    }
    if (status == SQLITE_OK)
        status = sqlite3_step(stmt);
    if (status != SQLITE_ROW || sqlite3_column_int(stmt, 0) != 1) {
        snprintf(reason, size, "read after reopen failed: %s",
                 probe ? sqlite3_errmsg(probe) : sqlite3_errstr(status));
        goto done;
    }
    if (!sqlite_helper_in_wal(probe)) {
        snprintf(reason, size, "not in WAL mode after reopen");
        goto done;
    }
    ok = true;

done:
    sqlite3_finalize(stmt);
    sqlite3_free(errmsg);
    sqlite3_close_v2(probe);
    remove_wal_probe(path);
    free(path);
    return ok;
}

#endif /* HAVE_SQLITE3 */
