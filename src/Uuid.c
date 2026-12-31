#include "Uuid.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define UUID_BYTES  16U

void Uuid_Create(char text[UUID_TEXT_SIZE])
{
    uint8_t bytes[UUID_BYTES];
    size_t used = 0U;
    FILE *random = fopen("/dev/urandom", "rb");

    (void)memset(bytes, 0, sizeof(bytes));

    if (random != NULL)
    {
        used = fread(bytes, 1U, sizeof(bytes), random);
        (void)fclose(random);
    }

    if (used != sizeof(bytes))
    {
        /* Still unique within this run. */
        static uint32_t counter = 0U;

        counter++;
        bytes[0] = (uint8_t)(counter & 0xFFU);
        bytes[1] = (uint8_t)((counter >> 8U) & 0xFFU);
        bytes[2] = (uint8_t)((counter >> 16U) & 0xFFU);
        bytes[3] = (uint8_t)((counter >> 24U) & 0xFFU);
    }

    bytes[6] = (uint8_t)((bytes[6] & 0x0FU) | 0x40U);
    bytes[8] = (uint8_t)((bytes[8] & 0x3FU) | 0x80U);
    used = 0U;

    for (size_t i = 0U; i < sizeof(bytes); i++)
    {
        const bool hasDash = (i == 4U) || (i == 6U) || (i == 8U) || (i == 10U);

        (void)snprintf(&text[used], UUID_TEXT_SIZE - used, "%s%02x", hasDash ? "-" : "", (uint32_t)bytes[i]);
        used += hasDash ? 3U : 2U;
    }
}
