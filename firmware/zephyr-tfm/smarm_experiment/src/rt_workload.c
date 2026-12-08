/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/counter.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/time_units.h>
#include <limits.h>
#include <string.h>

#include "rt_workload.h"
#include "smarm_partition.h"
#include "../crypto/smarm_config.h"

#if ATTEST_SHUFFLE_MODE == SMARM_MODE_ORIGINAL
#define SMARM_RT_MODE_NAME "Original"
#elif ATTEST_SHUFFLE_MODE == SMARM_MODE_PRNG
#define SMARM_RT_MODE_NAME "PRNG"
#else
#define SMARM_RT_MODE_NAME "FPE"
#endif

#define SONAR_TIMEOUT_US 30000U
#define DMR_ONTIME 0U
#define DMR_LATE 1U
#define DMR_INCOMPLETE 2U
#define DMR_CENSORED 3U
#define DMR_INSTR_LOST 4U

#define RT_TIM2_COUNTER_NODE DT_CHILD(DT_NODELABEL(timers2), counter)
#define RT_DWT_DEMCR (*(volatile uint32_t *)0xE000EDFCU)
#define RT_DWT_CTRL (*(volatile uint32_t *)0xE0001000U)
#define RT_DWT_CYCCNT (*(volatile uint32_t *)0xE0001004U)
#define RT_DWT_TRCENA (1UL << 24)
#define RT_DWT_CYCCNTENA (1UL << 0)
#define RT_DWT_NOCYCCNT (1UL << 25)
#define RT_CPU_HZ 110000000U

BUILD_ASSERT(DT_NODE_HAS_STATUS(RT_TIM2_COUNTER_NODE, okay),
	"Gate 3 requires enabled TIM2 counter");
static const struct device *const rt_tim2 = DEVICE_DT_GET(RT_TIM2_COUNTER_NODE);
static uint32_t rt_tim2_hz;

static const struct gpio_dt_spec sonar_sig =
	GPIO_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), gpios, 0);
static const struct gpio_dt_spec wheel_in =
	GPIO_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), gpios, 1);

static struct gpio_callback wheel_cb;
static volatile uint32_t wheel_edges;
static atomic_t ready_mask;
static atomic_t observation_t0_tick;
static atomic_t observation_stamp_ready;
static atomic_t observation_done_mask;
static uint32_t observation_tend_us;
static uint32_t observation_t0_us;
static uint32_t observation_tick0;
static struct smarm_rt_job_record sonar_rec[SMARM_RT_REC_CAP];
static struct smarm_rt_job_record wheel_rec[SMARM_RT_REC_CAP];
static uint32_t sonar_n, wheel_n, sonar_ovf, wheel_ovf;
static uint32_t sonar_sum_abs_jitter, wheel_sum_abs_jitter;
static uint32_t sonar_jitter_pairs, wheel_jitter_pairs;
static uint32_t sonar_prev_s, wheel_prev_s;
static uint32_t sonar_dmr[5], wheel_dmr[5];

#if SMARM_RT_ATTEST_ENABLE
static volatile uint32_t attest_rounds;
static volatile uint32_t attest_rounds_in_obs;
static volatile uint32_t attest_rounds_boundary;
static volatile uint32_t attest_failures;
static volatile uint32_t attest_runtime_sum_us;
static volatile uint32_t attest_runtime_last_us;
static volatile uint32_t attest_runtime_max_us;
static atomic_t attest_done;
#endif

static inline uint32_t rt_now_us(void)
{
	uint32_t ticks = 0U;
	(void)counter_get_value(rt_tim2, &ticks);
	return (uint32_t)(((uint64_t)ticks * 1000000ULL) / rt_tim2_hz);
}

