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

/* Create a temporary buffer with room for the given number of articles. */
static void
open_buffer(CYCBUFF *buffer, size_t articles)
{
    FILE *file = tmpfile();

    buffer->len = CNFS_HDR_PAGESIZE + (articles + 1) * CNFS_DFL_BLOCKSIZE;
    if (file == NULL || ftruncate(fileno(file), buffer->len) < 0
        || (buffer->fd = dup(fileno(file))) < 0)
        sysbail("cannot create temporary CNFS buffer");
    fclose(file);
    if (!CNFSinit_disks(buffer))
        bail("cannot initialize temporary CNFS buffer");
}

/* The writer and another process share the mapping but keep separate
   copies of the header fields. */
static void
check_publish(void)
{
    CYCBUFF writer = {.name = "TEST"};
    CYCBUFF *member = &writer;
    CYCBUFF other;
    METACYCBUFF meta = {.count = 1, .members = &member};
    CNFSEXPIRERULES rule = {.dest = &meta};
    char data[] = "article";
    struct iovec iov = {.iov_base = data, .iov_len = sizeof(data) - 1};
    ARTHANDLE article = {.iov = &iov, .iovcnt = 1, .len = iov.iov_len};

    open_buffer(&writer, 2);
    metaexprulestab = &rule;
    other = writer;
    CNFSReadFreeAndCycle(&other);
    is_int(1, other.cyclenum, "a new buffer's header records its first cycle");
    if (cnfs_store(article, 0).type != TOKEN_CNFS)
        bail("cannot store CNFS article");
    ok(writer.needflush, "a single store leaves the header flush pending");
    CNFSReadFreeAndCycle(&other);
    is_int(writer.free, other.free,
           "another process sees the free pointer after a store");
    CNFSshutdowncycbuff(&writer);
    metaexprulestab = NULL;
}

/* A process that cancels articles shares the mapping with the writer but
   keeps its own copy of the header.  Six one-block articles fill the
   buffer. */
static void
check_cancel(void)
{
    CYCBUFF writer = {.name = "TEST"};
    CYCBUFF *member = &writer;
    CYCBUFF other;
    METACYCBUFF meta = {.count = 1, .members = &member};
    CNFSEXPIRERULES rule = {.dest = &meta};
    char data[] = "article";
    struct iovec iov = {.iov_base = data, .iov_len = sizeof(data) - 1};
    ARTHANDLE article = {.iov = &iov, .iovcnt = 1, .len = iov.iov_len};
    CYCBUFF *renamed_member = &other;
    CYCBUFF seen;
    char renamed_name[] = "RENAMED";
    METACYCBUFF renamed = {.name = renamed_name,
                           .count = 1,
                           .members = &renamed_member,
                           .metamode = SEQUENTIAL};
    CYCBUFFEXTERN *header;
    TOKEN old[6], current;
    off_t next;
    size_t i;

    open_buffer(&writer, ARRAY_SIZE(old));
    metaexprulestab = &rule;
    other = writer;
    cycbufftab = &other;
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

    /* The next two stores reuse blocks before the next header flush. */
    if (cnfs_store(article, 0).type != TOKEN_CNFS
        || cnfs_store(article, 0).type != TOKEN_CNFS)
        bail("cannot store replacement articles");
    ok(writer.needflush, "the writer has not flushed its header");
    SMseterror(SMERR_NOERROR, NULL);
    ok(!cnfs_cancel(old[2]), "do not cancel an article in a reused block");
    is_int(SMERR_NOENT, SMerrno, "report the overwritten article as missing");
    ok(CNFSUsedBlock(&writer, writer.free - writer.blksz, false, false),
       "the replacement article keeps its start bit");

    /* innd writes its next article at the free pointer, possibly between
       another process's check and its clearing of the start bit. */
    SMseterror(SMERR_NOERROR, NULL);
    ok(!cnfs_cancel(old[3]), "leave the article at the free pointer to innd");
    is_int(SMERR_NOENT, SMerrno, "report the next block to reuse as missing");
    ok(CNFSUsedBlock(&writer, writer.free, false, false),
       "the article at the free pointer keeps its start bit");

    /* An article beyond the free pointer can be cancelled. */
    ok(cnfs_cancel(old[4]), "cancel an article from the previous cycle");
    ok(!CNFSUsedBlock(&writer, writer.free + writer.blksz, false, false),
       "the previous-cycle article's start bit is clear");
    if (cnfs_store(article, 0).type != TOKEN_CNFS
        || cnfs_store(article, 0).type != TOKEN_CNFS)
        bail("cannot store CNFS articles");
    ok(CNFSUsedBlock(&writer, writer.free - writer.blksz, false, false),
       "the next stores mark their articles in those blocks");

    /* A process starting with a different metacycbuff name corrects the
       buffer's metadata.  It read the header before the rollover, but its
       older free pointer and cycle must not replace the writer's. */
    other.cyclenum = 1;
    other.free = other.minartoffset;
    if (!CNFS_setcurrent(&renamed))
        bail("cannot correct CNFS metadata");
    header = writer.bitfield;
    ok(strncmp(header->metaname, renamed_name, CNFSNASIZ) == 0,
       "another process can update the buffer metadata");
    seen = writer;
    CNFSReadFreeAndCycle(&seen);
    is_int(writer.free, seen.free, "a metadata update keeps the free pointer");
    is_int(2, seen.cyclenum, "a metadata update keeps the cycle");
    ok(!cnfs_cancel(old[4]),
       "a metadata update does not expose a reused block");
    ok(CNFSUsedBlock(&writer, writer.free - writer.blksz, false, false),
       "the replacement keeps its start bit after a metadata update");

    /* The writer keeps its own position, even if another program writes an
       older free pointer into the mapping.  It can also cancel the article
       at its free pointer, since it has not stored there yet. */
    if (!CNFSflushhead(&writer))
        bail("cannot flush temporary CNFS buffer");
    memcpy(header->freea, CNFSofft2hex(writer.free - writer.blksz, true),
           CNFSLASIZ);
    cycbufftab = &writer;
    next = writer.free;
    ok(cnfs_cancel(old[5]),
       "the writer cancels the article at its free pointer");
    is_int(next, writer.free, "the writer does not reread an older header");

    CNFSshutdowncycbuff(&writer);
    cycbufftab = NULL;
    metaexprulestab = NULL;
}

