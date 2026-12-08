/**
 * Controlled security-integration models (thesis supporting evidence).
 *
 * Default OFF — does not change SMARM / Snap / Guard / PRNG / FPE / RT DMR.
 * Enable exactly one model via build script patch or -D.
 *
 * Dedicated: one app task + optional separately scheduled security task.
 * App 2 Hz / 250 ms work (IRQs on); Secure AboveNormal / 250 ms IRQ-off busy-wait.
 * Absolute osDelayUntil releases; Report > both workers; UART drain post-window only.
 * FAR offline vs measured no-security Dedicated baseline.
 *
 * Instrumentation: two concurrent Non-Secure app tasks (I1/I2) @ 2 Hz.
 * Embedded representative security segment inside each job (no CM_SecureTask).
 * Ratio R = C_sec/C_app * 100%; fixed total C_sec+C_app = 200000 us every cell.
 * UART raw CMI_EVT; FAR/jitter offline.
 */
#ifndef CONTROLLED_MODEL_CFG_H
#define CONTROLLED_MODEL_CFG_H

#ifndef CONTROLLED_MODEL_DEDICATED
#define CONTROLLED_MODEL_DEDICATED  0
#endif

#ifndef CONTROLLED_MODEL_INSTR
#define CONTROLLED_MODEL_INSTR  0
#endif

#if (CONTROLLED_MODEL_DEDICATED) && (CONTROLLED_MODEL_INSTR)
#error Enable only one controlled model at a time
#endif

#if CONTROLLED_MODEL_DEDICATED

/* Application fixed 2 Hz; Secure ∈ {0.25, 0.5, 1, 2} Hz when enabled. */
#ifndef CM_NORMAL_FREQ_HZ_NUM
#define CM_NORMAL_FREQ_HZ_NUM  2
#endif
#ifndef CM_NORMAL_FREQ_HZ_DEN
#define CM_NORMAL_FREQ_HZ_DEN  1
#endif

/* 0 = no-security baseline (application task only). */
#ifndef CM_SECURE_ENABLE
#define CM_SECURE_ENABLE  1
#endif

/* Secure frequency as fraction Hz = NUM/DEN (e.g. 1/4 = 0.25 Hz). Unused if disabled. */
#ifndef CM_SECURE_FREQ_HZ_NUM
#define CM_SECURE_FREQ_HZ_NUM  2
#endif
#ifndef CM_SECURE_FREQ_HZ_DEN
#define CM_SECURE_FREQ_HZ_DEN  1
#endif

/* Busy-wait slices (µs). Final matrix: 250000 for both application and security. */
#ifndef CM_NORMAL_SLICE_US
#define CM_NORMAL_SLICE_US  250000U
#endif
#ifndef CM_SECURE_SLICE_US
#define CM_SECURE_SLICE_US  250000U
#endif

/* Firmware observation window (ms). Offline analysis interval = 120 s. */
#ifndef CM_OBS_MS
#define CM_OBS_MS  122000U
#endif
#ifndef CM_ANALYSIS_INTERVAL_S
#define CM_ANALYSIS_INTERVAL_S  120U
#endif

/* Security initial phase offset (ms) relative to epoch. */
#ifndef CM_SECURE_PHASE_MS
#define CM_SECURE_PHASE_MS  250U
#endif

/*
 * Pre-observation warm-up (ms) before epoch / obs_active.
 * Gives the capture host time to open UART after reset. Excluded from all metrics.
 */
#ifndef CM_PRE_OBS_MS
#define CM_PRE_OBS_MS  2000U
#endif

/* Report monitor wake interval during observation (ms) — documented measurement overhead. */
#ifndef CM_MONITOR_WAKE_MS
#define CM_MONITOR_WAKE_MS  10U
#endif

#define CM_NORMAL_PERIOD_MS \
  ((1000U * (uint32_t)CM_NORMAL_FREQ_HZ_DEN) / (uint32_t)CM_NORMAL_FREQ_HZ_NUM)
#if CM_SECURE_ENABLE
#define CM_SECURE_PERIOD_MS \
  ((1000U * (uint32_t)CM_SECURE_FREQ_HZ_DEN) / (uint32_t)CM_SECURE_FREQ_HZ_NUM)
