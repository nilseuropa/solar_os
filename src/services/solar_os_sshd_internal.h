#pragma once

/* Internal SSH transport core. Portable C: no FreeRTOS, lwIP, or storage
 * dependencies; IO, storage, auth, and shell behavior arrive as callbacks
 * so the same code runs on device and in host tests. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "psa/crypto.h"
#include "solar_os_sshd.h"

#define SSHD_OK 0
#define SSHD_ERR_AGAIN (-1)   /* no data within the timeout */
#define SSHD_ERR_CLOSED (-2)  /* peer closed */
#define SSHD_ERR_TRANSPORT (-3)
#define SSHD_ERR_MEMORY (-4)
#define SSHD_ERR_PROTOCOL (-5)
#define SSHD_ERR_AUTH (-6)
#define SSHD_ERR_ARGUMENT (-7)
#define SSHD_ERR_STATE (-8)
#define SSHD_ERR_CRYPTO (-9)

/* RFC 4253 max packet 32768 bytes plus length prefix and GCM tag. */
#define SSHD_PACKET_MAX 32768U
#define SSHD_PACKET_OVERHEAD 20U
#define SSHD_OUT_PACKET_MAX 16384U
#define SSHD_BANNER_MAX 255U
#define SSHD_KEX_COOKIE_LEN 16U
#define SSHD_SHA256_LEN 32U
#define SSHD_AES128_KEY_LEN 16U
#define SSHD_GCM_NONCE_LEN 12U
#define SSHD_GCM_TAG_LEN 16U
#define SSHD_X25519_LEN 32U
#define SSHD_P256_POINT_LEN 65U
#define SSHD_P256_SCALAR_LEN 32U
#define SSHD_HOSTKEY_BLOB_MAX 256U
#define SSHD_CLIENT_KEY_MAX 4096U
#define SSHD_AUTH_HASH_MAX 4096U
#define SSHD_SIGNATURE_MAX 1024U
#define SSHD_NAME_MAX 64U
#define SSHD_TERM_DEFAULT "vt100"
#define SSHD_COLS_DEFAULT 80U
#define SSHD_ROWS_DEFAULT 24U
#define SSHD_COLS_MAX 500U
#define SSHD_ROWS_MAX 200U

/* Flow-control budget per attached session. The advertised client-to-server
 * window equals the shell ring so granted credit always fits. */
#define SSHD_TO_SHELL_RING_LEN 8192U
#define SSHD_TO_NET_RING_LEN 16384U
#define SSHD_CHANNEL_WINDOW SSHD_TO_SHELL_RING_LEN
#define SSHD_CHANNEL_WINDOW_LOW (SSHD_CHANNEL_WINDOW / 2U)

/* SSH message numbers. */
#define SSHD_MSG_DISCONNECT 1U
#define SSHD_MSG_IGNORE 2U
#define SSHD_MSG_UNIMPLEMENTED 3U
#define SSHD_MSG_DEBUG 4U
#define SSHD_MSG_SERVICE_REQUEST 5U
#define SSHD_MSG_SERVICE_ACCEPT 6U
#define SSHD_MSG_KEXINIT 20U
#define SSHD_MSG_NEWKEYS 21U
#define SSHD_MSG_KEXDH_INIT 30U
#define SSHD_MSG_KEXDH_REPLY 31U
#define SSHD_MSG_USERAUTH_REQUEST 50U
#define SSHD_MSG_USERAUTH_FAILURE 51U
#define SSHD_MSG_USERAUTH_SUCCESS 52U
#define SSHD_MSG_USERAUTH_PK_OK 60U
#define SSHD_MSG_GLOBAL_REQUEST 80U
#define SSHD_MSG_REQUEST_FAILURE 82U
#define SSHD_MSG_CHANNEL_OPEN 90U
#define SSHD_MSG_CHANNEL_OPEN_CONFIRMATION 91U
#define SSHD_MSG_CHANNEL_OPEN_FAILURE 92U
#define SSHD_MSG_CHANNEL_WINDOW_ADJUST 93U
#define SSHD_MSG_CHANNEL_DATA 94U
#define SSHD_MSG_CHANNEL_EXTENDED_DATA 95U
#define SSHD_MSG_CHANNEL_EOF 96U
#define SSHD_MSG_CHANNEL_CLOSE 97U
#define SSHD_MSG_CHANNEL_REQUEST 98U
#define SSHD_MSG_CHANNEL_SUCCESS 99U
#define SSHD_MSG_CHANNEL_FAILURE 100U

/* Negotiated algorithms (OpenSSH-compatible names). */
#define SSHD_KEX_NAMES "curve25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256"
#define SSHD_HOSTKEY_NAME "ecdsa-sha2-nistp256"
#define SSHD_CIPHER_NAME "aes128-gcm@openssh.com"
#define SSHD_COMPRESSION_NAME "none"

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} sshd_buf_t;

