/* Exercise CNFS header refreshes on a timer and on buffer rollover. */

#include "portable/system.h"
#include "portable/clock.h"

#define LIBTEST_NEW_FORMAT 1
#include "tap/basic.h"

static struct timeval elapsed;
static time_t wall = 10000;

#define inn_deadline_now_r(state) ((void) (state), elapsed)
#undef time
#define time(arg) wall
#include "../../storage/cnfs/cnfs.c"
#undef time
#undef inn_deadline_now_r

/* Ask for a different cycle so the lookup stops before reading the bitmap. */
static void
lookup(CYCBUFF *buffer, uint32_t cycle)
{
    (void) CNFSArtMayBeHere(buffer, 0, cycle);
}

/* A bad article size must leave the writer's next offset alone. */
static void
check_bad_size(CYCBUFF *buffer)
{
    CNFSARTHEADER article = {0};
    TOKEN token;
    FILE *file = tmpfile();
    off_t offset = buffer->minartoffset;
    off_t next = buffer->free;

    if (file == NULL)
        sysbail("cannot create temporary CNFS buffer");
    buffer->fd = fileno(file);
    article.size = htonl((uint32_t) buffer->len);
    if (pwrite(buffer->fd, &article, sizeof(article), offset)
        != (ssize_t) sizeof(article))
        sysbail("cannot write CNFS article header");
    token = CNFSMakeToken(buffer->name, offset, buffer->blksz,
                          buffer->cyclenum, 0);
    message_handlers_warn(0);
    ok(cnfs_retrieve(token, RETR_HEAD) == NULL,
       "reject an invalid article size");
    message_handlers_warn(1, message_log_stderr);
    is_string("CNFSARTHEADER size overflow", SMerrorstr,
              "report a size error");
    is_int(next, buffer->free, "a size error preserves the unflushed offset");
    fclose(file);
    buffer->fd = -1;
}

/* One writer and one cancelling process share the mapping but have
   separate cached positions.  Four one-block articles fill the buffer. */
static void
check_cancel(void)
{
    CYCBUFF writer = {.name = "TEST"};
    CYCBUFF *member = &writer;
    CYCBUFF reader;
    METACYCBUFF meta = {.count = 1, .members = &member};
    CNFSEXPIRERULES rule = {.dest = &meta};
    FILE *file = tmpfile();
    char data[] = "article";
    struct iovec iov = {.iov_base = data, .iov_len = sizeof(data) - 1};
    ARTHANDLE article = {.iov = &iov, .iovcnt = 1, .len = iov.iov_len};
    bool primary = true;
    TOKEN old[4], current;
    size_t i;

    writer.len =
        CNFS_HDR_PAGESIZE + (ARRAY_SIZE(old) + 1) * CNFS_DFL_BLOCKSIZE;
    if (file == NULL || ftruncate(fileno(file), writer.len) < 0
        || (writer.fd = dup(fileno(file))) < 0)
        sysbail("cannot create temporary CNFS buffer");
    fclose(file);
    if (!CNFSinit_disks(&writer))
        bail("cannot initialize temporary CNFS buffer");
    metaexprulestab = &rule;
    reader = writer;
    cycbufftab = &reader;
    for (i = 0; i < ARRAY_SIZE(old); i++) {
        old[i] = cnfs_store(article, 0);
        if (old[i].type != TOKEN_CNFS)
            bail("cannot store CNFS article");
    }
    current = cnfs_store(article, 0);
    is_int(2, writer.cyclenum, "the writer has rolled over");
    ok(cnfs_cancel(current), "cancel an article from a newer cycle");
    ok(!CNFSUsedBlock(&writer, writer.minartoffset, false, false),
       "the new article's start bit is clear");

    /* The next two stores reuse blocks in the same cycle, before the
       next periodic header flush. */
    if (cnfs_store(article, 0).type != TOKEN_CNFS
        || cnfs_store(article, 0).type != TOKEN_CNFS)
        bail("cannot store replacement articles");
    ok(writer.needflush, "the writer still has a pending header flush");
    errno = ENOENT;
    ok(!cnfs_cancel(old[2]), "reject a cancel for a reused block");
    is_int(SMERR_UNDEFINED, SMerrno,
           "do not report an uncertain cancel as missing");
    is_string("cannot safely cancel an article from the previous CNFS cycle",
              SMerrorstr, "do not report a previous-cycle cancel as removed");
    ok(CNFSUsedBlock(&writer, writer.free - writer.blksz, false, false),
       "the replacement article keeps its start bit");
    ok(!cnfs_cancel(old[3]),
       "a separate process defers a previous-cycle cancel");
    ok(CNFSUsedBlock(&writer, writer.free, false, false),
       "the article at the free pointer remains readable");

    /* A flush does not make innd's position stale.  It can still cancel
       an old article while its cached header is clean. */
    if (!CNFSflushhead(&writer))
        bail("cannot flush temporary CNFS buffer");
    ok(!writer.needflush, "the writer has flushed its position");
    cycbufftab = &writer;
    if (!SMsetup(SM_PRIMARY_WRITER, &primary))
        bail("cannot identify the CNFS writer");
    ok(cnfs_cancel(old[3]),
       "the writer can cancel an old article after flushing");
    ok(!CNFSUsedBlock(&writer, writer.free, false, false),
       "the previous article's start bit is clear");
    primary = false;
    if (!SMsetup(SM_PRIMARY_WRITER, &primary))
        bail("cannot clear the CNFS writer flag");

    /* The overwritten block is known to be gone and must not hold up
       a removal list. */
    cycbufftab = &reader;
    ok(!cnfs_cancel(old[2]), "an overwritten old token is absent");
    is_int(SMERR_NOENT, SMerrno, "report an overwritten old token as missing");
    ok(CNFSUsedBlock(&writer, writer.free - writer.blksz, false, false),
       "the replacement article remains readable");

    CNFSshutdowncycbuff(&writer);
    cycbufftab = NULL;
    metaexprulestab = NULL;
}

