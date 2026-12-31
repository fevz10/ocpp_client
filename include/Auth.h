#ifndef AUTH_H
#define AUTH_H

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

/*
 * Decides if a card or app user may charge. Asks the OCPP server, or uses the local list and the
 * answers the server gave earlier when it cannot be reached (OCPP 1.6, chapter 3.5).
 */
void Auth_Initialize(void);
void Auth_Destroy(void);

/* The answer arrives through Session_OnAuthorized(), possibly before this function returns. */
void Auth_Begin(const char *idTag);

/* Called with the answer to Authorize.req, or with NULL when there was none. */
void Auth_OnAnswer(const char *idTag, const cJSON *idTagInfo);

/* Remembers what the server says about a tag. */
void Auth_Update(const char *idTag, const cJSON *idTagInfo);
bool Auth_IsAccepted(const cJSON *idTagInfo);

/* Returns false when the authorization cache is switched off. */
bool Auth_ClearCache(void);

/* The list managed by the server. Version 0: empty, -1: switched off. */
int32_t Auth_GetListVersion(void);
/* Changes the whole list or nothing. Returns the status of SendLocalList.conf. */
const char *Auth_UpdateList(int32_t version, bool isFull, const cJSON *entries);

#endif /* AUTH_H */
