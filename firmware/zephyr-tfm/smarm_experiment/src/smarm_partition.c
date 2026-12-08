/*
 * SMARM Partition Non-Secure client (AuthReq protocol).
 *
 * Verifier-side test-harness helpers ported from FreeRTOS 6380be7
 * NonSecure/Src/main.c (ns_attest_*). Tokens are always built outside the
 * timed window so verifier work does not perturb runtime or FAR.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <tfm_ns_interface.h>
#include "smarm_partition.h"
#include "psa/client.h"
#include "hmac-sha256.h"

/*
 * Dummy evaluation master key (NOT a production secret).
 * Must match the Secure partition key so AuthReq tokens verify in lab runs.
 */
static const uint8_t ns_verifier_master_key[] = "MySecureKey123";
static uint8_t g_ns_k_req[32];
static uint32_t g_ns_k_req_ready;
uint64_t g_ns_chal_ctr;

static psa_handle_t g_attest_handle = PSA_NULL_HANDLE;

static void ns_attest_encode_chal_be(uint64_t chal, uint8_t out_be[ATTEST_CHAL_SIZE])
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

void smarm_attest_init_k_req(void)
{
	if (g_ns_k_req_ready != 0U) {
		return;
	}
	hmac_sha256 h;
	uint8_t lab = KDF_LABEL_REQ;

	hmac_sha256_initialize(&h, ns_verifier_master_key,
			       strlen((const char *)ns_verifier_master_key));
	hmac_sha256_update(&h, &lab, 1);
	hmac_sha256_finalize(&h, NULL, 0);
	memcpy(g_ns_k_req, h.digest, sizeof(g_ns_k_req));
	g_ns_k_req_ready = 1U;
}

void smarm_attest_build_req(SECURE_AttestRequest_t *req, uint64_t chal)
{
	uint8_t chal_be[ATTEST_CHAL_SIZE];
	hmac_sha256 h;

	smarm_attest_init_k_req();
	req->chal = chal;
	ns_attest_encode_chal_be(chal, chal_be);
	hmac_sha256_initialize(&h, g_ns_k_req, sizeof(g_ns_k_req));
	hmac_sha256_update(&h, chal_be, ATTEST_CHAL_SIZE);
	hmac_sha256_finalize(&h, NULL, 0);
	memcpy(req->token, h.digest, ATTEST_TOKEN_SIZE);
}

void smarm_attest_next_req(SECURE_AttestRequest_t *req)
{
	g_ns_chal_ctr++;
	smarm_attest_build_req(req, g_ns_chal_ctr);
}

psa_status_t smarm_attest_open(void)
{
	if (PSA_HANDLE_IS_VALID(g_attest_handle)) {
		return PSA_SUCCESS;
	}
	g_attest_handle = psa_connect(TFM_SMARM_SERVICE_SID, TFM_SMARM_SERVICE_VERSION);
	if (!PSA_HANDLE_IS_VALID(g_attest_handle)) {
		psa_status_t err = (psa_status_t)g_attest_handle;

		g_attest_handle = PSA_NULL_HANDLE;
		return (err != PSA_SUCCESS) ? err : PSA_ERROR_GENERIC_ERROR;
	}
	return PSA_SUCCESS;
}

int32_t smarm_attest_call(uint8_t digest[ATTEST_DIGEST_SIZE],
			  const SECURE_AttestRequest_t *req,
			  SECURE_AttestReport_t *report)
{
	psa_status_t status = smarm_attest_open();

	if (status == PSA_SUCCESS) {
		psa_invec in_vec[] = {
			{ .base = req, .len = sizeof(*req) },
		};
		psa_outvec out_vec[] = {
			{ .base = digest, .len = ATTEST_DIGEST_SIZE },
			{ .base = report, .len = sizeof(*report) },
		};

		status = psa_call(g_attest_handle, PSA_IPC_CALL, in_vec, IOVEC_LEN(in_vec),
				  out_vec, IOVEC_LEN(out_vec));
	}
	if (status != PSA_SUCCESS) {
		memset(digest, 0, ATTEST_DIGEST_SIZE);
		report->rc = ATTEST_ERR_INTERNAL;
		report->sau_config_avg_cycles = (uint32_t)status;
		report->t_disabled_avg_cycles = 0U;
		report->t_disabled_max_cycles = 0U;
		return ATTEST_ERR_INTERNAL;
	}
	return report->rc;
}
