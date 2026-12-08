/*
 * SMARM AuthReq request/report contract shared by the Non-Secure harness and
 * the TF-M Secure partition.
 *
 * Mirrors FreeRTOS feat/smarm-auth-req @ 6380be7 Secure_nsclib/secure_nsc.h.
 * Transport differences (PSA IPC instead of a CMSE NSC entry):
 *  - attest_phase_ptr is not carried: a Non-Secure pointer cannot cross the
 *    PSA IPC boundary.
 *  - rc carries the SECURE_ShuffledHMAC_secure() return code; the PSA reply
 *    status only reports transport errors.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef SMARM_ATTEST_API_H
#define SMARM_ATTEST_API_H

#include <stdint.h>

#define ATTEST_CHAL_SIZE              8U
#define ATTEST_TOKEN_SIZE             32U
#define ATTEST_DIGEST_SIZE            32U

#define ATTEST_OK                     ((int32_t)0)
#define ATTEST_ERR_CMSE_DIGEST        ((int32_t)-1)
#define ATTEST_ERR_CMSE_REQ           ((int32_t)-2)
#define ATTEST_ERR_INTERNAL           ((int32_t)-3)
#define ATTEST_ERR_DMA                ((int32_t)-4)
#define ATTEST_ERR_REENT              ((int32_t)-5)
#define ATTEST_ERR_AUTH               ((int32_t)-7)

#define ATTEST_CMSE_DIGEST_FAIL_CODE  0xBAD00001U
#define ATTEST_CMSE_REQ_FAIL_CODE     0xBAD00002U
#define ATTEST_INTERNAL_FAIL_CODE     0xBAD00003U
#define ATTEST_DMA_GUARD_FAIL_CODE    0xBAD00004U
#define ATTEST_REENT_REJECT_CODE      0xBAD00005U
#define ATTEST_AUTH_FAIL_CODE         0xBAD00007U

#define KDF_LABEL_PRP                 ((uint8_t)0x00)
#define KDF_LABEL_MAC                 ((uint8_t)0x01)
#define KDF_LABEL_REQ                 ((uint8_t)0x02)

typedef struct {
	uint64_t chal;
	uint8_t  token[ATTEST_TOKEN_SIZE];
} SECURE_AttestRequest_t;

typedef struct {
	int32_t  rc;
	uint32_t sau_config_avg_cycles;
	uint32_t t_disabled_avg_cycles;
	uint32_t t_disabled_max_cycles;
} SECURE_AttestReport_t;

#endif /* SMARM_ATTEST_API_H */
