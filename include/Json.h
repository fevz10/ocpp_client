#ifndef JSON_H
#define JSON_H

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

/* Read a member of an object. They fail when it is missing or has another type. */
const char *Json_GetString(const cJSON *object, const char *key);   /* NULL on failure */
bool Json_GetInteger(const cJSON *object, const char *key, int32_t *value);
bool Json_GetNumber(const cJSON *object, const char *key, double *value);
bool Json_GetTime(const cJSON *object, const char *key, int64_t *utc);

/* Compares two texts like the CiString type of OCPP, which ignores the case. */
bool Json_IsSameText(const char *first, const char *second);

#endif /* JSON_H */
