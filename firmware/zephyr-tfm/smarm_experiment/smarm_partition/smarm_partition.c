/*
 * SMARM Secure Partition (TF-M Application RoT, IPC model).
 *
 * Port of FreeRTOS feat/smarm-auth-req @ 6380be7 Secure/Src/secure_nsc.c,
 * SECURE_Attest_Init() + SECURE_ShuffledHMAC_secure(), baseline SMARM path
 * over the 256 KiB Non-Secure image at 0x08040000.
 *
 * Transport mapping (CMSE NSC -> PSA IPC):
 *   in_vec[0]  = SECURE_AttestRequest_t       (CMSE req check   -> in_size)
 *   out_vec[0] = 32-byte digest               (CMSE digest check -> out_size)
 *   out_vec[1] = SECURE_AttestReport_t        (rc + report fields)
 * TF-M serialises messages to this partition, so the PRIMASK reentrancy
 * guard of the NSC entry has no IPC equivalent.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "psa/service.h"
#include "psa_manifest/tfm_smarm_partition.h"
#include "../crypto/smarm_config.h"
#include "../crypto/smarm_attest_api.h"
#include "../crypto/smarm_crypto.h"
#include "../crypto/hmac-sha256/hmac-sha256.h"
#include "../crypto/speck/ff1_speck.h"

#define BLOCK_SIZE  ((int)ATTEST_BLOCK_SIZE)
#define TOTAL_SIZE  ((int)SMARM_NS256_SIZE_BYTES)
#define BLOCKS      (TOTAL_SIZE / BLOCK_SIZE)

static const uint8_t *const real_memory = (const uint8_t *)SMARM_NS256_BASE;

/*
 * Dummy evaluation master key (NOT a production secret).
 * Matches FreeRTOS 6380be7 / ZEPHYR_PORTING_SPEC.md section 2.1 so Secure
 * and Non-Secure derive the same k_req / k_prp / k_mac for lab measurements.
 */
static const uint8_t key[] = "MySecureKey123";

#define __disable_irq() __asm volatile("cpsid i" : : : "memory")
#define __enable_irq()  __asm volatile("cpsie i" : : : "memory")

#define SMARM_DEMCR        (*(volatile uint32_t *)0xE000EDFCU)
#define SMARM_DEMCR_TRCENA (1UL << 24)
#define SMARM_DWT_CTRL     (*(volatile uint32_t *)0xE0001000U)
#define SMARM_DWT_CYCCNT   (*(volatile uint32_t *)0xE0001004U)

static hmac_sha256 hmac;
static uint8_t s_k_prp[SMARM_SHA256_SIZE];
static uint8_t s_k_mac[SMARM_SHA256_SIZE];
static uint8_t s_k_req[SMARM_SHA256_SIZE];
static uint64_t s_attest_ctr;
static uint32_t s_attest_keys_ready;

#if ATTEST_SHUFFLE_MODE == SMARM_MODE_ORIGINAL
static int indices[BLOCKS];
#elif ATTEST_SHUFFLE_MODE == SMARM_MODE_PRNG
static uint8_t rtsmarm_used_bits[(BLOCKS + 7) / 8];
#else
static FF1_Key_Speck s_ff1_speck_key;
#endif

/*
 * CYCCNT is not reset here (6380be7 zeroes it): only differences are used,
 * and the Non-Secure harnesses read the same free-running counter.
 */
static void attest_enable_dwt(void)
{
	SMARM_DEMCR |= SMARM_DEMCR_TRCENA;
	SMARM_DWT_CTRL |= 1UL;
}

#if ATTEST_DMA_GUARD
/* DMA1/DMA2 Channel1..8 CCR through the Secure (*_S) alias, as 6380be7. */
#define SMARM_DMA1_BASE_S  0x50020000U
#define SMARM_DMA2_BASE_S  0x50020400U
#define SMARM_DMA_CH_CCR(base, ch) \
	(*(volatile const uint32_t *)((base) + 0x08U + 0x14U * ((ch) - 1U)))
#define SMARM_DMA_CCR_EN   0x1U

