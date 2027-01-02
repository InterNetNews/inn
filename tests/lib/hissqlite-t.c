/*
**  Runtime test for the hissqlite history backend.
**
**  Exercises the full HIS_METHOD vtable through the public HIS API against a
**  real SQLite database: open/create, write, remember, check, lookup, replace,
**  walk, the two-horizon expire (real->remembered transition +
**  remember-delete), sync, close, and persistence across reopen.
**
**  Written by Kevin Bowling in 2026.
*/

#include "portable/system.h"

#include "inn/history.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/storage.h"
#include "tap/basic.h"

#ifndef HAVE_SQLITE3

int
main(void)
{
    skip_all("not built with SQLite");
    return 0;
}

#else

#    include <errno.h>
#    include <fcntl.h>
#    include <sqlite3.h>
#    include <sys/stat.h>

#    define N_TOKEN    100 /* entries with a storage token */
#    define N_REMEMBER 20  /* remembered (token-less) entries */
#    define BASE       ((time_t) 1600000000)

/* msgid 0..N_TOKEN-1 are token entries; N_TOKEN..N_TOKEN+N_REMEMBER-1 are
   remembered.  arrived == posted == BASE + i for entry i. */
static char *
make_msgid(unsigned long n)
{
    char buf[64];
    snprintf(buf, sizeof(buf), "<art-%lu@hissqlite.test>", n);
    return xstrdup(buf);
}

struct walkcount {
    unsigned long total;
    unsigned long with_token;
};

static bool
walk_cb(void *cookie, const HASH *hash UNUSED, time_t arrived UNUSED,
        time_t posted UNUSED, time_t expires UNUSED, const TOKEN *token)
{
    struct walkcount *w = cookie;
    w->total++;
    if (token != NULL)
        w->with_token++;
    return true;
}

/* Expire policy: keep token entries with arrived >= cutoff, drop (->remember)
   the older ones. */
static time_t expire_cutoff;
static bool
decide_drop_old(void *cookie UNUSED, time_t arrived, time_t posted UNUSED,
                time_t expires UNUSED, TOKEN *token UNUSED)
{
    return arrived >= expire_cutoff;
}

static bool
decide_keep_all(void *cookie UNUSED, time_t arrived UNUSED,
                time_t posted UNUSED, time_t expires UNUSED,
                TOKEN *token UNUSED)
{
    return true;
}

/* Schedule just one change per page, and fail the second output check. */
struct expire_pages {
    bool selected;
    unsigned int checked;
};

static bool
drop_first(void *cookie, time_t arrived UNUSED, time_t posted UNUSED,
           time_t expires UNUSED, TOKEN *token UNUSED)
{
    struct expire_pages *pages = cookie;
    bool keep = pages->selected;

    pages->selected = true;
    return keep;
}

static bool
reject_second_page(void *cookie)
{
    struct expire_pages *pages = cookie;

    pages->selected = false;
    return ++pages->checked != 2;
}

/* Does HISlookup find this msgid, and (optionally) does it carry a token?
   HISlookup only reports token-bearing entries (as hisv6 does), so found
   implies has_token; the flag is kept so assertions read explicitly. */
static bool
present_with_token(struct history *h, unsigned long n, bool *has_token,
                   TOKEN *out)
{
    char *msgid = make_msgid(n);
    TOKEN token;
    bool found;

    memset(&token, 0, sizeof(token));
    found = HISlookup(h, msgid, NULL, NULL, NULL, &token);
    if (has_token != NULL)
        *has_token = (found && token.type != TOKEN_EMPTY);
    if (out != NULL)
        *out = token;
    free(msgid);
    return found;
}

/* Is this msgid a remembered entry: known to HIScheck (so it is refused on
   re-offer) but not found by HISlookup (no article to fetch), matching the
   hisv6 contract for token-less history lines? */
static bool
remembered(struct history *h, unsigned long n)
{
    char *msgid = make_msgid(n);
    bool r;

    r = HIScheck(h, msgid) && !HISlookup(h, msgid, NULL, NULL, NULL, NULL);
    free(msgid);
    return r;
}

/*
**  Return the longest file name allowed in the directory of path, or 255 if
**  the system does not say, as the probe assumes.
*/
static size_t
name_max(const char *path)
{
    char *dir, *slash;
    long max;

    dir = xstrdup(path);
    slash = strrchr(dir, '/');
    if (slash != NULL)
        *slash = '\0';
    max = pathconf(slash == NULL ? "." : dir, _PC_NAME_MAX);
    free(dir);
    return (max > 0) ? (size_t) max : 255;
}

/*
**  Return the longest full path of a database file that SQLite can use: its
**  name followed by "-journal" has to fit within SQLite's limit for path
**  names, and also within the system's, since SQLite opens files by their
**  full path.
*/
static size_t
db_path_limit(void)
{
    sqlite3_vfs *vfs = sqlite3_vfs_find(NULL);
    size_t limit;

    if (vfs == NULL)
        bail("can't find the SQLite VFS");
    limit = (size_t) vfs->mxPathname;
#    ifdef PATH_MAX
    /* PATH_MAX counts the terminating nul character. */
    if (limit > PATH_MAX - 1)
        limit = PATH_MAX - 1;
#    endif
    return limit - strlen("-journal");
}

