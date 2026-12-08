/*
 * SMARM Experiment - Non-Secure application.
 *
 * Default image: AuthReq FAR/Energy harness ported from FreeRTOS
 * feat/smarm-auth-req @ 6380be7 NonSecure/Src/main.c (NormalTask +
 * SMARM_Experiment_Task), UART contract per ZEPHYR_PORTING_SPEC.md section 6.
 *
 * Timebase: TIM2 counter at 1 MHz (FreeRTOS: TIM2 at 137.5 kHz); Runtime is
 * printed in the same integer-ms field. Strings end in "\n" only: the Zephyr
 * UART console emits "\r\n", matching the FreeRTOS wire bytes.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/counter.h>
#include <zephyr/sys/printk.h>
#include <stdint.h>
#include <string.h>

#include "smarm_partition.h"
#include "rt_workload.h"
#include "far_workload.h"
#include "mt_dmr_workload.h"
#include "../crypto/smarm_config.h"

#ifndef SMARM_GATE1_ENABLE
#define SMARM_GATE1_ENABLE 0
#endif
#ifndef ATTEST_AUTH_NEG_TEST
#define ATTEST_AUTH_NEG_TEST 0
#endif
#ifndef TARGET_FREQ_HZ
#define TARGET_FREQ_HZ 1000
#endif

#if !SMARM_GATE1_ENABLE && !SMARM_RT_WORKLOAD_ENABLE && !SMARM_FAR_ENABLE && \
	!SMARM_MT1000_ENABLE

#if (TARGET_FREQ_HZ != 10) && (TARGET_FREQ_HZ != 100) && (TARGET_FREQ_HZ != 1000)
#error "TARGET_FREQ_HZ must be 10, 100, or 1000"
#endif

#define ATTEST_ROUNDS            10U
#define HARNESS_STACK_SIZE       8192
#define CPU_HZ_MHZ               110U
#define TIM2_COUNTER_NODE        DT_CHILD(DT_NODELABEL(timers2), counter)

BUILD_ASSERT(DT_NODE_HAS_STATUS(TIM2_COUNTER_NODE, okay),
	     "AuthReq harness requires the TIM2 counter");

static const struct device *const tim2 = DEVICE_DT_GET(TIM2_COUNTER_NODE);

volatile uint32_t g_normal_counter;
static volatile uint32_t g_secure_busy;

static struct k_thread normal_thread_data;
static struct k_thread experiment_thread_data;
K_THREAD_STACK_DEFINE(normal_stack, HARNESS_STACK_SIZE);
K_THREAD_STACK_DEFINE(experiment_stack, HARNESS_STACK_SIZE);

static uint32_t tim2_now(void)
{
	uint32_t ticks = 0U;

	(void)counter_get_value(tim2, &ticks);
	return ticks;
}

static void normal_task_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	const uint64_t period_us = 1000000ULL / TARGET_FREQ_HZ;
	int64_t next = k_uptime_ticks();
	uint32_t hb = 0U;

	for (;;) {
		next += k_us_to_ticks_ceil64(period_us);
		k_sleep(K_TIMEOUT_ABS_TICKS(next));
		g_normal_counter++;
		if (g_secure_busy != 0U) {
			hb++;
			if ((hb % (TARGET_FREQ_HZ / 2U)) == 0U) {
				printk(".");
			}
		}
	}
}

#if ATTEST_AUTH_NEG_TEST
static int ns_digest_is_zero(const uint8_t d[ATTEST_DIGEST_SIZE])
{
	uint8_t acc = 0U;

	for (int i = 0; i < (int)ATTEST_DIGEST_SIZE; i++) {
		acc |= d[i];
	}
	return (acc == 0U) ? 1 : 0;
}

/*
 * AuthReq negative validation suite (6380be7 ns_attest_run_auth_neg_test):
 *   1) bad token for chal = ctr + 1 -> ATTEST_ERR_AUTH, zero digest, ctr kept;
 *   2) valid token for the same chal -> ATTEST_OK (proves ctr did not move);
 *   3) replay chal == ctr -> ATTEST_ERR_AUTH;
 *   4) stale chal < ctr -> ATTEST_ERR_AUTH.
 */
