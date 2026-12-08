/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    Secure_nsclib/secure_nsc.h
  * @author  MCD Application Team
  * @brief   Header for secure non-secure callable APIs list
  ******************************************************************************
  */
/* USER CODE END Header */

/* USER CODE BEGIN Non_Secure_CallLib_h */
#ifndef SECURE_NSC_H
#define SECURE_NSC_H

#include <stdint.h>
#include <stddef.h>
#include "attest_overhead_cfg.h"

extern void *pSecureFaultCallback;
extern void *pSecureErrorCallback;

typedef enum
{
  SECURE_FAULT_CB_ID     = 0x00U,
  GTZC_ERROR_CB_ID       = 0x01U
} SECURE_CallbackIDTypeDef;

/**
 * Written by Secure into NS RAM.
 * t_disabled_*: DWT CYCCNT span of each IRQ-off window (PRIMASK) in this round.
 *   Baseline = HMAC-update per block; Snap = memcpy per block;
 *   Guard = each SAU lock and each SAU unlock (hash runs with IRQs on).
 * sau_config_avg_cycles: Guard only — mean of (lock+unlock) cycles per block
 *   (legacy FAR log field; 0 for Baseline/Snap).
 */
typedef struct {
  uint32_t sau_config_avg_cycles;
  uint32_t t_disabled_avg_cycles;
  uint32_t t_disabled_max_cycles;
  volatile uint32_t *attest_phase_ptr;
} SECURE_AttestReport_t;

#define ATTEST_CHAL_SIZE              8U
#define ATTEST_TOKEN_SIZE             32U

/* Return codes for SECURE_ShuffledHMAC_secure(). */
#define ATTEST_OK                     ((int32_t)0)
#define ATTEST_ERR_CMSE_DIGEST        ((int32_t)-1)
#define ATTEST_ERR_CMSE_REQ           ((int32_t)-2)
#define ATTEST_ERR_INTERNAL           ((int32_t)-3)
#define ATTEST_ERR_DMA                ((int32_t)-4)
#define ATTEST_ERR_REENT              ((int32_t)-5)
#define ATTEST_ERR_AUTH               ((int32_t)-7)

/* Legacy/UART error markers written into report->sau_config_avg_cycles. */
#define ATTEST_CMSE_DIGEST_FAIL_CODE  0xBAD00001U
#define ATTEST_CMSE_REQ_FAIL_CODE     0xBAD00002U
#define ATTEST_INTERNAL_FAIL_CODE     0xBAD00003U
#define ATTEST_DMA_GUARD_FAIL_CODE    0xBAD00004U
#define ATTEST_REENT_REJECT_CODE      0xBAD00005U
#define ATTEST_AUTH_FAIL_CODE         0xBAD00007U

/**
 * Attestation request passed from Non-Secure to Secure NSC.
 *   chal:  monotonically increasing 64-bit counter (serialized big-endian for HMAC)
 *   token: HMAC-SHA256(k_req, chal_be)
 */
typedef struct {
  uint64_t chal;
  uint8_t  token[ATTEST_TOKEN_SIZE];
} SECURE_AttestRequest_t;

void SECURE_RegisterCallback(SECURE_CallbackIDTypeDef CallbackId, void *func);
void SECURE_LEDToggle(void);
/* NSC entry: at most 4 arguments (Arm CMSE — no stack args). */
int32_t SECURE_ShuffledHMAC_secure(uint8_t *out_digest,
                                   const SECURE_AttestRequest_t *req,
                                   SECURE_AttestReport_t *report);

#if ATTEST_DMA_GTZC_PROBE
/**
 * Validation-only GTZC / DMA enable-bit probe (ATTEST_DMA_GTZC_PROBE=1).
 * Filled by SECURE_DmaGtzcProbe into Non-Secure RAM.
 */
typedef struct {
  uint32_t tzsc_cr;        /* raw GTZC_TZSC->CR */
  uint32_t seccfgr1;       /* raw GTZC_TZSC->SECCFGR1 */
  uint32_t seccfgr2;       /* raw GTZC_TZSC->SECCFGR2 */
  uint32_t privcfgr1;      /* raw GTZC_TZSC->PRIVCFGR1 */
  uint32_t privcfgr2;      /* raw GTZC_TZSC->PRIVCFGR2 */
  uint32_t seccfgr2_impl;  /* TZSC_SECCFGR2 implemented-bit mask (HAL) */
  uint32_t rcc_ahb1secsr;  /* RCC->AHB1SECSR (DMA1/DMA2/DMAMUX1 SECF bits) */
  uint32_t dma1_ch1_ccr;   /* DMA1_Channel1 CCR via selected alias (SECM/EN) */
  uint32_t get_status;     /* bit8: HAL GetConfig(DMA1) rejected (expected) */
  uint32_t en_mask;        /* bit i = CCR.EN for scanned channel i (0..15) */
  uint32_t alias_mode;     /* 0 = *_S (TEST=0), 1 = *_NS (TEST=1) */
  uint32_t channel_count;  /* number of channels scanned (expect 16) */
  uint32_t tzsc_base;      /* GTZC_TZSC_S base address used for the read */
} SECURE_DmaGtzcProbe_t;

void SECURE_DmaGtzcProbe(SECURE_DmaGtzcProbe_t *out);
#endif /* ATTEST_DMA_GTZC_PROBE */

#endif /* SECURE_NSC_H */
/* USER CODE END Non_Secure_CallLib_h */
