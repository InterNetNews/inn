/* Tests for reading and preparing articles in innfeed. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"
#include "portable/mmap.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/wait.h>

#include "inn/libinn.h"
#include "inn/storage.h"
#include "tap/basic.h"

#include "../../innfeed/article.h"
#include "../../innfeed/buffer.h"
#include "../../innfeed/endpoint.h"
#include "../../innfeed/innfeed.h"

bool useMMap;
int SMerrno;
char *SMerrorstr;

static ARTHANDLE stored_article = ARTHANDLE_INITIALIZER;
static ARTHANDLE guarded_article = ARTHANDLE_INITIALIZER;
static void *guarded_mapping;
static size_t guarded_mapping_size;

/* Stubs for innfeed helpers not needed by these tests. */
void
d_printf(unsigned int level UNUSED, const char *format UNUSED, ...)
{
}

const char *
boolToString(bool value)
{
    return value ? "true" : "false";
}

void
addPointerFreedOnExit(char *pointer UNUSED)
{
}

TimeoutId
prepareSleep(EndpTCB function UNUSED, int seconds UNUSED, void *data UNUSED)
{
    return 1;
}

bool
IsToken(const char *text)
{
    return strcmp(text, "guarded-token") == 0
           || strcmp(text, "stored-token") == 0;
}

TOKEN
TextToToken(const char *text UNUSED)
{
    TOKEN token;

    memset(&token, 0, sizeof(token));
    return token;
}

ARTHANDLE *
SMretrieve(const TOKEN token UNUSED, const RETRTYPE amount UNUSED)
{
    long page_size;
    int fd;

    if (stored_article.data != NULL)
        return &stored_article;
    page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0)
        return NULL;
    guarded_mapping_size = (size_t) page_size * 2;
    fd = open("/dev/zero", O_RDWR);
    if (fd < 0)
        return NULL;
    guarded_mapping = mmap(NULL, guarded_mapping_size, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE, fd, 0);
    close(fd);
    if (guarded_mapping == MAP_FAILED) {
        guarded_mapping = NULL;
        return NULL;
    }
    if (mprotect((char *) guarded_mapping + page_size, (size_t) page_size,
                 PROT_NONE)
        < 0) {
        munmap(guarded_mapping, guarded_mapping_size);
        guarded_mapping = NULL;
        return NULL;
    }
    memset(guarded_mapping, 'a', (size_t) page_size);
    guarded_article.data = guarded_mapping;
    guarded_article.len = (size_t) page_size;
    return &guarded_article;
}

void
SMfreearticle(ARTHANDLE *article UNUSED)
{
    if (guarded_mapping != NULL) {
        munmap(guarded_mapping, guarded_mapping_size);
        guarded_mapping = NULL;
    }
}

static void
write_article(char *path, const char *data, size_t length)
{
    int fd;
    size_t offset = 0;

    fd = mkstemp(path);
    if (fd < 0)
        sysbail("cannot create article file");
    while (offset < length) {
        ssize_t status = write(fd, data + offset, length - offset);

        if (status < 0 && errno == EINTR)
            continue;
        if (status <= 0)
            sysbail("cannot write article file");
        offset += (size_t) status;
    }
    if (close(fd) < 0)
        sysbail("cannot close article file");
}

static void
read_buffer_report(char *output, size_t size)
{
    FILE *stream;
    size_t length;

    stream = tmpfile();
    if (stream == NULL)
        sysbail("cannot create buffer report");
    gPrintBufferInfo(stream, 0);
    if (fflush(stream) == EOF || fseek(stream, 0, SEEK_SET) < 0)
        sysbail("cannot rewind buffer report");
    length = fread(output, 1, size - 1, stream);
    if (ferror(stream))
        sysbail("cannot read buffer report");
    output[length] = '\0';
    if (fclose(stream) == EOF)
        sysbail("cannot close buffer report");
}

static bool
guarded_article_is_rejected(void)
{
    Article article;
    bool accepted;

    useMMap = true;
    article = newArticle("guarded-token", "<guarded@example>");
    accepted = artContentsOk(article);
    delArticle(article);
    return !accepted;
}

static bool
nntp_matches(Article article, const char *expected)
{
    Buffer *buffers = artGetNntpBuffers(article);
    size_t length = strlen(expected);
    bool matches;

    matches = buffers != NULL && buffers[0] != NULL && buffers[1] == NULL
              && bufferDataSize(buffers[0]) == length
              && memcmp(bufferBase(buffers[0]), expected, length) == 0;
    if (buffers != NULL)
        freeBufferArray(buffers);
    return matches;
}

int
main(void)
{
    static const char wire[] =
        "X-Note: one\ntwo\r\nPath: x\r\n\r\n..body\r\n.\r\n";
    static const char native[] = "Path: x\n\n.body\n";
    char article_data[750];
    char output[8192];
    char path[] = "/tmp/innfeed-article-XXXXXX";
    Article article;
    int status;
    pid_t child;

    plan(6);
    alarm(30);

    memset(article_data, 'a', sizeof(article_data));
    article_data[sizeof(article_data) - 1] = '\n';
    write_article(path, article_data, sizeof(article_data));
    useMMap = false;
    article = newArticle(path, "<estimate@example>");
    ok(artContentsOk(article), "prepare an article through fillContents");
    read_buffer_report(output, sizeof(output));
    ok(strstr(output, "data-size : 754") != NULL
           && strstr(output, "mem-size : 761") != NULL,
       "reserve the estimated capacity before NNTP preparation");
    delArticle(article);
    unlink(path);

    memcpy(path, "/tmp/innfeed-article-XXXXXX", sizeof(path));
    memset(article_data, 'a', sizeof(article_data));
    write_article(path, article_data, sizeof(article_data));
    article = newArticle(path, "<munged@example>");
    ok(!artContentsOk(article), "reject an article without a newline");
    delArticle(article);
    unlink(path);

    child = fork();
    if (child < 0)
        sysbail("cannot fork");
    if (child == 0)
        _exit(guarded_article_is_rejected() ? 0 : 1);
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR)
            sysbail("cannot wait for child");
    ok(WIFEXITED(status) && WEXITSTATUS(status) == 0,
       "bound the newline search in mapped article data");

    /* The storage API returns wire format.  A bare LF in the first header
       field must not cause another conversion; the bytes are sent as is. */
    stored_article.data = wire;
    stored_article.len = sizeof(wire) - 1;
    article = newArticle("stored-token", "<stored@example>");
    ok(nntp_matches(article, wire),
       "send a stored article with a bare LF in its first line unchanged");
    delArticle(article);

    /* A file supplied by name may still need conversion when mapped. */
    useMMap = true;
    memcpy(path, "/tmp/innfeed-article-XXXXXX", sizeof(path));
    write_article(path, native, sizeof(native) - 1);
    article = newArticle(path, "<mapped@example>");
    ok(nntp_matches(article, "Path: x\r\n\r\n..body\r\n.\r\n"),
       "convert a mapped file in native format to wire format");
    delArticle(article);
    unlink(path);

    alarm(0);
    return 0;
}