static void ns_attest_run_auth_neg_test(void)
{
	uint8_t dig[ATTEST_DIGEST_SIZE];
	SECURE_AttestRequest_t req_bad;
	SECURE_AttestRequest_t req_ok;
	SECURE_AttestRequest_t req_stale;
	SECURE_AttestReport_t rep;
	int32_t rc1, rc2, rc3, rc4;
	int ok1, ok2, ok3, ok4;
	uint64_t chal_test = g_ns_chal_ctr + 1U;

	smarm_attest_build_req(&req_bad, chal_test);
	req_bad.token[0] ^= 0x01U;
	memset(dig, 0xA5, sizeof(dig));
	memset(&rep, 0, sizeof(rep));
	g_secure_busy = 1U;
	rc1 = smarm_attest_call(dig, &req_bad, &rep);
	g_secure_busy = 0U;
	ok1 = (rc1 == ATTEST_ERR_AUTH) &&
	      (rep.sau_config_avg_cycles == ATTEST_AUTH_FAIL_CODE) &&
	      ns_digest_is_zero(dig);

	smarm_attest_build_req(&req_ok, chal_test);
	memset(dig, 0xA5, sizeof(dig));
	memset(&rep, 0, sizeof(rep));
	g_secure_busy = 1U;
	rc2 = smarm_attest_call(dig, &req_ok, &rep);
	g_secure_busy = 0U;
	ok2 = (rc2 == ATTEST_OK) && !ns_digest_is_zero(dig);
	if (rc2 == ATTEST_OK) {
		g_ns_chal_ctr = chal_test;
	}

	memset(dig, 0xA5, sizeof(dig));
	memset(&rep, 0, sizeof(rep));
	g_secure_busy = 1U;
	rc3 = smarm_attest_call(dig, &req_ok, &rep);
	g_secure_busy = 0U;
	ok3 = (rc3 == ATTEST_ERR_AUTH) &&
	      (rep.sau_config_avg_cycles == ATTEST_AUTH_FAIL_CODE) &&
	      ns_digest_is_zero(dig);

	smarm_attest_build_req(&req_stale, chal_test - 1U);
	memset(dig, 0xA5, sizeof(dig));
	memset(&rep, 0, sizeof(rep));
	g_secure_busy = 1U;
	rc4 = smarm_attest_call(dig, &req_stale, &rep);
	g_secure_busy = 0U;
	ok4 = (rc4 == ATTEST_ERR_AUTH) &&
	      (rep.sau_config_avg_cycles == ATTEST_AUTH_FAIL_CODE) &&
	      ns_digest_is_zero(dig);

	printk("AUTH_NEG_TEST pass=%d bad_tok=%d(rc=%ld) "
	       "same_chal_ok=%d(rc=%ld) replay_eq=%d(rc=%ld) "
	       "replay_lt=%d(rc=%ld)\n",
	       (ok1 && ok2 && ok3 && ok4) ? 1 : 0,
	       ok1, (long)rc1, ok2, (long)rc2, ok3, (long)rc3, ok4, (long)rc4);
}
#endif /* ATTEST_AUTH_NEG_TEST */

static void print_round_error(int32_t rc, uint32_t sau_avg)
{
	if (rc == ATTEST_ERR_AUTH || sau_avg == ATTEST_AUTH_FAIL_CODE) {
		printk("SAU_config_avg_cycles=AUTH_FAIL(AuthReq)\n");
	} else if (rc == ATTEST_ERR_DMA || sau_avg == ATTEST_DMA_GUARD_FAIL_CODE) {
		printk("SAU_config_avg_cycles=DMA_GUARD_ABORT\n");
	} else if (sau_avg == ATTEST_CMSE_REQ_FAIL_CODE) {
		printk("SAU_config_avg_cycles=CMSE_FAIL(req ptr)\n");
	} else if (sau_avg == ATTEST_CMSE_DIGEST_FAIL_CODE) {
		printk("SAU_config_avg_cycles=CMSE_FAIL(digest ptr)\n");
	} else {
		printk("SAU_config_avg_cycles=ATTEST_ERR(rc=%ld,code=0x%08lX)\n",
		       (long)rc, (unsigned long)sau_avg);
	}
}

