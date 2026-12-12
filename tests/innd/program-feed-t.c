/* Test the commands innd starts for program feeds. */

#define LIBTEST_NEW_FORMAT 1

#include "portable/system.h"

#include <sys/wait.h>

#include "inn/buffer.h"
#include "inn/libinn.h"
#include "tap/basic.h"

#include "../../innd/innd.h"

/* The size of the buffer in which SITEsend renders a command. */
#define LIMIT      ((size_t) BUFSIZ)

#define TOKEN_TEXT "@TOKEN@"

static char directory[] = "program-feed-XXXXXX";
static char *output;
static char *prefix;

/* Return a string made of count copies of a character. */
static char *
fill(int character, size_t count)
{
    char *string = xmalloc(count + 1);

    memset(string, character, count);
    string[count] = '\0';
    return string;
}

/* Give SITEsend one article for a program feed.  A NULL names argument makes
   it a plain feed, any other value a funnel feed that wants the names of the
   sites feeding into it, with the empty string standing for no site.  Every
   command in this test writes its arguments to the output file, so return
   what the command wrote, or NULL if innd did not start a process. */
static char *
feed(const char *command, const char *names)
{
    static SITE site;
    static ARTDATA data;
    char *result;
    FILE *file;
    size_t length = 0;
    int status;

    memset(&site, 0, sizeof(site));
    site.Name = "test";
    site.Type = FTprogram;
    site.Param = xstrdup(command);
    site.FNLwantsnames = (names != NULL);
    if (names != NULL && names[0] != '\0')
        buffer_set(&site.FNLnames, names, strlen(names));
    strlcpy(data.TokenText, TOKEN_TEXT, sizeof(data.TokenText));

    unlink(output);
    SITEsend(&site, &data);
    free(site.Param);
    free(site.FNLnames.data);
    if (waitpid(-1, &status, 0) < 0)
        return NULL;

    result = xmalloc(LIMIT + 1);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        file = fopen(output, "r");
        if (file != NULL) {
            length = fread(result, 1, LIMIT, file);
            fclose(file);
        }
    }
    result[length] = '\0';
    return result;
}

/* Check that innd runs the command and that it receives these arguments. */
static void
runs(const char *command, const char *names, const char *wanted,
     const char *description)
{
    char *seen = feed(command, names);

    if (seen == NULL)
        ok(false, "%s", description);
    else
        is_string(wanted, seen, "%s", description);
    free(seen);
}

/* Check that innd does not start a process for the command. */
static void
refused(const char *command, const char *names, const char *description)
{
    char *seen = feed(command, names);

    ok(seen == NULL, "%s", description);
    free(seen);
}

int
main(void)
{
    const char sites[] = "siteA siteB";
    char *command, *names, *padding, *wanted;
    size_t fixed;

    plan(15);
    alarm(30);
    if (mkdtemp(directory) == NULL)
        sysbail("cannot create output directory");
    output = concatpath(directory, "out");
    xasprintf(&prefix, ">%s echo ", output);
    Errlog = fopen("/dev/null", "w");
    if (Errlog == NULL)
        sysbail("cannot open /dev/null");

    /* The token replaces the one conversion wherever it is. */
    xasprintf(&command, "%s%%s x", prefix);
    runs(command, NULL, TOKEN_TEXT " x\n", "plain feed");
    free(command);
    xasprintf(&command, "%s%%s *", prefix);
    runs(command, sites, TOKEN_TEXT " siteA siteB\n",
         "funnel names after the token");
    runs(command, "", TOKEN_TEXT "\n", "funnel feed without names");

    /* A percent character in a site name is data.  Use an escaped percent
       sign because earlier versions of innd formatted the names and so
       rendered it as a single one. */
    runs(command, "a%%b siteB", TOKEN_TEXT " a%%b siteB\n",
         "percent characters in funnel names are kept");
    free(command);
    xasprintf(&command, "%s* %%s", prefix);
    runs(command, sites, "siteA siteB " TOKEN_TEXT "\n",
         "funnel names before the token");
    free(command);
    xasprintf(&command, "%s%%%% * %%%% %%s", prefix);
    runs(command, sites, "% siteA siteB % " TOKEN_TEXT "\n",
         "escaped percent signs on both sides of the names");
    free(command);

    /* A plain command has to fit the buffer with its terminating nul. */
    fixed = strlen(prefix) + strlen(TOKEN_TEXT " ");
    padding = fill('A', LIMIT - 1 - fixed);
    xasprintf(&command, "%s%%s %s", prefix, padding);
    xasprintf(&wanted, TOKEN_TEXT " %s\n", padding);
    runs(command, NULL, wanted, "longest plain command");
    free(command);
    free(wanted);
    free(padding);
    padding = fill('A', LIMIT - fixed);
    xasprintf(&command, "%s%%s %s", prefix, padding);
    refused(command, NULL, "plain command one byte too long");
    free(command);
    free(padding);

    /* The same limit applies to each part of a funnel command.  First the
       text before the names. */
    fixed = strlen(prefix) + strlen(" ");
    padding = fill('A', LIMIT - 1 - fixed);
    xasprintf(&command, "%s%s *", prefix, padding);
    xasprintf(&wanted, "%s\n", padding);
    runs(command, "", wanted, "longest text before the funnel names");
    free(command);
    free(wanted);
    free(padding);
    padding = fill('A', LIMIT - fixed);
    xasprintf(&command, "%s%s *", prefix, padding);
    refused(command, "", "text before the funnel names one byte too long");
    free(command);
    free(padding);

    /* Then the names themselves. */
    fixed = strlen(prefix) + strlen(TOKEN_TEXT " ");
    xasprintf(&command, "%s%%s *", prefix);
    names = fill('n', LIMIT - 1 - fixed);
    xasprintf(&wanted, TOKEN_TEXT " %s\n", names);
    runs(command, names, wanted, "longest funnel names");
    free(wanted);
    free(names);
    names = fill('n', LIMIT - fixed);
    refused(command, names, "funnel names one byte too long");
    free(names);

    /* The check on the text after the names also refuses names that are one
       byte too long, so use names well past the end of the buffer to cover
       the check that keeps them from being copied there. */
    names = fill('n', LIMIT + 100);
    refused(command, names, "funnel names well past the buffer");
    free(command);
    free(names);

    /* And the text after the names. */
    fixed =
        strlen(prefix) + strlen(TOKEN_TEXT " ") + strlen(sites) + strlen(" ");
    padding = fill('A', LIMIT - 1 - fixed);
    xasprintf(&command, "%s%%s * %s", prefix, padding);
    xasprintf(&wanted, TOKEN_TEXT " %s %s\n", sites, padding);
    runs(command, sites, wanted, "longest text after the funnel names");
    free(command);
    free(wanted);
    free(padding);
    padding = fill('A', LIMIT - fixed);
    xasprintf(&command, "%s%%s * %s", prefix, padding);
    refused(command, sites, "text after the funnel names one byte too long");
    free(command);
    free(padding);

    fclose(Errlog);
    unlink(output);
    if (rmdir(directory) < 0)
        sysdiag("cannot remove %s", directory);
    free(output);
    free(prefix);
    return 0;
}
