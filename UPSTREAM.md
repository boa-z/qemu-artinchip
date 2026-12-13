# QEMU upstream integration for ArtInChip

This inventory covers the November 2026 review of the ArtInChip development series
against QEMU mainline `9751c62358073580cbf330a4df22077a7c6a407c`.
Additional sources checked include the QEMU mailing-list archive on Patchew,
Alistair Francis's RISC-V `riscv-to-apply.next` at `4ac269ea5c18`, and Peter
Maydell's `staging` at `627634031092`. In-flight status is relative to this
snapshot. A compatible implementation can be selected when a subsequent
revision covers the register interface and passes the board regressions.

The QEMU upstream HEAD was rechecked at `fae886567b48` and the XuanTie
`xuantie-qemu-9.0` checkout at `0258f62b9436`. The mainline RISC-V CPU and
board sources, interrupt controllers, SSI, audio and DMA sources are
unchanged between the two mainline snapshots. The C908 model in
`2044a97253b6` shows how to review a CPU type independently of the K230
board. Its [reviewed patch](https://patchew.org/QEMU/cover.1781246408.git.chao.liu@processmission.com/a3e232ace12afd93adb60aed198cac3284daa56c.1781246408.git.chao.liu@processmission.com/)
is a reference for scope. E907 CLIC and fast-interrupt entry, independent
ISA changes, and board wiring each need their own review and tests.

The downstream series is based on QEMU upstream `master` at
`20c0565dea3c`. The immediately preceding baseline was `7223ad1c9ba3`.
The rebased shared series ends at `7b4b8da2c4` on `feat/qemu-common`.
That branch provides the Zbit ZB25VQ128A SPI NOR model. The Demo68 boot
fixtures and board tests for the part live on `feat/artinchip`.

See the [downstream peripheral coverage matrix](docs/system/riscv/artinchip-coverage.rst)
for instance counts, validation paths and open gaps. The shared ArtInChip
XSPI controller now also underlies the D13x PSRAM experiments. Keep this
controller separate from the board-specific legacy PBP interface and from
the D126 PBP2 Boot ROM protocol. AI-assisted downstream experiments are
subject to the contribution restrictions in
[QEMU's code provenance policy](docs/devel/code-provenance.rst).

The D13x and D12P I2S0 experiments reuse the same PCM FIFO and DMA model
as D21x and D33x. The board bindings retain the separate CMU clock trees
and DMA numbering. A downstream QTest verifies migration of queued PCM
and a pending frame timer on both RV32 boards. D21x CAP v1.0 reuses the
capture logic with separate bus/module clocks and v1.0 clock bits in
the shared PWMCS window. The Luban-Lite CAN FD HAL exposes distinct RX/TX
windows and byte-wide control registers on D12P. The D33x Bosch M_CAN
register and Message RAM model cannot be used for that interface.

The downstream PWMCS work shares EPWM, CAP and QEP models across the
four SoCs. Keep the versioned register behavior and virtual-time engines
in the device models, with pad mux, clocks, reset, interrupt and DMA
routes in the SoC bindings. The ordinary PWM block has a separate
register interface. See the [coverage matrix](docs/system/riscv/artinchip-coverage.rst)
for confirmed routes and the remaining register evidence for QOUT and SDFM.

The downstream RTP model shares the sampling logic across IP versions
1.0, 2.0 and 2.1, with SoC-specific clock, IRQ and DMA wiring. CAP v1.1
and v1.2 extend the shared timer model and have independent GPIO/CLIC
tests. DVP v2.1 and v2.2 share capture conversion and DMA with the
earlier DVP versions. The D12P CAN FD device is independent of the
D33x M_CAN DMU windows and TX, TX-event and RX DMA wiring. The register
layout, transfer counters and AP/RT request routes are D33x-specific.
The eight-byte TX-event comparison with the stock SDK is recorded in the
[D33x board chapter](docs/system/riscv/artinchip-d33x.rst).
The D12P codec binding reuses
the shared PCM and DMIC model. Device models, SoC bindings and tests
should be reviewed against the applicable SDK register definitions.

The downstream D33x Demo binding shares the SoC and NAND Boot ROM with
Demo132. ROM capacity validation, RGB0 device behavior and the board's
backlight and GT911 connections are independently reviewable. The ROM-tail
board parameters are a QEMU-specific interface. The external DDR mapping
has QTest coverage through 2 GiB. Boot validation uses the original 128 MiB
and 256 MiB DDR3 images with the explicit training replay. That replay and
the downstream development commits remain separate from upstream submissions.
The local ARTVG affine clipping experiment uses SDK command batches to test
source cropping without background fill. Its silicon behavior still needs
a reference capture. The DE v2.0 line compare is a separate change based
on the SDK driver's line-event ioctl and timing interrupt handler. The
GT911 contact-size property and its migration state are independent of
both display changes and the D33x board binding.
The D33x SoC uses the existing level-sensitive PLIC mode, which matches
the SDK SDMC1 interrupt binding and permits a pending data interrupt to
be delivered after completion of the previous interrupt.
The shared D33x NOR ROM transport and the QSPI v3.4 bulk receive DMA
change are separate local experiments. The NOR test starts the original
SPL and verifies the U-Boot kernel read and Linux JFFS2 through QSPI0.
The downstream MMC ROM experiment reuses SDMC0 and the QEMU eMMC card.
It shares the SPI ROM's PBP2, DDR and SPL validation, and its tests check
the SDMC0 handoff and error paths using a synthetic disk. Stock Demo MMC
reaches Linux and renders LVGL with explicit DDR replay and ARTVG clipping.
The SDMC clock update behavior and IDMA chain bounds can be evaluated
independently of the ROM and DDR replay. The ordinary JFFS2 NOR and
dedicated SquashFS Falcon builds take the same NOR ROM path and use
their own firmware's direct Linux restart after saving the arguments.
The QSPI bulk receive bounds and the DE direct-update acknowledgement
can each be evaluated independently of the ROM transports. The VE PNG
boundary tests follow the documented v5.1 output end-address register.

## Development branches

The fork stacks `feat/qemu-common` on QEMU upstream `master`, then
`feat/artinchip` on `feat/qemu-common`.

- `master` mirrors `upstream/master` without downstream commits.
- `feat/qemu-common` carries reusable QEMU changes, T-Head CPU and CLIC
  support, optional PLIC delegation, W25N01GV ECC injection and standalone
  device and CPU tests.
- `feat/artinchip` carries the integration for all supported ArtInChip SoCs,
  their peripherals, boards, boot ROMs and board-level validation. This
  includes D21x PLIC wiring, I2S DMA playback, display timing, thermal and
  watchdog models, and GE and JPEG tests.

Develop changes shared with other QEMU platforms on `feat/qemu-common`.
When updating the upstream base, rebase `feat/qemu-common` first. After
either a shared change or a base update, rebase `feat/artinchip` onto the
new shared tip using the previous shared tip as the old base. Fold
ArtInChip follow-up fixes into the corresponding SoC, device, board or
test commits when they form one logical change. Run the standalone tests
on the shared branch and the board tests on the integration branch before
updating the fork.

The [ArtInChip maintenance guide](docs/system/riscv/artinchip.rst) records
the family, machine and ROM naming conventions and the SDK fixture inputs.
Its experimental-path inventory identifies the evidence needed to retire
each replay or diagnostic option. The graphics RAM checks, AICP table layout
and migration test fixtures are shared between ArtInChip devices or ROM
profiles within `feat/artinchip`. The independent GT911 and SPI NAND
regressions continue to exercise the devices maintained on `feat/qemu-common`.
Use it when updating launch commands after a machine rename or adding
another board or boot-medium profile.

### Firmware release inputs

Build the SDK defconfig and convert its output to the raw medium described
in the corresponding [machine chapter](docs/system/riscv/artinchip.rst).
Keep an input JSON object keyed by the `QEMU_TEST_*` variables in
`scripts/artinchip-sdk-regression.py`. For each raw file, record its `path`
relative to the JSON file or as an absolute path, its `sdk_repo`, full Git
commit as `sdk_revision`, `defconfig`, and the raw-media `conversion`.
Archive the SDK build and conversion commands with the release evidence.
The packager emits architecture-prefixed zstd assets plus a manifest with
the raw byte size and SHA-256. It verifies each compressed file by decoding
it before making the output directory available.

```sh
python3 scripts/artinchip-sdk-regression.py /path/to/new-release-dir \
    /path/to/sdk-built-images.json --pack
```

Package all five families for a release. Use `--family` for a local subset.
To validate the release locally, decompress the assets beside the manifest
and run the script without `--pack`, with a QEMU build directory as the
first argument. In addition to the selected SDK cold boots, the Demo68
release gate requires the JPEG-backed screen test, NOR persistence and SD
file I/O. The gate requires each named TAP case to pass and rejects a
missing image, integrity mismatch, skip or incomplete result.

Review permission to distribute the complete media before uploading it.
Check vendor PBP blobs, third-party packages and other binary inputs
separately from the SDK source license. Record the source offer and notices
where applicable, and verify that the generated media contains only fixture
data. Create the versioned release with a maintainer credential. Set
`ARTINCHIP_FIRMWARE_REPO`, `ARTINCHIP_FIRMWARE_TAG` and
`ARTINCHIP_FIRMWARE_MANIFEST_SHA256` on `boa-z/qemu-artinchip` using the
reviewed release and the packager's reported manifest digest.

The QEMU workflow has read-only repository permissions, disables persisted
checkout credentials and never publishes firmware. For a private asset
repository, use a credential scoped to Contents read on that repository in
`ARTINCHIP_FIRMWARE_TOKEN`. Only the trusted branch's download step receives
that credential. Pull requests run platform checks without the firmware
credential. A release requires both trusted-branch architecture jobs to
pass. Missing release settings fail that run explicitly.

The board series uses the shared RISC-V CPU target, system memory and UI
core, GT911 I2C touchscreen and W25N01GV SPI NAND. The independent GT911
fixture uses i.MX25 I2C and the NAND fixture uses SiFive U SPI. Board
tests here cover the actual GPIO and interrupt routes and the ROM's NAND
page and spare-area reads through ArtInChip QSPI. The D33x serial reset
and baud-rate hooks remain in the platform series. Serial FIFO admission
and DMA request timing still need a non-ArtInChip UART regression before
changing shared defaults.

## Imported community patches

| Patch | Revision and source | Dependency and status |
| --- | --- | --- |
| `hw/char/dw8250: implement the UART status register` | Chao Liu, RK3588 v2 01/20, [original mail](https://patchew.org/QEMU/cover.1795893747.git.w-yf22@mails.tsinghua.edu.cn/e5b4867a457e5e2adaf17ea82781b13fce5d3489.1795893747.git.w-yf22@mails.tsinghua.edu.cn/) | Based on the mainline DW8250 model from `f543fa5d5818`. |
| `hw/char/dw8250: expose the baudbase property` | Chao Liu, RK3588 v2 02/20, [original mail](https://patchew.org/QEMU/cover.1795893747.git.w-yf22@mails.tsinghua.edu.cn/369a0eac27aee26b517c022307594994f6ace13d.1795893747.git.w-yf22@mails.tsinghua.edu.cn/) | Applied after 01/20. The ArtInChip board sets the input rate through this alias. |

Both patches come from the [RK3588 v2 archive](https://patchew.org/QEMU/cover.1795893747.git.w-yf22@mails.tsinghua.edu.cn/).
They retain the original authorship, sign-offs, and message IDs. They replace
the fork's independent USR and `baudbase` changes. The downstream TFL/RFL
increment follows separately because the Luban-Lite UART HAL reads RFL.

## Model comparison

| Area | Mainline or public reference | Integration decision |
| --- | --- | --- |
| UART | Mainline `hw/char/dw8250.c` is used by CV1800B and TT Atlantis. K230 uses `serial_mm_init()` with a separate placeholder for the extension area at the baseline. | Use DW8250 and RK3588 USR/`baudbase`. Retain the ArtInChip DMA wrapper and FIFO-level registers. |
| DMA | Mainline K230 GSDMA has a different descriptor and handshake interface. Staging also contains Xilinx AXI DMA work for that controller's registers. | Keep the ArtInChip descriptor/FIFO model. K230 QTests serve as regression checks for the existing platform. |
| SPI NAND | Mainline parallel NAND and `m25p80` SPI NOR have different transactions. K230 DWC SSI work addresses a separate controller. | Keep W25N01GV page-cache, OOB, and persistence behavior separate from the ArtInChip QSPI controller. No compatible replacement was identified in this review. |
| USB | Mainline EHCI/OHCI are already used for host mode. Mainline Aspeed UDC uses the generic control and data callbacks. | Retain the ArtInChip UDC. Its EP0 state machine consumes individual USB tokens, so raw token dispatch is selected by the device class. |
| GT911 | Mainline virtio multitouch implements a different guest transport. | Shared I2C device using the existing QEMU multitouch input events. The i.MX25 fixture covers five contacts and migration. |
| RISC-V CPU | Mainline has the T-Head vendor CSR framework. The [C906 mxstatus v2 discussion](https://patchew.org/QEMU/20240204054228.651-1-zhiwei._5Fliu@linux.alibaba.com/) covers related CSR work. | Retain the C906 MAEE and misaligned access behavior that is absent from the baseline. Keep E907FD and its instruction subset in the CPU layer. |
| CLIC | Public CLIC v0.9 RFC work uses a different revision from Demo88 CLIC v0.8. The T-Head `xuantie-qemu-9.0` branch at `0258f62b9436` remains a behavior reference for E907. | Retain the machine-mode model and E907-specific interrupt entry and stack behavior. Reassess reuse when a community model covers the required revision. |
| Video input | Public capture work found in the archive concerns host display output. | Retain the digital frame source interface, DVP guest DMA/IRQ model, and TP2825 I2C bridge. |

## Shared code retained

The ArtInChip UART wrapper sets the larger FIFO depth, programmable THRE
threshold, transmit halt, and FIFO notification. Existing 16550 instances
retain their default FIFO depth and exact-threshold character admission. Only
the FIFO observer used by ArtInChip enables admission of an extra byte at the
trigger, which allows the DMA handshake to progress. The D213 QTests exercise
the UART DMA path.

The USB token hook keeps existing USB devices on core control-transfer handling
unless their class selects raw tokens. The shared branch tests the EHCI
interrupt mask on q35 and packed PPM output with Bochs display. Platform
QTests verify the ArtInChip USB routes and display pixels. An AC97 QTest
checks audio cleanup on exit with the WAV backend. The shared branch also
carries the digital video source
interface. The [C906/C907FD CPU validation](docs/system/riscv/artinchip-c9xx-cpu.rst)
describes the CPU-only probes and shared RISC-V findings. Fork-specific code
remains experimental and is subject to the code provenance requirements in
`docs/devel/code-provenance.rst` for any upstream contribution.

## Validation of the integration

- Built `riscv32-softmmu` and `riscv64-softmmu` together. The selected QTest
  and functional suites cover D213, Demo88, RISC-V CSR, E907FD, OpenSBI, K230
  DDR and GSDMA, Milk-V Duo, and the machine-none configurations. The D213
  UART DMA case checks USR with receive data pending and transmit FIFO states
  from empty to full.
- The SDK burner image generated from the Luban `d211_demo128_nand` build
  booted on D213 through SPL, OpenSBI, U-Boot, and Linux 5.10.44. The console
  reported a read/write UBIFS root.
- In the separate guest ROM Linux shell test, Luban Linux 5.10.44 reached
  the prompt after an `S90adbd` store access fault at `ffffffff40970002`.
  The shell check does not validate ADB startup.
- The D21x Luban-Lite 1.3.3 burner image booted through tinySPL to MSH. The
  shell listed `/rodata` and `/data` and reported running RT-Thread tasks.
- The Demo88 production image imported to NAND booted the stock SPL, FIT,
  and Luban-Lite. The guest read and wrote the SDMC1 FAT volume. A QMP
  reset ran the functional ROM again and the written file was still present.

The tests ran under emulation. See `docs/system/riscv/artinchip-d21x.rst`
and `docs/system/riscv/artinchip-d13x.rst` for media preparation and board
limitations.
