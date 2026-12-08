/* Host-side deterministic smoke vectors for the Phase 1B crypto helpers. */
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "../smarm_crypto.h"

/* These symbols come from a separately compiled copy of the frozen FreeRTOS
 * FF1/Speck sources. They are intentionally not aliases of the Zephyr code. */
extern void REF_FF1_SetKey_Speck(FF1_Key_Speck *k, const uint8_t raw_key[16]);
extern uint32_t REF_FF1Permute_Speck(uint32_t index, uint32_t maxblocks,
					     const FF1_Key_Speck *key,
					     uint32_t tweak);
extern uint8_t REF_Speck_Init(SimSpk_Cipher *cipher,
					 enum cipher_config_t cipher_cfg, enum mode_t mode,
					 void *key, uint8_t *iv, uint8_t *counter);
extern void REF_Speck_Encrypt_128(const uint8_t round_limit,
					  const uint8_t *key_schedule,
					  const uint8_t *plaintext, uint8_t *ciphertext);
extern void REF_hmac_sha256_initialize(hmac_sha256 *hmac,
					       const uint8_t *key, uint32_t key_length);
extern void REF_hmac_sha256_update(hmac_sha256 *hmac,
					   const uint8_t *message, uint32_t length);
extern void REF_hmac_sha256_finalize(hmac_sha256 *hmac,
					     const uint8_t *message, uint32_t length);

static void hex(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; ++i) printf("%02x", p[i]);
}

