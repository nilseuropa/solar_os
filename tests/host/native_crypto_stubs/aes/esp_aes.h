#pragma once
/* AES-CTR of the ESP-IDF interface, on OpenSSL. */
#include <openssl/evp.h>
#include <stddef.h>

typedef struct { EVP_CIPHER_CTX *ecb; } esp_aes_context;

static inline void esp_aes_init(esp_aes_context *ctx) { ctx->ecb = NULL; }
static inline void esp_aes_free(esp_aes_context *ctx) { EVP_CIPHER_CTX_free(ctx->ecb); ctx->ecb = NULL; }
static inline int esp_aes_setkey(esp_aes_context *ctx, const unsigned char *key, unsigned bits)
{
    ctx->ecb = EVP_CIPHER_CTX_new();
    return !EVP_EncryptInit_ex(ctx->ecb, bits == 256 ? EVP_aes_256_ecb() : EVP_aes_128_ecb(), NULL, key, NULL);
}
static inline int esp_aes_crypt_ctr(esp_aes_context *ctx, size_t size, size_t *offset, unsigned char counter[16],
    unsigned char block[16], const unsigned char *input, unsigned char *output)
{
    for (size_t i = 0; i < size; i++) {
        if (!*offset) {
            int written;
            if (!EVP_EncryptUpdate(ctx->ecb, block, &written, counter, 16)) return -1;
            for (int j = 15; j >= 0 && !++counter[j]; j--) { }
        }
        output[i] = input[i] ^ block[*offset];
        *offset = (*offset + 1U) % 16U;
    }
    return 0;
}
