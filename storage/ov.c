/*
**  The implementation of the overview API.
**
**  This code handles calls to the overview API by passing them along to the
**  appropriate underlying overview method, as well as implementing those
**  portions of the overview subsystem that are independent of storage
**  method.
**
**  Written by Katsuhiro Kondou in 1999.
**
**  Various bug fixes, code and documentation improvements since then
**  in 1999-2006, 2008-2011, 2021, 2022, 2024, 2026.
*/

#include "portable/system.h"

#include <assert.h>
#include <ctype.h>
#include <fcntl.h>
#include <sys/stat.h>

#include "inn/innconf.h"
#include "inn/libinn.h"
#include "inn/messages.h"
#include "inn/ov.h"
#include "inn/vector.h"
#include "inn/wire.h"
#include "ovinterface.h"
#include "storage/ovmethods.h"

static bool OVdelayrm;
static OV_METHOD ov;

time_t OVrealnow = 0;
bool OVstatall = false;

bool
OVopen(int mode)
{
    return OVopen_with_fdlimit(mode, 0);
}

/* Look up the method without opening it or changing the active method. */
static const OV_METHOD *
find_method(const char *name)
{
    int i;

    for (i = 0; i < NUM_OV_METHODS; i++)
        if (strcmp(name, ov_methods[i].name) == 0)
            return &ov_methods[i];
    return NULL;
}

unsigned long
OVfdreserve(int fdlimit)
{
    const OV_METHOD *method;

    if (innconf == NULL || !innconf->enableoverview
        || innconf->ovmethod == NULL)
        return 0;
    method = find_method(innconf->ovmethod);
    if (method == NULL || method->fdreserve == NULL)
        return 0;
    return method->fdreserve(fdlimit);
}

bool
OVopen_with_fdlimit(int mode, int fdlimit)
{
    const OV_METHOD *method;
    bool val;

    if (ov.open)
        /* already opened */
        return true;

    /* if innconf isn't already read in, do so. */
    if (innconf == NULL)
        if (!innconf_read(NULL))
            return false;
    if (!innconf->enableoverview) {
        warn("enableoverview is not true");
        return false;
    }
    if (innconf->ovmethod == NULL) {
        warn("ovmethod is not defined");
        return false;
    }
    method = find_method(innconf->ovmethod);
    if (method == NULL) {
        warn("%s is not found for ovmethod", innconf->ovmethod);
        return false;
    }
    ov = *method;
    val = (*ov.open)(mode, fdlimit);
    if (atexit(OVclose) < 0) {
        OVclose();
        return false;
    }
    return val;
}

bool
OVgroupstats(char *group, int *lo, int *hi, int *count, int *flag)
{
    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return false;
    }
    return ((*ov.groupstats)(group, lo, hi, count, flag));
}

bool
OVgroupadd(char *group, ARTNUM lo, ARTNUM hi, char *flag)
{
    /* lomark should never be changed in each ovmethod if lo is 0 */
    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return false;
    }
    return ((*ov.groupadd)(group, lo, hi, flag));
}

bool
OVgroupdel(char *group)
{
    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return false;
    }
    return ((*ov.groupdel)(group));
}

/* Parse initial decimal digits as OVadd does, including strtoul's value
   on overflow.  The overview writers must use the same article number. */
ARTNUM
OVxrefnumber(const char *number)
{
    if (!isdigit((unsigned char) *number))
        return 0;
    return strtoul(number, NULL, 10);
}