typedef enum {
    SSHD_STATE_VERSION,
    SSHD_STATE_KEX,
    SSHD_STATE_AUTH,
    SSHD_STATE_SESSION,
} sshd_state_t;

typedef enum {
    SSHD_KEX_STEP_WAIT_KEXINIT,
    SSHD_KEX_STEP_WAIT_INIT,
    SSHD_KEX_STEP_WAIT_NEWKEYS,
    SSHD_KEX_STEP_DONE,
} sshd_kex_step_t;

/* AES-128-GCM per the OpenSSH AES-GCM extension: nonce 0000||seq(BE),
 * AAD is the 4-byte packet length, tag follows the ciphertext. The key
 * object lives from set_key until free. */
typedef struct {
    psa_key_id_t key;
    /* KDF IV; the GCM nonce is iv[0:4] || seq64 (RFC 5647 7.1). */
    uint8_t iv[SSHD_GCM_NONCE_LEN];
} sshd_gcm_t;

int sshd_gcm_set_key(sshd_gcm_t *gcm,
                     const uint8_t iv[SSHD_GCM_NONCE_LEN],
                     const uint8_t key[SSHD_AES128_KEY_LEN]);
void sshd_gcm_free(sshd_gcm_t *gcm);

#define SSHD_EXEC_COMMAND_MAX 512U
#define SSHD_TERM_NAME_MAX 32U

struct solar_os_sshd_session {
    solar_os_sshd_config_t config;
    sshd_state_t state;

    char password_copy[SOLAR_OS_SSHD_PASSWORD_MAX];
    char host_key_name_copy[SSHD_NAME_MAX];
    char authorized_keys_name_copy[SSHD_NAME_MAX];
    uint8_t *out_buf;

    /* Version exchange. */
    char client_version[SSHD_BANNER_MAX + 1];
    size_t client_version_len;

    /* Key exchange. */
    sshd_kex_step_t kex_step;
    char kex_algo[SSHD_NAME_MAX];
    uint8_t session_id[SSHD_SHA256_LEN];
    bool session_id_valid;
    psa_key_id_t ephemeral_key;
    uint8_t ephemeral_pub[SSHD_P256_POINT_LEN];
    size_t ephemeral_pub_len;
    bool ephemeral_p256;
    /* Shared secret K as SSH mpint (no sign byte for non-negative K). */
    uint8_t shared_k[SSHD_X25519_LEN];
    size_t shared_k_len;
    uint8_t shared_k_mpint[SSHD_X25519_LEN + 5U];
    size_t shared_k_mpint_len;
    uint8_t exchange_hash[SSHD_SHA256_LEN];
    uint8_t client_kexinit[4096];
    size_t client_kexinit_len;
    uint8_t own_kexinit[1024];
    size_t own_kexinit_len;

    /* Host key. */
    psa_key_id_t host_key;
    uint8_t host_key_blob[SSHD_HOSTKEY_BLOB_MAX];
    size_t host_key_blob_len;

    /* Encrypted transport; each direction switches at its own NEWKEYS. */
    bool tx_active;
    bool rx_active;
    /* Set while a rekey exchange is in flight; channel traffic defers. */
    bool rekey_active;
    sshd_gcm_t rx_gcm;
    sshd_gcm_t tx_gcm;
    uint32_t rx_seq;
    uint32_t tx_seq;
    uint8_t *in_buf;
    size_t in_len;
    size_t read_progress;
    uint8_t rx_len_buf[4];
    size_t rx_len_have;

    /* Authentication. */
    bool service_accepted;
    bool authenticated;
    bool pubkey_probe;            /* waiting to answer a probe with PK_OK */
    uint8_t pubkey_blob[SSHD_CLIENT_KEY_MAX];
    size_t pubkey_blob_len;
    bool pubkey_valid;            /* probe result of pubkey_blob */

    /* Session channel. */
    bool channel_open;
    bool channel_closed;
    bool client_eof;
    bool eof_sent;
    bool exec_mode;
    bool exit_sent;
    uint32_t peer_channel;
    uint64_t client_window;
    uint32_t client_max_packet;
    uint64_t client_consumed;
    char exec_command[SSHD_EXEC_COMMAND_MAX];
    char term[SSHD_TERM_NAME_MAX];
    uint16_t cols;
    uint16_t rows;

    /* Shell bridge rings. */
    uint8_t *to_shell;
    size_t to_shell_head;
    size_t to_shell_count;
    uint8_t *to_net;
    size_t to_net_head;
    size_t to_net_count;

    bool stop_requested;
    bool shell_exited;
    bool disconnected;
};

