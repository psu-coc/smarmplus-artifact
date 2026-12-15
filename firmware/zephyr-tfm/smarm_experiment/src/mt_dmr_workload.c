/*
 * Multi-task 1000Hz1000Hz Sonar + Wheel + AuthReq attestation harness with
 * the formal DMR ledger.
 *
 * Port of FreeRTOS feat/smarm-auth-req @ 6380be7 NonSecure/Src/main.c with
 * PULSE_SMOKE_TEST=1, PHASE3_WITH_ORIGINAL_SMARM=1, RT_DMR_FORMAL=1,
 * RT_SENSOR_PROFILE=RT_PROFILE_1000HZ_1000HZ (PulseSmoke_Task,
 * WheelSmoke_Task, Phase3_Attest_Task, obs_sync_t0, dmr_*,
 * phase2_try_dump_csv). UART contract: ZEPHYR_PORTING_SPEC.md section 3.3.
 *
 * Zephyr mapping: osDelayUntil -> k_sleep(K_TIMEOUT_ABS_TICKS), tick count ->
 * k_uptime_ticks() (1 kHz), TIM2 1 MHz counter -> us_now(), PRIMASK sections
 * -> irq_lock(). Attestation failures are counted and reported with the
 * spec error tags at dump time so the observation window stays UART-quiet.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/counter.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/linker/section_tags.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include "mt_dmr_workload.h"
#include "smarm_partition.h"
#include "../crypto/smarm_config.h"

BUILD_ASSERT(CONFIG_SYS_CLOCK_TICKS_PER_SEC == 1000,
	     "DMR release map assumes a 1 ms kernel tick");

/*
 * Default (SMARM_MT_HZ=1000, SMARM_MT_NO_ATTEST=0, SMARM_MT_WHEEL_ONLY=0)
 * is the finalized dual 1000Hz1000Hz wall15 cell. Dual 10 Hz / wall30 and
 * dual 100 Hz / wall10 reuse the same release map and formal_dmr.csv schema.
 *
 * SMARM_MT_WHEEL_ONLY=1 drops SonarTask and uses FreeRTOS single-task Wheel
 * observation windows: 10 Hz / 300 s, 100 Hz / 30 s, 1000 Hz / 3 s.
 */
#ifndef SMARM_MT_HZ
#define SMARM_MT_HZ 1000
#endif
#ifndef SMARM_MT_NO_ATTEST
#define SMARM_MT_NO_ATTEST 0
#endif
#ifndef SMARM_MT_WHEEL_ONLY
#define SMARM_MT_WHEEL_ONLY 0
#endif

#if SMARM_MT_WHEEL_ONLY
#if SMARM_MT_HZ == 1000
#define RT_PROFILE_NAME        "Wheel1000"
#define RT_RUN_NAME            "wall3"
#define RT_PERIOD_MS           1U
#define RT_OBS_DURATION_US     3000000U
#define RT_OBS_NOMINAL_JOBS    3000U
#define RT_JOB_CAP             3100U
#elif SMARM_MT_HZ == 100
#define RT_PROFILE_NAME        "Wheel100"
#define RT_RUN_NAME            "wall30"
#define RT_PERIOD_MS           10U
#define RT_OBS_DURATION_US     30000000U
#define RT_OBS_NOMINAL_JOBS    3000U
#define RT_JOB_CAP             3100U
#elif SMARM_MT_HZ == 10
#define RT_PROFILE_NAME        "Wheel10"
#define RT_RUN_NAME            "wall300"
#define RT_PERIOD_MS           100U
#define RT_OBS_DURATION_US     300000000U
#define RT_OBS_NOMINAL_JOBS    3000U
#define RT_JOB_CAP             3100U
#else
#error "SMARM_MT_HZ must be 10, 100, or 1000"
#endif
#define OBS_READY_MASK         2U
#define OBS_DONE_MASK          2U
#define RT_SONAR_JOB_CAP       1U
#else /* concurrent Sonar + Wheel */
#if SMARM_MT_HZ == 1000
#define RT_PROFILE_NAME        "1000Hz1000Hz"
#define RT_RUN_NAME            "wall15"
#define RT_PERIOD_MS           1U
#define RT_OBS_DURATION_US     1500000U
#define RT_OBS_NOMINAL_JOBS    1500U
#define RT_JOB_CAP             1600U
#elif SMARM_MT_HZ == 100
#define RT_PROFILE_NAME        "100Hz100Hz"
#define RT_RUN_NAME            "wall10"
#define RT_PERIOD_MS           10U
#define RT_OBS_DURATION_US     10000000U
#define RT_OBS_NOMINAL_JOBS    1000U
#define RT_JOB_CAP             1100U
#elif SMARM_MT_HZ == 10
#define RT_PROFILE_NAME        "10Hz10Hz"
#define RT_RUN_NAME            "wall30"
#define RT_PERIOD_MS           100U
#define RT_OBS_DURATION_US     30000000U
#define RT_OBS_NOMINAL_JOBS    300U
#define RT_JOB_CAP             360U
#else
#error "SMARM_MT_HZ must be 10, 100, or 1000"
#endif
#define OBS_READY_MASK         3U
#define OBS_DONE_MASK          3U
#define RT_SONAR_JOB_CAP       RT_JOB_CAP
#endif /* SMARM_MT_WHEEL_ONLY */

#if SMARM_MT_NO_ATTEST
#define MT_SHUFFLE_NAME "no-att"
#else
#define MT_SHUFFLE_NAME ATTEST_SHUFFLE_MODE_NAME
#endif

#define RT_PERIOD_US           (RT_PERIOD_MS * 1000U)
#define RT_OBS_WARMUP_US       2000000U
#define RT_OBS_BINS            ((RT_OBS_DURATION_US + 999999U) / 1000000U)
#define RT_SONAR_D_US          RT_PERIOD_US
#define RT_WHEEL_D_COMPUTE_US  1000U
#define RT_WALL_TARGET_US      RT_OBS_DURATION_US
#define RT_ATTEST_MEM_SIZE     SMARM_NS256_SIZE_BYTES

