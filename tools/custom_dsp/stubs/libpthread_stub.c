/* Link-time placeholders only; never install or load these on the device. */
#define LINK_STUB(name) void name(void) { __builtin_trap(); }

LINK_STUB(pthread_mutex_init)
LINK_STUB(pthread_mutex_destroy)
LINK_STUB(pthread_mutex_lock)
LINK_STUB(pthread_mutex_unlock)
LINK_STUB(pthread_create)
LINK_STUB(pthread_detach)
LINK_STUB(pthread_join)
LINK_STUB(pthread_once)
LINK_STUB(pthread_self)
LINK_STUB(pthread_setschedparam)