static uint32_t attest_dma_en_mask(void)
{
	uint32_t mask = 0U;
	for (uint32_t ch = 1U; ch <= 8U; ch++) {
		if ((SMARM_DMA_CH_CCR(SMARM_DMA1_BASE_S, ch) & SMARM_DMA_CCR_EN) != 0U) {
			mask |= 1UL << (ch - 1U);
		}
		if ((SMARM_DMA_CH_CCR(SMARM_DMA2_BASE_S, ch) & SMARM_DMA_CCR_EN) != 0U) {
			mask |= 1UL << (ch + 7U);
		}
	}
	return mask;
}

static int attest_dma_any_channel_enabled(void)
{
	return (attest_dma_en_mask() != 0U) ? 1 : 0;
}
#endif

static void report_fail(uint8_t *digest, SECURE_AttestReport_t *report,
			int32_t rc, uint32_t code)
{
	memset(digest, 0, ATTEST_DIGEST_SIZE);
	report->rc = rc;
	report->sau_config_avg_cycles = code;
	report->t_disabled_avg_cycles = 0U;
	report->t_disabled_max_cycles = 0U;
}

static void SECURE_Attest_Init(void)
{
	smarm_kdf_derive_32(s_k_prp, key, strlen((const char *)key), KDF_LABEL_PRP);
	smarm_kdf_derive_32(s_k_mac, key, strlen((const char *)key), KDF_LABEL_MAC);
	smarm_kdf_derive_32(s_k_req, key, strlen((const char *)key), KDF_LABEL_REQ);
	s_attest_ctr = 0U;
	s_attest_keys_ready = 1U;
}

static int attest_auth_req(const uint8_t k_req[SMARM_SHA256_SIZE], uint64_t chal,
			   const uint8_t chal_be[ATTEST_CHAL_SIZE],
			   const uint8_t token[ATTEST_TOKEN_SIZE], uint64_t ctr)
{
	uint8_t expected[SMARM_SHA256_SIZE];
	uint8_t diff;

	if (chal <= ctr) {
		return 0;
	}
	smarm_auth_token(expected, k_req, chal_be);
	diff = smarm_ct_memcmp_32(expected, token);
	memset(expected, 0, sizeof(expected));
	return (diff == 0U) ? 1 : 0;
}

/* UpdateCounter(ctr, chal): monotonic counter becomes the accepted challenge. */
static void attest_update_counter(uint64_t *ctr, uint64_t chal)
{
	*ctr = chal;
}