int main(void)
{
	/* Dummy evaluation master key (NOT a production secret). */
	static const uint8_t master[] = "MySecureKey123";
	static const uint8_t challenge[16] = {
		0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
		0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff
	};
	uint8_t prp[32], mac[32], key16[16], iv16[16];
	smarm_kdf_derive_32(prp, master, sizeof(master) - 1U, 0x00);
	smarm_kdf_derive_32(mac, master, sizeof(master) - 1U, 0x01);
	smarm_derive_challenge_material(key16, iv16, prp, challenge,
					 sizeof(challenge));
	static const uint8_t expected_prp[32] = {
		0x41,0x1d,0x88,0x3c,0x60,0xc2,0x9c,0xa7,0xe9,0x30,0xba,0xc1,0x96,0x47,0x40,0xfb,
		0x2e,0xd9,0x64,0xef,0x52,0x1b,0x1f,0xc5,0x46,0x53,0xad,0x7c,0x34,0x55,0xd6,0xbb
	};
	static const uint8_t expected_mac[32] = {
		0x17,0xd7,0x54,0x3c,0xc5,0x1c,0x1d,0xe4,0xab,0x62,0xd4,0xe3,0xc2,0x46,0xc4,0x3e,
		0xca,0x1f,0x02,0x2f,0x47,0x51,0x79,0x25,0xd3,0x82,0x2c,0xce,0xaa,0x14,0x5a,0x1a
	};
	static const uint8_t expected_key16[16] = {
		0xab,0x49,0xab,0x2f,0xd0,0x71,0x8a,0x23,0xa5,0x7c,0xe5,0xe8,0x37,0x97,0xb1,0x8d
	};
	static const uint8_t expected_iv16[16] = {
		0x98,0xb4,0x8a,0x78,0xc1,0x31,0x6a,0xae,0x90,0x23,0x70,0xc8,0xf0,0x9c,0x16,0xd5
	};
	assert(memcmp(prp, expected_prp, sizeof(prp)) == 0);
	assert(memcmp(mac, expected_mac, sizeof(mac)) == 0);
	assert(memcmp(key16, expected_key16, sizeof(key16)) == 0);
	assert(memcmp(iv16, expected_iv16, sizeof(iv16)) == 0);

	printf("k_prp="); hex(prp, sizeof(prp)); printf("\n");
	printf("k_mac="); hex(mac, sizeof(mac)); printf("\n");
	printf("challenge_key="); hex(key16, sizeof(key16)); printf("\n");
	printf("challenge_iv="); hex(iv16, sizeof(iv16)); printf("\n");

	int original[16];
	for (int i = 0; i < 16; ++i) original[i] = i;
	smarm_original_shuffle(original, 16, key16, iv16);
	static const int expected_original[16] =
		{14,5,2,9,11,8,13,6,3,10,0,4,15,1,7,12};
	assert(memcmp(original, expected_original, sizeof(original)) == 0);
	printf("original=");
	for (int i = 0; i < 16; ++i) printf("%s%d", i ? "," : "", original[i]);
	printf("\n");

	struct smarm_ctr_prng prng;
	smarm_ctr_prng_init(&prng, key16, iv16);
	uint8_t bits[2];
	struct smarm_used_bits used = { bits, 16U };
	smarm_used_bits_clear(&used);
	static const int expected_prng[16] =
		{12,7,1,15,5,0,2,8,13,4,10,14,3,11,6,9};
	printf("prng_order=");
	for (int i = 0; i < 16; ++i) {
		int index = smarm_prng_next_index(&prng, &used, 16 - i);
		assert(index == expected_prng[i]);
		printf("%s%d", i ? "," : "", index);
	}
	printf("\n");

	FF1_Key_Speck fpe;
	FF1_SetKey_Speck(&fpe, key16);
	FF1_Key_Speck ref_fpe;
	REF_FF1_SetKey_Speck(&ref_fpe, key16);
	printf("fpe=");
	for (uint32_t i = 0; i < 16; ++i) {
		uint32_t actual = smarm_fpe_permute(i, 16U, &fpe, 0x00112233U);
		uint32_t expected = REF_FF1Permute_Speck(i, 16U, &ref_fpe,
								 0x00112233U);
		assert(actual == expected);
		printf("%s%u", i ? "," : "", actual);
	}
	printf("\n");

	/* NS256 domains: 256 KiB, T=1, and the established block-size matrix. */
	static const uint32_t block_sizes[] = {64U, 128U, 256U, 512U,
							1024U, 2048U, 4096U};
	for (size_t b = 0; b < sizeof(block_sizes) / sizeof(block_sizes[0]); ++b) {
		uint32_t maxblocks = (256U * 1024U) / block_sizes[b];
		uint8_t seen[4096] = {0};
		for (uint32_t i = 0; i < maxblocks; ++i) {
			uint32_t actual = smarm_fpe_permute(i, maxblocks, &fpe,
								0x00112233U);
			uint32_t expected = REF_FF1Permute_Speck(i, maxblocks, &ref_fpe,
										0x00112233U);
			assert(actual == expected);
			assert(actual < maxblocks);
			assert(seen[actual] == 0U);
			seen[actual] = 1U;
		}
		for (uint32_t i = 0; i < maxblocks; ++i) {
			assert(seen[i] == 1U);
		}
		printf("fpe_block_size=%u blocks=%u PASS\n",
		       block_sizes[b], maxblocks);
	}

	/* Direct Speck regression against the separately compiled reference. */
	uint8_t plaintext[16], actual_ciphertext[16], expected_ciphertext[16];
	for (size_t i = 0; i < sizeof(plaintext); ++i) {
		plaintext[i] = (uint8_t)i;
	}
	SimSpk_Cipher actual_speck, expected_speck;
	assert(Speck_Init(&actual_speck, cfg_128_128, MODE_ECB, key16,
				  NULL, NULL) == 0);
	assert(REF_Speck_Init(&expected_speck, cfg_128_128, MODE_ECB, key16,
				      NULL, NULL) == 0);
	Speck_Encrypt_128(actual_speck.round_limit, actual_speck.key_schedule,
				 plaintext, actual_ciphertext);
	REF_Speck_Encrypt_128(expected_speck.round_limit,
				     expected_speck.key_schedule, plaintext,
				     expected_ciphertext);
	assert(memcmp(actual_ciphertext, expected_ciphertext,
			      sizeof(actual_ciphertext)) == 0);
	printf("speck128_regression=PASS\n");

	/* Final HMAC comparison over identical deterministic attested bytes. */
	static uint8_t attested[256U * 1024U];
	for (size_t i = 0; i < sizeof(attested); ++i) {
		attested[i] = (uint8_t)((i * 31U + 7U) & 0xFFU);
	}
	for (size_t b = 0; b < sizeof(block_sizes) / sizeof(block_sizes[0]); ++b) {
		uint32_t maxblocks = (256U * 1024U) / block_sizes[b];
		hmac_sha256 actual_hmac, expected_hmac;
		FF1_SetKey_Speck(&fpe, key16);
		REF_FF1_SetKey_Speck(&ref_fpe, key16);
		hmac_sha256_initialize(&actual_hmac, mac, sizeof(mac));
		REF_hmac_sha256_initialize(&expected_hmac, mac, sizeof(mac));
		for (uint32_t i = 0; i < maxblocks; ++i) {
			uint32_t actual = smarm_fpe_permute(i, maxblocks, &fpe,
								0x00112233U);
			uint32_t expected = REF_FF1Permute_Speck(i, maxblocks,
										&ref_fpe, 0x00112233U);
			assert(actual == expected);
			hmac_sha256_update(&actual_hmac,
					   attested + actual * block_sizes[b], block_sizes[b]);
			REF_hmac_sha256_update(&expected_hmac,
					       attested + expected * block_sizes[b], block_sizes[b]);
		}
		hmac_sha256_finalize(&actual_hmac, NULL, 0U);
		REF_hmac_sha256_finalize(&expected_hmac, NULL, 0U);
		assert(memcmp(actual_hmac.digest, expected_hmac.digest,
			      sizeof(actual_hmac.digest)) == 0);
		printf("hmac_block_size=%u PASS\n", block_sizes[b]);
	}

	/* Structural checks; expected bytes are recorded from the reference build. */
	for (int i = 0; i < 16; ++i) assert(original[i] >= 0 && original[i] < 16);
	for (int i = 0; i < 16; ++i)
		for (int j = i + 1; j < 16; ++j) assert(original[i] != original[j]);
	return 0;
}
