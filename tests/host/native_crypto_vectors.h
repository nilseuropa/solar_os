#pragma once
/* Published vectors for the native crypto service. The host test runs them
 * against OpenSSL-backed stand-ins for the SDK, and a module can run them on
 * the device. Returns NULL, or what failed. */
#include <stdbool.h>
#include <string.h>
#include "solar_os_native_crypto_abi.h"

static size_t vector_bytes(uint8_t *out, const char *hex)
{
    size_t size = 0;
    for (; hex[0] && hex[1]; hex += 2) {
        unsigned value = 0;
        for (unsigned i = 0; i < 2; i++) value = value * 16U +
            (unsigned)(hex[i] <= '9' ? hex[i] - '0' : hex[i] - 'a' + 10);
        out[size++] = (uint8_t)value;
    }
    return size;
}

static bool vector_equal(const uint8_t *bytes, const char *hex)
{
    uint8_t expected[256];
    const size_t size = vector_bytes(expected, hex);
    return !memcmp(bytes, expected, size);
}

/* NIST SP 800-38A F.5.1 and F.5.5, split at an uneven offset. */
static const char *check_aes_ctr(const solar_os_native_crypto_api_v1_t *api, const char *key_hex, const char *cipher)
{
    uint8_t key[32], counter[16], text[64], out[64];
    solar_os_native_handle_t handle = 0;
    const size_t key_size = vector_bytes(key, key_hex);
    vector_bytes(counter, "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
    vector_bytes(text,
        "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52ef"
        "f69f2445df4f9b17ad2b417be66c3710");
    if (api->aes_ctr_open(key, key_size, counter, &handle) || !handle) return "aes_ctr_open";
    if (api->aes_ctr_update(handle, text, 21, out) || api->aes_ctr_update(handle, text, 0, out) ||
        api->aes_ctr_update(handle, text + 21, 43, out + 21) || !vector_equal(out, cipher)) return "aes_ctr_update";
    if (api->close(handle)) return "aes_ctr close";
    if (api->aes_ctr_update(handle, text, 1, out) != SOLAR_OS_NATIVE_ERROR_NOT_FOUND) return "aes_ctr after close";
    return NULL;
}

/* Seal, open in place, then reject a changed tag and changed associated data. */
static const char *check_aead(const solar_os_native_crypto_api_v1_t *api, uint32_t algorithm, const char *key_hex,
    const char *nonce_hex, const char *ad_hex, const char *text_hex, const char *cipher, const char *tag_hex)
{
    uint8_t key[32], nonce[12], ad[32], text[128], out[128], tag[16];
    static const uint8_t zero[128];
    const size_t key_size = vector_bytes(key, key_hex), ad_size = vector_bytes(ad, ad_hex);
    const size_t size = vector_bytes(text, text_hex);
    vector_bytes(nonce, nonce_hex);
    if (api->aead_seal(algorithm, key, key_size, nonce, ad, ad_size, text, size, out, tag)) return "aead_seal";
    if (!vector_equal(out, cipher) || !vector_equal(tag, tag_hex)) return "aead_seal output";
    if (api->aead_open(algorithm, key, key_size, nonce, ad, ad_size, out, size, out, tag) ||
        memcmp(out, text, size)) return "aead_open";
    vector_bytes(out, cipher);
    tag[15] ^= 1;
    if (api->aead_open(algorithm, key, key_size, nonce, ad, ad_size, out, size, out, tag) !=
        SOLAR_OS_NATIVE_ERROR_FAILED || memcmp(out, zero, size)) return "aead_open accepted a changed tag";
    tag[15] ^= 1;
    ad[0] ^= 1;
    vector_bytes(out, cipher);
    if (api->aead_open(algorithm, key, key_size, nonce, ad, ad_size, out, size, out, tag) !=
        SOLAR_OS_NATIVE_ERROR_FAILED) return "aead_open accepted changed data";
    /* No message: the tag still covers the associated data. */
    if (api->aead_seal(algorithm, key, key_size, nonce, ad, ad_size, NULL, 0, NULL, tag) ||
        api->aead_open(algorithm, key, key_size, nonce, ad, ad_size, NULL, 0, NULL, tag)) return "aead without a message";
    return NULL;
}

static const char *check_key(const solar_os_native_crypto_api_v1_t *api, uint32_t type, const char *secret_hex,
    const char *public_hex, const char *peer_hex, const char *shared_hex)
{
    uint8_t secret[32], public_key[65], peer[65], shared[32];
    const size_t size = type == SOLAR_OS_NATIVE_CRYPTO_KEY_P256 ? 65U : 32U;
    vector_bytes(secret, secret_hex);
    if (api->key_public(type, secret, public_key, size - 1U) != SOLAR_OS_NATIVE_ERROR_INVALID_SIZE) return "key_public size";
    if (api->key_public(type, secret, public_key, size) || !vector_equal(public_key, public_hex)) return "key_public";
    if (!peer_hex) return NULL;
    const size_t peer_size = vector_bytes(peer, peer_hex);
    if (api->key_agree(type, secret, peer, peer_size, shared) || !vector_equal(shared, shared_hex)) return "key_agree";
    /* A point of small order (X25519) or off the curve (P-256). */
    memset(peer + (size == 65U), 0, 32);
    if (api->key_agree(type, secret, peer, peer_size, shared) != SOLAR_OS_NATIVE_ERROR_FAILED) return "key_agree bad peer";
    return NULL;
}

static const char *check_signature(const solar_os_native_crypto_api_v1_t *api, uint32_t type, const char *secret_hex,
    const char *public_hex, const void *data, size_t size, const char *signature_hex, bool exact)
{
    uint8_t secret[32], public_key[65], signature[64];
    const size_t public_size = vector_bytes(public_key, public_hex);
    vector_bytes(secret, secret_hex);
    if (api->sign(type, secret, data, size, signature) || (exact && !vector_equal(signature, signature_hex))) return "sign";
    if (api->verify(type, public_key, public_size, data, size, signature)) return "verify own signature";
    vector_bytes(signature, signature_hex);
    if (api->verify(type, public_key, public_size, data, size, signature)) return "verify";
    if (api->verify(type, public_key, public_size, data, size - 1U, signature) != SOLAR_OS_NATIVE_ERROR_FAILED)
        return "verify accepted other data";
    signature[63] ^= 1;
    if (api->verify(type, public_key, public_size, data, size, signature) != SOLAR_OS_NATIVE_ERROR_FAILED)
        return "verify accepted a changed signature";
    return NULL;
}

/* PKCS #1 v1.5 over "SolarOS" with a 2048-bit key made by OpenSSL. */
static const char *check_rsa(const solar_os_native_crypto_api_v1_t *api, uint32_t digest, const char *signature_hex)
{
    static const char modulus_hex[] =
        "b26e44e0833df39a11b6fce9259896b00beab9bedfca5118deec1f1e75754701b717e6a69982592161086eec227c8021"
        "afdfca6ed70b9ab936cc5e64ae7b265da2e0f126e9f52213de9e78514548d431685f22e5bb833299a5c6f3affec39a07"
        "a69c0c93a957d8e8cd6fe90357bd3747f0784676a39759a3b1bbfa7d2526737dae2de1a291318248e556484bdd49a54a"
        "f6761338d38805bfe6cedab771f9827a0f03d4ec1de8f48842f890417a001cd8ece47efb99a3c69cbb2c2b037e06e528"
        "75ae590dd9dec27729213bb2beb91978f62860becff9079399e9897d402a662be5a38993ca532721e232a645f652c8f6"
        "4a62162d496bae777ceb874de4e4c83f";
    static const uint8_t exponent[] = {1, 0, 1};
    uint8_t modulus[257] = {0}, signature[256];
    vector_bytes(modulus + 1, modulus_hex);
    vector_bytes(signature, signature_hex);
    /* SSH sends the modulus with a leading zero; both forms are accepted. */
    for (unsigned skip = 0; skip < 2; skip++) if (api->verify_rsa(digest, modulus + skip, 257U - skip,
        exponent, sizeof(exponent), "SolarOS", 7, signature, sizeof(signature))) return "verify_rsa";
    static const uint8_t padded_exponent[] = {0, 0, 0, 0, 0, 0, 1, 0, 1};
    if (api->verify_rsa(digest, modulus, 257, padded_exponent, sizeof(padded_exponent), "SolarOS", 7, signature,
        sizeof(signature))) return "verify_rsa with leading zeros in the exponent";
    if (api->verify_rsa(digest, modulus, 257, exponent, sizeof(exponent), "solarOS", 7, signature,
        sizeof(signature)) != SOLAR_OS_NATIVE_ERROR_FAILED) return "verify_rsa accepted other data";
    if (api->verify_rsa(digest ^ 3U, modulus, 257, exponent, sizeof(exponent), "SolarOS", 7, signature,
        sizeof(signature)) != SOLAR_OS_NATIVE_ERROR_FAILED) return "verify_rsa accepted another digest";
    if (api->verify_rsa(digest, modulus + 1, 255, exponent, sizeof(exponent), "SolarOS", 7, signature,
        255) != SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT) return "verify_rsa accepted a short key";
    return NULL;
}

/* A signature may replace the message it signs. With Ed25519 the message is
 * hashed twice, so an early write would also reveal the key. */
static const char *check_sign_in_place(const solar_os_native_crypto_api_v1_t *api)
{
    uint8_t secret[32], message[100], buffer[100], signature[64], key[65];
    for (unsigned i = 0; i < 32; i++) secret[i] = (uint8_t)(i + 1U);
    for (unsigned i = 0; i < 100; i++) message[i] = (uint8_t)(3U * i);
    for (uint32_t type = SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519; type <= SOLAR_OS_NATIVE_CRYPTO_KEY_P256; type++) {
        const size_t size = type == SOLAR_OS_NATIVE_CRYPTO_KEY_P256 ? 65 : 32;
        if (api->key_public(type, secret, key, sizeof(key))) return "key_public in place";
        for (unsigned offset = 0; offset <= 36; offset += 12) {
            memcpy(buffer, message, sizeof(buffer));
            if (api->sign(type, secret, buffer, sizeof(buffer), buffer + offset)) return "sign in place";
            memcpy(signature, buffer + offset, sizeof(signature));
            if (api->verify(type, key, size, message, sizeof(message), signature)) return "verify in place";
        }
    }
    return NULL;
}

/* Output may also replace a key, a nonce, a peer key or additional data. */
static const char *check_other_outputs_in_place(const solar_os_native_crypto_api_v1_t *api)
{
    uint8_t secret[32], nonce[12] = {7}, ad[32], input[32], cipher[32], tag[16], buffer[65], other[16];
    for (unsigned i = 0; i < 32; i++) {
        secret[i] = (uint8_t)(i + 1U);
        ad[i] = (uint8_t)(5U * i);
        input[i] = (uint8_t)(9U * i);
    }
    for (uint32_t algorithm = SOLAR_OS_NATIVE_CRYPTO_AEAD_AES_GCM;
         algorithm <= SOLAR_OS_NATIVE_CRYPTO_AEAD_CHACHA20_POLY1305; algorithm++) {
        if (api->aead_seal(algorithm, secret, 32, nonce, ad, 32, input, 32, cipher, tag)) return "aead_seal in place";
        for (unsigned shared = 0; shared < 4; shared++) {
            const uint8_t *parts[] = {input, ad, secret, nonce};
            memcpy(buffer, parts[shared], shared == 3 ? 12 : 32);
            if (api->aead_seal(algorithm, shared == 2 ? buffer : secret, 32, shared == 3 ? buffer : nonce,
                shared == 1 ? buffer : ad, 32, shared == 0 ? buffer : input, 32, buffer, other)) return "aead_seal in place";
            if (memcmp(buffer, cipher, 32) || memcmp(other, tag, 16)) return "aead_seal in place";
            memcpy(buffer, shared == 0 ? cipher : parts[shared], shared == 3 ? 12 : 32);
            if (api->aead_open(algorithm, shared == 2 ? buffer : secret, 32, shared == 3 ? buffer : nonce,
                shared == 1 ? buffer : ad, 32, shared == 0 ? buffer : cipher, 32, buffer, tag)) return "aead_open in place";
            if (memcmp(buffer, input, 32)) return "aead_open in place";
        }
    }
    for (uint32_t type = SOLAR_OS_NATIVE_CRYPTO_KEY_X25519; type <= SOLAR_OS_NATIVE_CRYPTO_KEY_P256; type++) {
        const size_t size = type == SOLAR_OS_NATIVE_CRYPTO_KEY_P256 ? 65 : 32;
        uint8_t key[65], shared[32];
        if (api->key_public(type, secret, key, sizeof(key))) return "key_public in place";
        memcpy(buffer, secret, 32);
        if (api->key_public(type, buffer, buffer, sizeof(buffer)) || memcmp(buffer, key, size)) return "key_public in place";
        if (type == SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519) continue;
        if (api->key_agree(type, secret, key, size, shared)) return "key_agree in place";
        memcpy(buffer, secret, 32);
        if (api->key_agree(type, buffer, key, size, buffer) || memcmp(buffer, shared, 32)) return "key_agree in place";
        memcpy(buffer, key, size);
        if (api->key_agree(type, secret, buffer, size, buffer) || memcmp(buffer, shared, 32)) return "key_agree in place";
    }
    return NULL;
}

/* exact_ecdsa: ECDSA nonces are derived as in RFC 6979, as on the device. */
static const char *check_native_crypto_vectors(const solar_os_native_crypto_api_v1_t *api, bool exact_ecdsa)
{
#define CHECK(call) do { const char *failure_ = (call); if (failure_) return failure_; } while (0)
    CHECK(check_aes_ctr(api, "2b7e151628aed2a6abf7158809cf4f3c",
        "874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff5ae4df3edbd5d35e5b4f09020db03eab"
        "1e031dda2fbe03d1792170a0f3009cee"));
    CHECK(check_aes_ctr(api, "603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4",
        "601ec313775789a5b7a7f504bbf3d228f443e3ca4d62b59aca84e990cacaf5c52b0930daa23de94ce87017ba2d84988d"
        "dfc9c58db67aada613c2dd08457941a6"));

    /* RFC 8439 section 2.4.2, whose text section 2.8.2 seals again below. */
    static const char sunscreen[] =
        "4c616469657320616e642047656e746c656d656e206f662074686520636c617373206f66202739393a20496620492063"
        "6f756c64206f6666657220796f75206f6e6c79206f6e652074697020666f7220746865206675747572652c2073756e73"
        "637265656e20776f756c642062652069742e";
    uint8_t key[32], nonce[12], text[128], out[128], tag[16];
    const size_t size = vector_bytes(text, sunscreen);
    for (unsigned i = 0; i < 32; i++) key[i] = (uint8_t)i;
    vector_bytes(nonce, "000000000000004a00000000");
    if (api->chacha20(key, 1, nonce, text, size, out) || !vector_equal(out,
        "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0bf91b65c5524733ab8f593dabcd62b357"
        "1639d624e65152ab8f530c359f0861d807ca0dbf500d6a6156a38e088a22b65e52bc514d16ccf806818ce91ab7793736"
        "5af90bbf74a35be6b40b8eedf2785e42874d")) return "chacha20";
    /* RFC 8439 section 2.5.2. */
    vector_bytes(key, "85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b");
    if (api->poly1305(key, "Cryptographic Forum Research Group", 34, tag) ||
        !vector_equal(tag, "a8061dc1305136c6c22b8baf0c0127a9")) return "poly1305";
    CHECK(check_aead(api, SOLAR_OS_NATIVE_CRYPTO_AEAD_CHACHA20_POLY1305,
        "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", "070000004041424344454647",
        "50515253c0c1c2c3c4c5c6c7", sunscreen,
        "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282fafb69da92728b"
        "1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
        "3ff4def08e4b7a9de576d26586cec64b6116",
        "1ae10b594f09e26a7e902ecbd0600691"));

    /* Test cases 4 and 16 of the GCM specification. */
    static const char gcm_text[] =
        "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525"
        "b16aedf5aa0de657ba637b39";
    CHECK(check_aead(api, SOLAR_OS_NATIVE_CRYPTO_AEAD_AES_GCM, "feffe9928665731c6d6a8f9467308308",
        "cafebabefacedbaddecaf888", "feedfacedeadbeeffeedfacedeadbeefabaddad2", gcm_text,
        "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa05"
        "1ba30b396a0aac973d58e091",
        "5bc94fbc3221a5db94fae95ae7121a47"));
    CHECK(check_aead(api, SOLAR_OS_NATIVE_CRYPTO_AEAD_AES_GCM,
        "feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308",
        "cafebabefacedbaddecaf888", "feedfacedeadbeeffeedfacedeadbeefabaddad2", gcm_text,
        "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa8cb08e48590dbb3da7b08b1056828838"
        "c5f61e6393ba7a0abcc9f662",
        "76fc6ece0f4e1768cddf8853bb2d551b"));

    /* RFC 7748 section 6.1 and RFC 5903 section 8.1. */
    CHECK(check_key(api, SOLAR_OS_NATIVE_CRYPTO_KEY_X25519,
        "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a",
        "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a",
        "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f",
        "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"));
    CHECK(check_key(api, SOLAR_OS_NATIVE_CRYPTO_KEY_P256,
        "c88f01f510d9ac3f70a292daa2316de544e9aab8afe84049c62a9c57862d1433",
        "04dad0b65394221cf9b051e1feca5787d098dfe637fc90b9ef945d0c37725811805271a0461cdb8252d61f1c456fa3e5"
        "9ab1f45b33accf5f58389e0577b8990bb3",
        "04d12dfb5289c8d4f81208b70270398c342296970a0bccb74c736fc7554494bf6356fbf3ca366cc23e8157854c13c58d"
        "6aac23f046ada30f8353e74f33039872ab",
        "d6840f6b42f6edafd13116e0e12565202fef8e9ece7dce03812464d04b9442de"));

    /* RFC 8032 section 7.1 test 3 and RFC 6979 section A.2.5. */
    CHECK(check_key(api, SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519,
        "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
        "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", NULL, NULL));
    CHECK(check_signature(api, SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519,
        "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
        "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "\xaf\x82", 2,
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc659"
        "4a7c15e9716ed28dc027beceea1ec40a", true));
    CHECK(check_signature(api, SOLAR_OS_NATIVE_CRYPTO_KEY_P256,
        "c9afa9d845ba75166b5c215767b1d6934e50c3db36e89b127b8a622b120f6721",
        "0460fed4ba255a9d31c961eb74c6356d68c049b8923b61fa6ce669622e60f29fb67903fe1008b8bc99a41ae9e95628bc"
        "64f2f1b20c2d7e9f5177a3c294d4462299", "sample", 6,
        "efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea84eaf3716f7cb1c942d657c41d436c7a1b6e29f65"
        "f3e900dbb9aff4064dc4ab2f843acda8", exact_ecdsa));

    CHECK(check_rsa(api, SOLAR_OS_NATIVE_CRYPTO_SHA256,
        "1339c932e8a0209624f8cef22c1cbdc923d3bff04d81e0dd4d003f4807baeef5e6e7b34fea61e980eba4a1ca137b2c37"
        "c406a88893d483d9aa8c25b6735889f355bee8797b8aa06477e8e6287337b0d9006fb88ef340e705f4366a368fe82ac0"
        "d6b35f1c1568fc079e75ff262f4a63ff381e1b0b3173aba6c7969797184e7d8a2d62405c1f7be86278a4c3275fb89e6a"
        "156fcd7c3b703fd2162bc1d3be934656e005cdb01807e29536595f6d9c491ea6d725104921e02f8c99db3278561adb1f"
        "c06a11105f1d2029b4f4ed7098c99f6ee54ffb807831ff10760297a0d80fa5f2bd498dd6ad229e4cdde64feb9020196d"
        "b63d7b3de03b3464bef45c57c3f08035"));
    CHECK(check_rsa(api, SOLAR_OS_NATIVE_CRYPTO_SHA512,
        "761b5d49bf8b5ac89097b0dbb7e84aed6dc8cd5d9ca70b25c84bc689403a4ed54f2b28b266b814bb183dbc9c8b30c90c"
        "92f60018f4222b7f3160e769977bba180ef552cad43171098a5f205c2e658201ea236aa1357c216a4478398a2498a264"
        "dd6f731f16cf16da653cfdfe97c33605f8ba71996bcf18b0b2e24dc9255151b16188540f72960f97a389e3ffdbefb238"
        "d5c74272555aec4a2437fb80e3636f176a621d418fc58f6cef96c53dc750c9c245b3415b468b1e550dfd23fdb320d214"
        "db87e9208ed882de7d00304c8cab938dd5e3288fc0fa0cba04d6216e2db73c37e8829256b18cd4b119508b5249aa669e"
        "5a5b6e1b2780e4778f20e020db9b334b"));
    CHECK(check_sign_in_place(api));
    CHECK(check_other_outputs_in_place(api));
#undef CHECK
    return NULL;
}
