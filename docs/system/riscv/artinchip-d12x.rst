ArtInChip D12x Demo68 NOR (``artinchip-d12x-demo68-nor``)
=========================================================

This downstream RV32 machine models the Demo68 configuration used by
``D12x_demo68-nor_rt-thread_helloworld_defconfig`` in Luban-Lite.
It has one T-Head E907F hart, a 96-source CLIC, a 4 MHz core timer,
32 KiB of boot ROM, 32 KiB of system SRAM at ``0x30040000``, 16 KiB of
video engine SRAM at ``0x30048000`` and 8 MiB of PSRAM at ``0x40000000``.
The board wires a 480×272 parallel RGB panel with a PE13 backlight and a
GT911 at I2C0 address ``0x5d`` with reset on PA10 and interrupt on PA11.
The SDK programs its own 1024×600 touch report range.
PE13 also carries PWM0_A, and PC7 carries PWM1_B when their alternate
functions are selected. QTest checks both output waveforms at the GPIO pads.

Boot the SDK image
------------------

The NOR backend expects a 16 MiB raw burner image. The SDK's ``.img``
file is an AIC firmware container. To generate a raw image from the
already built SDK output, copy the files to a staging directory and run
the SDK's packager::

    sdk=/mnt/data/luban-lite
    images="$sdk/output/d12x_demo68-nor_rt-thread_helloworld/images"
    stage=$(mktemp -d)
    cp -a "$images/." "$stage/"
    python3 "$sdk/tools/scripts/mk_image.py" --burner \
        --config "$stage/image_cfg.json" --datadir "$stage"

For SDK image version 1.0.0, launch QEMU with::

    qemu-system-riscv32 -M artinchip-d12x-demo68-nor,boot-nor=on \
        -serial null -serial stdio \
        -drive "if=none,id=nor,format=raw,file=$stage/burner/d12x_demo68-nor_v1.0.0.bin" \
        -device zb25vq128a,bus=qspi0,drive=nor

The fixture uses UART1 for the SPL and RT-Thread console. Use
``-serial stdio -serial null`` to display replacement ROM diagnostics
on UART0. By default the replacement ROM validates the unsigned NOR
containers, stages the SPL resources in PSRAM and enters the SDK SPL.
Guest NOR writes modify the raw image. Use a copy or add
``snapshot=on`` to the NOR drive for a disposable session.

The Demo68 schematic specifies a Zbit ZB25VQ128ASIG on QSPI0. The
``zb25vq128a`` device exposes the SDK's ``5e 40 18`` JEDEC ID, the
datasheet's SFDP header and basic parameter table, and the status
register 2 Quad Enable bit. Its erase geometry is 4, 32 and 64 KiB.
The SDK regression checks that RT-Thread identifies the Zbit device and
its 16 MiB capacity through SFDP. Existing launch commands can still
attach ``w25q128`` for the previous flash configuration.

Original PBP cold boot
----------------------

Add ``run-pbp=on`` to the machine options alongside ``boot-nor=on``.
The replacement ROM reads the unsigned primary container at NOR offset
zero through QSPI0 PIO. If validation fails, it tries the documented
backup offset ``0x20000`` and passes image ID 1 to the PBP. It stages
the selected PBP at entry address ``0x30043000``
and places the private parameters before a copy of the outer header in
SRAM. The November 2026 SDK PBP scans forward from the private parameters
to find this header and locate the SPL in NOR. The replacement ROM provides
the QSPI0, DMA and checksum services called by that PBP's default ROM
service table.

