# Third-party components

All dependencies are pinned. Do not upgrade them silently.

## Toolchain (not vendored)

| Component | Version | Notes |
|---|---|---|
| Arm GNU Toolchain (arm-none-eabi, darwin-arm64) | 14.2.Rel1 (gcc 14.2.1 20241119) | Installed project-local in `.toolchain/arm-gnu-14.2/`. Download: `https://developer.arm.com/-/media/Files/downloads/gnu/14.2.rel1/binrel/arm-gnu-toolchain-14.2.rel1-darwin-arm64-arm-none-eabi.tar.xz`. Archive `arm-gnu-toolchain-14.2.rel1-darwin-arm64-arm-none-eabi.tar.xz`, SHA256 `c7c78ffab9bebfce91d99d3c24da6bf4b81c01e16cf551eb2ff9f25b9e0a3818` (matches Arm's published `.sha256asc`). |
| Arm GNU Toolchain (arm-none-eabi, x86_64 Linux, used by CI) | 14.2.Rel1 | Download: `https://developer.arm.com/-/media/Files/downloads/gnu/14.2.rel1/binrel/arm-gnu-toolchain-14.2.rel1-x86_64-arm-none-eabi.tar.xz`, SHA256 `62a63b981fe391a9cbad7ef51b17e49aeaa3e7b0d029b36ca1e9c3b2a9b78823` (matches Arm's published `.sha256asc`). |

## Git submodules (`third_party/`)

| Component | Pin | Commit | Licence |
|---|---|---|---|
| Pico SDK | tag `2.3.1` | `079c6f39023649b154152db30f1d781e884879bc` | BSD-3-Clause |
| Bluepad32 | tag `5.0.0-beta1` (**beta**) | `1e81c8c824913378430e3586f804fccd3fec0f00` (annotated tag object `01a7172ce7d5ac154f217ab885f75987c9404381`) | Apache-2.0 (see its `LICENSE`). Its LICENSE header notes it depends on the BlueKitchen BTstack, which has a commercial licence (see the BTstack row below). |

Bluepad32 5.0.0-beta1 is a pre-release. It replaces 4.2.0, which does not build
against the BTstack in Pico SDK 2.3.1 (BTstack renamed `hids_client_*` to
`hids_host_*`). Bluepad32's own `external/btstack` submodule is deliberately
not initialised; the SDK's BTstack is used.

Pico SDK submodules initialised (only these):

| Component | Commit | Licence |
|---|---|---|
| TinyUSB 0.18.0 | `86ad6e56c1700e85f1c5678607a762cfe3aa2f47` | MIT |
| BTstack (v1.7-rc1-1219) | `eb0bb8b5ea6d234ccb940313b47f7a5c3b4e20ec` | `lib/btstack/LICENSE`: BSD-style (3 clauses) plus clause 4, "solely for personal benefit and not for any commercial purpose or for monetary gain"; commercial licences come from BlueKitchen. Raspberry Pi's grant in `src/rp2_common/pico_btstack/LICENSE.RP` licenses BTstack for use with or integration into Pico W/WH, Pico 2 W/WH and RM2 "Products" and "Customer Products", including distribution as part of them. That grant is what covers this firmware on those boards only. |
| cyw43-driver v1.1.1 | `055d64274b014dd7b1c2fc94d26e8a18face7124` | `lib/cyw43-driver/LICENSE.RP`: use and redistribution only with RP2040 or other Raspberry Pi semiconductor devices (the same code is also offered by its owner under other terms, see its `LICENSE`). The CYW43439 firmware blobs in `firmware/` are built into the image; their terms were not separately reviewed. |
| lwIP STABLE-2_2_1_RELEASE | `77dcd25a72509eb83f72b033d219b1d40cd8eb95` | BSD-3-Clause |

## Copied or adapted material

- `src/btstack_config.h`: adapted from `third_party/bluepad32/examples/pico_w/src/btstack_config.h` (itself from pico-examples, BSD-3-Clause), with `MAX_NR_HIDS_HOSTS` as in 5.0.0-beta1.
- `src/sdkconfig.h`: values from the same example's `sdkconfig.h`.
- `pico_sdk_import.cmake`: copied from the Pico SDK `external/` directory.
- `patches/btstack-hncp-one-handle.patch`: a change to BTstack's `src/hci.c`
  (`hci_host_num_completed_packets`) at the pinned commit above, applied at
  configure time; the patched file stays under BTstack's terms in the BTstack row.
- `board::bootsel_pressed()` follows the technique of pico-examples `picoboard/bootsel_button` (BSD-3-Clause).

- The DualSense USB HID report descriptor in `src/usb/identity.cpp` (337 bytes)
  is reproduced as published in awalol/DS5Dongle (`src/usb_descriptors.cpp`,
  master `5ecd384`), MIT, "Copyright (c) 2026 awalol"; that file carries the
  TinyUSB-derived notice "The MIT License (MIT) Copyright (c) 2023 HiFiPhile".
  It describes the real controller's reports; no DS5Dongle code is copied.

No code from GP2040-CE or other GIP implementations has been copied yet.