/* ---- session.c ---- */
/* Read one SSH binary packet with the negotiated (or absent) cipher. */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
} sshd_reader_t;

/* ---- wire.c ---- */
void sshd_buf_init(sshd_buf_t *buf, uint8_t *data, size_t cap);
void sshd_buf_clear(sshd_buf_t *buf);

void sshd_put_u8(sshd_buf_t *buf, uint8_t value);
void sshd_put_u32(sshd_buf_t *buf, uint32_t value);
void sshd_put_string(sshd_buf_t *buf, const void *data, size_t len);
void sshd_put_cstring(sshd_buf_t *buf, const char *text);
void sshd_put_raw(sshd_buf_t *buf, const void *data, size_t len);

int sshd_reader_u8(sshd_reader_t *r, uint8_t *value);
int sshd_reader_u32(sshd_reader_t *r, uint32_t *value);
int sshd_reader_string(sshd_reader_t *r, const uint8_t **data, size_t *len);
int sshd_reader_take(sshd_reader_t *r, size_t len, const uint8_t **data);
/* Read an SSH mpint and left-pad it into a fixed-size buffer (big-endian). */
int sshd_reader_mpint_padded(sshd_reader_t *r, uint8_t *out, size_t out_size);
/* Encode a raw big-endian value as an SSH mpint (u32 length prefix). */
int sshd_mpint_from_raw(const uint8_t *raw, size_t len,
                        uint8_t *out, size_t cap, size_t *out_len);

bool sshd_string_eq(const void *a, size_t a_len, const char *b);
bool sshd_blob_equal(const void *a, size_t a_len, const void *b, size_t b_len);

/* RFC 4253 hash-based key derivation for one direction letter A..F. */
int sshd_kdf_key(const uint8_t *k_mpint, size_t k_len,
                 const uint8_t *exchange_hash,
                 char letter,
                 const uint8_t *session_id,
                 size_t session_id_len,
                 uint8_t *out,
                 size_t out_len);

/* AES-128-GCM per the OpenSSH AES-GCM extension (definition above the
 * session struct): nonce 0000||seq(BE), AAD is the 4-byte packet length,
 * tag follows the ciphertext. */
int sshd_gcm_encrypt(sshd_gcm_t *gcm,
                     uint32_t seq,
                     const uint8_t *aad, size_t aad_len,
                     const uint8_t *plain, size_t plain_len,
                     uint8_t *out, size_t out_cap, size_t *out_len);
int sshd_gcm_decrypt(sshd_gcm_t *gcm,
                     uint32_t seq,
                     const uint8_t *aad, size_t aad_len,
                     const uint8_t *cipher, size_t cipher_len,
                     uint8_t *out, size_t out_cap, size_t *out_len);

/* ---- crypto.c (PSA) ---- */
int sshd_crypto_random(uint8_t *out, size_t len);
int sshd_crypto_sha256(const uint8_t *data, size_t len, uint8_t out[SSHD_SHA256_LEN]);
int sshd_crypto_sha256_multi(const uint8_t *a, size_t a_len,
                             const uint8_t *b, size_t b_len,
                             const uint8_t *c, size_t c_len,
                             uint8_t out[SSHD_SHA256_LEN]);
/* Stack-allocated SHA-256 context (no heap). */
typedef struct {
    psa_hash_operation_t op;
    bool started;
} sshd_crypto_sha256_t;

int sshd_crypto_sha256_start(sshd_crypto_sha256_t *ctx);
int sshd_crypto_sha256_update(sshd_crypto_sha256_t *ctx,
                              const uint8_t *data, size_t len);
int sshd_crypto_sha256_finish(sshd_crypto_sha256_t *ctx,
                              uint8_t out[SSHD_SHA256_LEN]);
void sshd_crypto_sha256_abort(sshd_crypto_sha256_t *ctx);

int sshd_crypto_x25519_generate(psa_key_id_t *key, uint8_t pub[SSHD_X25519_LEN]);
int sshd_crypto_x25519_shared(psa_key_id_t key,
                              const uint8_t *peer, size_t peer_len,
                              uint8_t shared[SSHD_X25519_LEN]);
int sshd_crypto_p256_generate(psa_key_id_t *key, uint8_t pub[SSHD_P256_POINT_LEN]);
int sshd_crypto_p256_shared(psa_key_id_t key,
                            const uint8_t *peer, size_t peer_len,
                            uint8_t shared[SSHD_SHA256_LEN]);

/* Host key pair: raw scalar in/out, raw uncompressed point for the blob. */
int sshd_crypto_ecdsa_generate_key(psa_key_id_t *key,
                                   uint8_t pub[SSHD_P256_POINT_LEN]);
int sshd_crypto_ecdsa_import_scalar(const uint8_t scalar[SSHD_P256_SCALAR_LEN],
                                    psa_key_id_t *key,
                                    uint8_t pub[SSHD_P256_POINT_LEN]);
