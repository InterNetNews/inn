/*
**  Written by Katsuhiro Kondou in 1999.
**
**  Various bug fixes, code and documentation improvements since then
**  in 1999-2004, 2006, 2009, 2015, 2017, 2021, 2022, 2026.
*/

#ifndef INN_OV_H
#define INN_OV_H

#include "inn/portable-macros.h"
#include "inn/portable-stdbool.h"
#include "inn/storage.h"

BEGIN_DECLS

#define OV_READ  1
#define OV_WRITE 2

typedef enum {
    OVSPACE,
    OVSORT,
    OVCUTOFFLOW,
    OVGROUPBASEDEXPIRE,
    OVSTATICSEARCH,
    OVSTATALL,
    OVCACHEKEEP,
    OVCACHEFREE,
    OVEXPIRESTART
} OVCTLTYPE;
#define OV_NOSPACE 100
typedef enum {
    OVNEWSGROUP,
    OVARRIVED,
    OVNOSORT
} OVSORTTYPE;
typedef enum {
    OVADDCOMPLETED,
    OVADDFAILED,
    OVADDGROUPNOMATCH,
    OVADDREJECTED,
    OVADDPARTIAL,
    OVADDSKIPPED /* Returned only by individual overview methods. */
} OVADDRESULT;

typedef struct _OVGE {
    bool delayrm;          /* append tokens to filename if true */
    bool usepost;          /* posting date is used to determine expiry
                              time if true */
    bool quiet;            /* statistics will be suppressed if true */
    bool keep;             /* keep article so long as any of crossposted
                              newsgroups is not expired if true */
    bool earliest;         /* purge article when any of crossposted
                              newsgroups is expired if true */
    bool ignoreselfexpire; /* purge article even if storing method has
                              self expiry */
    char *filename;        /* used to append tokens to this file if
                              delayrm is true */
    time_t now;            /* used as current time */
    float timewarp;        /* used to bias expiry time */
} OVGE;

extern bool OVstatall;

bool OVopen(int mode);
bool OVgroupstats(char *group, int *lo, int *hi, int *count, int *flag);
bool OVgroupadd(char *group, ARTNUM lo, ARTNUM hi, char *flag);
bool OVgroupdel(char *group);
OVADDRESULT OVadd(TOKEN token, char *data, int len, time_t arrived,
                  time_t expires);
bool OVcancel(TOKEN token);
void *OVopensearch(char *group, int low, int high);
bool OVsearch(void *handle, ARTNUM *artnum, char **data, int *len,
              TOKEN *token, time_t *arrived);
void OVclosesearch(void *handle);
bool OVgetartinfo(char *group, ARTNUM artnum, TOKEN *token);
bool OVexpiregroup(char *group, int *lo, void *cookie,
                   bool (*has_token)(void *, const char *));
bool OVctl(OVCTLTYPE type, void *val);
void OVclose(void);

END_DECLS

#endif /* INN_OV_H */
