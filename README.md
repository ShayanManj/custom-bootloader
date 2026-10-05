# Custom Bootloader and Firmware Update System

A bare-metal C bootloader for ARM Cortex-M with A/B firmware slots, image
validation, firmware update over UART, automatic rollback, and watchdog
integration. Developed against QEMU (`mps2-an385`), with the hardware layer
isolated for a later STM32 port.

Status: design phase. See
[docs/specs/2026-10-04-bootloader-design.md](docs/specs/2026-10-04-bootloader-design.md).
