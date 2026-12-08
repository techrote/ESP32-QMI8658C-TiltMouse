#pragma once
#include <stddef.h>
#include <stdint.h>
typedef int psa_status_t;
typedef unsigned psa_key_id_t;
typedef struct { unsigned unused; } psa_key_attributes_t;
#define PSA_KEY_ATTRIBUTES_INIT ((psa_key_attributes_t){0})
#define PSA_SUCCESS 0
#define PSA_KEY_TYPE_HMAC 1u
#define PSA_KEY_USAGE_SIGN_MESSAGE 1u
#define PSA_ALG_SHA_256 1u
#define PSA_ALG_HMAC(x) (x)
static inline void psa_set_key_type(psa_key_attributes_t *a, unsigned v)
{ (void)a; (void)v; }
static inline void psa_set_key_bits(psa_key_attributes_t *a, size_t v)
{ (void)a; (void)v; }
static inline void psa_set_key_usage_flags(psa_key_attributes_t *a, unsigned v)
{ (void)a; (void)v; }
static inline void psa_set_key_algorithm(psa_key_attributes_t *a, unsigned v)
{ (void)a; (void)v; }
static inline void psa_reset_key_attributes(psa_key_attributes_t *a)
{ (void)a; }
psa_status_t psa_crypto_init(void);
psa_status_t psa_import_key(const psa_key_attributes_t *attributes,
    const uint8_t *key, size_t key_size, psa_key_id_t *id);
psa_status_t psa_mac_compute(psa_key_id_t id, unsigned algorithm,
    const uint8_t *message, size_t size, uint8_t *digest, size_t capacity,
    size_t *written);
psa_status_t psa_destroy_key(psa_key_id_t id);