static int32_t SECURE_ShuffledHMAC_secure(uint8_t *out_digest,
					  const SECURE_AttestRequest_t *req_s,
					  SECURE_AttestReport_t *report)
{
	uint8_t chal_be[ATTEST_CHAL_SIZE];
	uint8_t key16[SMARM_AES128_SIZE];
	uint8_t iv16[SMARM_AES128_SIZE];
	uint64_t tdis_cycles_total = 0U;
	uint32_t tdis_windows = 0U;
	uint32_t tdis_max = 0U;
#if ATTEST_DMA_GUARD
	uint32_t dma_guard_check_cycles = 0U;
#endif

	smarm_encode_chal_be(req_s->chal, chal_be);

	/* Keys come from boot-time init only; re-init would roll s_attest_ctr back. */
	if (s_attest_keys_ready == 0U) {
		report_fail(out_digest, report, ATTEST_ERR_INTERNAL, 0U);
		return ATTEST_ERR_INTERNAL;
	}

	/* AuthReq precedes seed/bitmap/FFX/HMAC setup; failure leaves ctr unchanged. */
	if (!attest_auth_req(s_k_req, req_s->chal, chal_be, req_s->token, s_attest_ctr)) {
		report_fail(out_digest, report, ATTEST_ERR_AUTH, ATTEST_AUTH_FAIL_CODE);
		return ATTEST_ERR_AUTH;
	}
	/*
	 * UpdateCounter(ctr, chal): advance the monotonic counter immediately after
	 * AuthReq succeeds and before seed/permutation/PRNG/FFX init or block hashing
	 * (Algorithms 1--3). Failed AuthReq leaves ctr unchanged (above).
	 */
	attest_update_counter(&s_attest_ctr, req_s->chal);

	smarm_derive_challenge_material(key16, iv16, s_k_prp, chal_be, ATTEST_CHAL_SIZE);
	attest_enable_dwt();

	hmac_sha256_initialize(&hmac, s_k_mac, SMARM_SHA256_SIZE);
	hmac_sha256_update(&hmac, chal_be, ATTEST_CHAL_SIZE);

	for (uint32_t pass = 0U; pass < ATTEST_PASSES; pass++) {
#if ATTEST_SHUFFLE_MODE == SMARM_MODE_ORIGINAL
		uint8_t iv_pass[SMARM_AES128_SIZE];
		for (int i = 0; i < BLOCKS; i++) {
			indices[i] = i;
		}
		memcpy(iv_pass, iv16, sizeof(iv_pass));
		iv_pass[0] ^= (uint8_t)pass;
		smarm_original_shuffle(indices, BLOCKS, key16, iv_pass);
#elif ATTEST_SHUFFLE_MODE == SMARM_MODE_PRNG
		struct smarm_ctr_prng prng;
		struct smarm_used_bits used = {
			.bits = rtsmarm_used_bits,
			.bit_count = BLOCKS,
		};
		uint8_t iv_pass_prng[SMARM_AES128_SIZE];
		memcpy(iv_pass_prng, iv16, sizeof(iv_pass_prng));
		iv_pass_prng[0] ^= (uint8_t)pass;
		smarm_ctr_prng_init(&prng, key16, iv_pass_prng);
		smarm_used_bits_clear(&used);
#else
		/* Low 32 bits of the monotonic chal so the tweak varies every round. */
		uint32_t ff1_tweak = ((uint32_t)req_s->chal) ^ pass;
		FF1_SetKey_Speck(&s_ff1_speck_key, key16);
#endif

		for (int i = 0; i < BLOCKS; i++) {
			const uint8_t *blk;
#if ATTEST_SHUFFLE_MODE == SMARM_MODE_ORIGINAL
			blk = &real_memory[(size_t)indices[i] * BLOCK_SIZE];
#elif ATTEST_SHUFFLE_MODE == SMARM_MODE_PRNG
			{
				int remaining = BLOCKS - i;
				int k = smarm_prng_uniform(&prng, remaining);
				int idx = smarm_used_bits_find_kth_zero(&used, k);
				if (k < 0 || idx < 0) {
					memset(&hmac, 0, sizeof(hmac));
					report_fail(out_digest, report, ATTEST_ERR_INTERNAL,
						    ATTEST_INTERNAL_FAIL_CODE);
					return ATTEST_ERR_INTERNAL;
				}
				smarm_used_bits_set(&used, idx);
				blk = &real_memory[(size_t)idx * BLOCK_SIZE];
			}
#else
			{
				uint32_t idx = smarm_fpe_permute((uint32_t)i, (uint32_t)BLOCKS,
								 &s_ff1_speck_key, ff1_tweak);
				if (idx >= (uint32_t)BLOCKS) {
					memset(&hmac, 0, sizeof(hmac));
					report_fail(out_digest, report, ATTEST_ERR_INTERNAL,
						    ATTEST_INTERNAL_FAIL_CODE);
					return ATTEST_ERR_INTERNAL;
				}
				blk = &real_memory[(size_t)idx * BLOCK_SIZE];
			}
#endif
			{
				uint32_t t0;
				uint32_t t1;
				uint32_t dt;

				__disable_irq();
				t0 = SMARM_DWT_CYCCNT;
#if ATTEST_DMA_GUARD
				{
					uint32_t c0 = SMARM_DWT_CYCCNT;
					int dma_busy = attest_dma_any_channel_enabled();
					uint32_t c1 = SMARM_DWT_CYCCNT;
					if (dma_guard_check_cycles == 0U) {
						dma_guard_check_cycles = c1 - c0;
					}
					if (dma_busy) {
						__enable_irq();
						memset(&hmac, 0, sizeof(hmac));
						report_fail(out_digest, report, ATTEST_ERR_DMA,
							    ATTEST_DMA_GUARD_FAIL_CODE);
						return ATTEST_ERR_DMA;
					}
				}
#endif
				hmac_sha256_update(&hmac, blk, BLOCK_SIZE);
				t1 = SMARM_DWT_CYCCNT;
				__enable_irq();
				dt = t1 - t0;
				tdis_cycles_total += (uint64_t)dt;
				tdis_windows++;
				if (dt > tdis_max) {
					tdis_max = dt;
				}
			}
		}
	}

	hmac_sha256_finalize(&hmac, NULL, 0);
	memcpy(out_digest, hmac.digest, ATTEST_DIGEST_SIZE);
	memset(&hmac, 0, sizeof(hmac));

	report->rc = ATTEST_OK;
#if ATTEST_DMA_GUARD
	/* Reused field: DWT cycles of the first all-clear DMA check. */
	report->sau_config_avg_cycles = dma_guard_check_cycles;
#else
	report->sau_config_avg_cycles = 0U;
#endif
	report->t_disabled_avg_cycles = (tdis_windows > 0U)
		? (uint32_t)(tdis_cycles_total / (uint64_t)tdis_windows) : 0U;
	report->t_disabled_max_cycles = tdis_max;
	return ATTEST_OK;
}