#else
#define CM_SECURE_PERIOD_MS  0U
#endif

#define CM_NORMAL_SLICE_MS  ((uint32_t)(CM_NORMAL_SLICE_US / 1000U))
#define CM_SECURE_SLICE_MS  ((uint32_t)(CM_SECURE_SLICE_US / 1000U))

#endif /* CONTROLLED_MODEL_DEDICATED */

#if CONTROLLED_MODEL_INSTR

/* Two app tasks @ 2 Hz (period 500 ms); Task2 initial phase offset 250 ms. */
#ifndef CMI_TASK_FREQ_HZ
#define CMI_TASK_FREQ_HZ  2U
#endif
#ifndef CMI_PERIOD_MS
#define CMI_PERIOD_MS  (1000U / (uint32_t)CMI_TASK_FREQ_HZ)
#endif
#ifndef CMI_TASK2_PHASE_MS
#define CMI_TASK2_PHASE_MS  250U
#endif

/*
 * Fixed total modeled execution per job (µs).
 * Ratio R_sec/app = C_security / C_application * 100% — NOT % of total.
 * Enforce C_security + C_application = CMI_TOTAL_US for every supported ratio.
 */
#ifndef CMI_TOTAL_US
#define CMI_TOTAL_US  200000U
#endif

/*
 * Security-to-application ratio percent ∈ {0,10,50,100,200,500}.
 * 0 = no-security baseline (no IRQ-off segment).
 */
#ifndef CMI_RATIO_PERCENT
#define CMI_RATIO_PERCENT  0
#endif

#if (CMI_RATIO_PERCENT != 0) && (CMI_RATIO_PERCENT != 10) && \
    (CMI_RATIO_PERCENT != 50) && (CMI_RATIO_PERCENT != 100) && \
    (CMI_RATIO_PERCENT != 200) && (CMI_RATIO_PERCENT != 500)
#error CMI_RATIO_PERCENT must be one of 0,10,50,100,200,500
#endif

/*
 * Exact integer targets (µs) from the corrected fixed-total matrix.
 * C_app = round(TOTAL * 100 / (100+R)), C_sec = TOTAL - C_app,
 * with table values chosen so C_sec + C_app == 200000 exactly.
 */
#if CMI_RATIO_PERCENT == 0
#define CMI_C_SEC_US  0U
#define CMI_C_APP_US  200000U
#elif CMI_RATIO_PERCENT == 10
#define CMI_C_SEC_US  18182U
#define CMI_C_APP_US  181818U
#elif CMI_RATIO_PERCENT == 50
#define CMI_C_SEC_US  66667U
#define CMI_C_APP_US  133333U
#elif CMI_RATIO_PERCENT == 100
#define CMI_C_SEC_US  100000U
#define CMI_C_APP_US  100000U
#elif CMI_RATIO_PERCENT == 200
#define CMI_C_SEC_US  133333U
#define CMI_C_APP_US  66667U
#elif CMI_RATIO_PERCENT == 500
#define CMI_C_SEC_US  166667U
#define CMI_C_APP_US  33333U
#endif

#if ((CMI_C_SEC_US) + (CMI_C_APP_US)) != (CMI_TOTAL_US)
#error CMI_C_SEC_US + CMI_C_APP_US must equal CMI_TOTAL_US (200000)
#endif

/* Firmware observation window (ms). Offline analysis interval = 120 s. */
#ifndef CMI_OBS_MS
#define CMI_OBS_MS  122000U
#endif
#ifndef CMI_ANALYSIS_INTERVAL_S
#define CMI_ANALYSIS_INTERVAL_S  120U
#endif

/*
 * Pre-observation warm-up (ms) before epoch_tick / epoch_release_tim2 / obs_active.
 * Gives the capture host time to open UART after reset. Excluded from all metrics.
 */
#ifndef CMI_PRE_OBS_MS
#define CMI_PRE_OBS_MS  2000U
#endif

/* Report monitor wake interval during observation (ms) — documented measurement overhead. */
#ifndef CMI_MONITOR_WAKE_MS
#define CMI_MONITOR_WAKE_MS  10U
#endif

#endif /* CONTROLLED_MODEL_INSTR */

#endif /* CONTROLLED_MODEL_CFG_H */
