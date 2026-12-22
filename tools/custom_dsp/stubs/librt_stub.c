/* Link-time placeholder only; never install or load it on the device. */
void clock_gettime(void) { __builtin_trap(); }
