#ifndef BUFFINDEXED_H
#define BUFFINDEXED_H

#include "config.h"

struct overview_lookup;

BEGIN_DECLS

bool buffindexed_open(int mode, int fdlimit);
bool buffindexed_groupstats(const char *group, int *lo, int *hi, int *count,
                            int *flag);
bool buffindexed_groupadd(const char *group, ARTNUM lo, ARTNUM hi, char *flag);
bool buffindexed_groupdel(const char *group);
OVADDRESULT buffindexed_add(const char *group, ARTNUM artnum, TOKEN token,
                            char *data, int len, time_t arrived,
                            time_t expires);
bool buffindexed_cancel(const char *group, ARTNUM artnum);
void *buffindexed_opensearch(const char *group, int low, int high);
bool buffindexed_search(void *handle, ARTNUM *artnum, char **data, int *len,
                        TOKEN *token, time_t *arrived);
void buffindexed_closesearch(void *handle);
bool buffindexed_getartinfo(const char *group, ARTNUM artnum, TOKEN *token);
bool buffindexed_expiregroup(const char *group, int *lo,
                             const struct overview_lookup *lookup);
bool buffindexed_ctl(OVCTLTYPE type, void *val);
void buffindexed_close(void);
#define buffindexed_fdreserve NULL

END_DECLS

#endif /* _BUFFINDEXED_H_ */