#define DMR_ST_ONTIME          0U
#define DMR_ST_LATE            1U
#define DMR_ST_INCOMPLETE_MISS 2U
#define DMR_ST_CENSORED        3U
#define DMR_ST_INSTR_LOST      4U

#define SYST_LOAD (*(volatile uint32_t *)0xE000E014U)
#define SYST_VAL  (*(volatile uint32_t *)0xE000E018U)

#define TIM2_COUNTER_NODE DT_CHILD(DT_NODELABEL(timers2), counter)
BUILD_ASSERT(DT_NODE_HAS_STATUS(TIM2_COUNTER_NODE, okay),
	     "multi-task harness requires the TIM2 counter");
static const struct device *const tim2 = DEVICE_DT_GET(TIM2_COUNTER_NODE);

#if !SMARM_MT_WHEEL_ONLY
static const struct gpio_dt_spec sonar_sig =
	GPIO_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), gpios, 0);
#endif
static const struct gpio_dt_spec wheel_in =
	GPIO_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), gpios, 1);
static struct gpio_callback wheel_cb;
static volatile uint32_t g_wheel_edges;

typedef struct {
	uint32_t s_us;
	uint32_t f_us;
	uint32_t sched_wake_tick;
	uint16_t window_open_before_ms;
	uint8_t status;
	uint8_t flags;
} __packed dmr_job_rec_t;
BUILD_ASSERT(sizeof(dmr_job_rec_t) == 16, "DMR record must be 16 bytes");

typedef struct {
	uint32_t tick;
	uint32_t tim2_us;
	uint32_t sample_us;
	uint32_t elapsed_us;
	uint32_t load;
	uint32_t val;
	uint32_t val_span_cyc;
} dmr_tick_anchor_t;

static __noinit struct {
	uint32_t magic;
	uint32_t count;
} g_dmr_boot_store;
static uint32_t g_dmr_boot_count;

static dmr_job_rec_t g_dmr_sonar[RT_SONAR_JOB_CAP];
static dmr_job_rec_t g_dmr_wheel[RT_JOB_CAP];
static volatile uint32_t g_sonar_n, g_wheel_n;
static volatile uint32_t g_sonar_ovf, g_wheel_ovf;
static atomic_t g_done_mask;
static atomic_t g_dumped;
static volatile uint32_t g_wall_start_us, g_wall_end_us, g_wall_dump_us;

static volatile uint32_t g_attest_stop;
static volatile uint32_t g_attest_idle;
static volatile uint32_t g_attest_rounds;
static volatile uint32_t g_attest_rounds_at_stop;
static volatile uint32_t g_attest_rounds_boundary;
static volatile uint32_t g_attest_incomplete;
static volatile uint32_t g_attest_rounds_in_obs;
static volatile uint32_t g_attest_tdis_avg, g_attest_tdis_max, g_attest_last_ms;
static volatile uint32_t g_attest_errors;
static volatile int32_t g_attest_err_rc;
static volatile uint32_t g_attest_err_code;

static volatile uint32_t g_obs_epoch, g_obs_t0, g_obs_tend, g_obs_ready;
static volatile uint32_t g_obs_tick0, g_obs_tick_end, g_obs_drain_us;
static volatile uint32_t g_obs_tick0_tim2, g_obs_tick0_sample_us, g_obs_tick0_elapsed_us;
static volatile uint32_t g_obs_tick0_systick_load, g_obs_tick0_systick_val;
static volatile uint32_t g_obs_tick0_val_span;
static volatile uint32_t g_sonar_tick_entry, g_wheel_tick_entry;
static volatile uint32_t g_sonar_first_immediate, g_wheel_first_immediate;
static volatile uint32_t g_wheel_first_short_window;
static volatile uint32_t g_sonar_starts, g_sonar_comps, g_wheel_starts, g_wheel_comps;
static uint16_t g_sonar_bin_start[RT_OBS_BINS], g_sonar_bin_comp[RT_OBS_BINS];
static uint16_t g_wheel_bin_start[RT_OBS_BINS], g_wheel_bin_comp[RT_OBS_BINS];
static uint32_t g_sonar_isum, g_sonar_imax, g_sonar_imin, g_sonar_ipairs;
static uint32_t g_sonar_osum, g_sonar_omax, g_sonar_omin, g_sonar_opairs;
static uint32_t g_wheel_isum, g_wheel_imax, g_wheel_imin, g_wheel_ipairs;
static uint32_t g_wheel_osum, g_wheel_omax, g_wheel_omin, g_wheel_opairs;

static const struct device *const ns_uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

/*
 * Blocking UART output with IRQs enabled between characters, like the
 * FreeRTOS ns_uart_transmit(). CONFIG_PRINTK_SYNC holds a spinlock for a whole
 * mt_printf() line, which would drop SysTick ticks during the dump.
 */