int
main(void)
{
    struct innconf config = {0};
    CYCBUFF buffer = {0};
    CYCBUFFEXTERN header = {0};
    /* Block 40 needs two bitmap words on systems with 32-bit longs. */
    ULONG map[CNFS_BEFOREBITF / sizeof(ULONG) + 2];

    plan(44);
    innconf = &config;
    SMpreopen = true;
    SMopenmode = false;
    cycbufftab = &buffer;
    buffer.magicver = 4;
    buffer.cyclenum = 2;
    buffer.free = 0x80;
    buffer.bitfield = &header;
    refresh_interval = 30;
    strcpy(header.freea, "100");
    strcpy(header.updateda, "1");
    strcpy(header.cyclenuma, "2");
    lookup(&buffer, 1);
    is_int(0x100, buffer.free, "initial lookup refreshes at elapsed zero");

    strcpy(header.cyclenuma, "3");
    wall += 3600;
    elapsed.tv_sec = 30;
    lookup(&buffer, 1);
    is_int(2, buffer.cyclenum, "a forward step does not expire the interval");
    strcpy(header.cyclenuma, "4");
    wall -= 7200;
    elapsed.tv_sec++;
    lookup(&buffer, 1);
    is_int(4, buffer.cyclenum, "a backward step does not delay the refresh");

    strcpy(header.cyclenuma, "6");
    lookup(&buffer, 5);
    is_int(6, buffer.cyclenum,
           "possible rollover still refreshes immediately");
    strcpy(header.cyclenuma, "7");
    elapsed.tv_sec += 31;
    lookup(&buffer, 1);
    is_int(7, buffer.cyclenum, "periodic refresh continues");

    /* Detach the stack buffer before shutdown frees the buffer list.
       Reopen within the same refresh interval, without a rollover. */
    cycbufftab = NULL;
    cnfs_shutdown();
    cycbufftab = &buffer;
    strcpy(header.cyclenuma, "9");
    lookup(&buffer, 1);
    is_int(9, buffer.cyclenum, "first lookup after shutdown refreshes");

    /* expireover opens buffers read/write.  Simulate innd rolling the
       buffer over and storing an article in the first data block. */
    SMopenmode = true;
    buffer.blksz = CNFS_DFL_BLOCKSIZE;
    buffer.minartoffset = CNFS_HDR_PAGESIZE;
    buffer.len = 1024 * 1024;
    buffer.bitfield = map;
    strlcpy(header.cyclenuma, "a", sizeof(header.cyclenuma));
    strlcpy(header.freea, "5000", sizeof(header.freea));
    memset(map, 0xff, sizeof(map));
    memcpy(map, &header, sizeof(header));
    ok(CNFSArtMayBeHere(&buffer, buffer.minartoffset, 10),
       "a read/write lookup finds an article after rollover");
    is_int(10, buffer.cyclenum, "the cached cycle advances");
    is_int(0x5000, buffer.free, "the free pointer is refreshed");

    /* There may be no overview entries from the intervening cycle. */
    buffer.cyclenum = 10;
    strlcpy(header.cyclenuma, "c", sizeof(header.cyclenuma));
    memcpy(map, &header, sizeof(header));
    lookup(&buffer, 8);
    is_int(10, buffer.cyclenum, "an older token does not force a refresh");
    ok(CNFSArtMayBeHere(&buffer, buffer.minartoffset, 12),
       "a read/write lookup finds an article two cycles ahead");
    SMopenmode = false;
    buffer.cyclenum = 10;
    ok(CNFSArtMayBeHere(&buffer, buffer.minartoffset, 12),
       "a reader also catches up before its next periodic refresh");

    /* A writer may have advanced beyond the last header it flushed. */
    SMopenmode = true;
    buffer.needflush = true;
    buffer.free = 0x6000;
    lookup(&buffer, 14);
    is_int(0x6000, buffer.free,
           "a lookup preserves an unflushed free pointer");
    check_bad_size(&buffer);
    ok(!cnfs_cancel(CNFSMakeToken(buffer.name, 0x5000, buffer.blksz, 11, 0)),
       "a writer rejects a cancel below its unflushed free pointer");
    is_int(0x6000, buffer.free, "a cancel preserves the unflushed offset");
    buffer.needflush = false;

    /* Both formats wrap to cycle 2.  The first block has been reused,
       but an article at the free pointer still belongs to the last cycle. */
    strlcpy(header.cyclenuma, "2", sizeof(header.cyclenuma));
    memcpy(map, &header, sizeof(header));
    buffer.cyclenum = 0xffffff;
    ok(CNFSArtMayBeHere(&buffer, buffer.minartoffset, 2),
       "a lookup refreshes after a 24-bit cycle wrap");
    ok(CNFSArtMayBeHere(&buffer, 0x5000, 0xffffff),
       "the previous CNFSv4 cycle is still readable at the free pointer");
    ok(!CNFSArtMayBeHere(&buffer, buffer.minartoffset, 0xffffff),
       "an overwritten CNFSv4 article is gone");
    ok(!cnfs_cancel(
           CNFSMakeToken(buffer.name, 0x5000, buffer.blksz, 0xffffff, 0)),
       "defer a previous-cycle cancel after a CNFSv4 wrap");
    is_string("cannot safely cancel an article from the previous CNFS cycle",
              SMerrorstr, "a CNFSv4 wrap is not reported as removed");

    buffer.magicver = 3;
    buffer.blksz = 512;
    buffer.cyclenum = UINT32_MAX;
    ok(CNFSArtMayBeHere(&buffer, buffer.minartoffset, 2),
       "a lookup refreshes after a 32-bit cycle wrap");
    ok(CNFSArtMayBeHere(&buffer, 0x5000, UINT32_MAX),
       "the previous CNFSv3 cycle is still readable at the free pointer");
    ok(!CNFSArtMayBeHere(&buffer, buffer.minartoffset, UINT32_MAX),
       "an overwritten CNFSv3 article is gone");
    ok(!cnfs_cancel(
           CNFSMakeToken(buffer.name, 0x5000, buffer.blksz, UINT32_MAX, 0)),
       "defer a previous-cycle cancel after a CNFSv3 wrap");
    is_string("cannot safely cancel an article from the previous CNFS cycle",
              SMerrorstr, "a CNFSv3 wrap is not reported as removed");

    check_cancel();
    innconf = NULL;
    return 0;
}
