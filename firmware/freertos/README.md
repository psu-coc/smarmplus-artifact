# FreeRTOS AuthReq SMARM firmware

Bare-metal **Secure** image + **FreeRTOS Non-Secure** application for
`SMARM` / `SMARM+PRNG` / `SMARM+FPE` with **AuthReq** over a **256 KiB**
Non-Secure region at `0x08040000` on **STM32 NUCLEO-L552ZE-Q**.

## Toolchain

| Component | Version |
|---|---|
| IDE / GCC | STM32CubeIDE, **GNU Arm Embedded GCC 13.3.1**, `-Os` |
| MCU | STM32L552ZE-Q (TrustZone-M) |
| RTOS (NS) | FreeRTOS (in-tree `Middlewares/`) |

Shuffle mode is selected at compile time in the Secure build
(`ATTEST_SHUFFLE_MODE` / project macros):

| Value | Mode | Scheme |
|---:|---|---|
| `0` | `original` | SMARM |
| `1` | `prng` | SMARM+PRNG |
| `2` | `fpe` | SMARM+FPE |

Block size `B` is likewise a Secure/Non-Secure compile-time macro
(`ATTEST_BLOCK_SIZE` / matching NS config). Use `ATTEST_NS_256K_REGION=1`
for the paper’s 256 KiB window.

The master key `"MySecureKey123"` in Secure and Non-Secure sources is a
**dummy evaluation key only** (not a production secret). Both sides must match.

## Layout

```
firmware/freertos/
  Secure/           # TrustZone Secure world (AuthReq + shuffle + HMAC)
  NonSecure/        # FreeRTOS app (FAR / DMR / energy markers)
  Secure_nsclib/    # NSC veneers / shared headers
  Drivers/          # STM32 HAL/CMSIS
  Middlewares/      # FreeRTOS
  STM32CubeIDE/     # Eclipse/CubeIDE project files (no Debug/ binaries)
```

## Build and flash

1. Open `STM32CubeIDE/` as an STM32CubeIDE workspace/project pair
   (Secure + NonSecure).
2. Set Secure macros for the desired `(mode, B)` cell and rebuild
   **Secure**, then **NonSecure**, with `-Os`.
3. Flash Secure then NonSecure (TrustZone order) via ST-LINK.
4. Open the ST-LINK VCP UART at **115200 8N1** before reset.

Host capture / sweep scripts live in
[`../../harnesses/freertos/`](../../harnesses/freertos/).
Finalized AuthReq logs live in
[`../../logs/freertos/`](../../logs/freertos/)
(including `dmr_gap_fill/single_wheel_10Hz_wall300/` for Wheel-10 Hz wall300
and Dual-100 Hz AuthReq DMR). Single-task 10 Hz wall300 uses
`RT_PROFILE_WHEEL_10HZ` in `NonSecure/Inc/rt_experiment_profile.h`
(300 s obs, `RT_OBS_REC_CAP=3100`).

## Secure `UpdateCounter` order

After a successful `AuthReq`, `Secure/Src/secure_nsc.c` calls
`UpdateCounter(ctr, chal)` immediately—before permutation/PRNG/FFX setup and
block hashing—matching Algorithms 1–3. Failed `AuthReq` does not advance `ctr`.