static void print_t_disabled(uint32_t tdis_avg, uint32_t tdis_max)
{
	uint32_t avg_us_x1000 = (uint32_t)(((uint64_t)tdis_avg * 1000U) / CPU_HZ_MHZ);
	uint32_t max_us_x1000 = (uint32_t)(((uint64_t)tdis_max * 1000U) / CPU_HZ_MHZ);

	if (avg_us_x1000 >= 1000000U || max_us_x1000 >= 1000000U) {
		printk("t_disabled avg=%lu cy (%lu.%03lu ms), max=%lu cy (%lu.%03lu ms)\n",
		       (unsigned long)tdis_avg,
		       (unsigned long)(avg_us_x1000 / 1000000U),
		       (unsigned long)((avg_us_x1000 / 1000U) % 1000U),
		       (unsigned long)tdis_max,
		       (unsigned long)(max_us_x1000 / 1000000U),
		       (unsigned long)((max_us_x1000 / 1000U) % 1000U));
	} else {
		printk("t_disabled avg=%lu cy (%lu.%03lu us), max=%lu cy (%lu.%03lu us)\n",
		       (unsigned long)tdis_avg,
		       (unsigned long)(avg_us_x1000 / 1000U),
		       (unsigned long)(avg_us_x1000 % 1000U),
		       (unsigned long)tdis_max,
		       (unsigned long)(max_us_x1000 / 1000U),
		       (unsigned long)(max_us_x1000 % 1000U));
	}
}

static void experiment_task_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	static uint32_t durations_ms[ATTEST_ROUNDS];
	uint64_t far_sum_x10000 = 0U;
	uint32_t far_min_x10000 = UINT32_MAX;
	uint32_t far_max_x10000 = 0U;
	uint32_t far_valid_rounds = 0U;
	uint8_t digest[ATTEST_DIGEST_SIZE];
	SECURE_AttestRequest_t req;

	printk("\nSMARM FAR/Energy shuffle=%s B=%u |M|=256KiB @0x08040000, "
	       "1 pass/round, NormalTask @%u Hz, HMAC IRQ-off (10 rounds).\n",
	       ATTEST_SHUFFLE_MODE_NAME, (unsigned)ATTEST_BLOCK_SIZE,
	       (unsigned)TARGET_FREQ_HZ);

	smarm_attest_init_k_req();
	if (smarm_attest_open() != PSA_SUCCESS) {
		printk("SAU_config_avg_cycles=ATTEST_ERR(rc=%ld,code=0x%08lX)\n",
		       (long)ATTEST_ERR_INTERNAL, 0UL);
	}
	k_msleep(1000);
#if ATTEST_AUTH_NEG_TEST
	ns_attest_run_auth_neg_test();