/* An existing header with a zero free pointer must retain the initial
   normalization when cancellation rereads it before the first store. */
static void
check_zero_free(void)
{
    CYCBUFF writer = {.name = "ZERO"};
    CYCBUFF reopened = {.name = "ZERO"};
    CYCBUFF *member = &reopened;
    METACYCBUFF meta = {.count = 1, .members = &member};
    CNFSEXPIRERULES rule = {.dest = &meta};
    char data[] = "article";
    struct iovec iov = {.iov_base = data, .iov_len = sizeof(data) - 1};
    ARTHANDLE article = {.iov = &iov, .iovcnt = 1, .len = iov.iov_len};
    CYCBUFFEXTERN *header, ondisk;
    TOKEN token;
    uint32_t block, cycle;
    char name[CNFSMAXCYCBUFFNAME + 1];

    open_buffer(&writer, 2);
    header = writer.bitfield;
    memcpy(header->freea, CNFSofft2hex(0, true), CNFSLASIZ);
    reopened.len = writer.len;
    if ((reopened.fd = dup(writer.fd)) < 0)
        sysbail("cannot reopen zero-pointer buffer");
    CNFSshutdowncycbuff(&writer);
    if (!CNFSinit_disks(&reopened))
        bail("cannot initialize zero-pointer buffer");
    cycbufftab = &reopened;
    metaexprulestab = &rule;
    is_int(reopened.minartoffset, reopened.free,
           "opening a zero-pointer header normalizes the offset");
    token = CNFSMakeToken(reopened.name, reopened.minartoffset, reopened.blksz,
                          reopened.cyclenum, 0);
    ok(!cnfs_cancel(token), "an empty buffer refuses cancellation");
    is_int(SMERR_NOENT, SMerrno, "the refused cancel reports no article");
    is_int(reopened.minartoffset, reopened.free,
           "a refused cancel preserves the normalized offset");
    token = cnfs_store(article, 0);
    if (token.type != TOKEN_CNFS
        || !CNFSBreakToken(token, name, &block, &cycle))
        bail("cannot store an article in the zero-pointer buffer");
    is_int(reopened.minartoffset, (off_t) block * reopened.blksz,
           "the next article starts after the header");
    /* Check before shutdown, whose header flush could hide the damage. */
    if (pread(reopened.fd, &ondisk, sizeof(ondisk), 0)
        != (ssize_t) sizeof(ondisk))
        sysbail("cannot read the stored CNFS header");
    ok(strncmp(ondisk.magic, CNFS_MAGICV4, strlen(CNFS_MAGICV4)) == 0,
       "the next store preserves the header magic");
    CNFSshutdowncycbuff(&reopened);
    cycbufftab = NULL;
    metaexprulestab = NULL;
}

/* A restarted writer maps the buffer again.  It must resume after the last
   article stored, and if its first store rolls the buffer over, other
   processes must see the new cycle. */
