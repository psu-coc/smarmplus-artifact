/**
 * Validation-only Non-Secure DMA helper for ATTEST_DMA_GUARD tests.
 * Enabled solely when ATTEST_DMA_GUARD_TEST==1. Default builds exclude this path.
 *
 * Leaves DMA1 Channel1 EN=1 with CNDTR=0 (no active transfer / no Secure write).
 */
#ifndef ATTEST_DMA_GUARD_TEST_H
#define ATTEST_DMA_GUARD_TEST_H

#include "attest_overhead_cfg.h"

#if ATTEST_DMA_GUARD_TEST

#include "stm32l5xx_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

static uint32_t s_dma_guard_test_src;
static uint32_t s_dma_guard_test_dst;

/**
 * Enable DMA1 Channel1 with a harmless MEM2MEM configuration and CNDTR=0 so
 * CCR.EN stays set without performing a transfer. Does not touch Secure memory
 * or the attested flash window.
 */
static inline void attest_dma_guard_test_enable_ns_channel(void)
{
  __HAL_RCC_DMA1_CLK_ENABLE();

  /* Ensure channel is stopped before programming. */
  DMA1_Channel1->CCR = 0U;
  __DSB();

  s_dma_guard_test_src = 0U;
  s_dma_guard_test_dst = 0U;
  DMA1_Channel1->CPAR  = (uint32_t)&s_dma_guard_test_src;
  DMA1_Channel1->CM0AR = (uint32_t)&s_dma_guard_test_dst;
  DMA1_Channel1->CNDTR = 0U; /* no data motion while EN=1 */
  /* MEM2MEM, 32-bit, no interrupts, EN=1 */
  DMA1_Channel1->CCR =
      DMA_CCR_MEM2MEM | DMA_CCR_DIR | DMA_CCR_PSIZE_1 | DMA_CCR_MSIZE_1 | DMA_CCR_EN;
  __DSB();
}

/** Clear DMA1 Channel1 after a validation probe. */
static inline void attest_dma_guard_test_disable_ns_channel(void)
{
  DMA1_Channel1->CCR = 0U;
  DMA1_Channel1->CNDTR = 0U;
  DMA1_Channel1->CPAR = 0U;
  DMA1_Channel1->CM0AR = 0U;
  __DSB();
}

static inline int attest_dma_guard_test_channel_is_enabled(void)
{
  return ((DMA1_Channel1->CCR & DMA_CCR_EN) != 0U) ? 1 : 0;
}

#ifdef __cplusplus
}
#endif

#endif /* ATTEST_DMA_GUARD_TEST */

#endif /* ATTEST_DMA_GUARD_TEST_H */
