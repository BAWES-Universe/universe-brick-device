#include "link_crypto.h"

#include <string.h>

#include "mbedtls/base64.h"
#include "mbedtls/ecp.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"

/* base64url without padding */
static bool encode(const uint8_t *in, size_t n, char *out, size_t room)
{
    unsigned char b[184];       /* mbedTLS wants room for the padding too */
    size_t len = 0;
    if (mbedtls_base64_encode(b, sizeof b, &len, in, n)) return false;
    while (len && b[len - 1] == '=') len--;
    if (len >= room) return false;
    for (size_t i = 0; i < len; i++) out[i] = b[i] == '+' ? '-' : b[i] == '/' ? '_' : (char)b[i];
    out[len] = 0;
    mbedtls_platform_zeroize(b, sizeof b);
    return true;
}

static bool load(mbedtls_pk_context *pk, const uint8_t *der, size_t len, link_rng_t rng, void *ctx)
{
    mbedtls_pk_init(pk);
    return len && !mbedtls_pk_parse_key(pk, der, len, NULL, 0, rng, ctx) && mbedtls_pk_can_do(pk, MBEDTLS_PK_ECDSA);
}

bool link_key_make(uint8_t *der, size_t room, uint16_t *len, link_rng_t rng, void *ctx)
{
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    uint8_t buf[LINK_KEY_ROOM];
    int n = -1;
    if (!mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY))
        && !mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(pk), rng, ctx))
        n = mbedtls_pk_write_key_der(&pk, buf, sizeof buf);     /* written at the end of buf */
    const bool ok = n > 0 && (size_t)n <= room;
    if (ok) {
        memcpy(der, buf + sizeof buf - n, (size_t)n);
        *len = (uint16_t)n;
    }
    mbedtls_platform_zeroize(buf, sizeof buf);
    mbedtls_pk_free(&pk);
    return ok;
}

bool link_key_public(const uint8_t *der, size_t len, char *out, size_t room, link_rng_t rng, void *ctx)
{
    mbedtls_pk_context pk;
    uint8_t buf[120];
    bool ok = false;
    if (load(&pk, der, len, rng, ctx)) {
        const int n = mbedtls_pk_write_pubkey_der(&pk, buf, sizeof buf);
        ok = n > 0 && encode(buf + sizeof buf - n, (size_t)n, out, room);
    }
    mbedtls_pk_free(&pk);
    return ok;
}

bool link_key_sign(const uint8_t *der, size_t len, const char *text, char *out, size_t room, link_rng_t rng, void *ctx)
{
    mbedtls_pk_context pk;
    uint8_t hash[32], sig[MBEDTLS_PK_SIGNATURE_MAX_SIZE];
    size_t n = 0;
    const bool ok = load(&pk, der, len, rng, ctx)
                    && !mbedtls_sha256((const unsigned char *)text, strlen(text), hash, 0)
                    && !mbedtls_pk_sign(&pk, MBEDTLS_MD_SHA256, hash, sizeof hash, sig, sizeof sig, &n, rng, ctx)
                    && encode(sig, n, out, room);
    mbedtls_pk_free(&pk);
    return ok;
}

bool link_digest(const char *text, char out[LINK_DIGEST_ROOM])
{
    return link_digest_bytes(text, strlen(text), out);
}

bool link_digest_bytes(const void *data, size_t len, char out[LINK_DIGEST_ROOM])
{
    uint8_t hash[32];
    if (mbedtls_sha256((const unsigned char *)data, len, hash, 0)) return false;
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = hex[hash[i] >> 4];
        out[2 * i + 1] = hex[hash[i] & 15];
    }
    out[64] = 0;
    return true;
}

bool link_secret_make(char out[LINK_SECRET_ROOM], link_rng_t rng, void *ctx)
{
    uint8_t raw[32];
    const bool ok = !rng(ctx, raw, sizeof raw) && encode(raw, sizeof raw, out, LINK_SECRET_ROOM);
    mbedtls_platform_zeroize(raw, sizeof raw);
    return ok;
}

bool link_turn_make(char out[LINK_TURN_ROOM], link_rng_t rng, void *ctx)
{
    uint8_t raw[16];
    memcpy(out, "dev:", 4);
    const bool ok = !rng(ctx, raw, sizeof raw) && encode(raw, sizeof raw, out + 4, LINK_TURN_ROOM - 4);
    mbedtls_platform_zeroize(raw, sizeof raw);
    return ok;
}