static void
check_restart(void)
{
    CYCBUFF writer = {.name = "TEST"};
    CYCBUFF restarted = {.name = "TEST"};
    CYCBUFF *member = &writer;
    CYCBUFF other;
    METACYCBUFF meta = {.count = 1, .members = &member};
    CNFSEXPIRERULES rule = {.dest = &meta};
    char data[] = "article";
    struct iovec iov = {.iov_base = data, .iov_len = sizeof(data) - 1};
    ARTHANDLE article = {.iov = &iov, .iovcnt = 1, .len = iov.iov_len};
    size_t i;

    open_buffer(&writer, 2);
    metaexprulestab = &rule;
    for (i = 0; i < 2; i++)
        if (cnfs_store(article, 0).type != TOKEN_CNFS)
            bail("cannot store CNFS article");

    /* The writer stops without flushing its header, as if it were killed. */
    restarted.len = writer.len;
    if ((restarted.fd = dup(writer.fd)) < 0)
        sysbail("cannot reopen temporary CNFS buffer");
    if (!CNFSinit_disks(&restarted))
        bail("cannot map temporary CNFS buffer again");
    is_int(writer.free, restarted.free,
           "a restarted writer resumes after its last article");
    writer.needflush = false;
    member = &restarted;
    if (cnfs_store(article, 0).type != TOKEN_CNFS)
        bail("cannot store CNFS article");
    is_int(2, restarted.cyclenum, "the restarted writer has rolled over");
    other = writer;
    CNFSReadFreeAndCycle(&other);
    is_int(2, other.cyclenum, "another process sees the new cycle");
    is_int(restarted.free, other.free,
           "another process sees the free pointer after the rollover");
    CNFSshutdowncycbuff(&restarted);
    CNFSshutdowncycbuff(&writer);
    metaexprulestab = NULL;
}

/* A sequential metacycbuff moves to its next buffer when the current one
   fills.  The writer must then publish that buffer's position, even at a
   periodic header flush. */
static void
check_sequential(void)
{
    CYCBUFF first = {.name = "ONE"};
    CYCBUFF second = {.name = "TWO"};
    CYCBUFF *members[] = {&first, &second};
    CYCBUFF other;
    char name[] = "SEQ";
    METACYCBUFF meta = {
        .name = name, .count = 2, .members = members, .metamode = SEQUENTIAL};
    CNFSEXPIRERULES rule = {.dest = &meta};
    char data[] = "article";
    struct iovec iov = {.iov_base = data, .iov_len = sizeof(data) - 1};
    ARTHANDLE article = {.iov = &iov, .iovcnt = 1, .len = iov.iov_len};
    size_t i;

    open_buffer(&first, 2);
    open_buffer(&second, 2);
    other = second;
    metaexprulestab = &rule;
    metabuff_update = 3;
    for (i = 0; i < 3; i++)
        if (cnfs_store(article, 0).type != TOKEN_CNFS)
            bail("cannot store CNFS article");
    is_int(1, meta.memb_next, "the metacycbuff has moved to its next buffer");
    CNFSReadFreeAndCycle(&other);
    is_int(second.free, other.free,
           "a periodic flush publishes the next buffer's free pointer");
    if (cnfs_store(article, 0).type != TOKEN_CNFS)
        bail("cannot store CNFS article");
    CNFSReadFreeAndCycle(&other);
    is_int(second.free, other.free,
           "the next store publishes that buffer's free pointer");
    metabuff_update = METACYCBUFF_UPDATE;
    CNFSshutdowncycbuff(&second);
    CNFSshutdowncycbuff(&first);
    metaexprulestab = NULL;
}

int
main(void)
{
    struct innconf config = {0};
    CYCBUFF buffer = {0};
    CYCBUFFEXTERN header = {0};
    /* Blocks 40 and 48 need two bitmap words on systems with 32-bit longs. */
    ULONG map[CNFS_BEFOREBITF / sizeof(ULONG) + 2];

    plan(64);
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
    ok(cnfs_cancel(
           CNFSMakeToken(buffer.name, 0x6000, buffer.blksz, 0xffffff, 0)),
       "cancel a previous-cycle article after a CNFSv4 wrap");
    ok(!CNFSUsedBlock(&buffer, 0x6000, false, false),
       "the CNFSv4 article's start bit is clear");

    buffer.magicver = 3;
    buffer.blksz = 512;
    buffer.cyclenum = UINT32_MAX;
    ok(CNFSArtMayBeHere(&buffer, buffer.minartoffset, 2),
       "a lookup refreshes after a 32-bit cycle wrap");
    ok(CNFSArtMayBeHere(&buffer, 0x5000, UINT32_MAX),
       "the previous CNFSv3 cycle is still readable at the free pointer");
    ok(!CNFSArtMayBeHere(&buffer, buffer.minartoffset, UINT32_MAX),
       "an overwritten CNFSv3 article is gone");
    ok(cnfs_cancel(
           CNFSMakeToken(buffer.name, 0x6000, buffer.blksz, UINT32_MAX, 0)),
       "cancel a previous-cycle article after a CNFSv3 wrap");
    ok(!CNFSUsedBlock(&buffer, 0x6000, false, false),
       "the CNFSv3 article's start bit is clear");

    check_publish();
    check_cancel();
    check_restart();
    check_sequential();
    check_zero_free();
    innconf = NULL;
    return 0;
}
