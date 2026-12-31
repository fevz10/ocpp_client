#include "Json.h"

#include <stddef.h>
#include <strings.h>

#include "Clock.h"

const char *Json_GetString(const cJSON *object, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);

    return (cJSON_IsString(item) != 0) ? item->valuestring : NULL;
}

bool Json_GetInteger(const cJSON *object, const char *key, int32_t *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    const bool isNumber = (cJSON_IsNumber(item) != 0);

    if (isNumber)
    {
        *value = item->valueint;
    }

    return isNumber;
}

bool Json_GetNumber(const cJSON *object, const char *key, double *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    const bool isNumber = (cJSON_IsNumber(item) != 0);

    if (isNumber)
    {
        *value = item->valuedouble;
    }

    return isNumber;
}

bool Json_GetTime(const cJSON *object, const char *key, int64_t *utc)
{
    const char *text = Json_GetString(object, key);

    return (text != NULL) && Clock_Parse(text, utc);
}

bool Json_IsSameText(const char *first, const char *second)
{
    return strcasecmp(first, second) == 0;
}