static int rt_timebase_init(void)
{
	uint32_t t0, t1, d0, d1;

	if (!device_is_ready(rt_tim2)) {
		return -ENODEV;
	}
	if (counter_start(rt_tim2) < 0) {
		return -EIO;
	}
	rt_tim2_hz = counter_get_frequency(rt_tim2);
	if (rt_tim2_hz != 1000000U) {
		return -ERANGE;
	}

	RT_DWT_DEMCR |= RT_DWT_TRCENA;
	RT_DWT_CYCCNT = 0U;
	RT_DWT_CTRL |= RT_DWT_CYCCNTENA;
	if ((RT_DWT_CTRL & RT_DWT_NOCYCCNT) != 0U ||
	    (RT_DWT_CTRL & RT_DWT_CYCCNTENA) == 0U) {
		return -ENOTSUP;
	}
	t0 = counter_get_value(rt_tim2, &t0) == 0 ? t0 : 0U;
	d0 = RT_DWT_CYCCNT;
	k_busy_wait(1000U);
	(void)counter_get_value(rt_tim2, &t1);
	d1 = RT_DWT_CYCCNT;
	printk("RT_TIMEBASE source=TIM2 counter_hz=%u tim2_us=%u dwt_cycles=%u dwt_us=%u\r\n",
	       rt_tim2_hz, (uint32_t)(t1 - t0), d1 - d0,
	       (uint32_t)(((uint64_t)(d1 - d0) * 1000000ULL) / RT_CPU_HZ));
	return 0;
}

static void rt_sleep_until(uint32_t target_tick)
{
	for (;;) {
		uint32_t now = (uint32_t)k_uptime_ticks();
		int32_t delta = (int32_t)(target_tick - now);
		if (delta <= 0) {
			return;
		}
		k_sleep(K_TIMEOUT_ABS_TICKS(target_tick));
	}
}

static uint8_t rt_classify(uint32_t release_us, uint32_t finish_us,
				   bool have_finish)
{
	uint32_t deadline = release_us + SMARM_RT_PERIOD_US;
	if ((int32_t)(deadline - observation_tend_us) > 0) {
		return DMR_CENSORED;
	}
	if (!have_finish) {
		return DMR_INCOMPLETE;
	}
	return ((int32_t)(finish_us - deadline) > 0) ? DMR_LATE : DMR_ONTIME;
}

static void rt_record(struct smarm_rt_job_record *records, uint32_t *count,
			      uint32_t *overflow, uint32_t sched_tick,
			      uint32_t start_us, uint32_t finish_us,
			      uint32_t window_open_us, bool have_finish,
			      uint32_t *prev_start, uint32_t *jitter_sum,
			      uint32_t *jitter_pairs, uint32_t *dmr)
{
	uint32_t release_us = observation_t0_us +
		((uint32_t)(sched_tick - observation_tick0) * 1000U);
	uint32_t before_ms = 0U;
	uint8_t status;
	if (window_open_us != 0U && (int32_t)(start_us - window_open_us) >= 0) {
		uint32_t diff = start_us - window_open_us;
		before_ms = (diff + 500U) / 1000U;
		if (before_ms > UINT16_MAX) {
			before_ms = UINT16_MAX;
		}
	}
	status = rt_classify(release_us, finish_us, have_finish);
	if (*prev_start != 0U) {
		uint32_t interval = start_us - *prev_start;
		uint32_t abs_dev = (interval >= SMARM_RT_PERIOD_US) ?
			(interval - SMARM_RT_PERIOD_US) : (SMARM_RT_PERIOD_US - interval);
		*jitter_sum += abs_dev;
		(*jitter_pairs)++;
	}
	*prev_start = start_us;
	if (status < 5U) {
		dmr[status]++;
	}
	if (*count < SMARM_RT_REC_CAP) {
		struct smarm_rt_job_record *r = &records[*count];
		r->s_us = start_us;
		r->f_us = have_finish ? finish_us : 0U;
		r->sched_wake_tick = sched_tick;
		r->window_open_before_ms = (uint16_t)before_ms;
		r->status = status;
		r->flags = 0U;
		(*count)++;
	} else {
		(*overflow)++;
	}
}

