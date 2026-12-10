/*
**  MemorySanitizer intercepts gethostbyname but not these service lookups.
**  glibc fills the returned strings in uninstrumented code.  Describe the
**  fields used by INN without marking the backing allocation initialized.
*/

#include <netdb.h>
#include <sanitizer/msan_interface.h>
#include <string.h>

struct servent *__real_getservent(void);
struct servent *__real_getservbyname(const char *, const char *);
struct servent *__real_getservbyport(int, const char *);

static struct servent *
service_result(struct servent *service)
{
    if (service != NULL) {
        __msan_unpoison(&service->s_name, sizeof(service->s_name));
        __msan_unpoison(&service->s_proto, sizeof(service->s_proto));
        __msan_unpoison(&service->s_port, sizeof(service->s_port));
        __msan_unpoison_string(service->s_name);
        __msan_unpoison_string(service->s_proto);
    }
    return service;
}

struct servent *
__wrap_getservent(void)
{
    return service_result(__real_getservent());
}

struct servent *
__wrap_getservbyname(const char *name, const char *protocol)
{
    __msan_check_mem_is_initialized(name, strlen(name) + 1);
    if (protocol != NULL)
        __msan_check_mem_is_initialized(protocol, strlen(protocol) + 1);
    return service_result(__real_getservbyname(name, protocol));
}

struct servent *
__wrap_getservbyport(int port, const char *protocol)
{
    if (protocol != NULL)
        __msan_check_mem_is_initialized(protocol, strlen(protocol) + 1);
    return service_result(__real_getservbyport(port, protocol));
}
