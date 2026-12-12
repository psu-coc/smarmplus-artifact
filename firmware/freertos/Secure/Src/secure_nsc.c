/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    Secure/Src/secure_nsc.c
  * @author  MCD Application Team
  * @brief   This file contains the non-secure callable APIs (secure world)
  ******************************************************************************
  */
/* USER CODE END Header */

/* USER CODE BEGIN Non_Secure_CallLib */
/* Includes ------------------------------------------------------------------*/

#include "main.h"
#include "secure_nsc.h"
#include <stdio.h>
#include "secure_port_macros.h"
#include <string.h>
#include "Crypto/hmac-sha256/hmac-sha256.h"
//#include "aes-gcm/aes.h"   // รวม AES CBC, CTR, ECB ไว้หมด
#include "Aesnew/aes.h"
#include "arm_cmse.h"
#if ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_FPE
#include "Speck/ff1_speck.h"
#endif

#define SHA256_DIGEST_SIZE 32
#define BLOCK_SIZE ATTEST_BLOCK_SIZE
/*
 * Attested window (all three modes):
 *   ATTEST_FAULT_DEMO=1: |M|=256 KiB @ 0x08040000 (Guard Q3 demo; live NS XIP)
 *   ATTEST_NS_256K_REGION=1: |M|=256 KiB @ 0x08040000..0x0807FFFF (primary NS)
 *   ATTEST_TABLE_I_REGION=1: |M|=512 KiB @ 0x08000000..0x0807FFFF (historical)
 *   else: |M|=128 KiB @ 0x08060000..0x0807FFFF (FAR / Wheel default)
 *
 * Single shuffled traversal (ATTEST_PASSES = 1) unless otherwise noted.
 *
 * Professor lock sequence (Guard only):
 *   disable IRQ; DSB; SAU->CTRL disable; configure regions 6/7;
 *   SAU->CTRL enable; DSB; ISB; enable IRQ — then HMAC with IRQ on.
 */
#if ATTEST_FAULT_DEMO
#define ATTEST_DATA_BASE   0x08040000U
#define TOTAL_SIZE         0x40000U      /* 256 KiB = entire NS flash bank */
#elif ATTEST_NS_256K_REGION
#define ATTEST_DATA_BASE   0x08040000U
#define TOTAL_SIZE         0x40000U      /* 256 KiB Non-Secure flash only */
#elif ATTEST_TABLE_I_REGION
#define ATTEST_DATA_BASE   0x08000000U
#define TOTAL_SIZE         0x80000U      /* 512 KiB Access Table I window */
#else
#define ATTEST_DATA_BASE   0x08060000U
#define TOTAL_SIZE         0x20000U      /* 128 KiB pure Guard / FAR window */
#endif
#define ATTEST_PASSES      1U
#define BLOCKS             (TOTAL_SIZE / BLOCK_SIZE)

#define SAU_LOCK_BASE      ATTEST_DATA_BASE
#define SAU_LOCK_SIZE      TOTAL_SIZE
#define SAU_LOCK_END       (SAU_LOCK_BASE + SAU_LOCK_SIZE)

#define SAU_DATA_REGION_A  6U
#define SAU_DATA_REGION_B  7U

#if (BLOCK_SIZE < 32U) || ((BLOCK_SIZE & 31U) != 0U)
#error BLOCK_SIZE must be a multiple of the SAU 32-byte granule
#endif
#if ((ATTEST_DATA_BASE & 31U) != 0U) || ((TOTAL_SIZE & 31U) != 0U)
#error attestation window must be 32-byte aligned
#endif
#if (TOTAL_SIZE % BLOCK_SIZE) != 0U
#error TOTAL_SIZE must be divisible by BLOCK_SIZE
#endif
#if (ATTEST_PASSES < 1U)
#error ATTEST_PASSES must be >= 1
#endif