static void wheel_isr(const struct device *port, struct gpio_callback *cb,
			      uint32_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	wheel_edges++;
}

static int sonar_read_cm(uint32_t *echo_us, uint32_t *span_us)
{
	uint32_t span0 = rt_now_us();
	uint32_t t;
	int value = -1;
	*echo_us = 0U;
	*span_us = 0U;
	if (gpio_pin_configure_dt(&sonar_sig, GPIO_OUTPUT_INACTIVE) < 0) {
		return -10;
	}
	gpio_pin_set_dt(&sonar_sig, 0);
	k_busy_wait(2);
	gpio_pin_set_dt(&sonar_sig, 1);
	k_busy_wait(20);
	gpio_pin_set_dt(&sonar_sig, 0);
	if (gpio_pin_configure_dt(&sonar_sig, GPIO_INPUT) < 0) {
		return -11;
	}
	t = rt_now_us();
	while (gpio_pin_get_dt(&sonar_sig) > 0) {
		if ((rt_now_us() - t) > SONAR_TIMEOUT_US) {
			value = -4;
			goto done;
		}
	}
	t = rt_now_us();
	while (gpio_pin_get_dt(&sonar_sig) == 0) {
		if ((rt_now_us() - t) > SONAR_TIMEOUT_US) {
			value = -1;
			goto done;
		}
	}
	t = rt_now_us();
	while (gpio_pin_get_dt(&sonar_sig) > 0) {
		if ((rt_now_us() - t) > SONAR_TIMEOUT_US) {
			value = -2;
			goto done;
		}
	}
	*echo_us = rt_now_us() - t;
	value = (*echo_us < 100U) ? -3 : (int)(*echo_us / 58U);
done:
	*span_us = rt_now_us() - span0;
	return value;
}

/* Step 5F bounded Sonar workload: trigger only, then one non-blocking
 * level sample.  No echo wait or distance evaluation is part of this path. */
static int sonar_bounded_trigger_sample(uint32_t *sample_us, uint32_t *span_us)
{
	uint32_t start = rt_now_us();
	int level;

	*sample_us = 0U;
	*span_us = 0U;
	if (gpio_pin_configure_dt(&sonar_sig, GPIO_OUTPUT_INACTIVE) < 0) {
		return -10;
	}
	gpio_pin_set_dt(&sonar_sig, 0);
	k_busy_wait(2U);
	gpio_pin_set_dt(&sonar_sig, 1);
	k_busy_wait(20U);
	gpio_pin_set_dt(&sonar_sig, 0);
	if (gpio_pin_configure_dt(&sonar_sig, GPIO_INPUT) < 0) {
		return -11;
	}
	level = gpio_pin_get_dt(&sonar_sig);
	*sample_us = (uint32_t)(level > 0 ? 1U : 0U);
	*span_us = rt_now_us() - start;
	return level;
}

static void rt_wait_for_observation(uint32_t bit)
{
	uint32_t old = (uint32_t)atomic_or(&ready_mask, (atomic_val_t)bit);
	if ((old | bit) == 3U) {
		uint32_t now = (uint32_t)k_uptime_ticks();
		atomic_cas(&observation_t0_tick, 0, (atomic_val_t)(now +
			k_us_to_ticks_ceil32(SMARM_RT_WARMUP_US)));
	}
	while (atomic_get(&observation_t0_tick) == 0) {
		k_sleep(K_MSEC(1));
	}
	{
		uint32_t t0_tick = (uint32_t)atomic_get(&observation_t0_tick);
		rt_sleep_until(t0_tick);
		if (atomic_cas(&observation_stamp_ready, 0, 1)) {
			observation_tick0 = t0_tick;
			observation_t0_us = rt_now_us();
			observation_tend_us = observation_t0_us + SMARM_RT_OBS_US;
		}
		while (atomic_get(&observation_stamp_ready) == 0) {
			k_yield();
		}
	}
}

