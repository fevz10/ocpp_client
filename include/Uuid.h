#ifndef UUID_H
#define UUID_H

#define UUID_TEXT_SIZE  37U     /* With the terminating zero */

/* Creates a random UUID (RFC 4122, version 4). */
void Uuid_Create(char text[UUID_TEXT_SIZE]);

#endif /* UUID_H */
