/* RTTI/CRT symbols the MSVC compiler expects from the static CRT, provided
 * locally so the test DLLs link with /nodefaultlib. The test exception
 * runtime never dereferences the type_info vftable (it compares mangled
 * names), so a one-slot dummy is enough. */
__asm__(
  ".section .rdata,\"dr\"\n"
  ".globl \"??_7type_info@@6B@\"\n"
  "\"??_7type_info@@6B@\":\n"
  "  .long 0\n");

int _fltused = 0;

/* An opaque call for the SE-translator test: because it lives in another
 * translation unit the C++ compiler cannot prove it never throws, so it keeps
 * the enclosing try's EH frame active across the fault that follows. */
void eh_sink(volatile int *p) { (void)p; }

/* Opaque predicate (returns 1) so the compiler cannot prove BadDtor's
 * destructor always throws and delete the enclosing catch as dead. */
int eh_dtor_should_throw(void) { return 1; }
