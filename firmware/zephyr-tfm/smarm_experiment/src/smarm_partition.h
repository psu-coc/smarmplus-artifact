/*
 * SMARM Partition Non-Secure client (AuthReq protocol).
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SMARM_PARTITION_H
#define SMARM_PARTITION_H

#include <stdint.h>
#include <stddef.h>
#include <psa/client.h>

#include "smarm_attest_api.h"

#define TFM_SMARM_SERVICE_SID      (0xFFFFF040U)
#define TFM_SMARM_SERVICE_VERSION  (1U)

#define SHA256_DIGEST_SIZE 32

/* Last challenge issued by the harness verifier (starts at 0). */
extern uint64_t g_ns_chal_ctr;

/* Derive the verifier k_req = HMAC(master, 0x02); idempotent. */
void smarm_attest_init_k_req(void);

/* req = { chal, HMAC(k_req, chal_be) } */
void smarm_attest_build_req(SECURE_AttestRequest_t *req, uint64_t chal);

/* ++g_ns_chal_ctr, then build the request for it. */
void smarm_attest_next_req(SECURE_AttestRequest_t *req);

/* Open the persistent connection; returns PSA_SUCCESS or the connect error. */
psa_status_t smarm_attest_open(void);

/*
 * One SECURE_ShuffledHMAC_secure() over PSA IPC. Returns the Secure rc and
 * fills report. A transport failure returns ATTEST_ERR_INTERNAL with the PSA
 * status in report->sau_config_avg_cycles.
 */
int32_t smarm_attest_call(uint8_t digest[ATTEST_DIGEST_SIZE],
			  const SECURE_AttestRequest_t *req,
			  SECURE_AttestReport_t *report);

#endif /* SMARM_PARTITION_H */