int sshd_crypto_ecdsa_sign_key(psa_key_id_t key,
                               const uint8_t hash[SSHD_SHA256_LEN],
                               uint8_t sig_r_s[SSHD_SHA256_LEN * 2]);
int sshd_crypto_ecdsa_export_scalar(psa_key_id_t key,
                                    uint8_t scalar[SSHD_P256_SCALAR_LEN]);
/* Verify a client key signature: hash signed with P-256 ECDSA. */
int sshd_crypto_ecdsa_verify_raw(const uint8_t pub[SSHD_P256_POINT_LEN],
                                 const uint8_t hash[SSHD_SHA256_LEN],
                                 const uint8_t *sig_r_s, size_t sig_len);
/* RSA PKCS#1 v1.5 signature verification over a precomputed hash.
 * mod/exp are SSH mpint payloads (big-endian, no sign byte). */
int sshd_crypto_rsa_verify_hash(const uint8_t *modulus, size_t modulus_len,
                                const uint8_t *exponent, size_t exponent_len,
                                const uint8_t *hash, size_t hash_len,
                                bool sha512,
                                const uint8_t *sig, size_t sig_len);
void sshd_crypto_key_destroy(psa_key_id_t key);

/* ---- keys.c ---- */
/* Decode an OpenSSH authorized-keys line. On success *blob points into
 * decoded (caller-provided scratch, >= SSHD_CLIENT_KEY_MAX on device to
 * stay off the stack). */
bool sshd_keys_parse_authorized_line(const char *line,
                                     uint8_t *decoded, size_t decoded_cap,
                                     char *algo, size_t algo_cap,
                                     const uint8_t **blob, size_t *blob_len);
/* Extract (algorithm, modulus, exponent) from an ssh-rsa wire blob. */
bool sshd_keys_rsa_from_blob(const uint8_t *blob, size_t blob_len,
                             const uint8_t **modulus, size_t *modulus_len,
                             const uint8_t **exponent, size_t *exponent_len);
/* Extract the 65-byte P-256 point from an ecdsa-sha2-nistp256 blob. */
bool sshd_keys_p256_from_blob(const uint8_t *blob, size_t blob_len,
                              const uint8_t **point, size_t *point_len);
/* Build the PKCS#1 RSAPublicKey DER (modulus, exponent) for PSA import. */
int sshd_keys_rsa_pkcs1_der(const uint8_t *modulus, size_t modulus_len,
                            const uint8_t *exponent, size_t exponent_len,
                            uint8_t *der, size_t der_cap, size_t *der_len);
/* Compose the ecdsa-sha2-nistp256 wire blob from a raw point. */
int sshd_keys_p256_blob(const uint8_t pub[SSHD_P256_POINT_LEN],
                        uint8_t *blob, size_t blob_cap, size_t *blob_len);

/* ---- session.c ---- */
/* Read one SSH binary packet with the negotiated (or absent) cipher. */
int sshd_packet_read(solar_os_sshd_session_t *session, uint32_t timeout_ms);
/* Send one packet: encrypts when keys are active, then flushes via io.send. */
int sshd_packet_send(solar_os_sshd_session_t *session,
                     uint8_t msg, const uint8_t *payload, size_t payload_len);
int sshd_send_disconnect(solar_os_sshd_session_t *session,
                         uint32_t reason, const char *description);

int sshd_kex_start(solar_os_sshd_session_t *session);
int sshd_kex_handle_packet(solar_os_sshd_session_t *session, uint8_t msg,
                           const uint8_t *payload, size_t payload_len);
bool sshd_kex_active(const solar_os_sshd_session_t *session);

int sshd_auth_handle_packet(solar_os_sshd_session_t *session, uint8_t msg,
                            const uint8_t *payload, size_t payload_len);
bool sshd_auth_authenticated(const solar_os_sshd_session_t *session);

int sshd_channel_handle_packet(solar_os_sshd_session_t *session, uint8_t msg,
                               const uint8_t *payload, size_t payload_len);
void sshd_channel_close(solar_os_sshd_session_t *session);
/* Deliver shell output to the client as channel data; blocks on window. */
int sshd_channel_send_data(solar_os_sshd_session_t *session,
                           const uint8_t *data, size_t len);
void sshd_channel_shell_exited(solar_os_sshd_session_t *session);
/* Store one byte from the port callbacks; used by the shell attach. */
/* Accumulate consumed bytes; the window adjust itself goes out from the
 * session loop once no rekey is in flight. */
void sshd_channel_client_consumed(solar_os_sshd_session_t *session,
                                  size_t bytes);
/* Send a pending client window adjust when one is due. */
void sshd_channel_pump_window(solar_os_sshd_session_t *session);
