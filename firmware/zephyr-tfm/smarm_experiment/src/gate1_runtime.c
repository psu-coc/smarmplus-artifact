/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/counter.h>
#include <zephyr/sys/printk.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "smarm_partition.h"
#include "../crypto/smarm_config.h"

#define GATE1_TIM2_COUNTER_NODE DT_CHILD(DT_NODELABEL(timers2), counter)
#define GATE1_DWT_DEMCR (*(volatile uint32_t *)0xE000EDFCU)
#define GATE1_DWT_CTRL (*(volatile uint32_t *)0xE0001000U)
#define GATE1_DWT_CYCCNT (*(volatile uint32_t *)0xE0001004U)
#define GATE1_DWT_TRCENA (1UL << 24)
#define GATE1_DWT_CYCCNTENA (1UL << 0)
#define GATE1_DWT_NOCYCCNT (1UL << 25)
#define GATE1_CPU_HZ 110000000U
#define GATE1_ROUNDS 10U
#define GATE1_NS256_BYTES 0x40000U

#if ATTEST_SHUFFLE_MODE == SMARM_MODE_ORIGINAL
#define GATE1_MODE_NAME "Original"
#elif ATTEST_SHUFFLE_MODE == SMARM_MODE_PRNG
#define GATE1_MODE_NAME "PRNG"
#else
#define GATE1_MODE_NAME "FPE"
#endif

BUILD_ASSERT(DT_NODE_HAS_STATUS(GATE1_TIM2_COUNTER_NODE, okay),
             "Gate 1 requires enabled TIM2 counter");

static const struct device *const gate1_tim2 =
	DEVICE_DT_GET(GATE1_TIM2_COUNTER_NODE);
static uint32_t gate1_tim2_hz;

static uint32_t gate1_now_us(void)
{
	uint32_t ticks;

	if (counter_get_value(gate1_tim2, &ticks) != 0) {
		return 0U;
	}
	return (uint32_t)(((uint64_t)ticks * 1000000ULL) / gate1_tim2_hz);
}

static int gate1_timebase_init(void)
{
	uint32_t t0, t1, d0, d1;

	if (!device_is_ready(gate1_tim2)) {
		return -ENODEV;
	}
	if (counter_start(gate1_tim2) < 0) {
		return -EIO;
	}
	gate1_tim2_hz = counter_get_frequency(gate1_tim2);
	if (gate1_tim2_hz != 1000000U) {
		return -ERANGE;
	}

	GATE1_DWT_DEMCR |= GATE1_DWT_TRCENA;
	GATE1_DWT_CYCCNT = 0U;
	GATE1_DWT_CTRL |= GATE1_DWT_CYCCNTENA;
	if ((GATE1_DWT_CTRL & GATE1_DWT_NOCYCCNT) != 0U ||
	    (GATE1_DWT_CTRL & GATE1_DWT_CYCCNTENA) == 0U) {
		return -ENOTSUP;
	}

	(void)counter_get_value(gate1_tim2, &t0);
	d0 = GATE1_DWT_CYCCNT;
	k_busy_wait(1000U);
	(void)counter_get_value(gate1_tim2, &t1);
	d1 = GATE1_DWT_CYCCNT;
	printk("GATE1_TIMEBASE source=TIM2 counter_hz=%u tim2_us=%u "
	       "dwt_cycles=%u dwt_us=%u\r\n", gate1_tim2_hz, t1 - t0,
	       d1 - d0, (uint32_t)(((uint64_t)(d1 - d0) * 1000000ULL) /
       GATE1_CPU_HZ));
	return 0;
}

int main(void)
{
	uint8_t digest[ATTEST_DIGEST_SIZE];
	uint32_t runtime_ms[GATE1_ROUNDS];
	uint32_t failures = 0U;

	printk("GATE1_NS256 mode=%s B=%u region=0x08040000 size=0x40000 "
	       "rounds=10 no_NormalTask=1 irq_policy=per_block\r\n",
	       GATE1_MODE_NAME, (unsigned)ATTEST_BLOCK_SIZE);
	if (gate1_timebase_init() != 0) {
		printk("GATE1_ABORT timebase_init_failed\r\n");
		return 0;
	}

	printk("GATE1_READY no_rt_workload=1 traversal_bytes=%u "
	       "blocks=%u warmup_ms=1000 inter_round_ms=2000\r\n",
	       GATE1_NS256_BYTES,
	       (unsigned)(GATE1_NS256_BYTES / ATTEST_BLOCK_SIZE));
	smarm_attest_init_k_req();
	(void)smarm_attest_open();
	k_msleep(1000);

	for (uint32_t round = 0U; round < GATE1_ROUNDS; ++round) {
		SECURE_AttestRequest_t req;
		SECURE_AttestReport_t report;
		uint32_t start_us, end_us, elapsed_us;
		int32_t status;

		smarm_attest_next_req(&req);
		start_us = gate1_now_us();
		status = smarm_attest_call(digest, &req, &report);
		end_us = gate1_now_us();
		elapsed_us = end_us - start_us;
		runtime_ms[round] = elapsed_us / 1000U;
		if (status != ATTEST_OK) {
			failures++;
		}
		printk("GATE1_ROUND round=%u runtime_us=%u runtime_ms=%u "
		       "status=%d ns_activations=0\r\n", round + 1U, elapsed_us,
		       runtime_ms[round], (int)status);
		k_msleep(2000);
	}

	uint32_t sum = 0U;
	uint32_t min = runtime_ms[0];
	uint32_t max = runtime_ms[0];
	for (uint32_t i = 0U; i < GATE1_ROUNDS; ++i) {
		sum += runtime_ms[i];
		if (runtime_ms[i] < min) min = runtime_ms[i];
		if (runtime_ms[i] > max) max = runtime_ms[i];
	}
	printk("GATE1_SUMMARY mode=%s B=%u region=0x08040000 size=0x40000 "
	       "rounds=%u failures=%u ns_activations=0 mean_ms=%u min_ms=%u "
	       "max_ms=%u\r\n", GATE1_MODE_NAME,
	       (unsigned)ATTEST_BLOCK_SIZE, GATE1_ROUNDS, failures,
	       sum / GATE1_ROUNDS, min, max);
	printk("GATE1_DONE\r\n");
	return 0;
}