/* Length of the suffix added to the database path for the long name. */
static size_t
probe_suffix_length(void)
{
    char suffix[32];

    snprintf(suffix, sizeof(suffix), "-probe-%lu", (unsigned long) getpid());
    return strlen(suffix);
}

/*
**  Whether the full path of dbfile, given relative to the current directory,
**  leaves room for a suffix of extra bytes and the journal.
*/
static bool
db_path_fits(const char *dbfile, size_t extra)
{
    char cwd[1024];

    if (getcwd(cwd, sizeof(cwd)) == NULL)
        return false;
    return strlen(cwd) + 1 + strlen(dbfile) + extra <= db_path_limit();
}

/*
**  Store in buf, of size bytes, the name of the scratch database that the
**  probe of this process uses for the database file dbfile, relative to the
**  current directory like dbfile: its long name where that fits, otherwise
**  ".p" followed by the process ID in hexadecimal in the same directory.
*/
static void
probe_scratch(const char *dbfile, char *buf, size_t size)
{
    const char *slash;
    size_t suffix = probe_suffix_length();
    int dirlen;

    slash = strrchr(dbfile, '/');
    dirlen = (slash == NULL) ? 0 : (int) (slash - dbfile) + 1;
    if (db_path_fits(dbfile, suffix)
        && strlen(dbfile + dirlen) + suffix + strlen("-journal")
               <= name_max(dbfile)) {
        snprintf(buf, size, "%s-probe-%lu", dbfile, (unsigned long) getpid());
        return;
    }
    snprintf(buf, size, "%.*s.p%lx", dirlen, dbfile, (unsigned long) getpid());
}

/*
**  Open the new history histpath where the probe has to use its short
**  scratch name, ".p" followed by the process ID in hexadecimal in the
**  directory of the database.  Check as test first that the open fails
**  while a directory stands in place of that name's shared-memory file, as
**  first + 1 that it works once that is gone, and as first + 2 that the
**  short scratch name is gone afterwards.
*/
static void
check_short_name(const char *histpath, int first)
{
    char *dir, *scratch, *shm, *slash;
    struct history *ph;
    struct stat st;

    dir = xstrdup(histpath);
    slash = strrchr(dir, '/');
    if (slash != NULL)
        *slash = '\0';
    xasprintf(&scratch, "%s/.p%lx", dir, (unsigned long) getpid());
    xasprintf(&shm, "%s-shm", scratch);
    if (mkdir(shm, 0755) < 0)
        sysbail("can't create %s", shm);
    ph = HISopen(histpath, "hissqlite", HIS_CREAT | HIS_RDWR);
    ok(first, ph == NULL);
    if (ph != NULL)
        HISclose(ph);
    if (rmdir(shm) < 0)
        sysbail("can't remove %s", shm);
    ph = HISopen(histpath, "hissqlite", HIS_RDWR);
    ok(first + 1, ph != NULL);
    if (ph != NULL)
        HISclose(ph);
    ok(first + 2, stat(scratch, &st) < 0);
    free(shm);
    free(scratch);
    free(dir);
}

/*
**  Run check_short_name() as tests first to first + 2 for a new history
**  named name whose database file has a full path of exactly full bytes, in
**  directories created below tmpdir/sub.
*/
static void
check_long_path(const char *tmpdir, const char *sub, size_t full, int first,
                const char *name)
{
    char cwd[1024];
    char *lpath, *child;
    size_t len, n, end, cap, size;

    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        skip_block(first, 3, "can't find the current directory");
        return;
    }
    len = strlen(cwd) + 1 + strlen(tmpdir) + 1 + strlen(sub) + 1 + strlen(name)
          + strlen(".sqlite");

    /* A component takes at least two bytes with its slash, so a single
       byte left over cannot be filled. */
    if (len + 2 > full) {
        skip_block(first, 3, "no room for a long database path here");
        return;
    }

    /* The history path is relative, so it is shorter than the full path of
       its database file. */
    size = full + 1;
    lpath = xmalloc(size);
    snprintf(lpath, size, "%s/%s", tmpdir, sub);
    if (mkdir(lpath, 0755) < 0)
        sysbail("can't create %s", lpath);

    /* Directory names no longer than the limit for a file name. */
    xasprintf(&child, "%s/x", lpath);
    cap = name_max(child);
    free(child);
    if (cap > 200)
        cap = 200;
    while (len < full) {
        n = full - len - 1;
        if (n > cap)
            n = cap;
        if (full - len - (n + 1) == 1)
            n--;
        strlcat(lpath, "/", size);
        end = strlen(lpath);
        memset(lpath + end, 'd', n);
        lpath[end + n] = '\0';
        len += n + 1;
        if (mkdir(lpath, 0755) < 0)
            sysbail("can't create %s", lpath);
    }
    strlcat(lpath, "/", size);
    strlcat(lpath, name, size);

    check_short_name(lpath, first);
    free(lpath);
}

/*
**  Write a new entry, close the writer and check that a fresh reader
**  can see the entry.
*/
static bool
write_and_reopen(struct history *h, const char *path, const char *msgid)
{
    TOKEN token;
    bool written;

    if (h == NULL)
        return false;
    memset(&token, 0, sizeof(token));
    token.type = 1;
    written = HISwrite(h, msgid, BASE, BASE, 0, &token) && HISsync(h);
    if (!HISclose(h) || !written)
        return false;
    h = HISopen(path, "hissqlite", HIS_RDONLY);
    if (h == NULL)
        return false;
    written = HIScheck(h, msgid);
    return HISclose(h) && written;
}

