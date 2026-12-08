#ifndef INNFEED_TEMPLATE_H
#    define INNFEED_TEMPLATE_H 1

#    include "portable/system.h"

bool addressTemplateValid(const char *format);
size_t addressTemplateFormat(char *buffer, size_t size, const char *format,
                             const char *value);

#endif /* INNFEED_TEMPLATE_H */
