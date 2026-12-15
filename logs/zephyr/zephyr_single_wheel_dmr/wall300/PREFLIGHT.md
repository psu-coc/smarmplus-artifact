# Preflight — single-task Wheel DMR

- Serial port: `/dev/ttyACM0` (st_mode=0o20666)
- by-id: `['usb-STMicroelectronics_STM32_STLink_066AFF484971754867042518-if02']`
- Board: NUCLEO-L552ZE-Q, `nucleo_l552ze_q/stm32l552xx/ns`.
- AuthReq: `ATTEST_NS_256K_REGION=1`, `ATTEST_DMA_GUARD=1`, `ATTEST_AUTH_NEG_TEST=0`, `|M|=0x40000`.
- Flags: `SMARM_MT1000_ENABLE=1`, `SMARM_MT_WHEEL_ONLY=1`.
- Profiles: Wheel10/wall300, Wheel100/wall30, Wheel1000/wall3.
- Task priorities: Wheel 4, Attest 7 (no Sonar).
- Output: `/home/laoamarin/smarmplus-artifact/logs/zephyr/zephyr_single_wheel_dmr/wall300/`.

```
Bus 001 Device 001: ID 1d6b:0002 Linux Foundation 2.0 root hub
Bus 002 Device 004: ID 0483:374b STMicroelectronics ST-LINK/V2.1
Bus 002 Device 003: ID 0e0f:0002 VMware, Inc. Virtual USB Hub
Bus 002 Device 002: ID 0e0f:0003 VMware, Inc. Virtual Mouse
Bus 002 Device 001: ID 1d6b:0001 Linux Foundation 1.1 root hub
```
