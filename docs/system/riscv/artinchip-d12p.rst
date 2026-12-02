ArtInChip D126FxR-DEMO-V1-1 (``artinchip-d12p-d126-demo124-nor``)
=================================================================

This downstream machine models the D126FxR-DEMO-V1-1 board with a D12x Pro
SoC, a T-Head E907F CPU, 16 MiB of PSRAM, a W25Q128 SPI NOR flash, and
an EK79007AD DSI panel with GT911 touch. The CPU supports RV32IMAFC,
PMP and CLIC. The Luban-Lite configuration for this board is
``d12p_d126-demo124-nor_rt-thread_helloworld_defconfig``.

The `physical board documentation`_ describes the hardware. The QEMU
machine name follows the Luban-Lite board directory.

.. _physical board documentation: https://aicdoc.artinchip.com/topics/quickstart/d126-boards-d12xpro.html

Build and boot
--------------

From an out-of-tree QEMU build directory, configure
``--target-list=riscv32-softmmu,riscv64-softmmu`` and build
``qemu-system-riscv32``. Build the replacement boot ROM from the QEMU
source directory with a RISC-V bare-metal toolchain::

  make -C roms/artinchip BUILD_DIR=/tmp /tmp/artinchip-d12p-nor-rom.bin

In a separate Luban-Lite checkout with its RISC-V toolchain and SCons
dependencies configured, build the stock bootloader and RT-Thread image::

  scons --apply-def=d12p_d126-demo124-nor_baremetal_bootloader_defconfig
  scons -j8
  scons --apply-def=d12p_d126-demo124-nor_rt-thread_helloworld_defconfig
  scons -j8
  images=output/d12p_d126-demo124-nor_rt-thread_helloworld/images
  stage=$(mktemp -d)
  cp -a "$images/." "$stage/"
  python3 tools/scripts/mk_image.py --burner \
    --config "$stage/image_cfg.json" --datadir "$stage"
  cp "$stage/burner/d12p_d126-demo124-nor_v1.0.0.bin" d12p-nor.raw

Use the 16 MiB raw SPI NOR burner image as ``d12p-nor.raw``. The burner
image contains the AIC boot header at offset zero, the FIT at
``0x100000``, and the read-only and writable data partitions at
``0x500000`` and ``0xf00000``. Launch QEMU from the build directory::

  ./qemu-system-riscv32 -M artinchip-d12p-d126-demo124-nor \
    -bios /tmp/artinchip-d12p-nor-rom.bin -display none -serial stdio -monitor none \
    -audio driver=none \
    -drive if=none,id=nor,format=raw,file=d12p-nor.raw,snapshot=on \
    -device w25q128,bus=qspi0,drive=nor

The ROM reads the combined AIC image over QSPI, runs the image's PBP2
with Private2 data from SRAM, and loads the original tinySPL into PSRAM.
The SPL validates and starts the FIT image. The expected console stages
include ``Psram_init done.``, ``FDT CRC32 verify OK.`` and ``aic />``.
The snapshot protects the backing image. Use a writable copy and omit
``snapshot=on`` when testing persistent writes.

Use ``-bios none`` with the generic loader for standalone ELF diagnostics.
For graphical output, replace ``-display none`` with the display backend
appropriate for your host. Attach an SD card using
``-drive if=none,id=sd,format=raw,file=sd.raw -device sd-card,bus=sdmc1,drive=sd``.

Model coverage
--------------

