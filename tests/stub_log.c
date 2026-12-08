/* No-op log_line for host tests that link sbc_enc.c but do not need the
 * file logger. */
#include <stdarg.h>

void log_line(const char *fmt, ...)
{
    (void)fmt;
}