static void mt_printf(const char *fmt, ...)
{
	char line[768];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintk(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (n < 0) {
		return;
	}
	n = MIN(n, (int)sizeof(line) - 1);
	for (int i = 0; i < n; i++) {
		if (line[i] == '\n') {
			uart_poll_out(ns_uart, '\r');
		}
		uart_poll_out(ns_uart, line[i]);
	}
}

static inline uint32_t us_now(void)
{
	uint32_t v = 0U;

	(void)counter_get_value(tim2, &v);
	return v;
}

static inline uint32_t tick_now(void)
{
	return (uint32_t)k_uptime_ticks();
}

/*
 * CMSIS osDelayUntil(): returns at once when the target is not in the future.
 * k_sleep(K_TIMEOUT_ABS_TICKS(W)) with W <= now still sleeps one tick.
 */
static void delay_until_tick(uint32_t W, uint32_t tick_before)
{
	if ((int32_t)(W - tick_before) > 0) {
		k_sleep(K_TIMEOUT_ABS_TICKS(W));
	}
}

static void dmr_boot_account(void)
{
	if (g_dmr_boot_store.magic != 0x444D5231U) {
		g_dmr_boot_store.magic = 0x444D5231U;
		g_dmr_boot_store.count = 1U;
	} else {
		g_dmr_boot_store.count++;
	}
	g_dmr_boot_count = g_dmr_boot_store.count;
}

static int obs_in_window(uint32_t t_us)
{
	return ((t_us - g_obs_t0) < RT_OBS_DURATION_US) ? 1 : 0;
}

static uint32_t obs_bin_index(uint32_t t_us)
{
	uint32_t d = t_us - g_obs_t0;

	return (d >= RT_OBS_DURATION_US) ? RT_OBS_BINS : d / 1000000U;
}

static void obs_note_interval(uint32_t *sum, uint32_t *mx, uint32_t *mn,
			      uint32_t *npairs, uint32_t dt)
{
	if (*npairs == 0U) {
		*mn = dt;
		*mx = dt;
	} else {
		if (dt > *mx) {
			*mx = dt;
		}
		if (dt < *mn) {
			*mn = dt;
		}
	}
	*sum += dt;
	(*npairs)++;
}

/* TIM2 time of the current SysTick edge (not T0, not a task wake). */
static void dmr_latch_tick_edge(dmr_tick_anchor_t *a)
{
	uint32_t load, val_before, val_after, us, tick, elapsed_cyc;
	uint32_t spins = 0U;
	unsigned int key = irq_lock();

	load = SYST_LOAD;
	do {
		val_before = SYST_VAL;
		us = us_now();
		val_after = SYST_VAL;
		tick = tick_now();
		spins++;
	} while ((val_after > val_before) && (spins < 8U));
	irq_unlock(key);
	if (val_after > val_before) {
		val_after = val_before;
	}
	elapsed_cyc = (val_after <= load) ? (load - val_after) : 0U;
	a->tick = tick;
	a->sample_us = us;
	a->load = load;
	a->val = val_after;
	a->val_span_cyc = val_before - val_after;
	if ((load + 1U) == 0U) {
		a->elapsed_us = 0U;
		a->tim2_us = us;
	} else {
		a->elapsed_us = (uint32_t)(((uint64_t)elapsed_cyc * 1000ULL) /
					   ((uint64_t)load + 1ULL));
		a->tim2_us = us - a->elapsed_us;
	}
}

/* Last ready task publishes epoch; T0 = epoch + warmup. Block until T0. */
static void obs_sync_t0(uint32_t ready_bit)
{
	unsigned int key = irq_lock();

	g_obs_ready |= ready_bit;
	if (((g_obs_ready & OBS_READY_MASK) == OBS_READY_MASK) &&
	    (g_obs_epoch == 0U)) {
		g_obs_epoch = us_now();
		g_obs_t0 = g_obs_epoch + RT_OBS_WARMUP_US;
		g_obs_tend = g_obs_t0 + RT_OBS_DURATION_US;
		g_wall_start_us = g_obs_t0;
	}
	irq_unlock(key);
	while (g_obs_epoch == 0U) {
		k_msleep(1);
	}
	while ((int32_t)(us_now() - g_obs_t0) < 0) {
		k_msleep(1);
	}
	key = irq_lock();
	if (g_obs_tick0 == 0U) {
		dmr_tick_anchor_t anchor;

		dmr_latch_tick_edge(&anchor);
		g_obs_tick0 = anchor.tick;
		g_obs_tick0_tim2 = anchor.tim2_us;
		g_obs_tick0_sample_us = anchor.sample_us;
		g_obs_tick0_elapsed_us = anchor.elapsed_us;
		g_obs_tick0_systick_load = anchor.load;
		g_obs_tick0_systick_val = anchor.val;
		g_obs_tick0_val_span = anchor.val_span_cyc;
	}
	irq_unlock(key);
}

static uint32_t dmr_map_release_us(uint32_t W)
{
	return g_obs_tick0_tim2 + (W - g_obs_tick0) * 1000U;
}

static uint16_t dmr_open_before_ms(uint32_t window_open_us, uint32_t s_us)
{
	uint32_t ms;

	if (window_open_us == 0U || (int32_t)(s_us - window_open_us) < 0) {
		return 0U;
	}
	ms = (s_us - window_open_us + 500U) / 1000U;
	return (ms > UINT16_MAX) ? UINT16_MAX : (uint16_t)ms;
}

static uint8_t dmr_classify(uint32_t d_us, uint32_t f_us, int have_finish)
{
	if ((int32_t)(d_us - g_obs_tend) > 0) {
		return DMR_ST_CENSORED;
	}
	if (!have_finish) {
		return DMR_ST_INCOMPLETE_MISS;
	}
	return ((int32_t)(f_us - d_us) > 0) ? DMR_ST_LATE : DMR_ST_ONTIME;
}

static const char *dmr_status_name(uint8_t st)
{
	switch (st) {
	case DMR_ST_ONTIME:
		return "ontime";
	case DMR_ST_LATE:
		return "late";
	case DMR_ST_INCOMPLETE_MISS:
		return "incomplete_miss";
	case DMR_ST_CENSORED:
		return "censored";
	default:
		return "instr_lost";
	}
}

static void dmr_fill(dmr_job_rec_t *out, uint32_t W, uint32_t s_us, uint32_t f_us,
		     int have_finish, uint32_t window_open_us, uint8_t flags)
{
	uint32_t d_us = dmr_map_release_us(W) + RT_PERIOD_US;

	out->sched_wake_tick = W;
	out->s_us = s_us;
	out->f_us = have_finish ? f_us : 0U;
	out->window_open_before_ms = dmr_open_before_ms(window_open_us, s_us);
	out->flags = flags;
	out->status = dmr_classify(d_us, f_us, have_finish);
}

/* Rows whose release is pre-T0 warm-up are not eligible; overflow -> instr_lost. */
static void dmr_store(dmr_job_rec_t *buf, volatile uint32_t *n,
		      volatile uint32_t *ovf, const dmr_job_rec_t *src)
{
	uint32_t r_us = dmr_map_release_us(src->sched_wake_tick);

	if ((int32_t)(r_us - (g_obs_t0 - 1000U)) < 0) {
		return;
	}
	if (*n < RT_JOB_CAP) {
		buf[*n] = *src;
		(*n)++;
	} else {
		(*ovf)++;
	}
}

#if !SMARM_MT_WHEEL_ONLY
/* Trigger stub (not a ranging measurement): 2 us low, 20 us high, one sample. */
static void us_sonar_sched_stub(void)
{
	(void)gpio_pin_configure_dt(&sonar_sig, GPIO_OUTPUT_INACTIVE);
	gpio_pin_set_dt(&sonar_sig, 0);
	k_busy_wait(2U);
	gpio_pin_set_dt(&sonar_sig, 1);
	k_busy_wait(20U);
	gpio_pin_set_dt(&sonar_sig, 0);
	(void)gpio_pin_configure_dt(&sonar_sig, GPIO_INPUT);
	(void)gpio_pin_get_dt(&sonar_sig);
}
#endif

static void wheel_isr(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(port); ARG_UNUSED(cb); ARG_UNUSED(pins);
	g_wheel_edges++;
}

static void print_attest_error(int32_t rc, uint32_t sau_avg)
{
	if (rc == ATTEST_ERR_AUTH || sau_avg == ATTEST_AUTH_FAIL_CODE) {
		mt_printf("SAU_config_avg_cycles=AUTH_FAIL(AuthReq)\n");
	} else if (rc == ATTEST_ERR_DMA || sau_avg == ATTEST_DMA_GUARD_FAIL_CODE) {
		mt_printf("SAU_config_avg_cycles=DMA_GUARD_ABORT\n");
	} else if (sau_avg == ATTEST_CMSE_REQ_FAIL_CODE) {
		mt_printf("SAU_config_avg_cycles=CMSE_FAIL(req ptr)\n");
	} else if (sau_avg == ATTEST_CMSE_DIGEST_FAIL_CODE) {
		mt_printf("SAU_config_avg_cycles=CMSE_FAIL(digest ptr)\n");
	} else {
		mt_printf("SAU_config_avg_cycles=ATTEST_ERR(rc=%ld,code=0x%08lX)\n",
		       (long)rc, (unsigned long)sau_avg);
	}
}

static void dump_csv_rows(const char *task, const dmr_job_rec_t *buf, uint32_t n,
			  bool has_window)
{
	for (uint32_t i = 0U; i < n; i++) {
		const dmr_job_rec_t *r = &buf[i];
		uint32_t r_us = dmr_map_release_us(r->sched_wake_tick);
		uint32_t d_us = r_us + RT_PERIOD_US;
		uint32_t wopen = (has_window && r->window_open_before_ms != 0U)
			? r->s_us - (uint32_t)r->window_open_before_ms * 1000U : 0U;

		mt_printf("%s,%lu,%u,%lu,%lu,%lu,%lu,%lu,%lu,%s,%u,%u,%lu,%lu,%lu,%lu,%lu,1\n",
		       task, (unsigned long)i, (unsigned)i,
		       (unsigned long)r->sched_wake_tick, (unsigned long)r_us,
		       (unsigned long)d_us, (unsigned long)r->s_us,
		       (unsigned long)r->f_us, (unsigned long)wopen,
		       dmr_status_name(r->status), (unsigned)r->status,
		       (unsigned)r->flags, (unsigned long)g_obs_t0,
		       (unsigned long)g_obs_tend, (unsigned long)g_obs_tick0,
		       (unsigned long)g_obs_tick0_tim2, (unsigned long)RT_PERIOD_US);
	}
}

static void phase2_try_dump_csv(void)
{
	if ((atomic_get(&g_done_mask) & OBS_DONE_MASK) != OBS_DONE_MASK ||
	    !atomic_cas(&g_dumped, 0, 1)) {
		return;
	}
	g_wall_end_us = g_obs_tend;
	if (g_obs_tick_end == 0U) {
		g_obs_tick_end = tick_now();
	}

	g_attest_rounds_at_stop = g_attest_rounds;
	g_attest_stop = 1U;
	{
		uint32_t wait_n = 0U;
		uint32_t drain0 = us_now();

		while ((g_attest_idle == 0U) && (wait_n < 6000U)) {
			k_msleep(10);
			wait_n++;
		}
		if (g_attest_idle == 0U) {
			g_attest_incomplete = 1U;
		}
		g_obs_drain_us = us_now() - drain0;
	}
	g_attest_rounds_boundary = g_attest_rounds - g_attest_rounds_at_stop;
	g_wall_dump_us = us_now();

	mt_printf("\n=== PHASE3 SMARM + sensors dump ===\n"
	       "profile=%s run=%s shuffle_mode=%s B=%u IRQ_HMAC=%u "
	       "USE_SAU=%u USE_SNAP=%u |M|=0x%lX attest_rounds=%lu "
	       "rounds_at_stop=%lu rounds_boundary=%lu incomplete=%lu "
	       "tdis_avg=%lu tdis_max=%lu last_round_ms=%lu\n",
	       RT_PROFILE_NAME, RT_RUN_NAME, MT_SHUFFLE_NAME,
	       (unsigned)ATTEST_BLOCK_SIZE, (unsigned)ATTEST_IRQ_HMAC_MASK, 0U, 0U,
	       (unsigned long)RT_ATTEST_MEM_SIZE,
	       (unsigned long)g_attest_rounds, (unsigned long)g_attest_rounds_at_stop,
	       (unsigned long)g_attest_rounds_boundary,
	       (unsigned long)g_attest_incomplete, (unsigned long)g_attest_tdis_avg,
	       (unsigned long)g_attest_tdis_max, (unsigned long)g_attest_last_ms);
	mt_printf("sonar_n=%lu wheel_n=%lu sonar_ovf=%lu wheel_ovf=%lu\n"
	       "wall_start_us=%lu wall_sensor_end_us=%lu wall_sensor_elapsed_us=%lu "
	       "wall_dump_us=%lu wall_target_us=%lu\n",
	       (unsigned long)g_sonar_n, (unsigned long)g_wheel_n,
	       (unsigned long)g_sonar_ovf, (unsigned long)g_wheel_ovf,
	       (unsigned long)g_wall_start_us, (unsigned long)g_wall_end_us,
	       (unsigned long)RT_OBS_DURATION_US, (unsigned long)g_wall_dump_us,
	       (unsigned long)RT_WALL_TARGET_US);

	{
		uint32_t tick_delta = g_obs_tick_end - g_obs_tick0;
		uint32_t obs_sec = RT_OBS_DURATION_US / 1000000U;
		uint32_t s_mHz = (obs_sec > 0U) ? (g_sonar_starts * 1000U) / obs_sec : 0U;
		uint32_t w_mHz = (obs_sec > 0U) ? (g_wheel_starts * 1000U) / obs_sec : 0U;
		uint32_t s_bin_min = UINT32_MAX, s_bin_max = 0U, s_lt10 = 0U;
		uint32_t w_bin_min = UINT32_MAX, w_bin_max = 0U, w_lt10 = 0U;

		for (uint32_t bin = 0U; bin < RT_OBS_BINS; bin++) {
			uint32_t ss = g_sonar_bin_start[bin];
			uint32_t ws = g_wheel_bin_start[bin];

			s_bin_min = MIN(s_bin_min, ss);
			s_bin_max = MAX(s_bin_max, ss);
			w_bin_min = MIN(w_bin_min, ws);
			w_bin_max = MAX(w_bin_max, ws);
			s_lt10 += (ss < 10U) ? 1U : 0U;
			w_lt10 += (ws < 10U) ? 1U : 0U;
		}
		mt_printf("OBS_WALL mode=TIM2_warmup_plus_fixed T0=%lu Tend=%lu "
		       "epoch=%lu warmup_us=%lu duration_us=%lu drain_us=%lu\n"
		       "nominal_jobs=%u P_us=%u sonar_lattice_D_us=%u "
		       "wheel_D_compute_us=%u wheel_D_formal=%s "
		       "tick0=%lu tick_end=%lu tick_delta=%lu tick_expected_approx=%lu\n",
		       (unsigned long)g_obs_t0, (unsigned long)g_obs_tend,
		       (unsigned long)g_obs_epoch, (unsigned long)RT_OBS_WARMUP_US,
		       (unsigned long)RT_OBS_DURATION_US, (unsigned long)g_obs_drain_us,
		       RT_OBS_NOMINAL_JOBS, RT_PERIOD_US, RT_SONAR_D_US,
		       RT_WHEEL_D_COMPUTE_US, "APPROVED_Q1Q5_D_eq_P",
		       (unsigned long)g_obs_tick0, (unsigned long)g_obs_tick_end,
		       (unsigned long)tick_delta,
		       (unsigned long)(RT_OBS_DURATION_US / 1000U));
		mt_printf("sonar_tick_entry=%lu wheel_tick_entry=%lu "
		       "sonar_first_immediate=%lu wheel_first_immediate=%lu "
		       "wheel_first_short_window=%lu\n"
		       "NOTE_INSTR: sched_wake_tick is DelayUntil target; "
		       "wall_sched_candidate_us is diagnostic NOT verified release; "
		       "lattice flags != formal DMR.\n",
		       (unsigned long)g_sonar_tick_entry, (unsigned long)g_wheel_tick_entry,
		       (unsigned long)g_sonar_first_immediate,
		       (unsigned long)g_wheel_first_immediate,
		       (unsigned long)g_wheel_first_short_window);
		mt_printf("sonar_starts=%lu sonar_comps=%lu sonar_freq_mHz=%lu "
		       "sonar_start_ratio_ppm=%lu sonar_comp_ratio_ppm=%lu\n"
		       "wheel_starts=%lu wheel_comps=%lu wheel_freq_mHz=%lu "
		       "wheel_start_ratio_ppm=%lu wheel_comp_ratio_ppm=%lu\n",
		       (unsigned long)g_sonar_starts, (unsigned long)g_sonar_comps,
		       (unsigned long)s_mHz,
		       (unsigned long)((g_sonar_starts * 1000000U) / RT_OBS_NOMINAL_JOBS),
		       (unsigned long)((g_sonar_comps * 1000000U) / RT_OBS_NOMINAL_JOBS),
		       (unsigned long)g_wheel_starts, (unsigned long)g_wheel_comps,
		       (unsigned long)w_mHz,
		       (unsigned long)((g_wheel_starts * 1000000U) / RT_OBS_NOMINAL_JOBS),
		       (unsigned long)((g_wheel_comps * 1000000U) / RT_OBS_NOMINAL_JOBS));
		mt_printf("sonar_bin_starts min/max/lt10=%lu/%lu/%lu "
		       "wheel_bin_starts min/max/lt10=%lu/%lu/%lu\n",
		       (unsigned long)s_bin_min, (unsigned long)s_bin_max,
		       (unsigned long)s_lt10, (unsigned long)w_bin_min,
		       (unsigned long)w_bin_max, (unsigned long)w_lt10);
		mt_printf("sonar_inter_start_us n/min/avg/max=%lu/%lu/%lu/%lu "
		       "sonar_out_iv_us n/min/avg/max=%lu/%lu/%lu/%lu\n",
		       (unsigned long)g_sonar_ipairs, (unsigned long)g_sonar_imin,
		       (unsigned long)(g_sonar_ipairs ? g_sonar_isum / g_sonar_ipairs : 0U),
		       (unsigned long)g_sonar_imax,
		       (unsigned long)g_sonar_opairs, (unsigned long)g_sonar_omin,
		       (unsigned long)(g_sonar_opairs ? g_sonar_osum / g_sonar_opairs : 0U),
		       (unsigned long)g_sonar_omax);
		mt_printf("wheel_inter_start_us n/min/avg/max=%lu/%lu/%lu/%lu "
		       "wheel_out_iv_us n/min/avg/max=%lu/%lu/%lu/%lu\n",
		       (unsigned long)g_wheel_ipairs, (unsigned long)g_wheel_imin,
		       (unsigned long)(g_wheel_ipairs ? g_wheel_isum / g_wheel_ipairs : 0U),
		       (unsigned long)g_wheel_imax,
		       (unsigned long)g_wheel_opairs, (unsigned long)g_wheel_omin,
		       (unsigned long)(g_wheel_opairs ? g_wheel_osum / g_wheel_opairs : 0U),
		       (unsigned long)g_wheel_omax);
		mt_printf("attest_rounds_in_obs=%lu (NSC finish with TIM2 in [T0,T0+60s))\n",
		       (unsigned long)g_attest_rounds_in_obs);
		mt_printf("attest_rc_errors=%lu\n", (unsigned long)g_attest_errors);
		if (g_attest_errors != 0U) {
			print_attest_error(g_attest_err_rc, g_attest_err_code);
		}
		mt_printf("BEGIN obs_per_second.csv\n"
		       "sec,sonar_starts,sonar_comps,wheel_starts,wheel_comps\n");
		for (uint32_t bin = 0U; bin < RT_OBS_BINS; bin++) {
			mt_printf("%lu,%u,%u,%u,%u\n", (unsigned long)bin,
			       g_sonar_bin_start[bin], g_sonar_bin_comp[bin],
			       g_wheel_bin_start[bin], g_wheel_bin_comp[bin]);
		}
		mt_printf("END obs_per_second.csv\n");
	}
	mt_printf("NOTE: nominal_schedule_us is TIM2 model (not observed release). "
	       "Negative schedule_start_dev = SysTick phase vs epoch; do not zero-subtract. "
	       "schedule_to_finish is NOT formal release-to-completion response.\n"
	       "OBS: starts/comps if TIM2 stamp in [T0,Tend). "
	       "s_exec=post-DelayUntil (Wheel: window_end). "
	       "Formal DMR/jitter offline via release map — lattice flags != DMR.\n");

	{
		dmr_tick_anchor_t end_anchor;
		uint32_t delta_tick, delta_tim2;

		dmr_latch_tick_edge(&end_anchor);
		delta_tick = end_anchor.tick - g_obs_tick0;
		delta_tim2 = end_anchor.tim2_us - g_obs_tick0_tim2;
		mt_printf("DMR_ANCHOR method=systick_edge tick0=%lu tick0_tim2_us=%lu "
		       "sample_us=%lu elapsed_us=%lu systick_load=%lu systick_val=%lu "
		       "val_span_cyc=%lu T0_us=%lu Tend_us=%lu\n",
		       (unsigned long)g_obs_tick0, (unsigned long)g_obs_tick0_tim2,
		       (unsigned long)g_obs_tick0_sample_us,
		       (unsigned long)g_obs_tick0_elapsed_us,
		       (unsigned long)g_obs_tick0_systick_load,
		       (unsigned long)g_obs_tick0_systick_val,
		       (unsigned long)g_obs_tick0_val_span,
		       (unsigned long)g_obs_t0, (unsigned long)g_obs_tend);
		mt_printf("DMR_CLOCK tick_end=%lu tick_end_tim2_us=%lu delta_tick=%lu "
		       "delta_tim2_us=%lu continuity_err_us=%ld\n",
		       (unsigned long)end_anchor.tick, (unsigned long)end_anchor.tim2_us,
		       (unsigned long)delta_tick, (unsigned long)delta_tim2,
		       (long)(int32_t)(delta_tim2 - delta_tick * 1000U));
		mt_printf("DMR_SESSION boot=%lu magic=DMR1\n", (unsigned long)g_dmr_boot_count);
	}

	mt_printf("BEGIN formal_dmr.csv\n"
	       "task,job_id,iter_ord,sched_wake_tick,r_us,d_us,s_us,f_us,"
	       "window_open_us,status,status_code,flags,"
	       "T0_us,Tend_us,tick0,tick0_tim2_us,period_us,D_equals_P\n");
	dump_csv_rows("sonar", g_dmr_sonar, g_sonar_n, false);
	dump_csv_rows("wheel", g_dmr_wheel, g_wheel_n, true);
	mt_printf("END formal_dmr.csv\n"
	       "=== PHASE3 DMR done profile=%s run=%s. Idle. ===\n",
	       RT_PROFILE_NAME, RT_RUN_NAME);
}

#if !SMARM_MT_WHEEL_ONLY
static void sonar_thread(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	uint32_t next, job = 0U, prev_start_us = 0U, prev_finish_us = 0U;
	uint32_t have_prev = 0U;

	mt_printf("SonarTask profile=%s run=%s: TIM2 warm%lus+obs%lus @%ums D=%ums; work=%s.\n",
	       RT_PROFILE_NAME, RT_RUN_NAME,
	       (unsigned long)(RT_OBS_WARMUP_US / 1000000U),
	       (unsigned long)(RT_OBS_DURATION_US / 1000000U),
	       RT_PERIOD_MS, RT_PERIOD_MS, "trigger_stub_no_echo");
	obs_sync_t0(1U);
	g_sonar_tick_entry = tick_now();
	next = g_sonar_tick_entry;
	if (next >= RT_PERIOD_MS) {
		next -= RT_PERIOD_MS;
	}

	for (;;) {
		uint32_t W, tick_before, s_us, f_us, bin;
		uint8_t instr_flags = 0U;
		dmr_job_rec_t rec;

		next += RT_PERIOD_MS;
		W = next;
		tick_before = tick_now();
		delay_until_tick(W, tick_before);
		s_us = us_now();
		if ((int32_t)(W - tick_before) <= 0) {
			instr_flags |= 4U;
		}
		if (!obs_in_window(s_us)) {
			dmr_fill(&rec, W, s_us, 0U, 0, 0U, (instr_flags & 4U) ? 1U : 0U);
			dmr_store(g_dmr_sonar, &g_sonar_n, &g_sonar_ovf, &rec);
			break;
		}
		if ((instr_flags & 4U) && job == 0U) {
			g_sonar_first_immediate = 1U;
		}
		bin = obs_bin_index(s_us);
		g_sonar_starts++;
		if (bin < RT_OBS_BINS) {
			g_sonar_bin_start[bin]++;
		}
		if (have_prev) {
			obs_note_interval(&g_sonar_isum, &g_sonar_imax, &g_sonar_imin,
					  &g_sonar_ipairs, s_us - prev_start_us);
		}
		us_sonar_sched_stub();
		f_us = us_now();
		if (obs_in_window(f_us)) {
			uint32_t b2 = obs_bin_index(f_us);

			g_sonar_comps++;
			if (b2 < RT_OBS_BINS) {
				g_sonar_bin_comp[b2]++;
			}
			if (have_prev) {
				obs_note_interval(&g_sonar_osum, &g_sonar_omax, &g_sonar_omin,
						  &g_sonar_opairs, f_us - prev_finish_us);
			}
		}
		dmr_fill(&rec, W, s_us, f_us, 1, 0U, (instr_flags & 4U) ? 1U : 0U);
		dmr_store(g_dmr_sonar, &g_sonar_n, &g_sonar_ovf, &rec);
		prev_start_us = s_us;
		prev_finish_us = f_us;
		have_prev = 1U;
		job++;
	}
	g_obs_tick_end = tick_now();
	atomic_or(&g_done_mask, 1);
	phase2_try_dump_csv();
}
#endif /* !SMARM_MT_WHEEL_ONLY */

static void wheel_thread(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	uint32_t next, job = 0U, prev_start_us = 0U, prev_finish_us = 0U;
	uint32_t have_prev = 0U;

	mt_printf("WheelTask profile=%s run=%s: TIM2 warm%lus+obs%lus @%ums; "
	       "D_compute=%uus (formal D NOT approved). Quiet until dump.\n",
	       RT_PROFILE_NAME, RT_RUN_NAME,
	       (unsigned long)(RT_OBS_WARMUP_US / 1000000U),
	       (unsigned long)(RT_OBS_DURATION_US / 1000000U),
	       RT_PERIOD_MS, RT_WHEEL_D_COMPUTE_US);
	obs_sync_t0(2U);
	g_wheel_tick_entry = tick_now();
	next = g_wheel_tick_entry;
	if (next >= RT_PERIOD_MS) {
		next -= RT_PERIOD_MS;
	}

	for (;;) {
		uint32_t W, tick_before, window_open_us, s_us, f_us, bin;
		uint32_t edges0, pulse_count;
		uint8_t instr_flags = 0U;
		dmr_job_rec_t rec;

		window_open_us = us_now();
		if ((int32_t)(window_open_us - g_obs_tend) >= 0) {
			break;
		}
		edges0 = g_wheel_edges;
		next += RT_PERIOD_MS;
		W = next;
		tick_before = tick_now();
		delay_until_tick(W, tick_before);
		s_us = us_now();
		if ((int32_t)(W - tick_before) <= 0) {
			instr_flags |= 4U;
		}
		if ((s_us - window_open_us) + 1000U < RT_PERIOD_US) {
			instr_flags |= 8U;
		}
		if (!obs_in_window(s_us)) {
			uint8_t f = ((instr_flags & 4U) ? 1U : 0U) |
				    ((instr_flags & 8U) ? 2U : 0U);

			dmr_fill(&rec, W, s_us, 0U, 0, window_open_us, f);
			dmr_store(g_dmr_wheel, &g_wheel_n, &g_wheel_ovf, &rec);
			break;
		}
		if (job == 0U) {
			if (instr_flags & 4U) {
				g_wheel_first_immediate = 1U;
			}
			if (instr_flags & 8U) {
				g_wheel_first_short_window = 1U;
			}
		}
		bin = obs_bin_index(s_us);
		g_wheel_starts++;
		if (bin < RT_OBS_BINS) {
			g_wheel_bin_start[bin]++;
		}
		if (have_prev) {
			obs_note_interval(&g_wheel_isum, &g_wheel_imax, &g_wheel_imin,
					  &g_wheel_ipairs, s_us - prev_start_us);
		}
		pulse_count = g_wheel_edges - edges0;
		ARG_UNUSED(pulse_count);
		f_us = us_now();
		if (obs_in_window(f_us)) {
			uint32_t b2 = obs_bin_index(f_us);

			g_wheel_comps++;
			if (b2 < RT_OBS_BINS) {
				g_wheel_bin_comp[b2]++;
			}
			if (have_prev) {
				obs_note_interval(&g_wheel_osum, &g_wheel_omax, &g_wheel_omin,
						  &g_wheel_opairs, f_us - prev_finish_us);
			}
		}
		dmr_fill(&rec, W, s_us, f_us, 1, window_open_us,
			 ((instr_flags & 4U) ? 1U : 0U) | ((instr_flags & 8U) ? 2U : 0U));
		dmr_store(g_dmr_wheel, &g_wheel_n, &g_wheel_ovf, &rec);
		prev_start_us = s_us;
		prev_finish_us = f_us;
		have_prev = 1U;
		job++;
	}
	g_obs_tick_end = tick_now();
	atomic_or(&g_done_mask, 2);
	phase2_try_dump_csv();
}

#if !SMARM_MT_NO_ATTEST
static void attest_thread(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	uint8_t digest[ATTEST_DIGEST_SIZE];
	SECURE_AttestRequest_t req;

	mt_printf("AttestTask: shuffle_mode=%s B=%u IRQ_HMAC=%u (USE_SAU=0 USE_SNAP=0). "
	       "Quiet until dump.\n", MT_SHUFFLE_NAME,
	       (unsigned)ATTEST_BLOCK_SIZE, (unsigned)ATTEST_IRQ_HMAC_MASK);
	smarm_attest_init_k_req();
	(void)smarm_attest_open();
	k_msleep(200);
	while (g_obs_t0 == 0U) {
		k_msleep(1);
	}
	while (g_attest_stop == 0U) {
		if (!obs_in_window(us_now())) {
			k_msleep(1);
			continue;
		}
		smarm_attest_next_req(&req);
		{
			SECURE_AttestReport_t report = { 0 };
			uint32_t t0 = us_now();
			int32_t rc = smarm_attest_call(digest, &req, &report);
			uint32_t t1 = us_now();

			g_attest_last_ms = (t1 - t0) / 1000U;
			g_attest_tdis_avg = report.t_disabled_avg_cycles;
			g_attest_tdis_max = report.t_disabled_max_cycles;
			g_attest_rounds++;
			if (obs_in_window(t1)) {
				g_attest_rounds_in_obs++;
			}
			if (rc != ATTEST_OK) {
				g_attest_errors++;
				g_attest_err_rc = rc;
				g_attest_err_code = report.sau_config_avg_cycles;
			}
		}
	}
	g_attest_idle = 1U;
	for (;;) {
		k_sleep(K_FOREVER);
	}
}
#endif /* !SMARM_MT_NO_ATTEST */

#if !SMARM_MT_WHEEL_ONLY
K_THREAD_STACK_DEFINE(mt_sonar_stack, 4096);
#endif
K_THREAD_STACK_DEFINE(mt_wheel_stack, 4096);
#if !SMARM_MT_NO_ATTEST
K_THREAD_STACK_DEFINE(mt_attest_stack, 8192);
#endif
#if !SMARM_MT_WHEEL_ONLY
static struct k_thread mt_sonar_thread;
#endif
static struct k_thread mt_wheel_thread;
#if !SMARM_MT_NO_ATTEST
static struct k_thread mt_attest_thread;
#endif

void smarm_mt1000_start(void)
{
	dmr_boot_account();
#if SMARM_MT_WHEEL_ONLY && SMARM_MT_NO_ATTEST
	mt_printf("\n[NS boot] PHASE3 no-att Wheel-only profile=%s run=%s.\n"
	       "TIM2 warm 2s + obs %lus; Wheel %ums; Sonar disabled; Attest disabled.\n"
	       "Starting (Wheel)...\n",
	       RT_PROFILE_NAME, RT_RUN_NAME,
	       (unsigned long)(RT_OBS_DURATION_US / 1000000U), RT_PERIOD_MS);
#elif SMARM_MT_WHEEL_ONLY
	mt_printf("\n[NS boot] PHASE3 Original SMARM + Wheel-only profile=%s run=%s.\n"
	       "TIM2 warm 2s + obs %lus; Wheel %ums; Sonar disabled; Attest Low.\n"
	       "Starting (Wheel + Attest)...\n",
	       RT_PROFILE_NAME, RT_RUN_NAME,
	       (unsigned long)(RT_OBS_DURATION_US / 1000000U), RT_PERIOD_MS);
#elif SMARM_MT_NO_ATTEST
	mt_printf("\n[NS boot] PHASE3 no-att sensors profile=%s run=%s.\n"
	       "TIM2 warm 2s + obs %lus; Sonar/Wheel %ums; Attest disabled. Quiet then OBS+CSV.\n"
	       "Starting (Sonar + Wheel)...\n",
	       RT_PROFILE_NAME, RT_RUN_NAME,
	       (unsigned long)(RT_OBS_DURATION_US / 1000000U), RT_PERIOD_MS);
#elif SMARM_MT_HZ == 1000
	mt_printf("\n[NS boot] PHASE3 Original SMARM + sensors profile=%s run=%s.\n"
	       "TIM2 fixed 60s wall obs; Sonar/Wheel %ums; Attest Low. Quiet then OBS+CSV.\n"
	       "Starting FreeRTOS (Sonar + Wheel + Attest)...\n",
	       RT_PROFILE_NAME, RT_RUN_NAME, RT_PERIOD_MS);
#else
	mt_printf("\n[NS boot] PHASE3 Original SMARM + sensors profile=%s run=%s.\n"
	       "TIM2 warm 2s + obs %lus; Sonar/Wheel %ums; Attest Low. Quiet then OBS+CSV.\n"
	       "Starting FreeRTOS (Sonar + Wheel + Attest)...\n",
	       RT_PROFILE_NAME, RT_RUN_NAME,
	       (unsigned long)(RT_OBS_DURATION_US / 1000000U), RT_PERIOD_MS);
#endif

	if (!device_is_ready(tim2) || counter_start(tim2) < 0 ||
	    counter_get_frequency(tim2) != 1000000U) {
		mt_printf("SAU_config_avg_cycles=ATTEST_ERR(rc=%ld,code=0x%08lX)\n",
		       (long)ATTEST_ERR_INTERNAL, 0xBAD0F002UL);
		return;
	}
	if (gpio_pin_configure_dt(&wheel_in, GPIO_INPUT | GPIO_PULL_UP) == 0) {
		gpio_init_callback(&wheel_cb, wheel_isr, BIT(wheel_in.pin));
		if (gpio_add_callback(wheel_in.port, &wheel_cb) == 0) {
			(void)gpio_pin_interrupt_configure_dt(&wheel_in, GPIO_INT_EDGE_RISING);
		}
	}

#if SMARM_MT_NO_ATTEST
	g_attest_idle = 1U;
	mt_printf("AttestTask: disabled shuffle_mode=no-att B=%u. Quiet until dump.\n",
	       (unsigned)ATTEST_BLOCK_SIZE);
#endif
	k_thread_create(&mt_wheel_thread, mt_wheel_stack, K_THREAD_STACK_SIZEOF(mt_wheel_stack),
			wheel_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(4), 0, K_NO_WAIT);
#if !SMARM_MT_WHEEL_ONLY
	k_thread_create(&mt_sonar_thread, mt_sonar_stack, K_THREAD_STACK_SIZEOF(mt_sonar_stack),
			sonar_thread, NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);
#endif
#if !SMARM_MT_NO_ATTEST
	k_thread_create(&mt_attest_thread, mt_attest_stack,
			K_THREAD_STACK_SIZEOF(mt_attest_stack), attest_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(7), 0, K_NO_WAIT);
#endif
	k_thread_name_set(&mt_wheel_thread, "WheelTask");
#if !SMARM_MT_WHEEL_ONLY
	k_thread_name_set(&mt_sonar_thread, "SonarTask");
#endif
#if !SMARM_MT_NO_ATTEST
	k_thread_name_set(&mt_attest_thread, "AttestTask");
#endif
}
