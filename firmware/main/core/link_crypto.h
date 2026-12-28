/*
 * The few pieces of cryptography linking needs, from mbedTLS, the same on the board and in the tests:
 * an ECDSA P-256 key made on the device, its signatures, SHA-256 and random secrets.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LINK_KEY_ROOM 160           /* the private key in DER */
#define LINK_PUBLIC_ROOM 132        /* the public key, SPKI DER in base64url */
#define LINK_SIGNATURE_ROOM 100     /* a signature, DER in base64url */
#define LINK_SECRET_ROOM 44         /* 32 random bytes in base64url */
#define LINK_DIGEST_ROOM 65         /* SHA-256 in hex */

/* fills with random bytes; returns 0. The shape mbedTLS asks for. */
typedef int (*link_rng_t)(void *ctx, unsigned char *out, size_t n);

bool link_key_make(uint8_t *der, size_t room, uint16_t *len, link_rng_t rng, void *ctx);
bool link_key_public(const uint8_t *der, size_t len, char *out, size_t room, link_rng_t rng, void *ctx);
bool link_key_sign(const uint8_t *der, size_t len, const char *text, char *out, size_t room, link_rng_t rng, void *ctx);

/* lowercase hex of the SHA-256 of the text, as Orbit's digestOf writes it */
bool link_digest(const char *text, char out[LINK_DIGEST_ROOM]);
bool link_secret_make(char out[LINK_SECRET_ROOM], link_rng_t rng, void *ctx);
/* lowercase hex of the SHA-256 of bytes, as the gateway counts sound */
bool link_digest_bytes(const void *data, size_t len, char out[LINK_DIGEST_ROOM]);
/* "dev:" and 16 random bytes in base64url: the name of a spoken turn */
#define LINK_TURN_ROOM 27
bool link_turn_make(char out[LINK_TURN_ROOM], link_rng_t rng, void *ctx);
