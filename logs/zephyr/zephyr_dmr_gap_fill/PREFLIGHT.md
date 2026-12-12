# Preflight

- Serial port: `/dev/ttyACM0` (st_mode=0o20666)
- by-id: `['usb-STMicroelectronics_STM32_STLink_066AFF484971754867042518-if02']`
- OpenOCD probe (before this sweep): STLINK V2J34M25 VID:PID 0483:374B, target voltage 3.258 V, SWD DPIDR 0x0be12477, Cortex-M33 r0p2.
- Board: NUCLEO-L552ZE-Q, `nucleo_l552ze_q/stm32l552xx/ns`.
- AuthReq flags: `ATTEST_NS_256K_REGION=1`, `ATTEST_DMA_GUARD=1`, `ATTEST_AUTH_NEG_TEST=0`, `|M|=0x40000` at `0x08040000`.
- Task priorities (unchanged): Wheel 4, Sonar 5, Attest 7. no-att does not start Attest.
- CSV schema: `formal_dmr.csv` header identical to Dual-1000.
- Output: `logs/zephyr/zephyr_dmr_gap_fill/` (Dual-1000 raw logs are not written).

```
Bus 002 Device 001: ID 1d6b:0002 Linux Foundation 2.0 root hub
Bus 001 Device 004: ID 0483:374b STMicroelectronics ST-LINK/V2.1
Bus 001 Device 003: ID 0e0f:0002 VMware, Inc. Virtual USB Hub
Bus 001 Device 002: ID 0e0f:0003 VMware, Inc. Virtual Mouse
Bus 001 Device 001: ID 1d6b:0001 Linux Foundation 1.1 root hub
```
