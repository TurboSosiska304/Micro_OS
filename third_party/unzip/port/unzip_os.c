/*
 * Micro OS — the small OS glue for Info-ZIP UnZip 6.0.
 *
 * The unix port expects a timezone variable and tzset(). This machine keeps
 * UTC and has no timezone database; the DOS-time conversion gets a zero
 * offset and the content of the archive is the answer.
 */
#include "unzip_port.h"

long timezone = 0;
int daylight = 0;

void tzset(void)
{
}
