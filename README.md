# SMARM+ public artifact

Reproduction package for the Zephyr / TF-M **AuthReq** + **256 KiB** SMARM /
SMARM+PRNG / SMARM+FPE evaluation on STM32 **NUCLEO-L552ZE-Q**.

| Path | Contents |
|---|---|
| [`firmware/zephyr-tfm/`](firmware/zephyr-tfm/) | Secure partition + Non-Secure app, TF-M NS256 patches, porting spec, build/flash README |
| [`harnesses/zephyr/`](harnesses/zephyr/) | FAR sweep, FNB58 energy, and 1000 Hz DMR capture/analyze scripts |
| [`logs/zephyr/`](logs/zephyr/) | Finalized raw UART / energy logs (63 FAR + 3 energy + 9 DMR) |

Start with [`firmware/zephyr-tfm/README.md`](firmware/zephyr-tfm/README.md) and
[`firmware/zephyr-tfm/ZEPHYR_PORTING_SPEC.md`](firmware/zephyr-tfm/ZEPHYR_PORTING_SPEC.md).
