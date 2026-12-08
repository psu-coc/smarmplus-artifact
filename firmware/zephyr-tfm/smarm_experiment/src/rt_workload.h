/*
 * FreeRTOS-aligned Sonar/Wheel workload ledger for Zephyr.
 *
 * Profile values and timing rules mirror FreeRTOS commit
 * 1a997eac555f035bd1e3bb3443b7db6d64f44c9a.  This module never calls the
 * SMARM PSA service.
 */
#ifndef SMARM_RT_WORKLOAD_H
#define SMARM_RT_WORKLOAD_H

#include <stdint.h>

#define SMARM_RT_PROFILE_10HZ10HZ 1
#define SMARM_RT_PROFILE_WHEEL100 2
#define SMARM_RT_PROFILE_WHEEL1000 3
#define SMARM_RT_PROFILE_DUAL100 4
#define SMARM_RT_PROFILE_DUAL1000 5

#ifndef SMARM_RT_PROFILE
#define SMARM_RT_PROFILE SMARM_RT_PROFILE_10HZ10HZ
#endif

#ifndef SMARM_RT_DMR_FORMAL
#define SMARM_RT_DMR_FORMAL 0
#endif

#ifndef SMARM_RT_ATTEST_ENABLE
#define SMARM_RT_ATTEST_ENABLE 0
#endif

#if (SMARM_RT_PROFILE < SMARM_RT_PROFILE_10HZ10HZ) || \
	(SMARM_RT_PROFILE > SMARM_RT_PROFILE_DUAL1000)
#error "SMARM_RT_PROFILE must be 1..5 (10Hz10Hz, Wheel100, Wheel1000, Dual100, Dual1000)"
#endif

#define SMARM_RT_WARMUP_US 2000000U
#if SMARM_RT_PROFILE == SMARM_RT_PROFILE_WHEEL1000
#define SMARM_RT_OBS_US 3000000U
#define SMARM_RT_PERIOD_US 1000U
#define SMARM_RT_REC_CAP 3100U
#elif SMARM_RT_PROFILE == SMARM_RT_PROFILE_DUAL1000
#define SMARM_RT_OBS_US 1500000U
#define SMARM_RT_PERIOD_US 1000U
#define SMARM_RT_REC_CAP 1600U
#elif SMARM_RT_PROFILE == SMARM_RT_PROFILE_WHEEL100
#define SMARM_RT_OBS_US 30000000U
#define SMARM_RT_PERIOD_US 10000U
#define SMARM_RT_REC_CAP 3100U
#elif SMARM_RT_PROFILE == SMARM_RT_PROFILE_DUAL100
#define SMARM_RT_OBS_US 10000000U
#define SMARM_RT_PERIOD_US 10000U
#define SMARM_RT_REC_CAP 1100U
#else
#define SMARM_RT_OBS_US 30000000U
#define SMARM_RT_PERIOD_US 100000U
#define SMARM_RT_REC_CAP 360U
#endif

#define SMARM_RT_WHEEL_COMPUTE_D_US 1000U

/* The 16-byte record is the same fixed ledger shape used by rt_dmr_formal.h. */
struct smarm_rt_job_record {
	uint32_t s_us;
	uint32_t f_us;
	uint32_t sched_wake_tick;
	uint16_t window_open_before_ms;
	uint8_t status;
	uint8_t flags;
} __attribute__((packed));

void smarm_rt_announce(void);

#endif