static psa_status_t tfm_smarm_attest_ipc(psa_msg_t *msg)
{
	SECURE_AttestRequest_t req_s;
	SECURE_AttestReport_t report;
	uint8_t digest[ATTEST_DIGEST_SIZE];

	if (msg->out_size[1] != sizeof(report)) {
		return PSA_ERROR_INVALID_ARGUMENT;
	}

	memset(&report, 0, sizeof(report));
	memset(digest, 0, sizeof(digest));

	if (msg->out_size[0] != ATTEST_DIGEST_SIZE) {
		report.rc = ATTEST_ERR_CMSE_DIGEST;
		report.sau_config_avg_cycles = ATTEST_CMSE_DIGEST_FAIL_CODE;
	} else if (msg->in_size[0] != sizeof(req_s) ||
		   psa_read(msg->handle, 0, &req_s, sizeof(req_s)) != sizeof(req_s)) {
		report.rc = ATTEST_ERR_CMSE_REQ;
		report.sau_config_avg_cycles = ATTEST_CMSE_REQ_FAIL_CODE;
		psa_write(msg->handle, 0, digest, sizeof(digest));
	} else {
		(void)SECURE_ShuffledHMAC_secure(digest, &req_s, &report);
		psa_write(msg->handle, 0, digest, sizeof(digest));
	}

	psa_write(msg->handle, 1, &report, sizeof(report));
	memset(digest, 0, sizeof(digest));
	return PSA_SUCCESS;
}

typedef psa_status_t (*smarm_func_t)(psa_msg_t *);

static void smarm_signal_handle(psa_signal_t signal, smarm_func_t pfn)
{
	psa_status_t status;
	psa_msg_t msg;

	status = psa_get(signal, &msg);
	switch (msg.type) {
	case PSA_IPC_CONNECT:
		psa_reply(msg.handle, PSA_SUCCESS);
		break;
	case PSA_IPC_CALL:
		status = pfn(&msg);
		psa_reply(msg.handle, status);
		break;
	case PSA_IPC_DISCONNECT:
		psa_reply(msg.handle, PSA_SUCCESS);
		break;
	default:
		psa_panic();
	}
}

psa_status_t tfm_smarm_req_mngr_init(void)
{
	psa_signal_t signals = 0;

	SECURE_Attest_Init();

	while (1) {
		signals = psa_wait(PSA_WAIT_ANY, PSA_BLOCK);

		if (signals & TFM_SMARM_SERVICE_SIGNAL) {
			smarm_signal_handle(TFM_SMARM_SERVICE_SIGNAL,
					    tfm_smarm_attest_ipc);
		} else {
			psa_panic();
		}
	}

	return PSA_ERROR_SERVICE_FAILURE;
}