/*
**  Keep the WAL files after close, without leaving a connection open
**  whose shared memory the next writer could reuse.  Use a separate
**  history for each file since SQLite may remove both on close.
*/
static void
check_wal_file(const char *tmpdir, const char *suffix, int first)
{
    char path[160], dbfile[176], side[184];
    struct history *h;
    sqlite3 *raw = NULL;
    int persist = 1;

    snprintf(path, sizeof(path), "%s/readonly-%s", tmpdir, suffix);
    snprintf(dbfile, sizeof(dbfile), "%s.sqlite", path);
    snprintf(side, sizeof(side), "%s-%s", dbfile, suffix);
    h = HISopen(path, "hissqlite", HIS_CREAT | HIS_RDWR);
    if (!write_and_reopen(h, path, "<original@test>"))
        bail("can't populate %s", path);
    if (sqlite3_open_v2(dbfile, &raw, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK
        || sqlite3_file_control(raw, "main", SQLITE_FCNTL_PERSIST_WAL,
                                &persist)
               != SQLITE_OK
        || sqlite3_exec(raw, "select count(*) from sqlite_master;", NULL, NULL,
                        NULL)
               != SQLITE_OK
        || sqlite3_close(raw) != SQLITE_OK)
        bail("can't keep the WAL files of %s", dbfile);

    /* SQLite may still be able to write.  Any writer returned must
       actually store the entry while the file is protected. */
    if (chmod(side, 0444) < 0)
        sysbail("can't protect %s", side);
    h = HISopen(path, "hissqlite", HIS_RDWR);
    if (h != NULL)
        diag("writer opened with protected -%s, checking persistence", suffix);
    ok(first, h == NULL || write_and_reopen(h, path, "<protected@test>"));

    if (chmod(side, 0644) < 0 && errno != ENOENT)
        sysbail("can't restore write access to %s", side);
    h = HISopen(path, "hissqlite", HIS_RDWR);
    ok(first + 1, write_and_reopen(h, path, "<restored@test>"));
}

int
main(void)
{
    struct history *h;
    char tmpdir[64], histpath[128];
    TOKEN token, t2;
    unsigned long i;
    struct walkcount wc;
    bool has_token;

    test_init(71);

    strlcpy(tmpdir, "hissqlite-XXXXXX", sizeof(tmpdir));
    if (mkdtemp(tmpdir) == NULL)
        sysbail("can't create temp directory");
    snprintf(histpath, sizeof(histpath), "%s/history", tmpdir);

    /* create + populate */
    h = HISopen(histpath, "hissqlite", HIS_CREAT | HIS_RDWR);
    ok(1, h != NULL);
    if (h == NULL)
        bail("can't create hissqlite history at %s", histpath);

    memset(&token, 0, sizeof(token));
    token.type = 1;
    memcpy(token.token, "0123456789abcdef", sizeof(token.token));

    for (i = 0; i < N_TOKEN; i++) {
        char *msgid = make_msgid(i);
        if (!HISwrite(h, msgid, BASE + i, BASE + i, (time_t) 0, &token))
            bail("HISwrite %lu failed: %s", i, HISerror(h));
        free(msgid);
    }
    for (i = N_TOKEN; i < N_TOKEN + N_REMEMBER; i++) {
        char *msgid = make_msgid(i);
        if (!HISremember(h, msgid, BASE + i, BASE + i))
            bail("HISremember %lu failed: %s", i, HISerror(h));
        free(msgid);
    }
    ok(2, HISsync(h));
    ok(3, HISclose(h));

    /* reopen read/write and verify */
    h = HISopen(histpath, "hissqlite", HIS_RDWR);
    ok(4, h != NULL);
    if (h == NULL)
        bail("can't reopen hissqlite history");

    /* check: real present, remembered present, absent absent */
    {
        char *m_real = make_msgid(5);
        char *m_rem = make_msgid(N_TOKEN + 1);
        char *m_abs = make_msgid(99999);
        ok(5, HIScheck(h, m_real));
        ok(6, HIScheck(h, m_rem));
        ok(7, !HIScheck(h, m_abs));
        free(m_real);
        free(m_rem);
        free(m_abs);
    }

    /* lookup: real -> token round-trips; remembered -> not found (hisv6
       parity: only HIScheck reports remembered entries) */
    {
        char *m = make_msgid(5);
        time_t arrived = 0, posted = 0, expires = -1;
        memset(&t2, 0xff, sizeof(t2));
        ok(8, HISlookup(h, m, &arrived, &posted, &expires, &t2)
                  && arrived == BASE + 5 && posted == BASE + 5 && t2.type == 1
                  && memcmp(t2.token, token.token, sizeof(token.token)) == 0);
        free(m);
    }
    ok(9, remembered(h, N_TOKEN + 2));
    ok(10, !present_with_token(h, 99999, NULL, NULL) && !remembered(h, 99999));

    /* walk (before mutations): total and token counts */
    wc.total = wc.with_token = 0;
    HISwalk(h, NULL, &wc, walk_cb);
    ok(11, wc.total == N_TOKEN + N_REMEMBER);
    ok(12, wc.with_token == N_TOKEN);

    /* replace: change a token; downgrade real->remembered */
    memset(&t2, 0, sizeof(t2));
    t2.type = 2;
    memcpy(t2.token, "fedcba9876543210", sizeof(t2.token));
    {
        char *m = make_msgid(0);
        TOKEN got;
        HISreplace(h, m, BASE, BASE, 0, &t2);
        present_with_token(h, 0, &has_token, &got);
        ok(13, has_token && got.type == 2
                   && memcmp(got.token, t2.token, sizeof(t2.token)) == 0);
        free(m);
    }
    {
        char *m = make_msgid(1); /* real -> remembered (NULL token) */
        HISreplace(h, m, BASE + 1, BASE + 1, 0, NULL);
        ok(14, remembered(h, 1));
        free(m);
    }

    /* expire pass 1: drop old token entries -> remembered */
    expire_cutoff = BASE + N_TOKEN / 2; /* keep i>=50, drop i<50 */
    ok(15, HISexpire(h, NULL, NULL, true, NULL, (time_t) (BASE - 1),
                     decide_drop_old));
    /* #10 (arrived BASE+10 < cutoff) -> now remembered; #90 still a token */
    {
        bool r10 = remembered(h, 10);
        bool t90 = present_with_token(h, 90, &has_token, NULL) && has_token;
        ok(16, r10 && t90);
    }

    /* expire pass 2: remember-delete past the threshold */
    ok(17,
       HISexpire(h, NULL, NULL, true, NULL, BASE + 1000000, decide_keep_all));
    /* original remembered (#N_TOKEN+5) gone; surviving token (#90) stays */
    {
        char *m = make_msgid(N_TOKEN + 5);
        bool rem_gone = !HIScheck(h, m);
        bool tok_stays =
            present_with_token(h, 90, &has_token, NULL) && has_token;
        ok(18, rem_gone && tok_stays);
        free(m);
    }

    /* HISCTLG_INPLACEEXPIRE capability contract (expire.c relies on it) */
    {
        bool inplace = false;
        ok(19, HISctl(h, HISCTLG_INPLACEEXPIRE, &inplace) && inplace);
    }
    HISclose(h);

    /* A backend that does not implement the selector must leave the flag
       untouched (hisv6 -> stays false, i.e. rebuild-and-swap). */
    {
        struct history *hv;
        bool inplace = false;
        char hv6path[160];

        snprintf(hv6path, sizeof(hv6path), "%s/hv6", tmpdir);
        hv = HISopen(hv6path, "hisv6", HIS_CREAT | HIS_RDWR);
        if (hv != NULL)
            HISctl(hv, HISCTLG_INPLACEEXPIRE, &inplace);
        ok(20, hv != NULL && !inplace);
        if (hv != NULL)
            HISclose(hv);
    }

    /* corrupt token -> reported, and schema-version mismatch -> refused.
       Both need DB-level tampering there is no HIS API for, so reach in with
       SQLite directly (this whole test is already HAVE_SQLITE3-only). */
    {
        char vpath[160], vdb[176];
        struct history *vh;
        sqlite3 *raw;
        TOKEN tk;

        snprintf(vpath, sizeof(vpath), "%s/v", tmpdir);
        snprintf(vdb, sizeof(vdb), "%s.sqlite", vpath);
        vh = HISopen(vpath, "hissqlite", HIS_CREAT | HIS_RDWR);
        memset(&tk, 0, sizeof(tk));
        tk.type = 1;
        HISwrite(vh, "<corrupt@test>", BASE, BASE, 0, &tk);
        HISsync(vh);
        HISclose(vh);

        /* Truncate the stored token to a wrong length: lookup must report the
           entry as not-found rather than mask the corruption (MI2). */
        if (sqlite3_open(vdb, &raw) == SQLITE_OK) {
            sqlite3_exec(raw, "update hist set token = x'0011'", NULL, NULL,
                         NULL);
            sqlite3_close(raw);
        }
        vh = HISopen(vpath, "hissqlite", HIS_RDONLY);
        if (vh != NULL) {
            TOKEN got;
            memset(&got, 0, sizeof(got));
            ok(21, !HISlookup(vh, "<corrupt@test>", NULL, NULL, NULL, &got));
            HISclose(vh);
        } else {
            ok(21, false);
        }

        /* Bump the stored schema version: reopen must refuse cleanly (MA2). */
        if (sqlite3_open(vdb, &raw) == SQLITE_OK) {
            sqlite3_exec(raw,
                         "update misc set value = 99 where key = 'version'",
                         NULL, NULL, NULL);
            sqlite3_close(raw);
        }
        vh = HISopen(vpath, "hissqlite", HIS_RDONLY);
        ok(22, vh == NULL);
        if (vh != NULL)
            HISclose(vh);
    }

    /* deferred-open path: HISopen(NULL) then HISCTLS_PATH, as makehistory
       drives it.  The handle must defer the open until the path is set, then
       create the real database at that path (not an anonymous temp DB), and a
       write must land in that file. */
    {
        char dpath[160], ddb[176];
        struct history *dh;
        struct stat sb;
        TOKEN tk;

        snprintf(dpath, sizeof(dpath), "%s/deferred", tmpdir);
        snprintf(ddb, sizeof(ddb), "%s.sqlite", dpath);
        dh = HISopen(NULL, "hissqlite", HIS_CREAT | HIS_RDWR);
        ok(23, dh != NULL && HISctl(dh, HISCTLS_PATH, dpath)
                   && stat(ddb, &sb) == 0);
        if (dh != NULL) {
            memset(&tk, 0, sizeof(tk));
            tk.type = 1;
            HISwrite(dh, "<deferred@test>", BASE, BASE, 0, &tk);
            HISsync(dh);
            HISclose(dh);
        }
        /* Reopen the real file and confirm the entry persisted there, proving
           the write did not go to a throwaway temporary database. */
        dh = HISopen(dpath, "hissqlite", HIS_RDWR);
        ok(24, dh != NULL && HIScheck(dh, "<deferred@test>"));
        if (dh != NULL)
            HISclose(dh);

        /* Closing a deferred handle whose path was never set (so no database
           was ever opened) must be a clean no-op, not a NULL-connection crash.
         */
        dh = HISopen(NULL, "hissqlite", HIS_CREAT | HIS_RDWR);
        ok(25, dh != NULL && HISclose(dh));
    }

    /* duplicate HISwrite is tolerated (makehistory over a spool with a
       duplicate Message-ID must warn and continue, not abort): both calls
       succeed and the entry exists. */
    {
        char wpath[160];
        struct history *wh;
        TOKEN w1, w2;
        bool first, second;

        snprintf(wpath, sizeof(wpath), "%s/dup", tmpdir);
        wh = HISopen(wpath, "hissqlite", HIS_CREAT | HIS_RDWR);
        memset(&w1, 0, sizeof(w1));
        w1.type = 1;
        memset(&w2, 0, sizeof(w2));
        w2.type = 2;
        first = wh != NULL && HISwrite(wh, "<dup@test>", BASE, BASE, 0, &w1);
        second = wh != NULL && HISwrite(wh, "<dup@test>", BASE, BASE, 0, &w2);
        ok(26, first && second && wh != NULL && HIScheck(wh, "<dup@test>"));
        if (wh != NULL)
            HISclose(wh);
    }

    /* a dry-run expire (writing == false, as expire(8) -t now passes for an
       in-place backend) scans but must change nothing: an entry the policy
       would drop stays a real token. */
    {
        char epath[160];
        struct history *eh;
        TOKEN et, got;
        bool kept;

        snprintf(epath, sizeof(epath), "%s/dry", tmpdir);
        eh = HISopen(epath, "hissqlite", HIS_CREAT | HIS_RDWR);
        memset(&et, 0, sizeof(et));
        et.type = 1;
        if (eh != NULL)
            HISwrite(eh, "<dry@test>", BASE, BASE, 0, &et);
        expire_cutoff =
            BASE + 100; /* decide_drop_old would drop arrived=BASE */
        if (eh != NULL)
            HISexpire(eh, NULL, NULL, false, NULL, BASE + 1000000,
                      decide_drop_old);
        memset(&got, 0, sizeof(got));
        kept =
            eh != NULL && HISlookup(eh, "<dry@test>", NULL, NULL, NULL, &got)
            && got.type == 1; /* still real, not transitioned to remembered */
        ok(27, kept);
        if (eh != NULL)
            HISclose(eh);
    }

    /* bulk write batching: HIS_INCORE (the rebuild hint makehistory passes)
       makes writes commit in transactions of BULK_BATCH rows.  Writes inside
       an open batch are deferred (invisible to a WAL direct reader) until a
       commit: on batch full, on HISsync, and on close. */
#    define BULK_BATCH 50000 /* must match HISSQLITE_BULK_BATCH */
    {
        char bpath[160];
        struct history *bw, *br;
        TOKEN bt;
        unsigned long n;
        char msgid[64];

        snprintf(bpath, sizeof(bpath), "%s/batch", tmpdir);
        bw = HISopen(bpath, "hissqlite", HIS_CREAT | HIS_RDWR | HIS_INCORE);
        if (bw == NULL)
            bail("can't create bulk hissqlite history");
        memset(&bt, 0, sizeof(bt));
        bt.type = 1;

        /* 5 writes: the batch is far from full, so it is still open and a
           WAL direct reader must not see them yet. */
        for (n = 0; n < 5; n++) {
            snprintf(msgid, sizeof(msgid), "<batch-%lu@test>", n);
            if (!HISwrite(bw, msgid, BASE, BASE, 0, &bt))
                bail("batched HISwrite failed: %s", HISerror(bw));
        }
        br = HISopen(bpath, "hissqlite", HIS_RDONLY);
        ok(28, br != NULL && !HIScheck(br, "<batch-0@test>"));

        /* HISsync commits the open batch; the same reader now sees them. */
        ok(29, HISsync(bw) && br != NULL && HIScheck(br, "<batch-0@test>")
                   && HIScheck(br, "<batch-4@test>"));

        /* BULK_BATCH + 3 more writes: one batch fills and commits on its own
           (its last row, BULK_BATCH+4, becomes visible), three stay pending
           in the next batch (BULK_BATCH+5..+7, invisible). */
        for (n = 5; n < 5 + BULK_BATCH + 3; n++) {
            snprintf(msgid, sizeof(msgid), "<batch-%lu@test>", n);
            if (!HISwrite(bw, msgid, BASE, BASE, 0, &bt))
                bail("batched HISwrite failed: %s", HISerror(bw));
        }
        {
            bool committed, pending_hidden;

            snprintf(msgid, sizeof(msgid), "<batch-%d@test>", BULK_BATCH + 4);
            committed = br != NULL && HIScheck(br, msgid);
            snprintf(msgid, sizeof(msgid), "<batch-%d@test>", BULK_BATCH + 7);
            pending_hidden = br != NULL && !HIScheck(br, msgid);
            ok(30, committed && pending_hidden);
        }
        if (br != NULL)
            HISclose(br);

        /* Close flushes the pending tail; everything written is present. */
        if (!HISclose(bw))
            bail("batched HISclose failed");
        br = HISopen(bpath, "hissqlite", HIS_RDONLY);
        snprintf(msgid, sizeof(msgid), "<batch-%d@test>", BULK_BATCH + 7);
        ok(31, br != NULL && HIScheck(br, "<batch-0@test>")
                   && HIScheck(br, msgid));
        if (br != NULL)
            HISclose(br);
    }

    /* Without HIS_INCORE, writes autocommit: immediately visible to a direct
       reader with no sync -- the steady-state two-writer invariant. */
    {
        char apath[160];
        struct history *aw, *ar;
        TOKEN at;

        snprintf(apath, sizeof(apath), "%s/autocommit", tmpdir);
        aw = HISopen(apath, "hissqlite", HIS_CREAT | HIS_RDWR);
        memset(&at, 0, sizeof(at));
        at.type = 1;
        if (aw != NULL)
            HISwrite(aw, "<auto@test>", BASE, BASE, 0, &at);
        ar = HISopen(apath, "hissqlite", HIS_RDONLY);
        ok(32, aw != NULL && ar != NULL && HIScheck(ar, "<auto@test>"));
        if (ar != NULL)
            HISclose(ar);
        if (aw != NULL)
            HISclose(aw);
    }

    /* HISCTLG_ENTRYESTIMATE: a cheap, conservative overestimate of the entry
       count (expireover relies on it to size its Bloom filter).  The main
       database peaked at N_TOKEN + N_REMEMBER rows and pages are never
       returned to the filesystem, so the estimate must be at least that. */
    {
        struct history *eh;
        size_t est = 0;

        eh = HISopen(histpath, "hissqlite", HIS_RDONLY);
        ok(33, eh != NULL && HISctl(eh, HISCTLG_ENTRYESTIMATE, &est)
                   && est >= N_TOKEN + N_REMEMBER);
        if (eh != NULL)
            HISclose(eh);
    }

    /* hisv6 implements the estimate too (empty text file -> exactly 0,
       distinguishable from left-untouched by pre-loading a sentinel). */
    {
        struct history *hv;
        size_t est = (size_t) -1;
        char hv6path[160];

        snprintf(hv6path, sizeof(hv6path), "%s/hv6", tmpdir);
        hv = HISopen(hv6path, "hisv6", HIS_RDWR);
        ok(34,
           hv != NULL && HISctl(hv, HISCTLG_ENTRYESTIMATE, &est) && est == 0);
        if (hv != NULL)
            HISclose(hv);
    }

    /* A directory in place of the shared-memory file of the WAL probe's
       scratch database makes WAL mode unusable there, as on a filesystem
       without shared memory.  The probe then fails at its first write; its
       read-back through a new connection is not reached by these tests.
       The writer must refuse to open the history without leaving the
       scratch database behind, leave a new history with its schema so that
       an open without HIS_CREAT, as innd does, works once WAL mode works,
       and open a history already in WAL mode without probing. */
    {
        char ppath[160], dbfile[176], scratch[224], shm[232];
        struct history *ph;
        struct stat st;
        TOKEN pt;
        bool refused, used;

        snprintf(ppath, sizeof(ppath), "%s/probe", tmpdir);
        snprintf(dbfile, sizeof(dbfile), "%s.sqlite", ppath);
        probe_scratch(dbfile, scratch, sizeof(scratch));
        snprintf(shm, sizeof(shm), "%s-shm", scratch);
        if (!db_path_fits(dbfile, 0))
            skip_block(35, 4, "the working directory is too long");
        else {
            if (mkdir(shm, 0755) < 0)
                sysbail("can't create %s", shm);
            ph = HISopen(ppath, "hissqlite", HIS_CREAT | HIS_RDWR);
            refused = ph == NULL;
            ok(35, refused);
            if (ph != NULL)
                HISclose(ph);
            ok(36, refused && stat(scratch, &st) < 0);
            if (rmdir(shm) < 0)
                sysbail("can't remove %s", shm);
            ph = HISopen(ppath, "hissqlite", HIS_RDWR);
            memset(&pt, 0, sizeof(pt));
            pt.type = 1;
            used = ph != NULL
                   && HISwrite(ph, "<probe@test>", BASE, BASE, 0, &pt)
                   && HIScheck(ph, "<probe@test>");
            ok(37, used);
            if (ph != NULL)
                HISclose(ph);

            if (mkdir(shm, 0755) < 0)
                sysbail("can't create %s", shm);
            ph = HISopen(ppath, "hissqlite", HIS_RDWR);
            ok(38, ph != NULL);
            if (ph != NULL)
                HISclose(ph);
            rmdir(shm);
        }
    }

    /* Symbolic links to the database file are not supported, but SQLite
       versions that resolve them keep their files beside the target, so the
       probe must not run beside the link instead.  Put the history in
       rollback mode behind a link in another directory and make the probe
       fail beside the target, then beside the link only. */
    {
        char tdir[160], ldir[160], tpath[192], lpath[192], tfile[208];
        char lfile[208], tscratch[248], lscratch[248], tshm[256], lshm[256];
        struct history *ph;
        struct stat st;
        sqlite3 *db = NULL;
        const char *name;
        bool resolves = false, refused;

        snprintf(tdir, sizeof(tdir), "%s/target", tmpdir);
        snprintf(ldir, sizeof(ldir), "%s/link", tmpdir);
        if (mkdir(tdir, 0755) < 0 || mkdir(ldir, 0755) < 0)
            sysbail("can't create %s or %s", tdir, ldir);
        snprintf(tpath, sizeof(tpath), "%s/history", tdir);
        snprintf(lpath, sizeof(lpath), "%s/history", ldir);
        snprintf(tfile, sizeof(tfile), "%s.sqlite", tpath);
        snprintf(lfile, sizeof(lfile), "%s.sqlite", lpath);
        probe_scratch(tfile, tscratch, sizeof(tscratch));
        probe_scratch(lfile, lscratch, sizeof(lscratch));
        snprintf(tshm, sizeof(tshm), "%s-shm", tscratch);
        snprintf(lshm, sizeof(lshm), "%s-shm", lscratch);

        if (!db_path_fits(tfile, 0))
            skip_block(39, 3, "the working directory is too long");
        else {
            ph = HISopen(tpath, "hissqlite", HIS_CREAT | HIS_RDWR);
            if (ph == NULL)
                bail("can't create %s", tpath);
            HISclose(ph);
            if (sqlite3_open(tfile, &db) != SQLITE_OK
                || sqlite3_exec(db, "pragma journal_mode = delete;", NULL,
                                NULL, NULL)
                       != SQLITE_OK)
                bail("can't switch %s to a rollback journal", tfile);
            sqlite3_close(db);
            db = NULL;
            if (symlink("../target/history.sqlite", lfile) < 0)
                sysbail("can't link %s to %s", lfile, tfile);

            /* Older SQLite versions do not resolve links. */
            if (sqlite3_open_v2(lfile, &db, SQLITE_OPEN_READONLY, NULL)
                == SQLITE_OK) {
                name = sqlite3_db_filename(db, "main");
                resolves = name != NULL && strstr(name, "/target/") != NULL;
            }
            sqlite3_close(db);

            if (!resolves)
                skip_block(39, 3, "SQLite does not resolve symbolic links");
            else {
                if (mkdir(tshm, 0755) < 0)
                    sysbail("can't create %s", tshm);
                ph = HISopen(lpath, "hissqlite", HIS_RDWR);
                refused = ph == NULL;
                ok(39, refused);
                if (ph != NULL)
                    HISclose(ph);
                rmdir(tshm);
                if (mkdir(lshm, 0755) < 0)
                    sysbail("can't create %s", lshm);
                ph = HISopen(lpath, "hissqlite", HIS_RDWR);
                ok(40, refused && ph != NULL);
                if (ph != NULL)
                    HISclose(ph);
                rmdir(lshm);
                ok(41, refused && stat(tscratch, &st) < 0);
            }
        }
    }

    /* A leftover scratch database of this process that cannot be removed,
       here a directory in its place, must refuse the open rather than run
       the probe on it; once it is gone, the open works. */
    {
        char ppath[160], dbfile[176], leftover[224];
        struct history *ph;

        snprintf(ppath, sizeof(ppath), "%s/leftover", tmpdir);
        snprintf(dbfile, sizeof(dbfile), "%s.sqlite", ppath);
        probe_scratch(dbfile, leftover, sizeof(leftover));
        if (!db_path_fits(dbfile, 0))
            skip_block(42, 2, "the working directory is too long");
        else {
            if (mkdir(leftover, 0755) < 0)
                sysbail("can't create %s", leftover);
            ph = HISopen(ppath, "hissqlite", HIS_CREAT | HIS_RDWR);
            ok(42, ph == NULL);
            if (ph != NULL)
                HISclose(ph);
            if (rmdir(leftover) < 0)
                sysbail("can't remove %s", leftover);
            ph = HISopen(ppath, "hissqlite", HIS_RDWR);
            ok(43, ph != NULL);
            if (ph != NULL)
                HISclose(ph);
        }
    }

    /* Test the longest usable database path and the first path where the
       long probe's journal exceeds the tighter path limit by one byte.
       Both must use the short scratch name. */
    {
        size_t limit = db_path_limit();

        check_long_path(tmpdir, "long1", limit, 44, "history");
        check_long_path(tmpdir, "long2", limit + 1 - probe_suffix_length(), 47,
                        "history");
    }

    /* A database file name that leaves no room for "-probe-<pid>" within
       the limit for a file name, as a long makehistory -f name can: its
       journal name is exactly at that limit, so the probe must use its
       short name.  The test runs only where the probe's long name, the
       database file name followed by "-probe-<pid>", would fit with
       "-journal" within both path limits, so that the limit for a file
       name alone decides. */
    {
        char npath[1024], dbfile[1040];
        size_t max, n, end;

        snprintf(npath, sizeof(npath), "%s/name", tmpdir);
        if (mkdir(npath, 0755) < 0)
            sysbail("can't create %s", npath);
        strlcat(npath, "/x", sizeof(npath));
        max = name_max(npath);
        npath[strlen(npath) - 1] = '\0';
        n = (max > 300) ? 0 : max - strlen(".sqlite") - strlen("-journal");
        if (n < 16 || strlen(npath) + n + 1 >= sizeof(npath))
            skip_block(50, 3, "no usable limit for a file name");
        else {
            end = strlen(npath);
            memset(npath + end, 'h', n);
            npath[end + n] = '\0';
            snprintf(dbfile, sizeof(dbfile), "%s.sqlite", npath);
            if (!db_path_fits(dbfile, probe_suffix_length()))
                skip_block(50, 3, "the working directory is too long");
            else
                check_short_name(npath, 50);
        }
    }

    /* A one-letter history name at the limit for path names: the short
       name, no longer than that database name, must fit there too, which
       needs the process ID in hexadecimal once it has seven decimal
       digits. */
    check_long_path(tmpdir, "long3", db_path_limit(), 53, "h");

    /* A database file name for which "-probe-<pid>" fits within the limit
       for a file name but its journal name does not, by one byte: the probe
       must use its short name.  As above, the test runs only where the
       probe's long name would fit with "-journal" within both path limits. */
    {
        char npath[1024], dbfile[1040];
        size_t max, n, end, room;

        snprintf(npath, sizeof(npath), "%s/name2", tmpdir);
        if (mkdir(npath, 0755) < 0)
            sysbail("can't create %s", npath);
        strlcat(npath, "/x", sizeof(npath));
        max = name_max(npath);
        npath[strlen(npath) - 1] = '\0';
        room = strlen(".sqlite") + probe_suffix_length() + strlen("-journal");
        n = (max > 300 || max < room + 16) ? 0 : max + 1 - room;
        if (n == 0 || strlen(npath) + n + 1 >= sizeof(npath))
            skip_block(56, 3, "no usable limit for a file name");
        else {
            end = strlen(npath);
            memset(npath + end, 'j', n);
            npath[end + n] = '\0';
            snprintf(dbfile, sizeof(dbfile), "%s.sqlite", npath);
            if (!db_path_fits(dbfile, probe_suffix_length()))
                skip_block(56, 3, "the working directory is too long");
            else
                check_short_name(npath, 56);
        }
    }

    /* Writer opens must reject SQLite's fallback to a read-only connection
       and work once write permission is restored.  Readers must still open
       the protected database. */
    {
        char rpath[160], dbfile[176];
        struct history *ph;
        int fd;

        snprintf(rpath, sizeof(rpath), "%s/readonly", tmpdir);
        snprintf(dbfile, sizeof(dbfile), "%s.sqlite", rpath);
        ph = HISopen(rpath, "hissqlite", HIS_CREAT | HIS_RDWR);
        if (!write_and_reopen(ph, rpath, "<readonly@test>"))
            bail("can't populate %s", rpath);
        if (chmod(dbfile, 0444) < 0)
            sysbail("can't protect %s", dbfile);

        fd = open(dbfile, O_RDWR);
        if (fd >= 0) {
            close(fd);
            skip_block(59, 2, "file permissions do not prevent writing");
        } else {
            if (errno != EACCES && errno != EPERM)
                sysbail("can't check write access to %s", dbfile);
            ph = HISopen(rpath, "hissqlite", HIS_RDWR);
            ok(59, ph == NULL);
            if (ph != NULL)
                HISclose(ph);
            ph = HISopen(rpath, "hissqlite", HIS_CREAT | HIS_RDWR);
            ok(60, ph == NULL);
            if (ph != NULL)
                HISclose(ph);
        }
        if (chmod(dbfile, 0644) < 0)
            sysbail("can't restore write access to %s", dbfile);
        ph = HISopen(rpath, "hissqlite", HIS_RDWR);
        ok(61, write_and_reopen(ph, rpath, "<writable@test>"));
        if (chmod(dbfile, 0444) < 0)
            sysbail("can't protect %s", dbfile);
        ph = HISopen(rpath, "hissqlite", HIS_RDONLY);
        ok(62, ph != NULL && HIScheck(ph, "<readonly@test>"));
        ok(63, ph != NULL && HIScheck(ph, "<writable@test>"));
        if (ph != NULL)
            HISclose(ph);
    }

    check_wal_file(tmpdir, "wal", 64);
    check_wal_file(tmpdir, "shm", 66);

    /* The bulk-write fixture spans several expiry pages.  On failure,
       only the first page's change should be visible after reopening. */
    {
        char path[160];
        struct expire_pages pages = {false, 0};

        snprintf(path, sizeof(path), "%s/batch", tmpdir);
        h = HISopen(path, "hissqlite", HIS_RDWR);
        if (h == NULL)
            bail("cannot reopen bulk history for expiration");
        ok(68, !HISexpirechecked(h, NULL, NULL, true, &pages, BASE + 1,
                                 drop_first, reject_second_page));
        ok(69, HISerror(h) != NULL
                   && strcmp(HISerror(h), "history expiry output check failed")
                          == 0);
        ok(70, HISclose(h) && pages.checked == 2);
        h = HISopen(path, "hissqlite", HIS_RDONLY);
        wc.total = wc.with_token = 0;
        ok(71, h != NULL && HISwalk(h, NULL, &wc, walk_cb)
                   && wc.total == BULK_BATCH + 8
                   && wc.with_token == wc.total - 1);
        if (h != NULL)
            HISclose(h);
    }

    {
        char cmd[160];
        snprintf(cmd, sizeof(cmd), "/bin/rm -rf %s", tmpdir);
        if (system(cmd) < 0)
            sysdiag("can't clean up %s", tmpdir);
    }
    return 0;
}

#endif /* HAVE_SQLITE3 */