#endif

	for (uint32_t round = 0U; round < ATTEST_ROUNDS; round++) {
		/* Build (chal, token) strictly outside the measured window. */
		smarm_attest_next_req(&req);
		g_secure_busy = 1U;
		printk("Attest_Start round=%u\n", (unsigned)(round + 1U));

		SECURE_AttestReport_t attest_report = { 0 };
		uint32_t start_tim2 = tim2_now();
		uint32_t start_count = g_normal_counter;
		int32_t rc = smarm_attest_call(digest, &req, &attest_report);
		uint32_t end_tim2 = tim2_now();
		uint32_t end_count = g_normal_counter;
		uint32_t sau_avg = attest_report.sau_config_avg_cycles;
		uint32_t tdis_avg = attest_report.t_disabled_avg_cycles;
		uint32_t tdis_max = attest_report.t_disabled_max_cycles;

		g_secure_busy = 0U;
		printk("Attest_End round=%u\n", (unsigned)(round + 1U));

		uint32_t actual_run = end_count - start_count;
		uint32_t actual_duration_ms = (end_tim2 - start_tim2) / 1000U;

		durations_ms[round] = actual_duration_ms;
		uint32_t expected_run = (uint32_t)(((uint64_t)actual_duration_ms *
						    TARGET_FREQ_HZ) / 1000U);
		uint32_t far_x10000 = 0U;

		if (expected_run > 0U) {
			far_x10000 = (uint32_t)((((uint64_t)actual_run * 10000U) +
						 (expected_run / 2U)) / expected_run);
			far_sum_x10000 += far_x10000;
			if (far_x10000 < far_min_x10000) {
				far_min_x10000 = far_x10000;
			}
			if (far_x10000 > far_max_x10000) {
				far_max_x10000 = far_x10000;
			}
			far_valid_rounds++;
			printk("Round %u: Runtime=%lu ms, NS=%lu/%lu activations, "
			       "FAR=%lu.%04lu\n",
			       (unsigned)(round + 1U), (unsigned long)actual_duration_ms,
			       (unsigned long)actual_run, (unsigned long)expected_run,
			       (unsigned long)(far_x10000 / 10000U),
			       (unsigned long)(far_x10000 % 10000U));
		} else {
			printk("Round %u: Runtime=%lu ms, NS=%lu/%lu activations, FAR=N/A\n",
			       (unsigned)(round + 1U), (unsigned long)actual_duration_ms,
			       (unsigned long)actual_run, (unsigned long)expected_run);
		}

		if (rc != ATTEST_OK || sau_avg == ATTEST_AUTH_FAIL_CODE ||
		    sau_avg == ATTEST_DMA_GUARD_FAIL_CODE ||
		    sau_avg == ATTEST_CMSE_REQ_FAIL_CODE ||
		    sau_avg == ATTEST_CMSE_DIGEST_FAIL_CODE) {
			print_round_error(rc, sau_avg);
		} else {
			print_t_disabled(tdis_avg, tdis_max);
		}
		k_msleep(2000);
	}

	uint32_t sum = 0U;
	uint32_t min_val = durations_ms[0];
	uint32_t max_val = durations_ms[0];

	for (uint32_t i = 0U; i < ATTEST_ROUNDS; i++) {
		sum += durations_ms[i];
		if (durations_ms[i] < min_val) {
			min_val = durations_ms[i];
		}
		if (durations_ms[i] > max_val) {
			max_val = durations_ms[i];
		}
	}

	printk("\n=== SUMMARY SMARM Baseline FAR @%u Hz shuffle=%s B=%u (10 rounds) ===\n",
	       (unsigned)TARGET_FREQ_HZ, ATTEST_SHUFFLE_MODE_NAME,
	       (unsigned)ATTEST_BLOCK_SIZE);
	printk("Mean: %lu ms\n", (unsigned long)(sum / ATTEST_ROUNDS));
	printk("Min:  %lu ms\n", (unsigned long)min_val);
	printk("Max:  %lu ms\n", (unsigned long)max_val);
	if (far_valid_rounds > 0U) {
		uint32_t far_mean_x10000 = (uint32_t)(far_sum_x10000 / far_valid_rounds);

		printk("FAR mean=%lu.%04lu, min=%lu.%04lu, max=%lu.%04lu\n",
		       (unsigned long)(far_mean_x10000 / 10000U),
		       (unsigned long)(far_mean_x10000 % 10000U),
		       (unsigned long)(far_min_x10000 / 10000U),
		       (unsigned long)(far_min_x10000 % 10000U),
		       (unsigned long)(far_max_x10000 / 10000U),
		       (unsigned long)(far_max_x10000 % 10000U));
	}
	printk("t_disabled: DWT over each IRQ-off window (110 MHz).\n");
	printk("==========================================\n");
	printk("Done. Press RESET to run again.\n");

	for (;;) {
		k_sleep(K_FOREVER);
	}
}

static int authreq_harness_start(void)
{
	if (!device_is_ready(tim2) || counter_start(tim2) < 0 ||
	    counter_get_frequency(tim2) != 1000000U) {
		printk("SAU_config_avg_cycles=ATTEST_ERR(rc=%ld,code=0x%08lX)\n",
		       (long)ATTEST_ERR_INTERNAL, 0xBAD0F002UL);
		return -1;
	}
	k_thread_create(&normal_thread_data, normal_stack,
			K_THREAD_STACK_SIZEOF(normal_stack), normal_task_entry,
			NULL, NULL, NULL, K_PRIO_PREEMPT(3), 0, K_NO_WAIT);
	k_thread_create(&experiment_thread_data, experiment_stack,
			K_THREAD_STACK_SIZEOF(experiment_stack), experiment_task_entry,
			NULL, NULL, NULL, K_PRIO_PREEMPT(6), 0, K_NO_WAIT);
	k_thread_name_set(&normal_thread_data, "NormalTask");
	k_thread_name_set(&experiment_thread_data, "SMARM_Experiment_Task");
	return 0;
}

#endif /* default AuthReq harness */

#if !SMARM_GATE1_ENABLE
int main(void)
{
#if SMARM_RT_WORKLOAD_ENABLE
	smarm_rt_announce();
#if SMARM_RT_ATTEST_ENABLE
	printk("SMARM RT workload enabled; concurrent Original PSA attestation enabled.\n");
#else
	printk("SMARM RT workload enabled; PSA attestation is not invoked.\n");
#endif
#elif SMARM_FAR_ENABLE
	smarm_far_start();
#elif SMARM_MT1000_ENABLE
	smarm_mt1000_start();
#else
	(void)authreq_harness_start();
#endif
	return 0;
}
#endif
