/* SPDX-License-Identifier: Apache-2.0 */
#include "typewriter.h"

size_t saycraft_typewriter_step(saycraft_typewriter_t *writer, const char *text, int64_t now)
{
    enum { CHARACTER_INTERVAL_US = 45000 };
    if (!text[writer->shown] || now < writer->next_us) return 0;
    size_t end = writer->shown + 1;
    while (((unsigned char)text[end] & 0xc0) == 0x80) end++;
    writer->shown = end;
    writer->next_us = now + CHARACTER_INTERVAL_US;
    return end;
}