static void sonar_thread(void *a, void *b, void *c)
{
	uint32_t next, job = 0U;
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	rt_wait_for_observation(1U);
	#if (SMARM_RT_PROFILE == SMARM_RT_PROFILE_10HZ10HZ) || \
		(SMARM_RT_PROFILE == SMARM_RT_PROFILE_DUAL100) || \
		(SMARM_RT_PROFILE == SMARM_RT_PROFILE_DUAL1000)
	next = observation_tick0;
	for (;;) {
		uint32_t start, finish, echo, span;
		int cm;
		next += k_us_to_ticks_ceil32(SMARM_RT_PERIOD_US);
		rt_sleep_until(next);
		start = rt_now_us();
		if ((int32_t)(start - observation_tend_us) >= 0) {
			rt_record(sonar_rec, &sonar_n, &sonar_ovf, next, start, 0, 0, false,
				  &sonar_prev_s, &sonar_sum_abs_jitter, &sonar_jitter_pairs, sonar_dmr);
			break;
		}
	#if SMARM_RT_PROFILE == SMARM_RT_PROFILE_10HZ10HZ
		cm = sonar_read_cm(&echo, &span);
	#else
		cm = sonar_bounded_trigger_sample(&echo, &span);
	#endif
		ARG_UNUSED(cm); ARG_UNUSED(echo); ARG_UNUSED(span);
		finish = rt_now_us();
		rt_record(sonar_rec, &sonar_n, &sonar_ovf, next, start, finish, 0, true,
			  &sonar_prev_s, &sonar_sum_abs_jitter, &sonar_jitter_pairs, sonar_dmr);
		job++;
	}
#else
	ARG_UNUSED(next); ARG_UNUSED(job);
#endif
	atomic_or(&observation_done_mask, 1U);
}

static void wheel_thread(void *a, void *b, void *c)
{
	uint32_t next, job = 0U;
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	rt_wait_for_observation(2U);
	next = observation_tick0;
	for (;;) {
		uint32_t open, start, finish, tick;
		uint32_t edges0;
		uint32_t pulse_count;
		uint8_t flags = 0U;
		tick = next + k_us_to_ticks_ceil32(SMARM_RT_PERIOD_US);
		open = rt_now_us();
		if ((int32_t)(open - observation_tend_us) >= 0) {
			break;
		}
		edges0 = wheel_edges;
		next = tick;
		rt_sleep_until(next);
		start = rt_now_us();
		if ((int32_t)(start - observation_tend_us) >= 0) {
			/* Preserve the released boundary event, but do not execute a new
			 * Wheel workload after the observation window has closed. */
			rt_record(wheel_rec, &wheel_n, &wheel_ovf, next, start, 0, open, false,
				  &wheel_prev_s, &wheel_sum_abs_jitter, &wheel_jitter_pairs, wheel_dmr);
			break;
		}
		pulse_count = wheel_edges - edges0;
		finish = rt_now_us();
		rt_record(wheel_rec, &wheel_n, &wheel_ovf, next, start, finish, open, true,
			  &wheel_prev_s, &wheel_sum_abs_jitter, &wheel_jitter_pairs, wheel_dmr);
		if (finish - start > SMARM_RT_WHEEL_COMPUTE_D_US && wheel_n > 0U) {
			flags |= 1U;
		}
		if (wheel_n > 0U) {
			wheel_rec[wheel_n - 1U].flags = flags;
		}
		ARG_UNUSED(pulse_count);
		job++;
	}
	atomic_or(&observation_done_mask, 2U);
}