The XSPI PSRAM window starts disabled in this mode. The SDK PBP probes
the two parallel PSRAM lanes and programs XSPI to enable the window. It
then reads the SPL through QSPI0 and DMA, verifies the image and jumps to
the unmodified SDK SPL. UART1 shows ``Pre-Boot Program ... (``,
``Psram_init done.`` and ``goto run SPL`` before the SPL banner. The
functional test checks these messages and the RT-Thread prompt on two
separate QEMU launches using the same SDK image. A separate test corrupts
the primary container checksum and relocates the SDK PBP and SPL together
to ``0x20000`` in a temporary copy. The stock primary SPL spans that offset,
so the test uses a valid backup alongside an invalid primary.
With erased media the test checks the primary rejection, the backup
attempt and the backup rejection in order on UART0.

The physical BROM binary is unavailable in the SDK. Use ``-bios`` with
``boot-nor=off`` to supply a separate ROM. Boot straps, secure boot,
alternate media and other PBP revisions remain unverified. The official
boot overview lists 64 KiB of
SRAM. The model follows the official D12x address map and SDK linker
layout for the 32 KiB system SRAM. The PBP spans into the separate 16 KiB
video engine SRAM bank.

`D12x address map <https://aicdoc.artinchip.com/topics/product/memory-maps-d12x.html>`__

`D12x BROM overview <https://aicdoc.artinchip.com/topics/ic/brom/d12x/brom-overview.html>`__

`SPI NOR boot <https://aicdoc.artinchip.com/topics/ic/brom/common/brom-common-spi-nor-boot-1.html>`__

Board peripherals
-----------------

Attach a writable FAT-formatted SD image with
``-drive if=none,id=sd,format=raw,file=sd.raw`` and
``-device sd-card,bus=sdmc1,drive=sd``. The SDK mounts it at ``/sdcard``
after card discovery. For CAN traffic between QEMU devices, create a
bus with ``-object can-bus,id=demo-can`` and pass
``canbus0=demo-can`` in the machine options. The board also exposes
``canbus1``.

SPI flash encryption
--------------------

The SPI ENC v1.1 model applies AES-128-CTR to the programmed byte range on
QSPI0 or QSPI1. In XIP mode it uses the QSPI0 flash address for each memory
read. Supply a binary file with the 16-byte AES key followed by the 8-byte
nonce, in the byte order used by the SDK's ``spienctool``::

    -object secret,id=spikey,file=spi-key-and-nonce.bin \
    -M artinchip-d12x-demo68-nor,spienc-key-secret=spikey

The secret represents the material supplied by eFuse on hardware. Supply
the same secret at both ends of a migration. A ciphertext transfer without
a configured secret sets the key underflow flag and passes bytes through.
Key generation completes synchronously, with no FIFO timing or overflow
model. The replacement boot ROM still supports unsigned, unencrypted
images. The stock Demo68 helloworld firmware leaves SPI ENC disabled.
The ``ArtInChipDemo68.test_sdk_spienc_hal`` probe builds the SDK's v1.x HAL
with QSPI0 enabled. It reads a synthetic NOR fixture with the SDK tool's
37-byte ciphertext vector at an unaligned address. It checks the decrypted
bytes through QSPI PIO and mapped XIP, then checks that disabling XIP
decryption restores the ciphertext. Set ``QEMU_TEST_LUBAN_LITE`` to the SDK
checkout with its cross toolchain to run the probe.

Validation and coverage
-----------------------

The stock SDK image reaches the RT-Thread ``aic />`` prompt from NOR.
The functional suite checks SPL FIT verification, DMA memory copies,
CAN0 loopback, temperature sampling, RGB scanout, NOR file persistence
across a cold boot, and SDMC1 reads and writes verified against host files.
The display check requires ``--enable-artinchip-ve-jpeg`` and libjpeg.
The SD card check requires mtools. From the QEMU build directory run::

    QEMU_TEST_D12X_NOR="$stage/burner/d12x_demo68-nor_v1.0.0.bin" \
        ./run ./pyvenv/bin/meson test --print-errorlogs \
        func-riscv32-artinchip_d12x qtest-riscv32/artinchip-d12x-test

The SoC also maps UART0–3, QSPI0/1, SDMC0/1, XSPI, GPIO, I2C0/1,
CAN0/1, PWM, ADCIM, GPAI, RTP, TSEN, CIR, codec/DMIC, GE, VE, DCE, MTOP, GTC,
SID, WDT and WRI. Device-level coverage includes DMA and MTOP accounting,
VE clock/reset, GT911 I2C and GPIO interrupts, watchdog reset, and THS v2.0
sampling and overtemperature reset. The watchdog and thermal reset tests
verify the corresponding latched WRI flags. The watchdog test also checks
independent bus and 32 kHz module gates, peripheral reset, and the CMU
write lock. It migrates an active counter between instances and checks the
CLIC interrupt and reset thresholds against virtual time. The DCE QTest
checks CRC-32 and SUM, tail padding, address errors,
and completion interrupts. DCE operations complete synchronously in QEMU.
GPIO inputs use the two programmable debounce stages clocked by APB0.
QTest checks pulse rejection at both stages, input readback, edge and
level interrupts, clock gating and CMU reset. The model qualifies transitions by
elapsed clock periods. A rate change or clock gate restarts pending
qualification windows while preserving the last filtered level.
CIR QTest injects an infrared envelope at PC6 and observes carrier output
on PC7. The receiver qualifies input transitions using the programmed APB
noise threshold. Rejected glitches leave the current pulse width intact.
QTest checks rejection before and during a capture and migrates a pending
edge between instances. The SDK CIR HAL probe checks the NEC and RC5 carrier
and sample dividers, transmitter busy state and packet completion. Set
``QEMU_TEST_LUBAN_LITE`` to the SDK checkout with its cross toolchain to run
``ArtInChipDemo68.test_sdk_cir_hal``. Real infrared receive/decode and hardware
FIFO timing still need a board comparison.
The display engine applies the SDK-programmed color correction matrix
and Gamma lookup tables to composed RGB pixels. The RGB output QTest
checks the signed matrix offsets, clamping, Gamma interpolation, and the
5- and 6-bit output depth fields after a configuration update. The console
expands the quantized output back to 8-bit RGB for display.
Configuration updates latch at the frame boundary, clear the update request,
and set the configuration-complete status and optional interrupt.
The display engine also latches the line flag when scanout reaches the
programmed line. QTest verifies its position relative to vertical blank,
rescheduling after a compare write, and interrupt acknowledgement through
the CLIC. Line timing follows the model's virtual frame period.
The VE counts PNG decoder cycles using its virtual job duration and exposes
the counter through the legacy address read by the SDK.
The UART exposes the RS485 configuration registers used by the SDK. The
bus busy bit follows local UART transmit activity. RS485 direction timing,
address detection and reception filtering are outside the current model.
XSPI FIFO thresholds drive RX and TX requests on DMA port 24. QTest
checks both directions through the PSRAM mode-register commands and verifies
that changing a threshold resumes a paused DMA transfer.
QSPI0 and QSPI1 support byte-aligned transfers through their bit-mode
registers. QSPI1 also supports the controller's internal DMA. QTest reads
the flash JEDEC ID through both bit-mode interfaces and through QSPI1 DMA.
The QSPI and SDMC module clocks follow PLL_FRA0 and their CMU dividers.
The SDMC register interface keeps its independent bus clock. QTest verifies
that SDMC1 still accepts register accesses while a gated module clock
prevents CMD8 from reaching the card.
Indirect OPI data commands access the same PSRAM as the CPU window.
In parallel mode CS0 holds the even bytes and CS1 holds the odd bytes.
An indirect single-channel command accesses only the selected byte lane.
QTest checks both modes, transfer completion and FIFO underflow.
The cold-start QTest checks LUT lock readback and verifies that editing the
LUT changes the XIP window only after the update strobe.
Single-channel mode register commands keep separate CS0 and CS1 state.
QTest follows the SDK's per-chip initialization pattern, migrates both banks,
and verifies that resetting CS1 preserves CS0's mode register and reports
completion on CS1.
The codec module clock follows the SDK's AUDIO_SCLK PLL selection and divider.
QTest checks both parents, fractional PLL changes, clock gating and reset.
The playback FIFO exposes its free word count and latches threshold crossing,
overflow and underrun on CLIC source 54. QTest checks the threshold boundary,
interrupt masks, write-one-to-clear status, flush and reset. The model follows
the register descriptions in the D12x user manual and uses the strictly greater
comparison described in the interrupt section for the free-space threshold.
Playback uses the same DMA port 14 as DMIC capture, with separate transmit and
receive requests. QTest covers the SDK's mono halfword and stereo word writes,
including a stall at the FIFO free-space threshold and completion after resume.
The writable TX counter advances when a frame enters the FIFO. The playback
backend repeats the last transmitted frame or emits silence on underrun,
according to ``TX_UR_DATA``. The standalone codec test compares 64 distinct
stereo frames and both underrun modes against the host WAV output at 48 kHz.
Run it with
``python3 tests/qtest/artinchip_codec.py /path/to/build``.
The DMIC QTest uses the silent audio backend to check the SDK's mono
halfword and packed stereo word transfers on DMA port 14. The test also
checks that DMA waits while the codec module clock is gated.
The standalone D-Bus probe supplies signed PCM at 16 kHz and checks the
guest DMA samples and left/right order for mono and stereo. It requires a
build with D-Bus display support, a session bus and Python GObject bindings::

    dbus-run-session -- python3 tests/qtest/artinchip_d12x_dmic.py /path/to/build

Alternate pad functions, analog behavior, power modes, display dithering,
and codec/DMIC operation with SDK workloads remain partial or unverified.
AXICFG v1.1 exposes read and write configuration for the CPU, AHB bridge,
DE, GE and VE. Bus arbitration timing and AHBCFG are outside the current
model. The SPI ENC QTest uses an unaligned ciphertext vector from the SDK
to check QSPI writes, reads and XIP, plus interrupt, clock and reset behavior.

Open hardware checks
--------------------

* NOR SFDP. The Zbit model follows the schematic and the published SFDP
  tables. A physical Demo68 read of JEDEC ID and SFDP would confirm the
  populated part and parameter bytes for a particular board revision.
* AHBCFG. The SDK identifies ``0x104fe000`` as the register base. A
  register map and reset values are still needed to model guest access.
* XSPI. The stock firmware exercises mapped PSRAM. The indirect OPI model
  uses the manual's even/odd lane layout and the SDK's command lengths.
  Odd-length parallel transfers, parallel mode register commands and power-on
  mode register values still need a hardware comparison. The CPU window keeps
  the Demo68 boot configuration's interleaved layout across indirect mode
  changes.
* RS485. The current backend carries byte data. A ninth-bit-aware test
  transport is needed to exercise address detection and filtering.
* Audio. The stock Demo68 configuration disables the RT-Thread audio
  device. The D-Bus probe verifies the modeled 16 kHz capture path. An SDK
  workload with a known physical input is still needed to compare capture
  timing and channel order on hardware.
* Display. Frame CRC, single-frame timing and the dither modes still need
  hardware traces. The DE v1.2 register manual describes ``0x170`` as CRC
  control, while the shared SDK HAL also defines writeback fields there.
  A D12x frame CRC trace is needed to confirm the checksum input and format.
  The SDK defines a single-frame completion flag at ``0x1d8[8]`` while the
  D12x register reference marks that bit reserved. A trace from a DBI panel
  mode needs to establish the interrupt status and TE timing.
* SPI ENC. The software vector uses a fixture key and validates the v1.x
  HAL and QSPI data paths. eFuse provisioning and interrupt/FIFO timing
  still need a board comparison.
* Power and boot. Chip standby and wake-up transitions, analog behavior,
  and the vendor ROM's secure boot path need dedicated fixtures. The
  existing NOR boot test uses the unsigned replacement ROM flow.

Hardware references
-------------------

* `D12x user manual <https://aicdoc.artinchip.com/topics/product/d12xUserManual.html>`__
* `D12x datasheet <https://aicdoc.artinchip.com/out/downloads/D12x_Datasheet_EN.pdf>`__
* `DCE register reference <https://aicdoc.artinchip.com/topics/ic/dce/dce-register.html>`__
* `CIR register reference <https://aicdoc.artinchip.com/topics/ic/cir/cir-register.html>`__
* `GPIO debounce <https://aicdoc.artinchip.com/topics/ic/gpio/gpio-function.html>`__
* `SPI ENC register reference <https://aicdoc.artinchip.com/topics/ic/spi-enc/spi-enc-register.html>`__
* `UART register reference <https://aicdoc.artinchip.com/topics/ic/uart/uart-register.html>`__
* `XSPI register reference <https://aicdoc.artinchip.com/topics/ic/xspi/xspi-register.html>`__
* `XSPI channel and byte-lane mapping <https://aicdoc.artinchip.com/topics/ic/xspi/xspi-single-dual-channel-mode.html>`__
* `QSPI controller features <https://aicdoc.artinchip.com/topics/ic/qspi/qspi-module.html>`__
* `WRI register reference <https://aicdoc.artinchip.com/topics/ic/wri/wri-register.html>`__
* `Display engine register reference <https://aicdoc.artinchip.com/topics/ic/de/de-register_2-1.html>`__
* `Demo68 reference board <https://aicdoc.artinchip.com/topics/product/d12x-demo-v1.html>`__
* `Demo68 schematic <https://aicdoc.artinchip.com/out/downloads/D12x-DEMO-V1-0.pdf>`__
* `Zbit ZB25VQ128A datasheet <https://www.onwaytech.com/static/upload/datasheet/ZB25VQ128AWEG.pdf>`__
