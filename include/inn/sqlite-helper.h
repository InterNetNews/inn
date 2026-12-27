/*  SQLite helper header file.
**
**  Original implementation written by Bo Lindbergh (2020-12-17).
**  <2bfjdsla52kztwejndzdstsxl9athp@gmail.com>
**
**  Various bug fixes, code and documentation improvements since then
**  in 2021, 2026.
*/

#ifndef SQLITE_HELPER_H
#define SQLITE_HELPER_H

#include "config.h"

#ifdef HAVE_SQLITE3

#    include <sqlite3.h>
#    include <stddef.h>

#    include "inn/portable-stdbool.h"

typedef struct sqlite_helper_t {
    size_t stmt_count;
    char const *text;
} sqlite_helper_t;

BEGIN_DECLS

/*
 * Execute initialisation statements and prepare named statements.
 *
 * Returns a SQLite error code.
 *
 * In case of error, the caller is responsible for deallocating
 * the returned error message with sqlite3_free.
 */

extern int sqlite_helper_init(sqlite_helper_t const *helper,
                              sqlite3_stmt **stmts, sqlite3 *connection,
                              unsigned int prepare_flags, char **errmsg);

/*
 * Deallocate all the prepared statements.
 */

extern void sqlite_helper_term(sqlite_helper_t const *helper,
                               sqlite3_stmt **stmts);

/*
 * Return true if the database open on connection is in WAL journal mode.
 */

extern bool sqlite_helper_in_wal(sqlite3 *connection);

/*
 * Check that WAL mode works for the database open on db, using a scratch
 * database beside the file SQLite reports for it, named after it with
 * "-probe-<pid>" appended, or ".p" followed by the process ID in hexadecimal
 * where that name would be too long for SQLite or the filesystem.  The
 * scratch database and the files SQLite keeps beside it are removed again; a
 * probe that does not finish can leave them behind.
 *
 * Where the shared-memory file cannot be mapped, as on an illumos NFS client,
 * the journal mode pragma still returns "wal" and writes the WAL header, then
 * the first transaction fails and the database can no longer be opened.  The
 * probe switches the scratch database to WAL mode, writes a row, closes it,
 * and reads the row back through a new connection.
 *
 * Returns true only if all of that worked.  Otherwise, a short reason is
 * written to reason, which has room for size bytes.
 */

extern bool sqlite_helper_wal_probe(sqlite3 *db, char *reason, size_t size);

END_DECLS

#endif /* HAVE_SQLITE3 */

#endif /* ! SQLITE_HELPER_H */
