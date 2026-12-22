/* Included by build.py into the fast copies of aes.c, block_cipher.c and gcm.c: own names, so both copies fit in one library. */
#ifndef CICAA_GCM_FAST_H
#define CICAA_GCM_FAST_H
#ifndef MBEDTLS_ALLOW_PRIVATE_ACCESS
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#endif
#define mbedtls_aes_init             cicaaf_aes_init
#define mbedtls_aes_free             cicaaf_aes_free
#define mbedtls_aes_setkey_enc       cicaaf_aes_setkey_enc
#define mbedtls_aes_setkey_dec       cicaaf_aes_setkey_dec
#define mbedtls_aes_crypt_ecb        cicaaf_aes_crypt_ecb
#define mbedtls_aes_crypt_cbc        cicaaf_aes_crypt_cbc
#define mbedtls_aes_self_test        cicaaf_aes_self_test
#define mbedtls_internal_aes_encrypt cicaaf_internal_aes_encrypt
#define mbedtls_internal_aes_decrypt cicaaf_internal_aes_decrypt
#define mbedtls_block_cipher_free    cicaaf_block_cipher_free
#define mbedtls_block_cipher_setup   cicaaf_block_cipher_setup
#define mbedtls_block_cipher_setkey  cicaaf_block_cipher_setkey
#define mbedtls_block_cipher_encrypt cicaaf_block_cipher_encrypt
#define mbedtls_gcm_init             cicaaf_gcm_init
#define mbedtls_gcm_free             cicaaf_gcm_free
#define mbedtls_gcm_setkey           cicaaf_gcm_setkey
#define mbedtls_gcm_starts           cicaaf_gcm_starts
#define mbedtls_gcm_update_ad        cicaaf_gcm_update_ad
#define mbedtls_gcm_update           cicaaf_gcm_update
#define mbedtls_gcm_finish           cicaaf_gcm_finish
#define mbedtls_gcm_crypt_and_tag    cicaaf_gcm_crypt_and_tag
#define mbedtls_gcm_auth_decrypt     cicaaf_gcm_auth_decrypt
#define mbedtls_gcm_self_test        cicaaf_gcm_self_test
#include "mbedtls/gcm.h"
#include "cicaa_gcm_size.h"
typedef char cicaaf_context_fits[sizeof(mbedtls_gcm_context) <= CICAA_GCM_FAST_SIZE ? 1 : -1];
#endif
