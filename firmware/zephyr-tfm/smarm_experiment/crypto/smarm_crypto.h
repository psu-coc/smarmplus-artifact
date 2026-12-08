/*
 * SMARM+ crypto helpers shared by the TF-M Secure partition and host tests.
 *
 * Byte-level rules mirror FreeRTOS feat/smarm-auth-req @ 6380be7
 * (Secure/Src/secure_nsc.c): label KDF, big-endian challenge, AuthReq token,
 * AES-CTR PRNG with Lemire sampling, branch-free k-th-zero scan, FF1-Speck.
 */
#ifndef SMARM_CRYPTO_H
#define SMARM_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

#include "aes/aes.h"
#include "hmac-sha256/hmac-sha256.h"
#include "speck/ff1_speck.h"

#define SMARM_SHA256_SIZE 32U
#define SMARM_AES128_SIZE 16U
#define SMARM_CHAL_SIZE   8U

enum smarm_shuffle_mode {
	SMARM_SHUFFLE_ORIGINAL = 0,
	SMARM_SHUFFLE_PRNG = 1,
	SMARM_SHUFFLE_FPE = 2,
};

/* KDF(label) = HMAC-SHA256(master_key, one-byte label). */
void smarm_kdf_derive_32(uint8_t out[SMARM_SHA256_SIZE],
			 const uint8_t *master_key, size_t master_key_len,
			 uint8_t label);

void smarm_encode_chal_be(uint64_t chal, uint8_t out_be[SMARM_CHAL_SIZE]);

/* token = HMAC-SHA256(k_req, chal_be). */
void smarm_auth_token(uint8_t token[SMARM_SHA256_SIZE],
		      const uint8_t k_req[SMARM_SHA256_SIZE],
		      const uint8_t chal_be[SMARM_CHAL_SIZE]);

/* Returns 0 when equal; OR-of-XOR over all 32 bytes, no early exit. */
uint8_t smarm_ct_memcmp_32(const uint8_t *a, const uint8_t *b);

/* HMAC-SHA256(k_prp, challenge), split as AES-CTR key and IV. */
void smarm_derive_challenge_material(uint8_t key16[SMARM_AES128_SIZE],
				     uint8_t iv16[SMARM_AES128_SIZE],
				     const uint8_t k_prp[SMARM_SHA256_SIZE],
				     const uint8_t *challenge, size_t challenge_len);

struct smarm_ctr_prng {
	struct AES_ctx ctx;
	uint8_t buf[16];
	int idx;
};

void smarm_ctr_prng_init(struct smarm_ctr_prng *prng,
			 const uint8_t key16[SMARM_AES128_SIZE],
			 const uint8_t iv16[SMARM_AES128_SIZE]);
uint32_t smarm_ctr_next_u32(struct smarm_ctr_prng *prng);

/* Lemire unbiased sampler in [0, n); returns -1 when n <= 0. */
int smarm_prng_uniform(struct smarm_ctr_prng *prng, int n);

/* Fisher-Yates; stops early only if the sampler reports an error. */
void smarm_original_shuffle(int *indices, int count,
			    const uint8_t key16[SMARM_AES128_SIZE],
			    const uint8_t iv16[SMARM_AES128_SIZE]);

struct smarm_used_bits {
	uint8_t *bits;
	size_t bit_count;
};

void smarm_used_bits_clear(struct smarm_used_bits *used);

/*
 * Full-pass branch-free scan over used->bit_count bits; returns the index of
 * the k-th zero bit, or -1 when k is out of range.
 */
int smarm_used_bits_find_kth_zero(const struct smarm_used_bits *used, int k);
void smarm_used_bits_set(struct smarm_used_bits *used, int index);

uint32_t smarm_fpe_permute(uint32_t index, uint32_t maxblocks,
			   const FF1_Key_Speck *key, uint32_t tweak);

#endif