OVADDRESULT
OVadd(TOKEN token, char *data, int len, time_t arrived, time_t expires)
{
    char *next, *nextcheck;
    static char *xrefdata, *patcheck, *overdata;
    char *xrefstart = NULL;
    char *xrefend;
    static int xrefdatalen = 0, overdatalen = 0;
    bool added = false;
    bool found = false;
    bool rejected = false;
    int xreflen;
    int i;
    char *group;
    ARTNUM artnum;
    OVADDRESULT result;
    enum uwildmat groupmatch;

    if (!ov.open) {
        /* Must be opened. */
        warn("ovopen must be called first");
        return OVADDFAILED;
    }

    /*
     * Find last Xref header field in the overview line.  Note we need to find
     * the *last* Xref header field, since there have been corrupted articles
     * on Usenet with Xref header field fragments stuck in other header lines.
     * The last Xref header field is guaranteed to be from our server.
     */

    for (next = data;
         ((len - (next - data)) > 6)
         && ((next = memchr(next, 'X', len - (next - data))) != NULL);) {
        /* Check that the Xref header field is at the beginning of an overview
         * field. */
        if (memcmp(next, "Xref: ", 6) == 0 && next != data
            && next[-1] == '\t') {
            found = true;
            xrefstart = next;
        }
        next++;
    }

    if (!found)
        return OVADDFAILED;

    next = xrefstart;
    for (i = 0; (i < 2) && (next < (data + len)); i++) {
        if ((next = memchr(next, ' ', len - (next - data))) == NULL)
            return OVADDFAILED;
        next++;
    }
    xreflen = len - (next - data);

    /*
     * If there are other fields beyond the Xref header field in overview,
     * then we must find the end of the Xref header field body, or data
     * following is misinterpreted.
     */
    if ((xrefend = memchr(next, '\t', xreflen)) != NULL)
        xreflen = xrefend - next;

    /* The buffers have room for xrefdatalen bytes of Xref data plus the
     * terminating nul byte, as in the xrealloc() calls below. */
    if (xrefdatalen == 0) {
        xrefdatalen = BIG_BUFFER;
        xrefdata = xmalloc(xrefdatalen + 1);
        if (innconf->ovgrouppat != NULL)
            patcheck = xmalloc(xrefdatalen + 1);
    }
    if (xreflen > xrefdatalen) {
        xrefdatalen = xreflen;
        xrefdata = xrealloc(xrefdata, xrefdatalen + 1);
        if (innconf->ovgrouppat != NULL)
            patcheck = xrealloc(patcheck, xrefdatalen + 1);
    }
    if (overdatalen == 0) {
        overdatalen = BIG_BUFFER;
        overdata = xmalloc(overdatalen);
    }
    /* The overview data written below is made of the article number, a tab,
     * the len bytes of data and a final CRLF.  20 digits is enough for the
     * largest possible ARTNUM (unsigned long) printed by "%lu", which makes
     * 20 + 1 + len + 2 bytes. */
    if (len + 23 > overdatalen) {
        overdatalen = len + 23;
        overdata = xrealloc(overdata, overdatalen);
    }

    if (innconf->ovgrouppat != NULL) {
        memcpy(patcheck, next, xreflen);
        patcheck[xreflen] = '\0';
        for (group = patcheck; group && *group;
             group =
                 memchr(nextcheck, ' ', xreflen - (nextcheck - patcheck))) {
            while (isspace((unsigned char) *group))
                group++;
            if ((nextcheck = memchr(group, ':', xreflen - (group - patcheck)))
                == NULL)
                return OVADDFAILED;
            *nextcheck++ = '\0';

            groupmatch = uwildmat_poison(group, innconf->ovgrouppat);
            if (groupmatch == UWILDMAT_POISON) {
                return OVADDGROUPNOMATCH;
            } else if (groupmatch == UWILDMAT_FAIL) {
                if (!SMprobe(SELFEXPIRE, &token, NULL)
                    && innconf->groupbaseexpiry) {
                    /* This article will never be expired, since it does not
                     * have self expiry function in stored method and
                     * groupbaseexpiry is true. */
                    return OVADDFAILED;
                }
            }
        }
    }
    memcpy(xrefdata, next, xreflen);
    xrefdata[xreflen] = '\0';
    for (group = xrefdata; group && *group;
         group = memchr(next, ' ', xreflen - (next - xrefdata))) {
        /* Parse the Xref header field body into group name and article
         * number. */
        while (isspace((unsigned char) *group))
            group++;
        if ((next = memchr(group, ':', xreflen - (group - xrefdata))) == NULL)
            return OVADDFAILED;
        *next++ = '\0';
        artnum = OVxrefnumber(next);
        if (artnum == 0)
            continue;

        /* Skip overview generation according to ovgrouppat. */
        if (innconf->ovgrouppat != NULL
            && uwildmat_poison(group, innconf->ovgrouppat) != UWILDMAT_MATCH) {
            continue;
        }

        snprintf(overdata, overdatalen, "%lu\t", artnum);
        i = strlen(overdata);
        memcpy(overdata + i, data, len);
        i += len;
        memcpy(overdata + i, "\r\n", 2);
        i += 2;

        result =
            (*ov.add)(group, artnum, token, overdata, i, arrived, expires);
        if (result == OVADDFAILED || result == OVADDGROUPNOMATCH)
            return result;
        if (result == OVADDREJECTED)
            rejected = true;
        else if (result == OVADDCOMPLETED)
            added = true;
    }

    if (rejected)
        return added ? OVADDPARTIAL : OVADDREJECTED;
    return OVADDCOMPLETED;
}