#if SMARM_RT_ATTEST_ENABLE
static void attest_thread(void *a, void *b, void *c)
{
	uint8_t digest[ATTEST_DIGEST_SIZE];
	SECURE_AttestRequest_t req;
	SECURE_AttestReport_t report;
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);

	smarm_attest_init_k_req();
	(void)smarm_attest_open();
	while (atomic_get(&observation_stamp_ready) == 0) {
		k_sleep(K_MSEC(1));
	}
	while ((int32_t)(rt_now_us() - observation_tend_us) < 0) {
		uint32_t t0, t1, elapsed;
		int32_t status;

		smarm_attest_next_req(&req);
		t0 = rt_now_us();
		status = smarm_attest_call(digest, &req, &report);
		t1 = rt_now_us();
		elapsed = t1 - t0;
		attest_rounds++;
		attest_runtime_last_us = elapsed;
		attest_runtime_sum_us += elapsed;
		if (elapsed > attest_runtime_max_us) {
			attest_runtime_max_us = elapsed;
		}
		if (status != ATTEST_OK) {
			attest_failures++;
		}
		if ((int32_t)(t1 - observation_tend_us) < 0) {
			attest_rounds_in_obs++;
		} else {
			attest_rounds_boundary++;
		}
	}
	atomic_set(&attest_done, 1);
	for (;;) {
		k_sleep(K_FOREVER);
	}
}
#endif

K_THREAD_STACK_DEFINE(rt_sonar_stack, 4096);
K_THREAD_STACK_DEFINE(rt_wheel_stack, 2048);
static struct k_thread rt_sonar_thread_data, rt_wheel_thread_data;

static void rt_dump(const char *name, const struct smarm_rt_job_record *r,
			    uint32_t n, uint32_t ovf, uint32_t pairs,
			    uint32_t sum_jitter, const uint32_t dmr[5])
{
	uint32_t i;
	printk("RT_SUMMARY sensor=%s records=%u overflow=%u jitter_pairs=%u mean_abs_interstart_us=%u dmr_ontime=%u dmr_late=%u dmr_incomplete=%u dmr_censored=%u dmr_instr_lost=%u\r\n",
	       name, n, ovf, pairs, pairs ? sum_jitter / pairs : 0U,
	       dmr[0], dmr[1], dmr[2], dmr[3], dmr[4]);
	for (i = 0U; i < n; ++i) {
		printk("RT_REC sensor=%s index=%u s_us=%u f_us=%u sched_wake_tick=%u window_open_before_ms=%u status=%u flags=%u\r\n",
		       name, i, r[i].s_us, r[i].f_us, r[i].sched_wake_tick,
		       r[i].window_open_before_ms, r[i].status, r[i].flags);
	}
}

static void rt_dump_thread(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	while (atomic_get(&observation_stamp_ready) == 0) {
		k_sleep(K_MSEC(1));
	}
	#if (SMARM_RT_PROFILE == SMARM_RT_PROFILE_10HZ10HZ) || \
		(SMARM_RT_PROFILE == SMARM_RT_PROFILE_DUAL100) || \
		(SMARM_RT_PROFILE == SMARM_RT_PROFILE_DUAL1000)
	while ((atomic_get(&observation_done_mask) & 3U) != 3U) {
		k_sleep(K_MSEC(10));
	}
#else
	while ((atomic_get(&observation_done_mask) & 2U) == 0U) {
		k_sleep(K_MSEC(10));
	}
#endif
#if SMARM_RT_ATTEST_ENABLE
	while (atomic_get(&attest_done) == 0) {
		k_sleep(K_MSEC(10));
	}
	printk("RT_ATTEST rounds=%u in_window=%u boundary=%u failures=%u "
	       "runtime_sum_us=%u runtime_last_us=%u runtime_max_us=%u\r\n",
	       attest_rounds, attest_rounds_in_obs, attest_rounds_boundary,
	       attest_failures, attest_runtime_sum_us, attest_runtime_last_us,
	       attest_runtime_max_us);
#endif
	printk("RT_OBS profile=%u warmup_us=%u duration_us=%u period_us=%u "
	       "period_ticks=%u tick0=%u t0_us=%u tend_us=%u first_release_tick=%u "
	       "tim2_hz=%u d_compute_us=%u\r\n",
	       SMARM_RT_PROFILE, SMARM_RT_WARMUP_US, SMARM_RT_OBS_US,
	       SMARM_RT_PERIOD_US, k_us_to_ticks_ceil32(SMARM_RT_PERIOD_US),
	       observation_tick0, observation_t0_us, observation_tend_us,
	       observation_tick0 + k_us_to_ticks_ceil32(SMARM_RT_PERIOD_US),
	       rt_tim2_hz, SMARM_RT_WHEEL_COMPUTE_D_US);
	#if (SMARM_RT_PROFILE == SMARM_RT_PROFILE_10HZ10HZ) || \
		(SMARM_RT_PROFILE == SMARM_RT_PROFILE_DUAL100) || \
		(SMARM_RT_PROFILE == SMARM_RT_PROFILE_DUAL1000)
	rt_dump("sonar", sonar_rec, sonar_n, sonar_ovf, sonar_jitter_pairs,
		 sonar_sum_abs_jitter, sonar_dmr);
#endif
	rt_dump("wheel", wheel_rec, wheel_n, wheel_ovf, wheel_jitter_pairs,
		 wheel_sum_abs_jitter, wheel_dmr);
	while (1) {
		k_sleep(K_FOREVER);
	}
}