.. list-table::
   :header-rows: 1
   :widths: 22 43 35

   * - Block
     - Exercised behavior
     - Remaining limitations
   * - UART, CLIC, CORET
     - UART0 Shell, UART0–4 DMA loopback, receive IRQ and independent
       CMU reset in QTest, timer interrupt assertion and clear
     - UART1–4 board pin routing and SDK transfers are unverified.
       E907F fast-interrupt edge cases need hardware comparison
   * - CMU, Reset, WRI, WDT
     - PLL write authorization and lock, clock gating, watchdog expiry
       and stock firmware reboot
     - Analog clock startup and hardware reset domains are approximated
   * - XSPI and PSRAM
     - Mode register ID reads, latched XIP LUT and gated RAM access,
       stock PBP2 training and handoff
     - Memory timing and signal integrity are outside the model
   * - QSPI and NOR
     - QSPI0–5 JEDEC ID through FIFO and system DMA and transfer IRQs.
       Independent CMU clocks and two SDK reset groups (0/2/4 and 1/3/5).
       QSPI0 iDMA, boot, LittleFS read/write and reopen.
     - The ROM covers unsigned and unencrypted images on QSPI0.
       QSPI1–5 pin routing, SDK transfers and the hardware reset groups
       remain unverified.
   * - XPWM0–7
     - Continuous PWM outputs, compare events on CLIC 96–103, and
       separate AHB1 clock gates and resets. QTest checks output edges,
       interrupt acknowledgement, pause and resume, and reset.
     - The v1.1 pulse FIFO uses DMA requests 40–47. Pausing the shared
       ptimer can round the counter by one tick. PWM-to-pad routing and
       SDK waveform tests remain open.
   * - PWMCS
     - Three EPWM v1.2 channels on CLIC 108–110, two CAP channels and
       two QEP channels on CLIC 119–120. EPWM outputs can feed CAP.
       The SDK RT-Thread ``pwm`` and ``test_cap`` commands exercised
       EPWM0A to CAP0 with its interrupt on CLIC 113. At a programmed
       period of 1 ms and high time of 250 us, the second three-second
       capture reported 1000 Hz and 24.99 percent duty. With EPWM
       disabled, the same input produced no captures in two seconds.
     - Confirm external EPWM and QEP pad routes on D126FxR.
   * - DMA v3.0
     - Linked descriptor memory transfer, QSPI FIFO handshake,
       repeating 32-bit RAM fill, completion IRQ, bad link ID and
       rejection of MMIO destinations on memory ports
     - Writeback and 40-bit addresses are unsupported
   * - I2S0
     - PCM loopback through DMA request 34. QTest compares sample words
       and exercises CMU v3.2 gating, reset and CLIC source 52.
       The I2S migration QTest verifies ordered reception of two PCM
       words queued before migration while the frame timer is pending.
     - External I2S audio and the I2C1 JY6311 remain open.
   * - On-chip codec
     - QTest DMA request 35 playback. The WAV backend captures 64 stereo
       frames with checked sample values. The test covers clock gates,
       reset, completion and illegal DMA port error interrupts.
     - SDK playback and microphone input are unverified.
   * - CAN FD v1.0
     - QTest 64-byte bidirectional frame transfer with a separate bus
       peer, acceptance filtering, CLIC 106 and reset. For a host CAN
       connection, attach the backend to ``-object can-bus,id=canfd0``.
       The Luban-Lite HAL probe checks internal loopback and external
       loopback with self-acknowledgement, including 8-byte classic CAN,
       8-byte FD and 64-byte FD frames. External loopback sends a frame
       onto the bus and passes it through the local receive filter.
       An SDK RT-Thread build with ``CONFIG_AIC_USING_CANFD0`` and
       ``CONFIG_AIC_CANFD_DRV_TEST`` enabled also exchanged frames with a
       Linux ``vcan`` interface. Across eight rounds ``canfd_tx`` sent
       eight distinct classic frames to the host. ``canfd_rx`` received
       four classic and four extended 64-byte FD frames in alternation.
       Each ID and payload was compared. The SDK command
       ``test_canfd_loopback canfd0 fd ext 12345#20.21.22.23.24.25.26.27``
       also delivered the same extended FD payload to the guest and the
       host. SocketCAN reported BRS. These tests used interrupt-driven PIO.
     - DMA request 30 and the physical loopback timing remain unverified.
   * - CAP, DVP and RTP
     - QTest filtered capture events and CLIC, NV12 pixel DMA from a
       synthetic video source, and RTP sampling, IRQ and DMA request 49.
       With ``QEMU_TEST_LUBAN_LITE`` pointing to the SDK checkout, the
       functional suite builds its unmodified DVP v2 HAL and captures two
       successive NV16 frames into separate buffer pairs with a single
       capture start. It compares both planes and their stride padding.
     - Board-level capture timing, camera input and resistive touch
       have yet to be compared against hardware.
   * - GPIO, PINMUX, I2C
     - PF.0 backlight, GT911 initialization, and host touch coordinates
       read through I2C0 with PA.11 interrupt delivery to CLIC. Separate
       CMU gates and resets for I2C0 and I2C1
     - Other board I2C targets including the audio codec are unmodeled
   * - DE, GE, DSI
     - DCS sleep/display state and 1024x600 scanout of the stock LVGL UI
     - GE dithering and some DE v1.1 registers are unsupported. In the
       stock NOR trace, a queued blit with output control ``0xe10`` sets
       ``DITHER_EN`` and reports GE error status 2. Capture the same input
       and output pixels on hardware to characterize dithering. The VE
       v3.0 compatibility path covers a subset of the SDK's v3.1 IP.
   * - SDMC1
     - FAT mount, host-to-guest read and guest-to-host persistent write
     - SDMC0 and alternate pin routing have limited coverage
   * - USB
     - EHCI port-change IRQ, mass-storage enumeration and FAT mount with
       the SDK's SPL U-disk option enabled
     - The stock demo disables the U-disk path. D126 gadget operation
       remains unverified
   * - RTC v1.2.1
     - RT-Thread date setting and warm-reset retention, one-shot alarm
       via CLIC, and write-protected wake and backup registers
     - RTC pin events, sleep and wake transitions, oscillator failure
       and clock calibration effects are unmodeled

Regression tests
----------------

Build ``tests/qtest/artinchip-d12p-test`` alongside QEMU, then run from the
build directory::

  QEMU_TEST_D126_NOR=/absolute/path/to/d12p-nor.raw \
    ./run meson test --no-rebuild --print-errorlogs \
    qtest-riscv32/artinchip-d12p-test func-riscv32-artinchip_d12p \
    func-riscv32-thead_e907fd

The functional test builds the ROM from source. With the stock NOR fixture
set, it checks cold boot, a file read, pixel output, RTC time setting
and retention across QMP reset, and a watchdog reset from the stock
firmware. With ``mformat`` and ``mcopy`` from mtools available, the SDMC1
test also boots the stock firmware with a temporary FAT image and verifies
file transfers in both directions. The malformed-header test uses a
generated fixture.
