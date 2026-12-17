/*
**  Public interface for the tradindexed overview method.
**
**  The exact API specified here must match the expectations of the overview
**  API.  Any changes here have to be made to all the overview methods at the
**  same time.
*/

#ifndef TRADINDEXED_H
#define TRADINDEXED_H

#include "config.h"
#include <sys/types.h>

#include "inn/ov.h"
#include "inn/storage.h"

struct overview_lookup;

BEGIN_DECLS

bool tradindexed_open(int mode, int caller_limit);
bool tradindexed_groupstats(const char *group, int *low, int *high, int *count,
                            int *flag);
bool tradindexed_groupadd(const char *group, ARTNUM low, ARTNUM high,
                          char *flag);
bool tradindexed_groupdel(const char *group);
OVADDRESULT tradindexed_add(const char *group, ARTNUM artnum, TOKEN token,
                            char *data, int length, time_t arrived,
                            time_t expires);
bool tradindexed_cancel(const char *group, ARTNUM artnum);
void *tradindexed_opensearch(const char *group, int low, int high);
bool tradindexed_search(void *handle, ARTNUM *artnum, char **data, int *length,
                        TOKEN *token, time_t *arrived);
void tradindexed_closesearch(void *handle);
bool tradindexed_getartinfo(const char *group, ARTNUM artnum, TOKEN *token);
bool tradindexed_expiregroup(const char *group, int *low,
                             const struct overview_lookup *lookup);
bool tradindexed_ctl(OVCTLTYPE type, void *val);
void tradindexed_close(void);
unsigned long tradindexed_fdreserve(int fdlimit);

END_DECLS

#endif /* TRADINDEXED_H */
