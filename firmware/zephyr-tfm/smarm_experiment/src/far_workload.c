/*
 * Standalone Gate 2 FAR harness for Zephyr.
 *
 * Protocol follows FreeRTOS commit 1a997eac:
 * a periodic dummy NormalTask counter runs at TARGET_FREQ_HZ while a lower
 * priority task performs ten PSA attestation calls. FAR is actual/expected,
 * where expected = duration_ms * TARGET_FREQ_HZ / 1000.
 */
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <psa/client.h>
#include <stdint.h>
#include <string.h>

#include "far_workload.h"
#include "smarm_partition.h"

#define FAR_DWT_DEMCR (*(volatile uint32_t *)0xE000EDFCU)
#define FAR_DWT_CTRL (*(volatile uint32_t *)0xE0001000U)
#define FAR_DWT_CYCCNT (*(volatile uint32_t *)0xE0001004U)
#define FAR_SYSTICK_LOAD (*(volatile uint32_t *)0xE000E014U)
#define FAR_RCC_CR (*(volatile uint32_t *)0x40021000U)
#define FAR_RCC_CFGR (*(volatile uint32_t *)0x40021008U)
#define FAR_RCC_PLLCFGR (*(volatile uint32_t *)0x4002100CU)
#define FAR_DWT_TRCENA (1UL << 24)
#define FAR_DWT_CYCCNTENA (1UL << 0)
#define FAR_DWT_NOCYCCNT (1UL << 25)

#ifndef SMARM_FAR_ENABLE
#define SMARM_FAR_ENABLE 0
#endif
#ifndef SMARM_FAR_TARGET_HZ
#define SMARM_FAR_TARGET_HZ 1000
#endif

#if (SMARM_FAR_TARGET_HZ != 10) && (SMARM_FAR_TARGET_HZ != 100) && \
	(SMARM_FAR_TARGET_HZ != 1000)
#error "SMARM_FAR_TARGET_HZ must be 10, 100, or 1000"
#endif

#define FAR_ROUNDS 10U
#define FAR_STACK_SIZE 8192

static volatile uint32_t far_normal_counter;
static struct k_thread far_normal_thread_data;
static struct k_thread far_experiment_thread_data;
K_THREAD_STACK_DEFINE(far_normal_stack, FAR_STACK_SIZE);
K_THREAD_STACK_DEFINE(far_experiment_stack, FAR_STACK_SIZE);

static bool far_dwt_available;

static void far_dwt_init(void)
{
	FAR_DWT_DEMCR |= FAR_DWT_TRCENA;
	FAR_DWT_CYCCNT = 0U;
	FAR_DWT_CTRL |= FAR_DWT_CYCCNTENA;
	far_dwt_available = (FAR_DWT_CTRL & FAR_DWT_NOCYCCNT) == 0U &&
						(FAR_DWT_CTRL & FAR_DWT_CYCCNTENA) != 0U;
}

static uint32_t far_dwt_get(void)
{
	return FAR_DWT_CYCCNT;
}

static uint32_t far_dwt_ms(uint32_t cycles)
{
	return (uint32_t)(((uint64_t)cycles * 1000ULL) /
				  sys_clock_hw_cycles_per_sec());
}

static void far_normal_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	const int64_t period_us = 1000000LL / SMARM_FAR_TARGET_HZ;
	int64_t next = k_uptime_ticks();

	for (;;) {
		next += k_us_to_ticks_ceil64((uint64_t)period_us);
		k_sleep(K_TIMEOUT_ABS_TICKS(next));
		far_normal_counter++;
	}
}

static uint32_t far_uptime_ms_from_cycles(uint32_t delta)
{
	uint32_t hz = sys_clock_hw_cycles_per_sec();
	return (uint32_t)(((uint64_t)delta * 1000ULL) / hz);
}

