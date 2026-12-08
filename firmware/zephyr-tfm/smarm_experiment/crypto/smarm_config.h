/*
 * SMARM AuthReq build configuration (ZEPHYR_PORTING_SPEC.md section 3).
 *
 * Mode numbers intentionally match FreeRTOS attest_overhead_cfg.h:
 *   0 Original, 1 PRNG, 2 FPE.
 */
#ifndef SMARM_CONFIG_H
#define SMARM_CONFIG_H

#define SMARM_MODE_ORIGINAL 0
#define SMARM_MODE_PRNG     1
#define SMARM_MODE_FPE      2

#ifndef ATTEST_NS_256K_REGION
#define ATTEST_NS_256K_REGION 1
#endif

#ifndef ATTEST_TABLE_I_REGION
#define ATTEST_TABLE_I_REGION 0
#endif

#ifndef ATTEST_SHUFFLE_MODE
#define ATTEST_SHUFFLE_MODE SMARM_MODE_ORIGINAL
#endif

#ifndef ATTEST_BLOCK_SIZE
#define ATTEST_BLOCK_SIZE 1024U
#endif

#ifndef ATTEST_PASSES
#define ATTEST_PASSES 1
#endif

#ifndef ATTEST_DMA_GUARD
#define ATTEST_DMA_GUARD 1
#endif

#ifndef ATTEST_IRQ_HMAC_MASK
#define ATTEST_IRQ_HMAC_MASK 1
#endif

/* Layout gate consumed by the TF-M nucleo_l552ze_q flash_layout.h. */
#ifndef SMARM_NS256_LAYOUT_VERIFIED
#define SMARM_NS256_LAYOUT_VERIFIED 0
#endif

#define SMARM_NS256_BASE       0x08040000U
#define SMARM_NS256_SIZE_BYTES 0x40000U
#define SMARM_MAX_BLOCKS       (SMARM_NS256_SIZE_BYTES / 64U)

#if ATTEST_SHUFFLE_MODE == SMARM_MODE_ORIGINAL
#define ATTEST_SHUFFLE_MODE_NAME "original"
#elif ATTEST_SHUFFLE_MODE == SMARM_MODE_PRNG
#define ATTEST_SHUFFLE_MODE_NAME "prng"
#elif ATTEST_SHUFFLE_MODE == SMARM_MODE_FPE
#define ATTEST_SHUFFLE_MODE_NAME "fpe"
#else
#error "ATTEST_SHUFFLE_MODE must be ORIGINAL (0), PRNG (1), or FPE (2)"
#endif

#if (ATTEST_BLOCK_SIZE < 64U) || (ATTEST_BLOCK_SIZE > 4096U) || \
	((ATTEST_BLOCK_SIZE % 32U) != 0U)
#error "ATTEST_BLOCK_SIZE must be in 64..4096 and a multiple of 32"
#endif

#if (SMARM_NS256_SIZE_BYTES % ATTEST_BLOCK_SIZE) != 0U
#error "ATTEST_BLOCK_SIZE must divide the 256 KiB attested region"
#endif

#if !ATTEST_NS_256K_REGION || ATTEST_TABLE_I_REGION
#error "Only the 256 KiB @0x08040000 region (ATTEST_NS_256K_REGION=1) is ported"
#endif

#if !SMARM_NS256_LAYOUT_VERIFIED
#error "ATTEST_NS_256K_REGION requires the NS256 TF-M flash layout (SMARM_NS256_LAYOUT_VERIFIED=1)"
#endif

#if ATTEST_PASSES != 1
#error "Only ATTEST_PASSES=1 is part of the AuthReq contract"
#endif

#if !ATTEST_IRQ_HMAC_MASK
#error "ATTEST_IRQ_HMAC_MASK=0 (FAR-REF) is not ported"
#endif

#endif