/* DWT CYCCNT keeps counting while PRIMASK masks IRQs — used for t_disabled. */
static void attest_enable_dwt(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

#if USE_SAU_APPROACH

/* Program one enabled Non-Secure SAU region [start, end_inclusive]. */
static void sau_program_ns_region(uint32_t rnr, uint32_t start, uint32_t end_inclusive)
{
    SAU->RNR  = rnr;
    SAU->RBAR = start & SAU_RBAR_BADDR_Msk;
    SAU->RLAR = (end_inclusive & SAU_RLAR_LADDR_Msk) | SAU_RLAR_ENABLE_Msk;
}

static void sau_disable_region(uint32_t rnr)
{
    SAU->RNR  = rnr;
    SAU->RBAR = 0U;
    SAU->RLAR = 0U;
}

/* True if the whole block lies in the SAU-lockable NS data window. */
static int block_in_sau_lock_window(const uint8_t *blk)
{
    const uint32_t start = (uint32_t)blk;
    const uint32_t end   = start + (uint32_t)BLOCK_SIZE;
    return (start >= SAU_LOCK_BASE) && (end <= SAU_LOCK_END);
}

/* Program R6/R7 only over the lockable NS data window (not full |M|). */
static void sau_program_cover_window_ns(void)
{
    sau_program_ns_region(SAU_DATA_REGION_A,
                          SAU_LOCK_BASE,
                          SAU_LOCK_END - 1U);
    sau_disable_region(SAU_DATA_REGION_B);
}

/*
 * Leave [blk, blk+BLOCK_SIZE) uncovered → Secure by default;
 * rest of the *lock* window stays NS via R6/R7.
 */
static void sau_program_hole_for_block(const uint8_t *blk)
{
    const uint32_t hole_start = (uint32_t)blk;
    const uint32_t hole_end   = hole_start + (uint32_t)BLOCK_SIZE;
    const uint32_t win_start  = SAU_LOCK_BASE;
    const uint32_t win_end    = SAU_LOCK_END;

    const uint32_t left_start  = win_start;
    const uint32_t left_end_ex = hole_start;
    const uint32_t right_start = hole_end;
    const uint32_t right_end_ex = win_end;

    const int have_left  = (left_end_ex > left_start);
    const int have_right = (right_end_ex > right_start);

    if (have_left && have_right) {
        sau_program_ns_region(SAU_DATA_REGION_A, left_start, left_end_ex - 1U);
        sau_program_ns_region(SAU_DATA_REGION_B, right_start, right_end_ex - 1U);
    } else if (have_left) {
        sau_program_ns_region(SAU_DATA_REGION_A, left_start, left_end_ex - 1U);
        sau_disable_region(SAU_DATA_REGION_B);
    } else if (have_right) {
        sau_program_ns_region(SAU_DATA_REGION_A, right_start, right_end_ex - 1U);
        sau_disable_region(SAU_DATA_REGION_B);
    } else {
        sau_disable_region(SAU_DATA_REGION_A);
        sau_disable_region(SAU_DATA_REGION_B);
    }
}

/*
 * Professor / AN lock sequence: finish prior accesses, toggle SAU, program, barriers.
 * Returns DWT cycle span of the full sequence (for SAU_config_avg_cycles).
 */
static uint32_t sau_apply_configuration_locked(int lock_block, const uint8_t *blk)
{
    uint32_t t0;
    uint32_t t1;

    __disable_irq();
    t0 = DWT->CYCCNT;
    __DSB();
    SAU->CTRL &= ~SAU_CTRL_ENABLE_Msk;
    __DSB();
    if (lock_block) {
        sau_program_hole_for_block(blk);
    } else {
        sau_program_cover_window_ns();
    }
    SAU->CTRL |= SAU_CTRL_ENABLE_Msk;
    __DSB();
    __ISB();
    t1 = DWT->CYCCNT;
    __enable_irq();
    return (t1 - t0);
}

static uint32_t sau_memory_lock_block(const uint8_t *blk)
{
    return sau_apply_configuration_locked(1, blk);
}

static uint32_t sau_memory_unlock_window(void)
{
    return sau_apply_configuration_locked(0, NULL);
}

static void sau_cover_data_window_ns(void)
{
    (void)sau_memory_unlock_window();
}
#endif /* USE_SAU_APPROACH */

/* Global variables ----------------------------------------------------------*/
void *pSecureFaultCallback = NULL;   /* Pointer to secure fault callback in Non-secure */
void *pSecureErrorCallback = NULL;   /* Pointer to secure error callback in Non-secure */
static volatile uint32_t *s_ns_phase_for_call = NULL;

#define ATTEST_PHASE_ENTER        1U
#define ATTEST_PHASE_SHUFFLE      2U
#define ATTEST_PHASE_SAU          3U
#define ATTEST_PHASE_BLOCK_BASE   100U
#define ATTEST_PHASE_DONE         9000U

static void attest_phase_set(uint32_t v)
{
    if (s_ns_phase_for_call != NULL) {
        *s_ns_phase_for_call = v;
    }
}

/**
  * @brief  Secure registration of non-secure callback.
  * @param  CallbackId  callback identifier
  * @param  func        pointer to non-secure function
  * @retval None
  */
CMSE_NS_ENTRY void SECURE_RegisterCallback(SECURE_CallbackIDTypeDef CallbackId, void *func)
{
  if(func != NULL)
  {
    switch(CallbackId)
    {
      case SECURE_FAULT_CB_ID:           /* SecureFault Interrupt occurred */
        pSecureFaultCallback = func;
        break;
      case GTZC_ERROR_CB_ID:             /* GTZC Interrupt occurred */
        pSecureErrorCallback = func;
        break;
      default:
        /* unknown */
        break;
    }
  }
}

/*CMSE_NS_ENTRY*/secureportNON_SECURE_CALLABLE void SECURE_LEDToggle(void)
{
  BSP_LED_Toggle(LED1);
}

uint8_t *real_memory = (uint8_t *)ATTEST_DATA_BASE;
static const uint8_t key[] = "MySecureKey123"; /* DUMMY evaluation key only — not a production secret */
static hmac_sha256 hmac;
#if USE_SNAP
static uint8_t hmac_blk_scratch[BLOCK_SIZE];
#endif

#if ATTEST_DMA_GUARD || ATTEST_DMA_GTZC_PROBE
/*
 * Alias selection:
 *   - ATTEST_DMA_GUARD_TEST=1 → read *_NS (validation / NS-view scan)
 *   - production TEST=0 → read *_S (Secure-world view of DMA registers)
 * STM32L5 DMA is channel-SECM TrustZone-aware (not GTZC TZSC-securable);
 * Secure can read channel CCR.EN via *_S. Does not disable/reconfigure channels.
 */
static DMA_Channel_TypeDef * const s_attest_dma_chans[] = {
#if ATTEST_DMA_GUARD_TEST
    DMA1_Channel1_NS, DMA1_Channel2_NS, DMA1_Channel3_NS, DMA1_Channel4_NS,
    DMA1_Channel5_NS, DMA1_Channel6_NS, DMA1_Channel7_NS, DMA1_Channel8_NS,
    DMA2_Channel1_NS, DMA2_Channel2_NS, DMA2_Channel3_NS, DMA2_Channel4_NS,
    DMA2_Channel5_NS, DMA2_Channel6_NS, DMA2_Channel7_NS, DMA2_Channel8_NS,
#else
    DMA1_Channel1_S, DMA1_Channel2_S, DMA1_Channel3_S, DMA1_Channel4_S,
    DMA1_Channel5_S, DMA1_Channel6_S, DMA1_Channel7_S, DMA1_Channel8_S,
    DMA2_Channel1_S, DMA2_Channel2_S, DMA2_Channel3_S, DMA2_Channel4_S,
    DMA2_Channel5_S, DMA2_Channel6_S, DMA2_Channel7_S, DMA2_Channel8_S,
#endif
};

static uint32_t attest_dma_en_mask(void)
{
    uint32_t mask = 0U;
    const unsigned n = (unsigned)(sizeof(s_attest_dma_chans) / sizeof(s_attest_dma_chans[0]));
    for (unsigned i = 0U; i < n; i++) {
        if ((s_attest_dma_chans[i]->CCR & DMA_CCR_EN) != 0U) {
            mask |= (1UL << i);
        }
    }
    return mask;
}
#endif /* ATTEST_DMA_GUARD || ATTEST_DMA_GTZC_PROBE */

/* Secure-RAM attestation in-progress lock (re-entrancy guard). */
static volatile uint32_t s_attest_in_progress = 0U;
#if ATTEST_REENTRANCY_TEST
static volatile uint32_t s_reent_probe_done = 0U;
static volatile uint32_t s_reent_nested_rejected = 0U;
#endif
#define ATTEST_REENT_PROBE_OK     0xAE010001U

static int attest_try_enter(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if (s_attest_in_progress != 0U) {
        __set_PRIMASK(primask);
        return 0;
    }
    s_attest_in_progress = 1U;
    __set_PRIMASK(primask);
    return 1;
}

static void attest_leave(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    s_attest_in_progress = 0U;
    __set_PRIMASK(primask);
}

#if ATTEST_DMA_GUARD
/* Return 1 if any DMA1/DMA2 channel enable bit is set. */
static int attest_dma_any_channel_enabled(void)
{
    return (attest_dma_en_mask() != 0U) ? 1 : 0;
}

/* Abort after IRQ were disabled: restore IRQ, invalidate NS digest, clear HMAC. */
static void attest_dma_guard_abort(uint8_t *out_digest, SECURE_AttestReport_t *report)
{
    __enable_irq();
    if (out_digest != NULL) {
        memset(out_digest, 0, SHA256_DIGEST_SIZE);
    }
    memset(&hmac, 0, sizeof(hmac));
    if (report != NULL) {
        report->sau_config_avg_cycles = ATTEST_DMA_GUARD_FAIL_CODE;
        report->t_disabled_avg_cycles = 0U;
        report->t_disabled_max_cycles = 0U;
    }
}
#endif /* ATTEST_DMA_GUARD */

#if ATTEST_DMA_GTZC_PROBE
/*
 * STM32L5: DMA1/DMA2/DMAMUX1 are TrustZone-aware masters (per-channel SECM in
 * DMA_CCR), not GTZC TZSC securable peripherals. SECCFGR2 implemented bits are
 * only TZSC_SECCFGR2_ALL (through OCTOSPI); CMSIS GTZC_CFGR2_DMA*_Pos bits are
 * outside that mask. HAL Get/ConfigPeriphAttributes(DMA*) also rejects them
 * (array index >= GTZC_TZSC_PERIPH_NUMBER).
 */
#if defined(STM32L562xx)
#define ATTEST_TZSC_SECCFGR2_IMPL  (0x0007FFFFUL)
#else
#define ATTEST_TZSC_SECCFGR2_IMPL  (0x00076FFFUL)
#endif

__attribute__((cmse_nonsecure_entry))
void SECURE_DmaGtzcProbe(SECURE_DmaGtzcProbe_t *out)
{
    SECURE_DmaGtzcProbe_t *ns_out;
    uint32_t attr_hal = 0U;
    uint32_t status = 0U;

    ns_out = (SECURE_DmaGtzcProbe_t *)cmse_check_pointed_object(out, CMSE_NONSECURE);
    if (ns_out == NULL) {
        return;
    }
    memset(ns_out, 0, sizeof(*ns_out));

    ns_out->tzsc_base = (uint32_t)GTZC_TZSC_S;
    ns_out->tzsc_cr = READ_REG(GTZC_TZSC_S->CR);
    ns_out->seccfgr1 = READ_REG(GTZC_TZSC_S->SECCFGR1);
    ns_out->seccfgr2 = READ_REG(GTZC_TZSC_S->SECCFGR2);
    ns_out->privcfgr1 = READ_REG(GTZC_TZSC_S->PRIVCFGR1);
    ns_out->privcfgr2 = READ_REG(GTZC_TZSC_S->PRIVCFGR2);
    ns_out->seccfgr2_impl = ATTEST_TZSC_SECCFGR2_IMPL;
    ns_out->rcc_ahb1secsr = READ_REG(RCC->AHB1SECSR);

    if (HAL_GTZC_TZSC_GetConfigPeriphAttributes(GTZC_PERIPH_DMA1, &attr_hal) != HAL_OK) {
        status |= (1U << 8);
    }
    ns_out->get_status = status;

#if ATTEST_DMA_GUARD_TEST
    ns_out->alias_mode = 1U;
    ns_out->dma1_ch1_ccr = READ_REG(DMA1_Channel1_NS->CCR);
#else
    ns_out->alias_mode = 0U;
    ns_out->dma1_ch1_ccr = READ_REG(DMA1_Channel1_S->CCR);
#endif
    ns_out->channel_count =
        (uint32_t)(sizeof(s_attest_dma_chans) / sizeof(s_attest_dma_chans[0]));
    ns_out->en_mask = attest_dma_en_mask();
}
#endif /* ATTEST_DMA_GTZC_PROBE */

/*
 * Domain-separated KDF (pre-derived once at Secure boot in SECURE_Attest_Init):
 *   KDF(label, k) := HMAC-SHA256(k, label)  with one-byte label
 *   k_prp := KDF(0x00, k)   — order generation (AES-CTR / FFX key material)
 *   k_mac := KDF(0x01, k)   — attestation evidence HMAC
 *   k_req := KDF(0x02, k)   — request authentication token HMAC
 */
#define KDF_LABEL_PRP  ((uint8_t)0x00)
#define KDF_LABEL_MAC  ((uint8_t)0x01)
#define KDF_LABEL_REQ  ((uint8_t)0x02)

/* Pre-derived subkeys and monotonic replay counter stored in Secure RAM. */
static uint8_t  s_k_prp[32];
static uint8_t  s_k_mac[32];
static uint8_t  s_k_req[32];
static uint64_t s_attest_ctr = 0U;
static uint32_t s_attest_keys_ready = 0U;

static void kdf_derive_32(uint8_t out32[32], uint8_t label)
{
    hmac_sha256 kdf_hmac;
    uint8_t lab = label;
    hmac_sha256_initialize(&kdf_hmac, (const uint8_t *)key, (int)strlen((const char *)key));
    hmac_sha256_update(&kdf_hmac, &lab, 1);
    hmac_sha256_finalize(&kdf_hmac, NULL, 0);
    memcpy(out32, kdf_hmac.digest, 32);
    memset(&kdf_hmac, 0, sizeof(kdf_hmac));
}

/* Secure-only boot initializer: derive subkeys once and reset Secure counter. */
void SECURE_Attest_Init(void)
{
    kdf_derive_32(s_k_prp, KDF_LABEL_PRP);
    kdf_derive_32(s_k_mac, KDF_LABEL_MAC);
    kdf_derive_32(s_k_req, KDF_LABEL_REQ);
    s_attest_ctr = 0U;
    s_attest_keys_ready = 1U;
}

/* Serialize 64-bit monotonic challenge counter in canonical big-endian order. */
static void attest_encode_chal_be(uint64_t chal, uint8_t out_be[ATTEST_CHAL_SIZE])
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

static uint32_t ct_memcmp_32(const uint8_t a[32], const uint8_t b[32])
{
    uint32_t diff = 0U;
    for (size_t i = 0U; i < 32U; i++) {
        diff |= (uint32_t)(a[i] ^ b[i]);
    }
    return diff;
}

/*
 * AuthReq(k_req, chal, token, ctr):
 *   Verify chal > ctr and token == HMAC-SHA256(k_req, chal_be) in constant time.
 *   Returns 1 on success, 0 on failure.
 */
static int attest_auth_req(const uint8_t k_req[32],
                           uint64_t chal,
                           const uint8_t chal_be[ATTEST_CHAL_SIZE],
                           const uint8_t token[ATTEST_TOKEN_SIZE],
                           uint64_t ctr)
{
    hmac_sha256 auth_hmac;
    uint32_t diff;

    if (chal <= ctr) {
        return 0;
    }
    hmac_sha256_initialize(&auth_hmac, k_req, 32);
    hmac_sha256_update(&auth_hmac, chal_be, (int)ATTEST_CHAL_SIZE);
    hmac_sha256_finalize(&auth_hmac, NULL, 0);
    diff = ct_memcmp_32(auth_hmac.digest, token);
    memset(&auth_hmac, 0, sizeof(auth_hmac));
    return (diff == 0U) ? 1 : 0;
}

static void attest_update_counter(uint64_t *ctr, uint64_t chal)
{
    *ctr = chal;
}

/* Seed for shuffle/PRNG/FFX: HMAC-SHA256(k_prp, chal_be) -> 16B AES key + 16B IV */
static void derive_aes_key_iv_from_challenge(uint8_t key16[16],
                                             uint8_t iv16[16],
                                             const uint8_t *k_prp32,
                                             const uint8_t *chal_be,
                                             size_t clen)
{
    hmac_sha256_initialize(&hmac, k_prp32, 32);
    hmac_sha256_update(&hmac, chal_be, (int)clen);
    hmac_sha256_finalize(&hmac, NULL, 0);
    memcpy(key16, hmac.digest, 16);
    memcpy(iv16, hmac.digest + 16, 16);
}

// ---- PRNG: AES-CTR keystream -> 32-bit samples
// keep a small keystream buffer so we don’t re-encrypt every time
typedef struct {
    struct AES_ctx ctx;
    uint8_t  buf[16];
    int      idx;   // next unread byte in buf (0..16)
} ctr_prng_t;

static void prng_init(ctr_prng_t *p, const uint8_t key16[16], const uint8_t iv16[16])
{
    AES_init_ctx_iv(&p->ctx, key16, iv16);
    memset(p->buf, 0, sizeof(p->buf));
    p->idx = 16; // force refill on first use
}

static void prng_refill_block(ctr_prng_t *p)
{
    // encrypt zero block → keystream, tiny-AES increments IV internally
    uint8_t zero[16] = {0};
    memcpy(p->buf, zero, 16);
    AES_CTR_xcrypt_buffer(&p->ctx, p->buf, 16); // p->ctx.Iv auto-increments
    p->idx = 0;
}

static uint32_t prng_next_u32(ctr_prng_t *p)
{
    if (p->idx > 12) {           // not enough bytes left → refill
        prng_refill_block(p);
    }
    uint32_t v;
    memcpy(&v, &p->buf[p->idx], 4);
    p->idx += 4;
    return v;
}

/* Unbiased integer in [0, n). Lemire nearly-divisionless multiply-high:
 * no `% n` / UDIV on the secret PRNG word. The only modulo uses public n
 * to form the rejection threshold. Rejection count depends on whether the
 * draw fell in a biased residue class, not on the accepted output value. */
__attribute__((noinline))
static int prng_uniform_u32(ctr_prng_t *p, int n)
{
    if (n <= 0) {
        return -1; /* fail closed */
    }
    const uint32_t s = (uint32_t)n;
    /* 2^32 % s, public operand only */
    const uint32_t threshold = (uint32_t)(0u - s) % s;
    for (;;) {
        uint32_t r = prng_next_u32(p);
        uint64_t m = (uint64_t)r * (uint64_t)s;
        uint32_t lo = (uint32_t)m;
        if (lo >= threshold) {
            return (int)(m >> 32);
        }
        /* reject and redraw; independent of the would-be output */
    }
}

// ---- Fisher–Yates using the PRNG above (Original SMARM only)
#if ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_ORIGINAL
static void shuffle_secure_aes_ctr(int *arr, int n,
                                   const uint8_t key16[16],
                                   const uint8_t iv16[16])
{
    ctr_prng_t prng;
    prng_init(&prng, key16, iv16);

    for (int i = n - 1; i > 0; i--) {
        int j = prng_uniform_u32(&prng, i + 1);
        if (j < 0) {
            /* fail closed: leave prefix unshuffled rather than index OOB */
            return;
        }
        int tmp = arr[i]; arr[i] = arr[j]; arr[j] = tmp;
    }
}
#endif /* ATTEST_SHUFFLE_ORIGINAL */

#if ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_PRNG
/* Ported from bitarray @ 65daa56 SECURE_RTSMARM_ShuffledHMAC_secure helpers.
 * Same always-scan FindKthZero; IRQ-off HMAC is applied in the shared loop. */
#define RTSMARM_BITARRAY_BYTES  (((BLOCKS) + 7) / 8)
static uint8_t rtsmarm_used_bits[RTSMARM_BITARRAY_BYTES];

static int rtsmarm_get_bit(int i)
{
    return (rtsmarm_used_bits[i / 8] >> (i % 8)) & 1;
}

static void rtsmarm_set_bit(int i)
{
    rtsmarm_used_bits[i / 8] |= (uint8_t)(1U << (i % 8));
}

static void rtsmarm_clear_bits(int n)
{
    memset(rtsmarm_used_bits, 0, (size_t)((n + 7) / 8));
}

/* Full-pass, branch-free scan: always iterates i = 0..n-1.
 * Loop body uses only arithmetic on the public index i and Secure bitmap
 * bits; no early exit and no data-dependent conditional branch.
 * noinline keeps the scan auditable in the Secure ELF disassembly. */
__attribute__((noinline))
static int rtsmarm_find_kth_zero(int n, int k)
{
    if (n <= 0 || k < 0 || k >= n) {
        return -1; /* fail closed; checked outside the secret-dependent scan */
    }
    uint32_t count = 0U;
    uint32_t result = 0U;
    const uint32_t kk = (uint32_t)k;
    for (int i = 0; i < n; i++) {
        /* z in {0,1}: 1 iff unused. No compare/branch on the bit. */
        uint32_t z = 1U ^ ((uint32_t)rtsmarm_get_bit(i) & 1U);
        uint32_t x = count ^ kk;
        uint32_t e;
        uint32_t t;
        /* Force MSB extract without IT/compare if-conversion. */
        __asm__ volatile(
            "orr  %[t], %[x], %[nx]\n\t"
            "lsrs %[e], %[t], #31\n\t"
            "eor  %[e], %[e], #1\n\t"
            : [e] "=&r"(e), [t] "=&r"(t)
            : [x] "r"(x), [nx] "r"(0U - x)
            :);
        uint32_t m = 0U - (z & e); /* all-ones iff unused match */
        result |= m & (uint32_t)i;
        count += z;
    }
    return (int)result;
}
#endif /* ATTEST_SHUFFLE_PRNG */

#if ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_FPE
static FF1_Key_Speck s_ff1_speck_key;
#endif

// ---- Non-secure callable: AuthReq + secure shuffle + HMAC over blocks
__attribute__((cmse_nonsecure_entry))
int32_t SECURE_ShuffledHMAC_secure(uint8_t *out_digest,
                                   const SECURE_AttestRequest_t *req,
                                   SECURE_AttestReport_t *report)
{
    SECURE_AttestRequest_t req_s;
    uint8_t chal_be[ATTEST_CHAL_SIZE];
    const SECURE_AttestRequest_t *req_ns = req;

    s_ns_phase_for_call = NULL;
    if (report != NULL) {
        report = (SECURE_AttestReport_t *)cmse_check_pointed_object(report, CMSE_NONSECURE);
        if (report != NULL && report->attest_phase_ptr != NULL) {
            s_ns_phase_for_call = (volatile uint32_t *)cmse_check_pointed_object(
                (void *)report->attest_phase_ptr, CMSE_NONSECURE);
        }
    }

    /* Reject nested/re-entrant calls without touching the active outer state. */
    if (!attest_try_enter()) {
        if (report != NULL) {
            report->sau_config_avg_cycles = ATTEST_REENT_REJECT_CODE;
            report->t_disabled_avg_cycles = 0U;
            report->t_disabled_max_cycles = 0U;
        }
#if ATTEST_REENTRANCY_TEST
        s_reent_nested_rejected = 1U;
#endif
        return ATTEST_ERR_REENT;
    }

    /* Validate NS pointers before reading/writing across the security boundary. */
    out_digest = cmse_check_address_range(out_digest, SHA256_DIGEST_SIZE, CMSE_NONSECURE);
    if (!out_digest) {
        if (report != NULL) {
            report->sau_config_avg_cycles = ATTEST_CMSE_DIGEST_FAIL_CODE;
            report->t_disabled_avg_cycles = 0U;
            report->t_disabled_max_cycles = 0U;
        }
        attest_leave();
        return ATTEST_ERR_CMSE_DIGEST;
    }
    if (req_ns == NULL) {
        memset(out_digest, 0, SHA256_DIGEST_SIZE);
        if (report != NULL) {
            report->sau_config_avg_cycles = ATTEST_CMSE_REQ_FAIL_CODE;
            report->t_disabled_avg_cycles = 0U;
            report->t_disabled_max_cycles = 0U;
        }
        attest_leave();
        return ATTEST_ERR_CMSE_REQ;
    }
    req_ns = (const SECURE_AttestRequest_t *)cmse_check_pointed_object(
        (void *)req_ns, CMSE_NONSECURE);
    if (!req_ns) {
        memset(out_digest, 0, SHA256_DIGEST_SIZE);
        if (report != NULL) {
            report->sau_config_avg_cycles = ATTEST_CMSE_REQ_FAIL_CODE;
            report->t_disabled_avg_cycles = 0U;
            report->t_disabled_max_cycles = 0U;
        }
        attest_leave();
        return ATTEST_ERR_CMSE_REQ;
    }
    memcpy(&req_s, req_ns, sizeof(req_s));
    attest_encode_chal_be(req_s.chal, chal_be);

    /*
     * Fail-closed: keys must have been derived by SECURE_Attest_Init() at boot.
     * Do NOT re-initialize here: that would reset s_attest_ctr to 0 (rollback).
     */
    if (s_attest_keys_ready == 0U) {
        memset(out_digest, 0, SHA256_DIGEST_SIZE);
        if (report != NULL) {
            report->sau_config_avg_cycles = 0U;
            report->t_disabled_avg_cycles = 0U;
            report->t_disabled_max_cycles = 0U;
        }
        attest_leave();
        return ATTEST_ERR_INTERNAL;
    }

    /*
     * AuthReq(k_req, chal, token, ctr):
     * Must run before seed/bitmap/FFX/HMAC initialization. Abort immediately
     * without advancing s_attest_ctr if token or counter check fails.
     */
    if (!attest_auth_req(s_k_req, req_s.chal, chal_be, req_s.token, s_attest_ctr)) {
        memset(out_digest, 0, SHA256_DIGEST_SIZE);
        if (report != NULL) {
            report->sau_config_avg_cycles = ATTEST_AUTH_FAIL_CODE;
            report->t_disabled_avg_cycles = 0U;
            report->t_disabled_max_cycles = 0U;
        }
        attest_leave();
        return ATTEST_ERR_AUTH;
    }
    /*
     * UpdateCounter(ctr, chal): advance the monotonic counter immediately after
     * AuthReq succeeds and before seed/permutation/PRNG/FFX init or block hashing
     * (Algorithms 1--3). Failed AuthReq leaves ctr unchanged (above).
     */
    attest_update_counter(&s_attest_ctr, req_s.chal);

#if ATTEST_REENTRANCY_TEST
    /* One nested call while the outer lock is held; must reject and not clear it. */
    if (s_reent_probe_done == 0U) {
        s_reent_probe_done = 1U;
        s_reent_nested_rejected = 0U;
        (void)SECURE_ShuffledHMAC_secure(out_digest, req_ns, report);
    }
#endif

    BSP_LED_Toggle(LED1);
    attest_phase_set(ATTEST_PHASE_ENTER);

#if ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_ORIGINAL
    static int indices[BLOCKS];
    uint8_t iv_pass[16];
#endif
    uint8_t key16[16], iv16[16];
    derive_aes_key_iv_from_challenge(key16, iv16, s_k_prp, chal_be, ATTEST_CHAL_SIZE);

    attest_enable_dwt();
#if USE_SAU_APPROACH
    sau_cover_data_window_ns();
    attest_phase_set(ATTEST_PHASE_SAU);
#endif

    /* One NS round: ATTEST_PASSES × |M| bytes (default: 1 × 128 KiB). */
    hmac_sha256_initialize(&hmac, s_k_mac, 32);
    hmac_sha256_update(&hmac, chal_be, (int)ATTEST_CHAL_SIZE);
    uint64_t tdis_cycles_total = 0U;
    uint32_t tdis_windows = 0U;
    uint32_t tdis_max = 0U;
#if ATTEST_DMA_GUARD
    uint32_t dma_guard_check_cycles = 0U; /* first successful all-clear check */
#endif
#if USE_SAU_APPROACH
    uint64_t sau_cycles_total = 0U;
    uint32_t sau_lock_blocks = 0U;
#endif

    for (uint32_t pass = 0U; pass < ATTEST_PASSES; pass++) {
#if ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_ORIGINAL
        for (int i = 0; i < BLOCKS; i++) {
            indices[i] = i;
        }
        memcpy(iv_pass, iv16, sizeof(iv_pass));
        iv_pass[0] ^= (uint8_t)pass; /* distinct shuffle per pass */
        shuffle_secure_aes_ctr(indices, BLOCKS, key16, iv_pass);
#elif ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_PRNG
        ctr_prng_t prng;
        uint8_t iv_pass_prng[16];
        memcpy(iv_pass_prng, iv16, sizeof(iv_pass_prng));
        iv_pass_prng[0] ^= (uint8_t)pass;
        prng_init(&prng, key16, iv_pass_prng);
        rtsmarm_clear_bits(BLOCKS);
#elif ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_FPE
        /* Use low 32 bits of monotonic chal so tweak varies every round. */
        uint32_t ff1_tweak = ((uint32_t)req_s.chal) ^ (uint32_t)pass;
        FF1_SetKey_Speck(&s_ff1_speck_key, key16);
#endif
        attest_phase_set(ATTEST_PHASE_SHUFFLE);

        for (int i = 0; i < BLOCKS; i++) {
            const uint8_t *blk;
#if ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_ORIGINAL
            blk = &real_memory[(size_t)indices[i] * BLOCK_SIZE];
#elif ATTEST_SHUFFLE_MODE == ATTEST_SHUFFLE_PRNG
            {
                int remaining = BLOCKS - i;
                int k = prng_uniform_u32(&prng, remaining);
                int idx = rtsmarm_find_kth_zero(BLOCKS, k);
                if (k < 0 || idx < 0) {
                    memset(out_digest, 0, SHA256_DIGEST_SIZE);
                    memset(&hmac, 0, sizeof(hmac));
                    if (report != NULL) {
                        report->sau_config_avg_cycles = ATTEST_INTERNAL_FAIL_CODE;
                        report->t_disabled_avg_cycles = 0U;
                        report->t_disabled_max_cycles = 0U;
                    }
                    attest_leave();
                    return ATTEST_ERR_INTERNAL;
                }
                rtsmarm_set_bit(idx);
                blk = &real_memory[(size_t)idx * BLOCK_SIZE];
            }
#else /* ATTEST_SHUFFLE_FPE */
            {
                uint32_t idx = FF1Permute_Speck((uint32_t)i, (uint32_t)BLOCKS,
                                                &s_ff1_speck_key, ff1_tweak);
                if (idx >= (uint32_t)BLOCKS) {
                    memset(out_digest, 0, SHA256_DIGEST_SIZE);
                    memset(&hmac, 0, sizeof(hmac));
                    if (report != NULL) {
                        report->sau_config_avg_cycles = ATTEST_INTERNAL_FAIL_CODE;
                        report->t_disabled_avg_cycles = 0U;
                        report->t_disabled_max_cycles = 0U;
                    }
                    attest_leave();
                    return ATTEST_ERR_INTERNAL;
                }
                blk = &real_memory[(size_t)idx * BLOCK_SIZE];
            }
#endif
#if USE_SAU_APPROACH
            if (((uint32_t)blk < ATTEST_DATA_BASE) ||
                (((uint32_t)blk + (uint32_t)BLOCK_SIZE) > (ATTEST_DATA_BASE + TOTAL_SIZE)) ||
                (((uint32_t)blk & 31U) != 0U) ||
                !block_in_sau_lock_window(blk)) {
                sau_cover_data_window_ns();
                memset(out_digest, 0, SHA256_DIGEST_SIZE);
                memset(&hmac, 0, sizeof(hmac));
                if (report != NULL) {
                    report->sau_config_avg_cycles = 0U;
                    report->t_disabled_avg_cycles = 0U;
                    report->t_disabled_max_cycles = 0U;
                }
                attest_leave();
                return ATTEST_ERR_INTERNAL;
            }

            if (i == 0 || ((i & 3) == 0) || (i + 1) == BLOCKS) {
                attest_phase_set(ATTEST_PHASE_BLOCK_BASE +
                                 (pass * (uint32_t)BLOCKS) + (uint32_t)i);
                if ((i & 7) == 7) {
                    BSP_LED_Toggle(LED1);
                }
            }

            {
                uint32_t lock_c = sau_memory_lock_block(blk);
                uint32_t unlock_c;
                sau_cycles_total += (uint64_t)lock_c;
                tdis_cycles_total += (uint64_t)lock_c;
                tdis_windows++;
                if (lock_c > tdis_max) {
                    tdis_max = lock_c;
                }
                hmac_sha256_update(&hmac, blk, BLOCK_SIZE);
                unlock_c = sau_memory_unlock_window();
                sau_cycles_total += (uint64_t)unlock_c;
                tdis_cycles_total += (uint64_t)unlock_c;
                tdis_windows++;
                if (unlock_c > tdis_max) {
                    tdis_max = unlock_c;
                }
                sau_lock_blocks++;
            }
#elif USE_SNAP
            {
                uint32_t t0;
                uint32_t t1;
                uint32_t dt;
                __disable_irq();
                t0 = DWT->CYCCNT;
#if ATTEST_DMA_GUARD
                {
                    uint32_t c0 = DWT->CYCCNT;
                    int dma_busy = attest_dma_any_channel_enabled();
                    uint32_t c1 = DWT->CYCCNT;
                    if (dma_guard_check_cycles == 0U) {
                        dma_guard_check_cycles = c1 - c0;
                    }
                    if (dma_busy) {
                        attest_dma_guard_abort(out_digest, report);
                        attest_leave();
                        return ATTEST_ERR_DMA;
                    }
                }
#endif
                memcpy(hmac_blk_scratch, blk, (size_t)BLOCK_SIZE);
                t1 = DWT->CYCCNT;
                __enable_irq();
                dt = t1 - t0;
                tdis_cycles_total += (uint64_t)dt;
                tdis_windows++;
                if (dt > tdis_max) {
                    tdis_max = dt;
                }
            }
            hmac_sha256_update(&hmac, hmac_blk_scratch, BLOCK_SIZE);
#else
            /* Baseline SMARM: hash the live block (IRQ-off unless FAR reference). */
            {
#if FAR_REF_NO_IRQ_DISABLE
                /* EVAL-ONLY: same HMAC workload, no IRQ mask — not a secure design. */
#if ATTEST_DMA_GUARD
                {
                    uint32_t c0 = DWT->CYCCNT;
                    int dma_busy = attest_dma_any_channel_enabled();
                    uint32_t c1 = DWT->CYCCNT;
                    if (dma_guard_check_cycles == 0U) {
                        dma_guard_check_cycles = c1 - c0;
                    }
                    if (dma_busy) {
                        memset(out_digest, 0, SHA256_DIGEST_SIZE);
                        memset(&hmac, 0, sizeof(hmac));
                        if (report != NULL) {
                            report->sau_config_avg_cycles = ATTEST_DMA_GUARD_FAIL_CODE;
                            report->t_disabled_avg_cycles = 0U;
                            report->t_disabled_max_cycles = 0U;
                        }
                        attest_leave();
                        return ATTEST_ERR_DMA;
                    }
                }
#endif
                hmac_sha256_update(&hmac, blk, BLOCK_SIZE);
#else
                uint32_t t0;
                uint32_t t1;
                uint32_t dt;
                __disable_irq();
                t0 = DWT->CYCCNT;
#if ATTEST_DMA_GUARD
                {
                    uint32_t c0 = DWT->CYCCNT;
                    int dma_busy = attest_dma_any_channel_enabled();
                    uint32_t c1 = DWT->CYCCNT;
                    if (dma_guard_check_cycles == 0U) {
                        dma_guard_check_cycles = c1 - c0;
                    }
                    if (dma_busy) {
                        attest_dma_guard_abort(out_digest, report);
                        attest_leave();
                        return ATTEST_ERR_DMA;
                    }
                }
#endif
                hmac_sha256_update(&hmac, blk, BLOCK_SIZE);
                t1 = DWT->CYCCNT;
                __enable_irq();
                dt = t1 - t0;
                tdis_cycles_total += (uint64_t)dt;
                tdis_windows++;
                if (dt > tdis_max) {
                    tdis_max = dt;
                }
#endif /* FAR_REF_NO_IRQ_DISABLE */
            }
#endif
        }
    }

    hmac_sha256_finalize(&hmac, NULL, 0);
    memcpy(out_digest, hmac.digest, SHA256_DIGEST_SIZE);
    memset(&hmac, 0, sizeof(hmac));
#if USE_SAU_APPROACH
    sau_cover_data_window_ns();
    attest_phase_set(ATTEST_PHASE_DONE);
#endif
    if (report != NULL) {
#if ATTEST_REENTRANCY_TEST
        /* Validation-only marker: nested reject observed under outer lock. */
        report->sau_config_avg_cycles =
            (s_reent_nested_rejected != 0U) ? ATTEST_REENT_PROBE_OK : 0xBAD00006U;
#elif USE_SAU_APPROACH
        report->sau_config_avg_cycles =
            (sau_lock_blocks > 0U)
                ? (uint32_t)(sau_cycles_total / (uint64_t)sau_lock_blocks)
                : 0U;
#elif ATTEST_DMA_GUARD
        /* Reuse unused baseline field: DWT cycles of first all-clear DMA check. */
        report->sau_config_avg_cycles = dma_guard_check_cycles;
#else
        report->sau_config_avg_cycles = 0U;
#endif
        report->t_disabled_avg_cycles =
            (tdis_windows > 0U)
                ? (uint32_t)(tdis_cycles_total / (uint64_t)tdis_windows)
                : 0U;
        report->t_disabled_max_cycles = tdis_max;
    }
    attest_leave();
    return ATTEST_OK;
}

/* USER CODE END Non_Secure_CallLib */