static void far_experiment_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	uint8_t digest[ATTEST_DIGEST_SIZE];
	SECURE_AttestRequest_t req;
	SECURE_AttestReport_t report;
	uint64_t sum_x10000 = 0U;
	uint32_t min_x10000 = UINT32_MAX;
	uint32_t max_x10000 = 0U;
	uint32_t valid = 0U;

	smarm_attest_init_k_req();
	(void)smarm_attest_open();
	k_msleep(1000); /* FreeRTOS Gate 2 pre-round delay. */
	printk("FAR_START mode=%d block=%d target_hz=%d rounds=10 ns256=0x08040000-0x0807ffff\r\n",
	       ATTEST_SHUFFLE_MODE, ATTEST_BLOCK_SIZE,
	       SMARM_FAR_TARGET_HZ);

	for (uint32_t round = 0U; round < FAR_ROUNDS; ++round) {
		smarm_attest_next_req(&req);

		uint32_t start_cycle = k_cycle_get_32();
		uint32_t start_dwt = far_dwt_get();
		uint32_t start_count = far_normal_counter;
		int32_t status = smarm_attest_call(digest, &req, &report);
		uint32_t end_dwt = far_dwt_get();
		uint32_t end_cycle = k_cycle_get_32();
		uint32_t end_count = far_normal_counter;
		uint32_t dwt_cycles = end_dwt - start_dwt;
		uint32_t kcycle_delta = end_cycle - start_cycle;
		uint32_t duration_ms = far_dwt_ms(dwt_cycles);
		uint32_t expected = (duration_ms * SMARM_FAR_TARGET_HZ) / 1000U;
		uint32_t actual = end_count - start_count;
		uint32_t far_x10000 = 0U;

		if (status == ATTEST_OK && expected > 0U) {
			far_x10000 = (uint32_t)((((uint64_t)actual * 10000U) +
				(expected / 2U)) / expected);
			sum_x10000 += far_x10000;
			if (far_x10000 < min_x10000) min_x10000 = far_x10000;
			if (far_x10000 > max_x10000) max_x10000 = far_x10000;
			valid++;
		}

		printk("FAR_ROUND round=%u status=%d duration_ms=%u actual=%u expected=%u far_x10000=%u\r\n",
		       round + 1U, (int)status, duration_ms, actual, expected, far_x10000);
		printk("FAR_TIMEBASE round=%u dwt_cycles=%u dwt_ms=%u kcycle_delta=%u kcycle_ms=%u\r\n",
		       round + 1U, dwt_cycles, duration_ms, kcycle_delta,
		       far_uptime_ms_from_cycles(kcycle_delta));
		k_msleep(2000); /* Preserve FreeRTOS inter-round delay. */
	}

	if (valid > 0U) {
		uint32_t mean = (uint32_t)(sum_x10000 / valid);
		printk("FAR_SUMMARY valid_rounds=%u mean_x10000=%u min_x10000=%u max_x10000=%u target_hz=%d block=%d\r\n",
		       valid, mean, min_x10000, max_x10000,
		       SMARM_FAR_TARGET_HZ, ATTEST_BLOCK_SIZE);
	} else {
		printk("FAR_SUMMARY valid_rounds=0 mean_x10000=NA min_x10000=NA max_x10000=NA target_hz=%d block=%d\r\n",
		       SMARM_FAR_TARGET_HZ, ATTEST_BLOCK_SIZE);
	}

	for (;;) {
		k_sleep(K_FOREVER);
	}
}

void smarm_far_start(void)
{
	far_dwt_init();
	printk("FAR_DWT_INIT available=%u dwt_ctrl=0x%08x sys_hz=%u tick_hz=%u "
	       "systick_load=%u rcc_cr=0x%08x rcc_cfgr=0x%08x rcc_pllcfgr=0x%08x\r\n",
	       far_dwt_available, FAR_DWT_CTRL, sys_clock_hw_cycles_per_sec(),
	       CONFIG_SYS_CLOCK_TICKS_PER_SEC, FAR_SYSTICK_LOAD, FAR_RCC_CR,
	       FAR_RCC_CFGR, FAR_RCC_PLLCFGR);
	if (!far_dwt_available) {
		printk("FAR_DWT_ERROR unavailable\r\n");
		return;
	}
	printk("FAR_HARNESS dummy NormalTask priority=3 ExperimentTask priority=6\r\n");
	k_thread_create(&far_normal_thread_data, far_normal_stack,
			K_THREAD_STACK_SIZEOF(far_normal_stack), far_normal_entry,
			NULL, NULL, NULL, K_PRIO_PREEMPT(3), 0, K_NO_WAIT);
	k_thread_create(&far_experiment_thread_data, far_experiment_stack,
			K_THREAD_STACK_SIZEOF(far_experiment_stack), far_experiment_entry,
			NULL, NULL, NULL, K_PRIO_PREEMPT(6), 0, K_NO_WAIT);
	k_thread_name_set(&far_normal_thread_data, "NormalTask");
	k_thread_name_set(&far_experiment_thread_data, "FARExperimentTask");
}
