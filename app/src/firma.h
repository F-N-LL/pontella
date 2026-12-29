/* Verifies that a package was built by Pontella's author. Plain C without Qt: also used by pontella-actualizar, which runs as root.
   Signs a text containing the version, system and package hash: none of the three can be altered on its own. */
#pragma once
#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>

/* Public key (Ed25519). The private key is not in the repo: see instaladores/firmar.sh */
#ifndef PONTELLA_CLAVE
#define PONTELLA_CLAVE "41327cec2c6df360b0f4a56c3144cdd46c02dfd86cfee9f5139f089cb6a4c0d7"
#endif
enum { PontellaFirma = 64, PontellaSuma = 64 }; /* bytes; hex digits */

/* Exactly n lowercase hex bytes */
static inline int pontella_hex(const char *s, unsigned char *d, size_t n)
{
    if (strlen(s) != n * 2 || strspn(s, "0123456789abcdef") != n * 2) return 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned v;
        if (sscanf(s + i * 2, "%2x", &v) != 1) return 0;
        d[i] = (unsigned char)v;
    }
    return 1;
}

/* Three numbers and nothing else: a.b.c. Returns -1 otherwise */
static inline long long pontella_version(const char *s)
{
    unsigned a, b, c;
    char otra[32];
    if (strlen(s) > 14 || sscanf(s, "%4u.%4u.%4u", &a, &b, &c) != 3) return -1;
    snprintf(otra, sizeof otra, "%u.%u.%u", a, b, c);
    return strcmp(s, otra) ? -1 : a * 100000000LL + b * 10000LL + c;
}

static inline int pontella_firma_buena(const char *version, const char *sistema, const char *suma, const char *firma)
{
    unsigned char clave[32], f[PontellaFirma], nada[PontellaSuma / 2];
    char texto[256];
    if (pontella_version(version) < 0 || !*sistema || strlen(sistema) > 32 || strspn(sistema, "abcdefghijklmnopqrstuvwxyz0123456789.") != strlen(sistema)
        || !pontella_hex(suma, nada, sizeof nada) || !pontella_hex(firma, f, sizeof f) || !pontella_hex(PONTELLA_CLAVE, clave, sizeof clave)) return 0;
    const int n = snprintf(texto, sizeof texto, "pontella-actualizacion\n%s\n%s\n%s\n", version, sistema, suma);
    EVP_PKEY *k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, clave, sizeof clave);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    const int bien = k && c && EVP_DigestVerifyInit(c, NULL, NULL, NULL, k) == 1 && EVP_DigestVerify(c, f, sizeof f, (const unsigned char *)texto, (size_t)n) == 1;
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(k);
    return bien;
}
