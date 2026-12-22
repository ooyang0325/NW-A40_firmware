/* Link-time placeholders only; never install or load these on the device. */
#define LINK_STUB(name) void name(void) { __builtin_trap(); }

LINK_STUB(dlsym)
LINK_STUB(dlvsym)
LINK_STUB(dlopen)
LINK_STUB(dlclose)
LINK_STUB(dlerror)
