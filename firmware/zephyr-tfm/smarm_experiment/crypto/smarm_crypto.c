#include "smarm_crypto.h"

#include <string.h>

void smarm_kdf_derive_32(uint8_t out[SMARM_SHA256_SIZE],
                         const uint8_t *master_key, size_t master_key_len,
                         uint8_t label)
{
	hmac_sha256 hmac;
	hmac_sha256_initialize(&hmac, master_key, master_key_len);
	hmac_sha256_update(&hmac, &label, 1U);
	hmac_sha256_finalize(&hmac, NULL, 0U);
	memcpy(out, hmac.digest, SMARM_SHA256_SIZE);
	memset(&hmac, 0, sizeof(hmac));
}

void smarm_encode_chal_be(uint64_t chal, uint8_t out_be[SMARM_CHAL_SIZE])
{
	out_be[0] = (uint8_t)(chal >> 56);
	out_be[1] = (uint8_t)(chal >> 48);
	out_be[2] = (uint8_t)(chal >> 40);
	out_be[3] = (uint8_t)(chal >> 32);
	out_be[4] = (uint8_t)(chal >> 24);
	out_be[5] = (uint8_t)(chal >> 16);
	out_be[6] = (uint8_t)(chal >> 8);
	out_be[7] = (uint8_t)(chal);
}

void smarm_auth_token(uint8_t token[SMARM_SHA256_SIZE],
                      const uint8_t k_req[SMARM_SHA256_SIZE],
                      const uint8_t chal_be[SMARM_CHAL_SIZE])
{
	hmac_sha256 hmac;
	hmac_sha256_initialize(&hmac, k_req, SMARM_SHA256_SIZE);
	hmac_sha256_update(&hmac, chal_be, SMARM_CHAL_SIZE);
	hmac_sha256_finalize(&hmac, NULL, 0U);
	memcpy(token, hmac.digest, SMARM_SHA256_SIZE);
	memset(&hmac, 0, sizeof(hmac));
}

uint8_t smarm_ct_memcmp_32(const uint8_t *a, const uint8_t *b)
{
	uint8_t diff = 0U;
	for (size_t i = 0; i < SMARM_SHA256_SIZE; ++i) {
		diff |= (uint8_t)(a[i] ^ b[i]);
	}
	return diff;
}

void smarm_derive_challenge_material(uint8_t key16[SMARM_AES128_SIZE],
                                     uint8_t iv16[SMARM_AES128_SIZE],
                                     const uint8_t k_prp[SMARM_SHA256_SIZE],
                                     const uint8_t *challenge,
                                     size_t challenge_len)
{
	hmac_sha256 hmac;
	hmac_sha256_initialize(&hmac, k_prp, SMARM_SHA256_SIZE);
	if (challenge != NULL && challenge_len != 0U) {
		hmac_sha256_update(&hmac, challenge, challenge_len);
	}
	hmac_sha256_finalize(&hmac, NULL, 0U);
	memcpy(key16, hmac.digest, SMARM_AES128_SIZE);
	memcpy(iv16, hmac.digest + SMARM_AES128_SIZE, SMARM_AES128_SIZE);
	memset(&hmac, 0, sizeof(hmac));
}

void smarm_ctr_prng_init(struct smarm_ctr_prng *prng,
                         const uint8_t key16[SMARM_AES128_SIZE],
                         const uint8_t iv16[SMARM_AES128_SIZE])
{
	AES_init_ctx_iv(&prng->ctx, key16, iv16);
	memset(prng->buf, 0, sizeof(prng->buf));
	prng->idx = 16;
}

static void smarm_ctr_refill(struct smarm_ctr_prng *prng)
{
	memset(prng->buf, 0, sizeof(prng->buf));
	AES_CTR_xcrypt_buffer(&prng->ctx, prng->buf, sizeof(prng->buf));
	prng->idx = 0;
}

uint32_t smarm_ctr_next_u32(struct smarm_ctr_prng *prng)
{
	if (prng->idx > 12) {
		smarm_ctr_refill(prng);
	}
	uint32_t value;
	memcpy(&value, &prng->buf[prng->idx], sizeof(value));
	prng->idx += (int)sizeof(value);
	return value;
}

__attribute__((noinline)) int smarm_prng_uniform(struct smarm_ctr_prng *prng,
                                                 int n)
{
	if (n <= 0) {
		return -1;
	}
	const uint32_t s = (uint32_t)n;
	const uint32_t threshold = (uint32_t)(0U - s) % s;
	for (;;) {
		uint32_t r = smarm_ctr_next_u32(prng);
		uint64_t m = (uint64_t)r * (uint64_t)s;
		uint32_t lo = (uint32_t)m;
		if (lo >= threshold) {
			return (int)(m >> 32);
		}
	}
}

void smarm_original_shuffle(int *indices, int count,
                            const uint8_t key16[SMARM_AES128_SIZE],
                            const uint8_t iv16[SMARM_AES128_SIZE])
{
	struct smarm_ctr_prng prng;
	smarm_ctr_prng_init(&prng, key16, iv16);
	for (int i = count - 1; i > 0; --i) {
		int j = smarm_prng_uniform(&prng, i + 1);
		if (j < 0) {
			return;
		}
		int tmp = indices[i];
		indices[i] = indices[j];
		indices[j] = tmp;
	}
}

void smarm_used_bits_clear(struct smarm_used_bits *used)
{
	memset(used->bits, 0, (used->bit_count + 7U) / 8U);
}

static int smarm_used_bits_get(const struct smarm_used_bits *used, int index)
{
	return (used->bits[index / 8] >> (index % 8)) & 1;
}

void smarm_used_bits_set(struct smarm_used_bits *used, int index)
{
	used->bits[index / 8] |= (uint8_t)(1U << (index % 8));
}

__attribute__((noinline)) int
smarm_used_bits_find_kth_zero(const struct smarm_used_bits *used, int k)
{
	const int n = (int)used->bit_count;
	if (n <= 0 || k < 0 || k >= n) {
		return -1;
	}
	uint32_t count = 0U;
	uint32_t result = 0U;
	const uint32_t kk = (uint32_t)k;
	for (int i = 0; i < n; i++) {
		uint32_t z = 1U ^ ((uint32_t)smarm_used_bits_get(used, i) & 1U);
		uint32_t x = count ^ kk;
		uint32_t e;
#if defined(__arm__) || defined(__thumb__)
		uint32_t t;
		/* Force MSB extract without IT/compare if-conversion. */
		__asm__ volatile(
			"orr  %[t], %[x], %[nx]\n\t"
			"lsrs %[e], %[t], #31\n\t"
			"eor  %[e], %[e], #1\n\t"
			: [e] "=&r"(e), [t] "=&r"(t)
			: [x] "r"(x), [nx] "r"(0U - x)
			: "cc");
#else
		e = ((x | (0U - x)) >> 31) ^ 1U;
#endif
		uint32_t m = 0U - (z & e);
		result |= m & (uint32_t)i;
		count += z;
	}
	return (int)result;
}

uint32_t smarm_fpe_permute(uint32_t index, uint32_t maxblocks,
                           const FF1_Key_Speck *key, uint32_t tweak)
{
	return FF1Permute_Speck(index, maxblocks, key, tweak);
}