K_THREAD_STACK_DEFINE(rt_dump_stack, 2048);
static struct k_thread rt_dump_thread_data;
#if SMARM_RT_ATTEST_ENABLE
K_THREAD_STACK_DEFINE(rt_attest_stack, 8192);
static struct k_thread rt_attest_thread_data;
#endif

void smarm_rt_announce(void)
{
	int ret;
	ret = rt_timebase_init();
	if (ret < 0) {
		printk("RT_ERROR timebase=%d\r\n", ret);
		return;
	}
	ret = gpio_pin_configure_dt(&wheel_in, GPIO_INPUT | GPIO_PULL_UP);
	if (ret < 0) {
		printk("RT_ERROR wheel_gpio=%d\r\n", ret);
		return;
	}
	gpio_init_callback(&wheel_cb, wheel_isr, BIT(wheel_in.pin));
	if (gpio_add_callback(wheel_in.port, &wheel_cb) < 0 ||
	    gpio_pin_interrupt_configure_dt(&wheel_in, GPIO_INT_EDGE_RISING) < 0) {
		printk("RT_ERROR wheel_irq\r\n");
		return;
	}
#if SMARM_RT_ATTEST_ENABLE
	printk("RT_WORKLOAD profile=%u sonar=D11_PA7 wheel=D12_PA6 "
	       "attestation=%s_B%u uart_records=machine_readable\r\n",
	       SMARM_RT_PROFILE, SMARM_RT_MODE_NAME,
	       (unsigned)ATTEST_BLOCK_SIZE);
#else
	printk("RT_WORKLOAD profile=%u sonar=D11_PA7 wheel=D12_PA6 "
	       "no_attestation=1 uart_records=machine_readable\r\n",
	       SMARM_RT_PROFILE);
#endif
	k_thread_create(&rt_sonar_thread_data, rt_sonar_stack,
			K_THREAD_STACK_SIZEOF(rt_sonar_stack), sonar_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
	k_thread_create(&rt_wheel_thread_data, rt_wheel_stack,
			K_THREAD_STACK_SIZEOF(rt_wheel_stack), wheel_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(4), 0, K_NO_WAIT);
#if SMARM_RT_ATTEST_ENABLE
	k_thread_create(&rt_attest_thread_data, rt_attest_stack,
			K_THREAD_STACK_SIZEOF(rt_attest_stack), attest_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(6), 0, K_NO_WAIT);
#endif
	k_thread_create(&rt_dump_thread_data, rt_dump_stack,
			K_THREAD_STACK_SIZEOF(rt_dump_stack), rt_dump_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(6), 0, K_NO_WAIT);
}
