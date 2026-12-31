#ifndef AUTH_H
#define AUTH_H

#include <stdbool.h>

#include "cJSON.h"

/*
 * Decides if a card or app user may charge. Asks the OCPP server, or uses the answers it gave
 * earlier when it cannot be reached (OCPP 1.6, chapter 3.5).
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

#endif /* AUTH_H */