bool
OVcancel(TOKEN token)
{
    ARTHANDLE *art;
    const char *xref, *xrefend, *group;
    size_t xreflen, i;
    char *xref_copy, *p;
    ARTNUM artnum;
    struct cvector *groups;

    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return false;
    }

    /* There's no easy way to go from a token to the group and article number
       pairs that we need to do this.  Retrieve the article and find the Xref
       header field and then parse it to figure out what to cancel.  Articles
       without Xref header fields lose. */
    art = SMretrieve(token, RETR_HEAD);
    if (art == NULL)
        return false;
    xref = wire_findheader(art->data, art->len, "Xref", true);
    if (xref == NULL)
        goto fail;
    xrefend = wire_endheader(xref, art->data + art->len - 1);
    if (xrefend == NULL)
        goto fail;
    xreflen = xrefend - xref + 1;
    xref_copy = xstrndup(xref, xreflen);
    SMfreearticle(art);
    groups = cvector_split_space(xref_copy, NULL);
    for (i = 0; i < groups->count; i++) {
        group = groups->strings[i];
        p = (char *) strchr(group, ':');
        if (p == NULL || p == group || p[1] == '-')
            continue;
        *p++ = '\0';
        /* Older overchan versions stored numbers with a leading plus. */
        if (*p == '+')
            p++;
        artnum = OVxrefnumber(p);
        if (artnum == 0)
            continue;

        /* Don't worry about the return status; the article may have already
           expired out of some or all of the groups. */
        (*ov.cancel)(group, artnum);
    }
    free(xref_copy);
    cvector_free(groups);
    return true;

fail:
    SMfreearticle(art);
    return false;
}

void *
OVopensearch(char *group, int low, int high)
{
    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return NULL;
    }
    return ((*ov.opensearch)(group, low, high));
}

bool
OVsearch(void *handle, ARTNUM *artnum, char **data, int *len, TOKEN *token,
         time_t *arrived)
{
    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return false;
    }
    return ((*ov.search)(handle, artnum, data, len, token, arrived));
}

void
OVclosesearch(void *handle)
{
    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return;
    }
    (*ov.closesearch)(handle);
    return;
}

bool
OVgetartinfo(char *group, ARTNUM artnum, TOKEN *token)
{
    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return false;
    }
    return ((*ov.getartinfo)(group, artnum, token));
}

bool
OVexpiregroup(char *group, int *lo, void *cookie,
              bool (*has_token)(void *, const char *))
{
    const struct overview_lookup lookup = {OVstatall, cookie, has_token};

    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return false;
    }
    if (EXPunlinkfailed)
        return false;
    return ov.expiregroup(group, lo, &lookup);
}

bool
OVctl(OVCTLTYPE type, void *val)
{
    if (!ov.open) {
        /* must be opened */
        warn("ovopen must be called first");
        return false;
    }
    switch (type) {
    case OVGROUPBASEDEXPIRE:
        if (!innconf->groupbaseexpiry) {
            warn("OVGROUPBASEDEXPIRE is not allowed if groupbaseexpiry is"
                 " false");
            return false;
        }
        if (((OVGE *) val)->delayrm) {
            if ((((OVGE *) val)->filename == NULL)
                || (strlen(((OVGE *) val)->filename) == 0)) {
                warn("file name must be specified");
                return false;
            }
            if ((EXPunlinkfile = fopen(((OVGE *) val)->filename, "w"))
                == NULL) {
                syswarn("fopen: %s failed", ((OVGE *) val)->filename);
                return false;
            }
        }
        OVdelayrm = ((OVGE *) val)->delayrm;
        EXPunlinkfailed = false;
        EXParticlefailed = false;
        OVusepost = ((OVGE *) val)->usepost;
        OVrealnow = ((OVGE *) val)->now;
        OVnow = ((OVGE *) val)->now + (time_t) ((OVGE *) val)->timewarp;
        OVquiet = ((OVGE *) val)->quiet;
        OVkeep = ((OVGE *) val)->keep;
        OVearliest = ((OVGE *) val)->earliest;
        OVignoreselfexpire = ((OVGE *) val)->ignoreselfexpire;
        return true;
    case OVSTATALL:
        OVstatall = *(bool *) val;
        return true;
    default:
        return ((*ov.ctl)(type, val));
    }
}

void
OVclose(void)
{
    if (!ov.open)
        return;
    (*ov.close)();
    memset(&ov, '\0', sizeof(ov));
    OVEXPcleanup();
}
