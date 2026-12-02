ArtInChip D33x boards
======================

Demo NAND and external DDR (``artinchip-d33x-demo``)
----------------------------------------------------

The Demo machine uses the same D33x SoC and two C907FD application harts as
Demo132. The stock ``d33x_demo_nand_defconfig`` board has 256 MiB DDR3,
an R_UART0 console, a 1024×600 24-bit parallel RGB panel on DE Port 0,
and an active-high PR2 backlight. The GT911 touchscreen uses I2C1 address
``0x5d``, PA16 reset and PA17 falling-edge interrupt. The LCD0 CMU gate
and reset control RGB0. QTest checks the pixels read from DDR by DE and
presented through RGB0, output blanking when the LCD0 clock is gated,
and register reset. Serial RGB, DBI and programmable signal routing
remain unmodeled.

.. list-table:: Luban D33x variants
   :header-rows: 1

   * - Defconfig
     - Media
     - DDR3
     - Panel link
   * - ``d33x_demo132_nand_defconfig``
     - SPI NAND
     - 128 MiB
     - DSI0
   * - ``d33x_demo_nand_defconfig``
     - SPI NAND
     - 256 MiB
     - RGB0
   * - ``d33x_demo_nor_defconfig``
     - SPI NOR
     - 256 MiB
     - RGB0
   * - ``d33x_demo_falcon_nor_defconfig``
     - SPI NOR
     - 256 MiB
     - RGB0
   * - ``d33x_demo_mmc_defconfig``
     - MMC
     - 256 MiB
     - RGB0

The four Demo configurations have identical SDK ``ddr_init.json`` files
and share the panel wiring. Relative to Demo132, the Demo file changes
``memsize``, ``para1`` and ``tpr13`` and selects R_UART0 for PBP2 output.
The NOR configurations select a NOR chip on QSPI0. The MMC configuration
uses 8-bit eMMC on SDMC0 and places its first SPL at byte offset ``0x4400``.
The shared ROM supports local NOR and MMC reset boot experiments. Falcon
Mode is selected by the firmware after the ROM has loaded SPL.

The Demo machine accepts ``-m`` from 64 MiB through 2048 MiB in whole MiB.
This controls the mapped external DDR capacity beginning at ``0x40000000``.
The upper limit follows the `D33x DRAM controller specification
<https://aicdoc.artinchip.com/topics/ic/dramc/dramc-module-d33x.html>`__.
For a ROM with space at the end of the 48 KiB Boot ROM region, QEMU writes
a little-endian board signature and capacity to the last eight bytes.
The common ROM bounds the SPL header by this capacity, and then
bounds loading by the usable capacity that PBP2 publishes in WRI. A ROM
without a board descriptor uses the legacy 128 MiB limit. The Demo132
machine continues to require 128 MiB. QTest checks the ROM parameters
and end of RAM at 256 MiB, 512 MiB and 2048 MiB. An external-DDR board
also needs PBP2 parameters matching its device, geometry and clock.
Only the 128 MiB and 256 MiB SDK images have been boot-tested. With
``-m 512M`` and the unmodified 256 MiB NAND image, PBP2 and U-Boot still
report 256 MiB, and Linux mounts UBIFS with 256 MiB in its memory map.
DDR PHY training for other parts and capacities remains unverified.
Functional tests use synthetic PBP2 images to check that the ROM rejects
a reported capacity larger than the board mapping and a load that crosses
the end of the reported RAM.

From the Luban SDK root, run ``make d33x_demo_nand_defconfig`` and
``make``. From the QEMU source root, import the SDK output and build the
common ROM using the SDK cross compiler or an equivalent RV64 compiler::

  sdk=/path/to/luban-d33x
  out=$sdk/output/d33x_demo_nand
  work=/path/to/existing/work-directory
  cross=$out/host/bin/riscv64-unknown-linux-gnu-
  python3 scripts/artinchip-d33x-nand.py "$sdk" \
      "$out/images/d33x_demo_nand_page_2k_block_128k_v1.0.0.img" \
      "$work/d33x_demo_nand.raw"
  make -C roms/artinchip CROSS_COMPILE="$cross" BUILD_DIR="$work" \
      "$work/artinchip-d33x-nand-rom.bin"

The importer validates component CRCs and packs the original payloads
using the SDK's AICP table and UBI tools. The resulting backend contains
65,536 pages of 2048 data bytes and 64 OOB bytes each. The following
command uses the second serial backend for the SDK console and saves
QEMU Boot ROM diagnostics from the first serial backend::

  qemu-system-riscv64 -M artinchip-d33x-demo -display none -monitor none \
      -serial "file:$work/boot-rom.log" -serial stdio \
      -bios "$work/artinchip-d33x-nand-rom.bin" \
      -global artinchip-d33x-ddr.experimental-demo132-training=on \
      -drive "if=none,id=nand,format=raw,snapshot=on,file=$work/d33x_demo_nand.raw" \
      -device w25n01gv,bus=qspi0,drive=nand

Select a graphical display backend to view the panel. The explicit DDR
training replay allows the stock Demo PBP2 to initialize and load SPL.
The functional test with ``QEMU_TEST_D33X_DEMO_NAND`` set to this raw image
checks that U-Boot completes the DE register update without a CMDQ timeout,
then checks two online CPUs, DRM framebuffer registration and UBIFS root
mount. It captures visible calibration pixels at 1024×600, sends all five
touches, and reaches the Linux shell with the original ``test_lvgl`` process
running. A QMP reset reboots through PBP2 and SPL. The second boot reuses
``/etc/pointercal`` and reads back a file synced to UBIFS before reset.

The same test attaches a raw SD card to ``sdmc1``. The stock Linux driver
reads a known pattern, writes a second pattern, and reads it back after
the reset. The host card image is opened with ``snapshot=on``. D33x uses
level-sensitive PLIC inputs, as specified for SDMC1 in the SDK device
tree. Before enabling that mode, the SD trace reached ACMD51 and Linux
reported that its data interrupt was pending but not delivered. QTest
checks that PLIC source 85 becomes pending again on completion while
the SDMC1 interrupt remains high, then clears once the driver has
acknowledged the device status.

The test varies the size of each GT911 contact through QMP. A read-only
debugger trace at ``evdev_events`` showed that Linux filters repeated pressure
values on the same slot. The SDK's single-touch tslib reader clears its
cached pressure on release, so it needs a fresh pressure event when the next
contact starts. To set the size for subsequent contacts, send this QMP request
before the corresponding ``input-send-event`` press::

  {"execute":"qom-set","arguments":{"path":"/machine/soc/touchscreen",
                                    "property":"contact-size","value":16}}

The contact size defaults to one. The functional test uses five different
values. The stock LVGL frame is black after calibration. The SDK enables
``LV_USE_DRAW_ARTVG`` in its LVGL 9.5 configuration, while the Demo NAND
kernel configuration has ``CONFIG_ARTINCHIP_ARTVG`` disabled. The Demo NOR
and Falcon NOR configurations also omit the driver. The Demo MMC defconfig
selects both the driver and the Buildroot ARTVG userspace package. Restarting
the original application with its output visible reports failure to open
``/dev/artvg``. A separate diagnostic loaded the matching SDK driver into
the running guest through its serial console and temporary filesystem.
The driver registered ``/dev/artvg`` and received command batches from the
same application. The driver reported an error on an affine operation with
background fill disabled and source coordinates outside the source crop.
The default model rejects that operation. The local option
``-global artinchip-artvg.experimental-affine-clip=on`` instead skips the
out-of-crop pixels and leaves those destination pixels intact. QTest covers
fully and partially clipped transfers. The precise silicon edge behavior
remains unverified. LVGL aliases the background and output buffers. A
hardware test with distinct background and output buffers can distinguish
preserved output pixels from a transparent sample blended with the background.
ARTVG migration version 2 requires the same clip setting on both ends. The
version 1 stream omits this setting. The affine QTest migrates a pending
completion interrupt and checks the subsequent pixels and IRQ acknowledgement.

Before DE line events were modeled, ARTVG rendered into guest RAM while
the MPP display server was blocked in
``DRM_IOCTL_ARTINCHIP_WAIT_LINE_EVENT``. The SDK interrupt handler expects
bit 1 of DE timing status. The model now schedules a line compare from
the programmed frame timings, sets that status bit, and routes the
unmasked interrupt to the PLIC. QTest checks its timing, write-one-to-clear
status, reset, and migration with a pending compare. For a zero-length
command queue, a successful direct update consumes ``CONFIG_UPDATE`` at
vblank. QTest checks that a second command requires a fresh update request.
With the diagnostic
module and clipping option, the original application and MPP display
server produce the LVGL Meter page over the RGB0 scanout at 1024×600.
The functional test swipes left through GT911 and checks the new page's
selection indicator in the displayed pixels.

For this diagnostic, use the already-built Demo NAND kernel tree and its
matching toolchain and symbol versions. Build the module from the SDK
sources in a separate directory, without rebuilding the NAND image::

  mod=$(mktemp -d "$work/artvg.XXXXXX")
  src=$sdk/source/linux-6.6/drivers/video/artinchip/artvg
  cp "$src/Makefile" "$src/artvg_cmdq.c" "$mod/"
  make -C "$out/build/linux-6.6" ARCH=riscv CROSS_COMPILE="$cross" \
      M="$mod" CONFIG_ARTINCHIP_ARTVG=m modules
  "${cross}strip" --strip-debug -o "$mod/artvg-diag.ko" "$mod/artvg_drv.ko"

From a QEMU build directory, point the optional functional test at the raw
image and module::

  QEMU_TEST_D33X_DEMO_NAND="$work/d33x_demo_nand.raw" \
  QEMU_TEST_D33X_ARTVG_MODULE="$mod/artvg-diag.ko" \
      ./run meson test --no-rebuild --print-errorlogs \
          func-riscv64-artinchip_d33x

The test uses a snapshot of NAND and transfers the module into guest
``/tmp`` over the console. The unmodified Demo NAND kernel configuration
still needs ARTVG support for LVGL to render on its own.

In U-Boot, a read-only debugger capture at VE
completion showed output address ``0x4f7d9450``, output limit ``0x258000``,
and stride ``0x1000``. The limit matches the 1024×600 framebuffer size in
bytes. The SDK's framebuffer path writes a byte count there, while its
temporary-buffer path writes an end address on this VE revision. The
`D33x VE PNG register reference
<https://aicdoc.artinchip.com/topics/ic/ve/ve-png-register-d33x.html>`__
defines offset ``0x0134`` as ``OUTPUT_BUF_END_ADDR``. QTest checks the
exact end of a strided output buffer and verifies that a short end address
or a byte count raises an error without writing output. The U-Boot
framebuffer decode requires a correction in the SDK.

Demo NOR image layout
~~~~~~~~~~~~~~~~~~~~~

The Luban ``d33x_demo_nor_defconfig`` build produces
``output/d33x_demo_nor/images/d33x_demo_nor_v1.0.0.img``. This is an update
container. The corresponding 32 MiB flash layout has the AIC SPL at byte
zero, the U-Boot FIT at ``0x80000``, the environment at ``0x190000``, the
logo FIT at ``0x1d0000``, the kernel FIT at ``0x250000``, and JFFS2 at
``0x850000``. The secondary SPL slot at ``0x40000`` is erased in the SDK
burner image. The SPL contains the original PBP2 and Demo DDR data.

The SDK ``mk_image.py --burner`` command generates this physical layout,
and also reruns preprocessing. The regenerated U-Boot, logo, and kernel
FITs can differ from the files inside a previously built container. For a
byte-for-byte firmware test, place the container's original target payloads
at the configured offsets and check their component CRCs. A local check
verified all six component CRCs and sampled their flash offsets through
QSPI0, including four-byte addressing above 16 MiB.

Build the shared ROM with the same command as for NAND, using
``$work/artinchip-d33x-nor-rom.bin`` as the target.
The NOR ROM shares PBP2, private data and SPL validation with NAND. If the
primary header, resources or SPL fail validation, it retries from byte
``0x40000``, as specified by the `D33x NOR boot description`_. Offsets in
each header refer to that slot. Each slot is limited to 256 KiB. The NOR
experiment uses the same explicit DDR training replay as NAND::

  qemu-system-riscv64 -M artinchip-d33x-demo -display none -monitor none \
      -serial "file:$work/nor-rom.log" -serial stdio \
      -bios "$work/artinchip-d33x-nor-rom.bin" \
      -global artinchip-d33x-ddr.experimental-demo132-training=on \
      -drive "if=none,id=nor,format=raw,snapshot=on,file=$work/d33x_demo_nor.raw" \
      -device w25q256,bus=qspi0,drive=nor

The stock U-Boot reads about 6 MiB in one QSPI IDMA transaction and
expects completion within one second. With byte-sized DMA writes,
the receive length counted down but the driver could reach its timeout
before completion. QSPI v3.4 batches receive-only transfers into RAM for
this workload. It keeps the bulk write within a single writable RAM region.
QTest verifies the data prefix and descriptor state after a RAM boundary
or a receive length shorter than the SPI transaction. The functional case selected by
``QEMU_TEST_D33X_DEMO_NOR`` checks SMP, the JFFS2 root, the Linux shell,
and readback of a file synced to JFFS2 before a QMP reset.

The normal Demo NOR SPL enables Falcon Mode. On the first boot it runs
U-Boot, which saves the Falcon arguments and boot environment. The reset
test requires SPL to print ``Jumping to Linux via RISC-V OpenSBI`` and
verifies the JFFS2 file after the direct boot. The SDK uses the same U-Boot
defconfig for the dedicated Falcon NOR build and recalculates the kernel
and argument offsets from the image layout.

The stock ``d33x_demo_falcon_nor_defconfig`` image uses the same NOR launch
command with its own raw backend. Its environment, Falcon arguments and
kernel slots start at the same offsets as the ordinary NOR build, and its
SquashFS root starts at ``0x750000``. Set
``QEMU_TEST_D33X_DEMO_FALCON_NOR`` to the resulting raw image to exercise
the shared ROM with the original SPL and U-Boot, then direct SPL boot.
The test checks two online harts and read-only SquashFS on both boots.
It follows each visible calibration target because the stock init script
runs calibration on every boot and the read-only root cannot store
``/etc/pointercal``. The stock Falcon kernel omits the ARTVG driver.

Demo MMC reset transport
~~~~~~~~~~~~~~~~~~~~~~~~~

Build the ``artinchip-d33x-mmc-rom.bin`` profile and attach a
sector-addressed eMMC image to ``sdmc0``. The experimental ROM reads the
primary SPL at LBA 34 using programmed I/O in legacy one-bit mode. The
`D33x eMMC boot description`_ specifies the backup SPL at LBA 546. The
ROM retries there if reading or validating the primary image fails. The
SDK SPL receives the device and controller in the low byte of ``a0``
(``0x11`` for eMMC and ``0x44`` for NOR), and the image index in bits
15:12 as defined in the SDK's ``d33x/boot_param.h``. ``a1`` points to
its relocated private data. PBP2 must report a usable DDR size on either
path. A stall during vendor DDR training still blocks boot.
The card image must include the SDK GPT and the original target payloads::

  qemu-system-riscv64 -M artinchip-d33x-demo -display none -monitor none \
      -serial "file:$work/mmc-rom.log" -serial stdio \
      -bios "$work/artinchip-d33x-mmc-rom.bin" \
      -global artinchip-d33x-ddr.experimental-demo132-training=on \
      -global artinchip-artvg.experimental-affine-clip=on \
      -drive "if=none,id=card,format=raw,snapshot=on,file=$work/d33x_demo_mmc.raw" \
      -device emmc,bus=sdmc0,drive=card

Functional tests cover reads across sectors, PBP2 to SPL handoff, QMP
reset, and absent media. Additional images with a bad primary checksum
and a valid backup run the secondary SPL on NOR and eMMC and check its
arguments. A separate eMMC case fails validation on both slots.
The stock test takes a raw disk through ``QEMU_TEST_D33X_DEMO_MMC``. Its
fixture uses the original target payloads from the SDK
``d33x_demo_mmc_defconfig`` update container. The SDK environment provides
the GPT partition sizes and the import verifies the target CRCs before
placing the payloads. An 8 GiB sparse eMMC image was used for this run.

The SDK Demo eMMC layout places the next FIT at byte ``0x80000``. When
preparing a backup slot at ``0x44400``, copy the AIC header's image length
and check it fits before that FIT. Copying a full 256 KiB from the primary
slot overlaps the FIT by 17 KiB. Tests on copies of the SDK images placed
the original SPL in the backup slot (153872 bytes on eMMC, 162576 on NOR)
and invalidated the primary header. Both booted dual-hart Linux, reset
through QMP and read back a file written before reset. The boot medium
is selected by the ROM build profile. eFuse device
selection, cross-medium retry and speed fallback remain unmodeled.

.. _D33x NOR boot description: https://aicdoc.artinchip.com/topics/ic/brom/common/brom-common-spi-nor-boot-2-d33x.html
.. _D33x eMMC boot description: https://aicdoc.artinchip.com/topics/ic/brom/common/brom-common-mmc-boot-2-d33x.html

The D33x SDMC clock update command applies the programmed clock enable
to the card clock domain. The stock SPL applies an enabled card clock,
then clears the register enable without applying the new configuration.
QTest covers command traffic on both sides of the clock update and reset.
The U-Boot kernel read uses 1515 linked IDMA descriptors for 6201856 bytes.
The SDMC model bounds its synchronous transfers to 8192 descriptors
and 32 MiB, which also covers the SDK's 65535-block eMMC request limit
with 512-byte blocks and eight blocks per descriptor. A QTest checks a
1025-descriptor read, byte count, final ownership writeback and tail data.

The original MMC firmware boots via SPL and U-Boot to dual-hart Linux and
remounts ext4 read-write. The functional test writes and syncs a file,
resets through QMP, checks the direct SPL-to-Linux Falcon jump, and reads
the file back. It also captures the 1024×600 LVGL Meter page through MPP,
DRM and RGB0 using the built-in SDK ARTVG driver and the explicit clipping
option. The stock MMC Linux configuration disables ``CONFIG_TOUCHSCREEN_GT9XX``,
so this test covers scanout while the Demo NAND tests cover touch.
Linux occasionally logs SDMC interrupt latency warnings during this run.
U-Boot's boot logo still hits the PNG output argument issue described above.

See the `D33x SDMC register reference
<https://aicdoc.artinchip.com/topics/ic/sdmc/sdmc-register-d33x.html>`_
for the clock-domain update command.

Demo132 NAND (``artinchip-d33x-demo132-nand``)
----------------------------------------------

This experimental machine models the Luban ``d33x_demo132_nand_defconfig``
configuration with two RV64 T-Head C907FD harts, 128 MiB of DDR3 and a
W25N01GV-compatible SPI NAND interface. The SoC maps ROM and SRAM at
``0x30000000`` and ``0x30040000``. The board boots from ``qspi0``.
The SoC exposes four QSPI v3.4 buses, ``qspi0`` through ``qspi3``,
with individual CMU gates, resets and PLIC sources 80 through 83.
DMA0 uses request ports 49 through 52 for the four controllers' TX and RX
FIFOs. QTest programs and reads back 128 bytes through DMA0 on each bus
using a W25Q64 device. A separate test exercises the built-in QSPI DMA
engine with the boot NAND device.

The separate RT-domain SPI bus ``r-spi`` sits at ``0x01400000``.
It uses PRCM offset ``0x460`` for module and AHB clocks and reset. Bit 27
of R_PLL_COM selects the 24 MHz oscillator, with R_PLL_INT as the other
source. The RT DMA request is 20. QTest programs and reads back 128 bytes
on a W25Q64 attached to this bus and checks gating, reset and controller
completion status. CPU interrupt routing and stock RT firmware use of
the bus remain unverified.

I2S0–2 at ``0x18600000`` (stride ``0x1000``) reuse the I2S v1.0 model.
The CMU exposes independent APB and audio clocks and resets at offsets
``0x820`` through ``0x828``. DMA0 uses requests 113 through 115 and the
PLIC uses sources 112 through 114. QTest transfers PCM samples through
the TX and RX FIFOs with DMA, checks sample values and the RX interrupt,
and exercises module clock gating and reset. The stock Demo132 kernel
enables ``CONFIG_SND_SOC_AIC_I2S``, while the device tree disables the
I2S nodes and both external-codec cards. ``CONFIG_SND_SOC_AIC_SAI`` is
disabled. The four DTSI SAI ports share ``0x18608000`` and PLIC 115.
External audio, SAI and other I2S modes beyond the shared model's
loopback remain unverified.

Hart 1 starts held in reset. The CMU implements the protected CPU1 reset
control and the reset entry address used by the SDK OpenSBI HSM driver.
The stock Demo132 kernel has SMP disabled. In direct boot, an SDK kernel
built with ``CONFIG_SMP=y`` reported both harts online with the SDK DTB
and OpenSBI.

The NAND boot ROM searches the candidate blocks in the order in the
`D33x NAND boot description`_. A bad OOB marker, unreadable table,
incorrect self-address, invalid page size or entry count, or failed checksum
causes a retry at the next candidate. A functional test corrupts the first table
checksum and boots a synthetic SPL via a valid relocated table in block 1.
The ROM reads the SDK's extended AICP format. Combining pages from
multiple redundant images remains unimplemented. It verifies the PBP2 and
PDAT data and passes control to the vendor PBP2 in SRAM. PBP2 reads the
DDR PHY cold-reset state at ``0x18500288``,
selects the DDR3 parameters and programs the controller and PHY over APB.
The model handles configuration readback and APB resets. It commits
``DFIMISC`` on the rising edge of ``SWCTL.sw_done``. With the controller
and PHY core clocks and resets configured, it models DFI initialization
as a digital handshake and exposes PHY readiness once the controller enters
normal mode. SYSCFG exposes the DDR reference resistor control that PBP2
programs before ZQ. The PHY accepts the start request and exposes the
pending status at ``0x18500164``. The original PBP2 waits for the completion
bit there. Automatic calibration results and data-lane training remain
unimplemented. The PHY stores the calibration apply, training control and
per-lane delay configuration writes. It exposes the write-leveling, DQS
gating and read/write training status registers without indicating
completion. On its cold boot path, the boot ROM clears the WRI DDR size
before calling PBP2. It loads the SPL only after PBP2 publishes a usable
DDR size and the SPL fits within that extent.

The SoC shares the ArtInChip SDMC and watchdog models. SDMC0 through SDMC2
expose the ``sdmc0`` through ``sdmc2`` card buses. The CMU provides their
clock and reset signals. Watchdog expiry raises the board reset and records
the cause in WRI. The watchdog model uses a fixed 32 kHz tick. Four RT XPWM
instances at ``0x01240000`` and eight AP XPWM v1.0 instances at ``0x11240000``
share the XPWM model. Each instance has its own AHB gate and reset.
AP XPWM interrupts use PLIC 144–147 and 152–155 and DMA0 requests
56–63. RT PWM uses CLIC 28–31 when the E907 is present and PLIC 28–31
otherwise, with RT DMA requests 2–5. Simultaneous AP and RT interrupt
delivery requires hardware evidence. The stock Demo132 DT disables the
four AP nodes it declares. The model routes AP outputs through their SDK
pinmux alternatives and RT PWM0/PWM2 to PR8/PR6 respectively. QTest checks
the DMA-driven waveform on PC6, FIFO migration, and the PR6 waveform across
clock gating and reset. The analog voltage regulator remains open.

GPT0–3 expose independent counters at ``0x11300000`` with a ``0x100``
stride. Each uses its CMU AHB clock and reset. The model implements the
divider, software counter writes and clears, automatic one-shot and
periodic modes, and W1C status. GPT0–3 route interrupts to PLIC 56–59.
The model exposes pinmuxed trigger inputs and two compare outputs
per channel. The count wraps after ``CNTR_MAX + 1`` ticks, following
the SDK clocksource's 32-bit wrap convention. The stock Demo132 kernel
uses the RISC-V timer. CPU halt control remains open.

The main-domain EPWM supports continuous up, down and up/down counting
on six channels, with A/B output actions, clock division, zero-count
shadow updates, and CMU clock gating and reset. The model exposes the A/B
signals as GPIO outputs. QTest checks direction-specific compare actions,
the down-count reload, PLIC delivery for a descending compare event and
migration before a pending descending compare.
The model also exposes a synchronized phase load and immediate EPWM fault
output overrides with an IRQ on PLIC 50. External fault pin routes and
delayed protection require further work. Ten QEP channels
share PLIC 53, with QEP0 input routed through the documented pad muxes.
On every QEP channel the input selector at offset ``0x8c`` can route
EPWM0–5 outputs to the encoder A, B and index inputs. QTest drives
EPWM5 into QEP9 and checks quadrature position, index IRQ, reset and
migration during a quadrature step. The shared QEP capture timer retains
its fractional prescaler progress across writes to unrelated clock gates.
DMA0, DMA1 and R_DMA use the shared ArtInChip DMA engine with the v3.2
interrupt groups and respectively 12, 4 and 4 channels. The model supports
memory copies, repeating 32-bit RAM fill and codec FIFO transfers from
32-bit-addressed linked descriptors, CMU and PRCM gating and reset, and
completion interrupts.
It accepts the SDK Linux driver's ``0xff`` next-address byte for
32-bit links. Other peripheral handshake routes, 40-bit addressing, AXI
transfer timing, descriptor writeback, and the full v3.2 pause behavior
are pending. QTest verifies concurrent completion, link ID and address
errors in separate channel groups, and AHB read and write faults using the
codec FIFO. A masked address error survives migration alongside a paused
fill, which resumes and posts its completion interrupt on the destination.
MTOP v4.0 samples descriptor reads and RAM transfers by these three DMA
masters in periodic or software-triggered windows and raises the update
interrupt through the PLIC. CPU and other bus masters are outside the
accounting model.
AXICFG v2.1 stores the documented read and write QoS selections and values
for each master port. AXI arbitration and bandwidth limiting are pending.
EPWM counter zero, period and compare A/B events can raise PLIC interrupt
51 through the programmable event divisor. The shared PWMCS status page
reports the pending channel and the per-channel clear register acknowledges
the event. ADC conversion routes and extended trigger sources are pending.

PWMCS CAP exposes three capture channels at ``0x11201000``, shared PWMCS
clock and reset controls, and PLIC interrupt 52. The model captures up to
four successive edges, with independent polarity and counter reset on
each event. It supports continuous and one-shot capture, input edge
division, and the internal routes from EPWM0–5 A/B. The stock Demo132
kernel's PWM capture driver measures an internally routed EPWM signal
when the CAP node is enabled in a diagnostic device tree. The AP GPIO
pinmux routes alternative PD, PE and PF pads to their CAP channels.
QTest drives the pad signals and checks capture counts, glitch rejection,
clock gating and migration partway through a sample window. The optional
pre-filter and sample window use the PWMCS clock. Sampling starts on the
first transition after idle, with zero filter stages delivering edges
immediately. Simultaneously selected pads are combined as a logical OR.
The sampling phase and multiple-pad selection have not been checked on
hardware. CAP DMA and CAP PWM output remain pending.

The eight application UARTs and two RT UARTs use the ArtInChip UART model.
Serial backends are assigned in
the order UART0, RT UART0, UART1 through UART7, and RT UART1. DMA0 uses
request ports 37 through 44 and 8 through 9 respectively. RT UARTs route
interrupts to the E907 CLIC when the experimental RT core is enabled and
to the PLIC for Linux-only operation. QTest verifies that each UART's
paired TX and RX descriptors wait for the handshake register and carry
bytes through internal loopback into DDR. It also checks the PLIC receive
interrupt. SDK CMU and PRCM reset operations clear the addressed UART's
FIFOs, interrupt state and DMA handshake. The serial timing follows the CMU
or PRCM clock divider and the RT PLL/crystal selection. When the module
clock is off, the model falls back to the 60 MHz boot console rate and
still permits register access. Reset is applied on assertion as a pulse.
The SID v2.1 exposes the eFuse shadow to Linux NVMEM and supports the
U-Boot read command and six timing registers. The CMU controls its bus
and module clocks. The virtual fuses default to blank and can be seeded
with the SID model's properties for testing. Fuse programming and
board-specific fuse contents are outside the model.
The CE v3.0 node uses the shared ArtInChip CE model with CMU gating,
reset and PLIC interrupt 67. The model executes AES ECB, CBC, CTR and
whole-block XTS with user-provided keys through DDR descriptors. For XTS,
the first descriptor supplies the initial tweak and subsequent descriptors
advance it within the same task. QTest checks XTS ciphertext across two
descriptors, in-place decryption and malformed chain flags. It also checks
CTR counter writeback, interrupt acknowledgement, reset, and pending error
state across migration. The SDK Linux driver passes AES-128 encryption and
decryption known-answer tests via AF_ALG for these four modes. The model uses
synchronous descriptor execution and the shared model's version value.
XTS ciphertext stealing for a partial final block remains unsupported.
Secure SRAM, eFuse-backed keys, the hardware task queue and other CE v3.0
algorithms remain unverified or unimplemented.
USB Host0 and Host1 share the ArtInChip EHCI/OHCI wrapper and use the CMU
gates and the SYSCFG USB PLL. SYSCFG selects the DRD role for port 0.
The Demo132 SDK device tree disables both hosts. In a diagnostic copy
with Host1 enabled, the SDK Linux EHCI driver enumerates USB mass storage
and reads its data through ``/dev/sda``.
The shared ArtInChip UDC model exposes eight endpoints on D33x, with
v3 endpoint register banks, programmable TX FIFO depths, CMU gating and
reset, and PLIC interrupt 68. With Host1 enabled, the SDK Linux configfs
mass-storage gadget enumerates through the QEMU UDC and EHCI connection.
The guest reads a marker and writes an 8 KiB block, which is verified
in the gadget backing file.
The four application I2C and two RT I2C controllers share the ArtInChip
I2C master model with v2.0 identification, separate buses, CMU or PRCM
gates and resets, and PLIC interrupts. The application buses use DMA0
and the RT buses use the RT DMA controller. The model executes commands
immediately and stalls DMA command writes when the receive FIFO is full.
The SDK Linux driver writes and reads an AT24C EEPROM through I2C3 with
DMA enabled in a diagnostic DTB. Board-specific slaves remain pending.
Mailbox v1.1 exposes both application and real-time apertures and their
paired 32-word FIFOs. The application interrupt is routed to PLIC 88.
With ``-smp 3``, the real-time interrupt is routed to E907F CLIC 89. A
functional test runs an interrupt handler on the E907F and verifies its
FIFO reply on the C907. Debug loopback is pending.
ADCIM v1.3 has CMU-controlled APB access and reset, module enable, calibration
configuration and version registers. Analog calibration and conversion
are pending.
GPAI v2.2 exposes 16 channels with timed sampling, FIFO accounting and
PLIC interrupt 148. The ``input-code`` property sets the 12-bit sample
value and defaults to zero. Each channel can feed DMA0 through request
ports 80 through 95, as defined by the SDK. The model asserts an enabled
request while the channel FIFO meets its data-ready threshold and clears
it when the FIFO is drained below that threshold. QTest verifies that
channel 15 waits for sufficient samples, writes two sample words into
DDR, and raises a DMA completion interrupt. It also checks clock gating,
FIFO flush and reset. With periodic DMA enabled in a diagnostic DTB and
the Linux IIO sysfs trigger module loaded, the SDK driver configures a
256-byte transfer from channel 15. All 64 words in the DMA destination
match the configured sample code. Periodic sampling supports high and low
threshold alarms with separate release thresholds, interrupt flags and
optional FIFO filtering. The ``channelN-sample-code`` QOM property sets
the next sample for one channel. Queued samples and alarm state survive
migration. With thresholds enabled in a diagnostic DTB, the SDK driver
reports both alarm transitions and both release transitions on channel 15.
Analog input remains outside the model.
THS v1.21 at ``0x19253000`` reuses the shared temperature sensor model
with the D33x acquisition and interval registers, CMU gate and reset, and
PLIC interrupt 150. QTest checks timed single and periodic conversions,
high and low thresholds with hysteresis, and alarm state across migration.
Both channels are disabled in the stock Demo132 device tree. Once enabled
in a diagnostic DTB, the SDK thermal driver converts the default raw codes
to 20,680 and 20,562 millidegrees Celsius. The ``channelN-sample-code`` QOM
property supplies the low 12 bits of an injected ADC sample. Acquisition
timing uses the APB clock. Analog calibration and overtemperature protection
remain pending.
The three application GMAC instances share the ArtInChip descriptor DMA
model. Each has an independent CMU gate and reset and a separate PLIC
interrupt (73 through 75). QTest transfers and compares Ethernet frames
through GMAC0 in both directions using an explicit socket NIC. That
configuration attaches the shared model's PHY at MDIO address 1. The SDK
Demo132 device tree leaves the MAC nodes disabled. The MAC version register
follows the published register manual's reset value ``0x101``.
DMA descriptor contents and ring stride are independent. The D33x SDK
uses the enhanced control-word layout with four descriptor words and four
skipped words. QTest checks advancement across this gap and verifies that
receive DMA preserves the skipped words. A diagnostic Demo132 device tree
using the sibling SDK board's MAC1 RMII and MDIO wiring transfers ARP and
three 113-byte ICMP payloads in both directions with the SDK Linux driver.
The audio codec reuses the v1.0 model with separate CMU APB and module
clocks and reset. DMA0 request 111 serves playback and digital microphone
capture. Request 112 serves analog capture. QTest verifies that descriptors
wait for codec requests, that playback reaches a WAV backend with matching
stereo samples, and that both capture FIFOs write samples to guest RAM.
The stock Demo132 NAND Linux driver also played a 4096-frame stereo
fixture using its cyclic DMA descriptors. All supplied samples reached the
WAV backend unchanged, followed by one period of silence.
The real-time global counter reuses GTC v1.0 at ``0x09050000``. The PRCM
provides the 24 MHz input and reset. At the default divisor the counter
advances at 4 MHz when enabled.
VE v5.1 at ``0x18c00000`` uses the shared PNG and JPEG engine with the
newer register layout, CMU clock and reset controls, and PLIC interrupt
138. The software model uses one effective clock for its APB, module and
AXI gates. The stock Luban Linux driver and SDK ``mpp_test`` have decoded
a PNG and a grayscale JPEG through ``/dev/aic_ve``. The decoded ARGB and
luma buffers match their reference pixels. QTest also checks strided PNG
pixel writes, AXI clock gating, interrupt acknowledgment and reset.
For invalid Deflate blocks, exhausted final input and invalid row filters,
the decoder reports the corresponding error in register ``0x10c`` before
writing pixel data. Acknowledging the interrupt at ``0x104`` leaves the
read-only error indication visible until the next start or reset. With
libavcodec enabled, the v5.1 AVC register interface decodes progressive
single-slice I frames and weighted or unweighted P frames. P frames use
the programmed reference list and read the reference planes from guest RAM.
The model supports the v5.1 luma and chroma weight tables. The single
reference cache command validates its configuration and frame addresses.
The decode backend reads the planes directly from RAM. The SDK ``mpp_test``
compared a 16 by 16 I_PCM frame and a following CAVLC P frame against
reference YUV with no differences for both weighted and unweighted streams.
QTest checks NV21 DMA, reference-list and weight-table write enables,
cache command validation, and completion and error interrupts.
B frames, multi-slice pictures, VLD consumption offsets and
AVC post-processing are pending.

Display and graphics
--------------------

ARTVG v1.0 fetches commands and packed RGB surfaces from guest RAM. It
supports solid fill, packed RGB blits with quarter-turn rotation and
mirroring, packed RGB affine sampling, and a subset of alpha blending with
source color keying. Completion and error interrupts report command execution.
Affine sampling truncates the inverse matrix coordinates to select a source
pixel. Explicit background fill supports a fixed color or a replicated edge
pixel. Hardware interpolation and edge blending are pending.
The projective path fetches the SDK's packed and separate-coordinate LUT
formats and bilinearly interpolates the inverse coordinates between grid
points. It uses the same packed RGB sampling and explicit edge fill as the
affine path. Silicon interpolation precision and cropped LUT layouts need
separate validation.
Unrotated RGB copies can fetch an A8 mask through a separate DMA address
and stride. The mask scales the alpha of each output pixel. QTest checks
partial and zero alpha, row stride and rejection of MMIO as mask input.
ARTVG also fetches semiplanar and planar YUV through separate luma and
chroma DMA addresses and converts it to packed RGB using the selected CSC3
color space and range. QTest covers NV12, NV21, planar 4:2:0, 4:2:2 and
4:4:4 inputs with padded strides, and invalid chroma DMA. On the SDK Linux
diagnostic kernel, userspace probes of NV12 and YUV420P use the SDK
library to blit to a DRM framebuffer. The YUV420P probe compares all 2,048
DMA pixels and all 614,400 panel pixels. The conversion uses fixed-point BT.601 and
BT.709 matrices. CSC3 also accepts single-plane YUV400 and the four packed
4:2:2 byte orders, using complete two-pixel groups. QTest checks the
unused plane addresses, short packed strides and all four CSC3 modes.

The SDK ``get_crop_phy_addr()`` in ``aic-mpp/artvg/artvg.c`` adds the
source crop offset to each DMA address before submitting the command.
For planar 4:2:0 it divides both origin coordinates by two for the
chroma planes. A diagnostic SDK run used a 64 by 32 source with alternating
luma (60 and 100) and alternating chroma pairs (85, 174) and (128, 128).
With a 63 by 31 crop starting at (1, 1), the SDK library blitted to
(3, 5) in the DRM framebuffer. All 1,953 DMA pixels and 614,400 scanout
pixels matched a crop-relative nearest-neighbour reference. A packed UYVY
crop of 62 by 31 at (2, 1) matched all 1,922 DMA pixels and the scanout.
For a board comparison, repeat the planar pattern with origins (0, 0),
(1, 0), (0, 1) and (1, 1). Record the three command addresses, source
stride and DMA output before display conversion. At limited-range BT.601,
neutral chroma and luma 235 produce RGB (254, 254, 254) with the model's
truncation. This pixel distinguishes rounding to nearest (255, 255, 255).
Silicon rounding, chroma filtering and packed crops starting on the
second pixel of a group still need measurements.
Linear gradient fills sample the 16-, 64- or 256-entry color table loaded
by CMDQ. The model implements pad, reflect and repeat using the signed
gradient origin and steps. QTest checks DMA output for all three spread
modes, including negative phase. The model selects one table entry per
pixel without interpolation. The unmodified SDK gradient DRM test checks
the 1024-by-600 scanout with a 256-entry color table and edge padding.

DVP v2.1 port 0 can capture packed 24-bit RGB through the SDK's parallel
RGB input mode with its default channel mapping. For example, send raw
frames of 640 by 480 RGB triplets through this socket::

  -chardev socket,id=camera,path=/tmp/d33x-camera.sock,server=on,wait=off
  -device digital-video-input,chardev=camera,sink=/machine/soc/dvp,encoding=rgb24,width=640,height=480

The guest must enable the DVP and configure the dimensions, line stride,
and DMA address. The Demo132 SDK device tree disables the DVP. QTest
checks pixel order, stride padding and the single-plane DMA write.

DE v2.0 port 0 fetches its command
descriptors and scanout buffer from guest RAM. The display clock drives
vblank and the pending buffer becomes active at the frame boundary. The
Demo132 display path uses DSI0, the separate TX D-PHY0 and the panel mode
programmed by the EK79007AD driver. GPIO C7 controls the backlight. The
D-PHY model covers digital bring-up. The display clock mux supports
PLL_FRA2 and DPLL0. QTest checks pixel contents, a page flip, display-clock
switching, PHY gating, and backlight blanking.
DE can also scan out opaque planar, semiplanar and packed YUV, including
YUV400. Planar and semiplanar formats use independent luma and chroma DMA
addresses. The model applies the programmed color conversion matrix and
samples the scaler using its programmed phase and ratio. QTest checks
NV12, NV21, YUV420P, NV16 and UYVY, including invalid Cr DMA and independent
luma and chroma scaler rows. The SDK DRM driver presents YUV420P, NV16 and
UYVY with the expected 1024-by-600 scanout. The model uses nearest-neighbor
sampling. The hardware multi-tap scaler is pending.

For independent port 1 testing, the SDK DRM driver uses a second CMDQ
header at DE offset ``0x40``, a layer mask at ``0x14`` and PLIC source
136 (port 0 uses 135). ``artinchip_check_de_ports()`` requires disjoint
layer masks and distinct primary layers in independent mode. The Demo132
NAND DTS exposes only ``dp0`` to DSS and assigns it mask ``0xf``. The
disabled ``dp1`` uses mask ``0xa``, primary layer 1 and a reciprocal
endpoint to LVDS1. The disabled DSI1 input endpoint refers to itself.
A future dual-port diagnostic DT can assign layers 0/2 to port 0 and
1/3 to port 1 and enable the second LVDS path. Verify separate vblank
counts and page flips, with one port stopped while the other scans out.
Board wiring and panel timing still need confirmation before enabling
a second physical output by default.

The stock Demo132 NAND kernel enables DRM but leaves
``CONFIG_ARTINCHIP_ARTVG`` and ``CONFIG_ARTINCHIP_MIPI_DSI`` disabled.
To run the SDK graphics tests, build the SDK kernel with both options and
``CONFIG_DRM_PANEL_FITIPOWER_EK79007AD`` enabled. Boot with the SDK DTB and
enable the backlight through the Linux backlight device if the bootloader
has left it off. The SDK ``artvg_clear_drm``, ``artvg_blit_drm`` and
``artvg_blit_blend_drm`` applications were verified with the stock NAND
root filesystem and the separately built kernel. The clear and blend tests
check all 614,400 pixels of the 1024 by 600 QMP screen dump, including
40,000 overlapping pixels in the blend test. The blit test compares the
28,800-pixel image against the SDK source asset. The SDK
``artvg_ge_blit_drm`` test also compares the entire scanout after a
90-degree rotation and horizontal mirroring of a 240 by 120 source image.
The same SDK blit test checks a two-to-one affine scale at a nonzero
destination offset, and the SDK blend test checks color keying. Both tests
compare the entire scanout.
The SDK ``artvg_affine_drm`` application was verified with a translated
image and both fixed-color and replicated-edge fills. A separate Linux DRM
test submitted an NV12 framebuffer and compared all 614,400 converted
scanout pixels across four different luma and chroma combinations.
The native SDK ``artvg_projective_drm`` application produced a matching
full scanout with a perspective transform and 16 by 16 LUT cells. A Linux
diagnostic also imported the SDK AVC decoder's NV12 DMA-BUFs into DRM and
compared the resulting 16 by 16 image and full scanout against reference YUV.
The SDK DRM helper submitted two distinct framebuffer IDs in sequence.
Each vblank-completed submission produced the expected 614,400 pixels.

Building and running the boot ROM
---------------------------------

Set ``CROSS_COMPILE`` to the prefix of a RISC-V GCC toolchain that supports
RV64 and the LP64 ABI. From the QEMU source directory, build the ROM with::

  make -C roms/artinchip CROSS_COMPILE="$CROSS_COMPILE" BUILD_DIR="$PWD" \
      "$PWD/artinchip-d33x-nand-rom.bin"

The flash backend contains 65,536 pages, each with 2,048 data bytes followed
by 64 spare bytes. It uses the stock firmware's partition layout. An AIC.FW
production container must first be converted to this layout. Then run::

  qemu-system-riscv64 -M artinchip-d33x-demo132-nand -nographic \
      -bios artinchip-d33x-nand-rom.bin \
      -drive if=none,id=nand,format=raw,snapshot=on,file=demo132-nand.raw \
      -device w25n01gv,bus=qspi0,drive=nand

For direct Linux debugging, supply the SDK's ``fw_dynamic.elf`` with
``-bios``, ``Image`` with ``-kernel`` and ``u-boot.dtb`` with ``-dtb``.

Experimental Demo132 DDR3 training replay
-----------------------------------------

The downstream property ``experimental-demo132-training`` allows the stock
Demo132 NAND to exercise the full boot path from PBP2 through Linux. Add
the following option to the NAND command above::

  -global artinchip-d33x-ddr.experimental-demo132-training=on

The replay is disabled by default. It matches the observed DDR3 936 MHz
PBP2 sequence after the DFI handshake, including the ZQ request with
references ``0x80db`` and ``0x80aa``, write leveling, DQS gating, and read
and write training. Each matched stage exposes synthetic completion and
result values from a QEMU/GDB boot experiment. The values, including ZQ
result ``0x0f0f0505``, have no physical calibration or timing validation.
Other DDR configurations and PBP2 revisions require separate validation.
Use the same replay setting on both ends of a migration.
DDR migration version 4 checks the setting even while idle. A destination
with replay disabled also rejects a version 3 stream with training in
progress. An idle version 3 stream carries no source policy. The DDR QTest
migrates after ZQ and continues training on the destination.

Validation status
-----------------

The functional tests cover vendor PBP2 bringing the DDR controller into
normal mode and starting ZQ with the Demo132 reference values. They also
cover rejection of an invalid NAND page table and refusal to load SPL when
PBP2 returns without publishing the initialized DDR size. Set
``QEMU_TEST_D33X_NAND`` to the
converted NAND backend and ``QEMU_TEST_RISCV64_GCC`` to the cross compiler
to run the vendor PBP2 tests. One test checks the default pending ZQ
status. Another enables the replay and checks the SPL hand-off, Linux
shell, and read-write NAND UBIFS root mount. It then uses the vendor
kernel's built-in ``dmatest`` to verify eight DMA fills per selected channel.
The qtests cover clock authorization, DDR APB reset and register access,
the DFI handshake, ZQ and training control readback and pending status,
NAND iDMA, SD card command response,
interrupt routing, SDMC reset, watchdog expiry, RT XPWM and EPWM output
timing, USB host role, reset and device connection detection, and ADCIM
access gating and reset. The DMA tests copy data from SRAM to DDR on
each instance and check completion interrupts, gates and resets. They
also check MTOP sample counts, IRQ delivery, acknowledgement and reset.
The AXICFG test checks the version, per-channel configuration and reset.
The UDC test checks endpoint 7 FIFO accounting and flush, endpoint interrupt
delivery and acknowledgement, and CMU reset.
The I2C test checks independent domain gating, a write and repeated-start
read of an EEPROM, the STOP interrupt and CMU reset.
The mailbox test exchanges data between both apertures and checks completion
and watermark status, the application interrupt and FIFO error handling.
It also checks W1C after a partial drain, FIFO wraparound, overwrite,
notification suppression and reset. The downstream option ``-global
driver=artinchip-mbox-v1.1,property=experimental-replay-completions,value=on``
keeps receiver completion asserted after W1C while the FIFO still contains
a word that generated completion. This option defaults to off pending
hardware confirmation of W1C behavior.
The RT UART test checks data loopback and delivery of the receive interrupt.
The GPAI test checks a channel 15 conversion, FIFO consumption, interrupt
delivery, interrupt acknowledgement and CMU reset.
The codec test checks APB gating, playback FIFO accounting and CMU reset.
The GTC test checks the counter rate, clock pause and resume, and PRCM reset.

Four Bosch M_CAN v3.3.1 instances use the two shared Message RAM apertures.
Machine properties ``canbus0`` and ``canbus1`` connect the AP controllers,
and ``canbus2`` and ``canbus3`` connect the RT-domain controllers. Set each
property to an ``-object can-bus,id=...`` instance. QTest exchanges classic
CAN and 64-byte CAN FD with BRS in each domain, checking both interrupt
outputs through the Linux DTS PLIC routes, the TX event FIFO, clock gates,
reset and out-of-range Message RAM accesses. Demo132's stock DT disables
all four CAN nodes. A diagnostic DT can enable the AP pair to run stock
Linux ``cansend`` and ``candump``. The SDK driver's default RX and TX event
watermarks for these nodes are twelve frames. Tests using these watermarks
matched twelve classic CAN frames in one direction and twelve extended
CAN FD frames with BRS and 64-byte payloads in the other. A migration test
checks unread CAN data, TX events and a pending Mailbox completion after
the destination loads the VM state.

The D33x DMU also exposes TX, RX FIFO 0, RX FIFO 1 and TX-event PIO windows.
With the two AP nodes enabled in a diagnostic DT, the stock Luban Linux driver
supports selecting this path by first writing ``0`` to ``enable_dma``,
then ``1`` to ``enable_dmu`` under ``/sys/class/net/canN/device`` before
bringing the interface up. The SDK setter for ``enable_dma`` also changes
``enable_dmu``. The earlier test wrote the attributes in reverse order and
exercised Message RAM. The corrected test checks both attributes and the
four DMU transfer counters at offset ``0x3c8``. Each controller reported
``0x0c000c0c`` (12 TX-event, 0 RX1, 12 RX0 and 12 TX elements).
``cansend`` and ``candump`` exchanged twelve
classic frames and twelve extended 64-byte CAN FD frames with BRS in the
opposite direction. Each receiver returned the original data and both
interfaces reported zero TX and RX errors.

Bosch M_CAN application note AN004, sections 6 and 9.1, describes RX FIFO
dequeue after the DMA master reads the configured element size. Each FIFO
uses its own ``RXESC`` setting, including payload space beyond the received
DLC. The D33x register manual documents ``DR0AIA`` and ``DR1AIA`` for
repeated word accesses to the same address. QTest checks both RX windows,
including migration between words, and partial TX-event reads and TX writes.

The Linux DTS routes both RX requests on each controller to AP DMA0. The
request numbers for FIFO 0 and FIFO 1 are 25/26 (AP0), 30/31 (AP1),
12/13 (RT0) and 17/18 (RT1). QEMU models the SDK configuration with both
single and burst enables set and automatic write-back enabled. QTest checks
all eight routes with successive Classical CAN and CAN FD frames, clock
gating and migration with a pending RX request on a partially completed
DMA descriptor. With AP0
transmitting by DMU PIO and AP1 receiving by DMA, the unmodified SDK Linux
driver delivered twelve 4-byte Classical CAN frames and twelve extended
64-byte CAN FD frames with BRS to ``candump``. The receiver counted 816
bytes in 24 packets with zero errors or drops.

The same DTS lists AP DMA0 requests for TX and TX-event as 24/27 (AP0),
29/32 (AP1), 11/14 (RT0) and 16/19 (RT1). TX DMA writes successive
words to the fixed window at ``0x200`` using ``DTAIA``. The parser enqueues
the frame after its DLC-defined payload. TX-event DMA reads successive
words from ``0x380`` using ``DTEAIA``. With timestamp transfer disabled,
each event consists of the two Message RAM header words. QTest checks
all four controller pairs of DMA requests, the actual peer payload,
message markers, DMA boundaries and event descriptor migration.

With the unmodified SDK image, AP1 transmitted twelve 4-byte Classical CAN
frames followed by twelve extended 64-byte FD/BRS frames using DMA; AP0
verified each ID and payload. The Linux TX statistics increased by only
12 packets and 166 bytes for these 24 packets and 816 bytes. The SDK uses
``TXE_DMA_BLOCK_SIZE = 12`` for both DMA length and callback stride, even
with TSU disabled. Bosch AN004 describes 8-byte TX events; the D33x guide
requires ``CCCR.UTSU`` to append a TSU word with ``DMUC.TTS``. The guest
read ``CCCR=0x300``, ``DMUC=0``, ``DMUQCR=0x12001818`` (24 TX, 18
TX-event transfers) and a final ``TXEFS.EFFL=6``. At eight
bytes per event the driver's first 144-byte request consumes 18 events
and its callback interprets only twelve records. On silicon, submit
the same frames, sample DMA residue and ``TXEFS`` at events 12, 18 and
24, and compare the raw DMA words with the Message RAM events. A trace
with TSU and TTS explicitly enabled would identify the timestamp layout.

On hardware, capture the RX FIFO fill level, ``DMUIR`` (0x3c4), DMU
interrupt status and enable (0x3cc and 0x3d0), DMA remaining length and
PLIC pending bits before a transfer and around the final word. Repeat with
single-only and burst-only enables and with 8- and 64-byte configured
payloads. These observations are needed for the individual handshake modes,
DMU interrupt routing and error recovery after out-of-order window accesses.
Bit timing, arbitration, automatic retransmission, TSU,
wakeup and E907 CLIC routing remain open.

References: `ArtInChip D33x M_CAN registers
<https://aicdoc.artinchip.com/topics/ic/mcan/mcan-register-d33x.html>`_ and
`Bosch AN004, M_CAN DMU handling
<https://www.bosch-semiconductors.com/media/ip_modules/m_can_an004_dmu_handling.zip>`_.

An independent SPL diagnostic loads the vendor SPL into DDR and supplies
the initial QSPI clock state. SPL loads the NAND FIT and OpenSBI enters
U-Boot. U-Boot reads its environment, kernel and device tree from
SPI NAND and enters the original Linux kernel. ADCIM v1.3, EPWM, all three
DMA controllers, RT UART0, MTOP, AXICFG, UDC, I2C3, the mailbox and GPAI probe.
Linux detects the SPI NAND chip and enumerates its partitions. Its remoteproc
driver attaches to the shared rings. Linux registers the ALSA sound card,
mounts the NAND UBIFS root filesystem and enters the stock Luban shell.
The ``test_linux_socketcan_ap_pair`` functional test takes the Demo132 raw
NAND in ``QEMU_TEST_D33X_NAND`` and the matching SDK images directory in
``QEMU_TEST_D33X_SDK_IMAGES``. It uses ``fdtput`` to enable the two AP
controllers in a copy of the board DTB and boots the SDK kernel directly.
With DMU PIO enabled, guest SocketCAN tools compare twelve ordered
Classical CAN payloads in one direction and twelve extended-ID 64-byte
FD/BRS payloads in the other direction over one QEMU CAN bus. The test
then brings the receiving interface down, enables DMA and brings it up
again. It checks both frame formats through the SDK receive and transmit
DMA paths.

Set ``QEMU_TEST_D33X_SPL`` to the vendor ``u-boot-spl-dtb.bin`` and
``QEMU_TEST_D33X_SPL_ROM`` to the diagnostic ROM that starts the loaded SPL
at ``0x40060100``. With ``QEMU_TEST_D33X_NAND`` set, the shell test checks
the read-write UBIFS root mount, an IIO conversion on GPAI channel 15 and
GTC MMIO.
Default NAND cold boot still requires a validated DDR training model.
The experimental ``-smp 3`` configuration includes an E907F held at reset
until the PRCM enables its clock and releases reset. The core uses a private
CLIC, timer and SYSMAP over shared RAM and peripheral mappings. SYSMAP
stores region boundaries and attributes without simulating cache policy.
The PRCM reset entry defaults to ``0x30040000``. The mailbox functional test
loads its RV32 program there and releases the core through PRCM. It checks
the CLIC interrupt stack and restoration of registers through ``th.ipush``
and ``th.ipop`` before sending the mailbox reply. The test checks that
``mscratch`` resets to zero and exchanges a distinct payload on each of
three PRCM start cycles. The diagnostic program initializes its interrupt
stack before enabling interrupts on each cycle.
This configuration assigns the E907F hart ID 2. The application harts and
the real-time hart appear as separate GDB processes with RV64 and RV32
register descriptions. Use ``target extended-remote`` to connect, then
``add-inferior``, ``inferior 2`` and ``attach 2`` to inspect the E907F.
In the Demo132 NAND boot trace, the SDK FIT loader places the PM companion
in memory and releases the E907F at the RT main image entry (``0x40100000``).
The loaded image matched the SDK binary byte for byte. At ``0x401000f8``,
before the firmware enables machine interrupts, ``sp`` is ``0x4012b758``,
``mscratch`` is zero and ``mexstatus.SPSWAP`` is enabled. The official
T-Head QEMU implementation and public E906 RTL exchange ``sp`` and
``mscratch`` on entry to this first interrupt from CLIC level zero. At
``0x40100380`` the model takes CLIC source 7 with ``sp=0``. The first
``th.ipush`` store faults with ``mtval=0xfffffffc``. This trace uses GDB
hardware breakpoints and register reads. The RT main image has no
``mscratch`` initialization on the traced boot path. A board trace at
PRCM release, immediately before enabling MIE, and at the first interrupt
entry should capture PC, SP, ``mscratch``, ``mexstatus``, ``mintstatus``
and ``mcause`` to identify any additional board startup behavior.
The SDK's separate PM image writes ``mscratch`` at offset ``0x28``.
The observed FIT boot loads that image and releases the E907F at the
RT main image. Include the reset entry from PRCM and the first executed
PC in the board trace to check whether the PM entry runs on hardware.

A repeat on the December 2026 branch recovered the same RT binary
(``11b16782b01e86058fa760ae602aba26ce3b982a7f2dc51c88bff375fe2507ea``)
and the same CLIC7 stack fault. The diagnostic mailbox test drives
``CLK_R_CPU.CPU_RSTN`` low with the clock enabled between three boots.
On each release the RT code programs a future MTIMECMP, takes CLIC7,
clears its source by advancing the comparator, returns with ``mret``,
then takes the mailbox interrupt. The test enables the mailbox source
after servicing the timer. This verifies timer delivery and return with
a diagnostic handler. Clock gating alone currently resets the modeled
hart. Silicon clock-only pause/resume and the reset coverage of private
CLIC and SYSMAP registers still require independent validation.

An A/B timer experiment compared ACLINT, which evaluates the zero
comparator when resetting MTIME through MMIO, with the T-Head CLINT in
``xuantie-qemu-9.0`` at ``0258f62b9436``, which leaves the comparator
unevaluated during initialization. Suppressing the reset-time evaluation
in the E907 timer cleared the initial CLIC7 pending bit. Under normal TCG,
the first guest compare was still only 3453 ticks (about 0.86 ms at 4 MHz)
ahead of MTIME. Both CLIC3 and CLIC7 were pending before MIE and CLIC7
still entered the handler with zero SP. With ``-accel tcg,thread=single
-icount shift=0``, the compare was 4000 ticks ahead and the first vector
instead reached the CLIC3 software handler at ``0x40100162``. The
instruction-counted run timed out before reaching a Linux shell. In
normal TCG, Linux completed three remoteproc detach/attach cycles and no
``/dev/rsh`` appeared. These observations leave the silicon timer reset
semantics and RT stack bring-up unresolved.

To repeat the trace, add ``-S -gdb tcp:127.0.0.1:1234`` to the Demo132
NAND diagnostic launch and select the E907F GDB inferior as above. Set
hardware breakpoints at the PM entry ``0x30040100``, main entry
``0x40100000``, pre-MIE site ``0x401000f8`` and both first-vector sites.
At those stops, read MTIMECMP at ``0x20004000``, MTIME at ``0x2000bff8``,
and the CLIC3 and CLIC7 pending/control bytes at ``0x2080100c`` and
``0x2080101c``. The lowest-effort board sample would include the same
registers before the first compare write and at MIE and vector entry,
plus SP, ``mscratch`` and the relative PM/main entry order.

Source ``scripts/artinchip-d33x-rt.gdb`` and run ``d33x-rt-sample`` at
each stop. In a three-hart Demo132 NAND replay with the executable ROM,
the main entry breakpoint fired while the PM entry breakpoint was still
armed. PRCM contained ``0x40100000``. Before MIE the four CLIC bytes
(pending, enable, attribute, control) were ``01 01 c3 1f`` for source 3
and ``01 01 c1 1f`` for source 7. At the source 7 vector, ``mcause`` was
``0xb8000007`` and ``mintstatus`` changed from zero to ``0x1f000000``.
The pre-MIE SP had moved to ``mscratch``. Compare these points on a D33x
board before changing the modeled interrupt priority or reset state.

The SDK Linux remoteproc driver registers the RT core as already booted
and detached. Its start, stop and attach callbacks return without
touching PRCM. Detach sends the ``stop`` Mailbox word. Prior diagnostic
runs with an initialized interrupt stack carried ten consecutive
``rsh help`` requests and responses. In the reconnect experiment the
Mailbox delivered and acknowledged the ``stop`` word, and the RT firmware
then reached an assertion in ``ulog_formater`` from the Mailbox ISR. The
firmware logging code supplies a null buffer in ISR context when
``ULOG_USING_ISR_LOG`` is disabled. The first kick after reattachment
timed out. Stock unattended RPMsg and ``rsh`` recovery remain blocked by
the RT startup and detach paths. PRCM reset cycling is covered separately
by the diagnostic ROM test.

The ``test_linux_rpmsg_diagnostic_peer`` functional test boots the SDK
Linux image from ``QEMU_TEST_D33X_NAND`` with the explicit Demo132 DDR
training option. After Linux reaches its shell, it uses PRCM reset and
entry selection to run a separate polling E907 echo program at
``0x401e0000`` in the DT's reserved RT memory. The program consumes
the two 32-entry, 4 KiB-aligned split virtqueues at ``0x401f0000``
and ``0x401f2000``. It advertises ``rpmsg-console`` through RPMsg name
service, acknowledges mailbox kicks and returns payloads to the Linux
endpoint that sent them. The test checks 40 distinct round trips through
the SDK's ``/dev/rsh`` and kernel console, crossing the ring boundary.
It then detaches and attaches twice, checking device-node removal,
channel discovery and two more echoes on each attachment. This exercises
the Linux mailbox IRQ handler, remoteproc, virtio and console drivers
with a diagnostic RT peer. The SDK RT-Thread cold-start and ISR logging
issues above still apply to the original RT peer.

Reattachment can also fail with the diagnostic peer. In one run all 40
initial echoes arrived, although the SDK Linux log reported kick timeouts
(``-ETIME``), followed by queue exhaustion (``-ENOBUFS``). The polling
peer can process virtqueue descriptors while mailbox kicks fail. Linux
logged ``remote FW detach without ack`` and reported a successful detach
and attach, but the console endpoint did not reappear. The SDK detach
callback returns success even when it cannot submit the stop word. On a
discovery timeout the test records the remoteproc state, FIFO counts and
IRQ status from both mailbox ports. These reads leave queued words in
place for comparison with a hardware trace.

Use ``-trace 'artinchip_mbox_*' -D mailbox.log`` to capture FIFO transfers,
IRQ status reads and W1C writes. Port 0 is the AP aperture and port 1 is
the RT aperture. To investigate a missing AP transmit acknowledgement,
record the AP status read with bit 3 set, the next AP WCOMP, the RT RCOMP
and the AP W1C mask. The SDK v1.1 handler calls ``mbox_chan_txdone()``
before clearing the captured status. That callback can submit a queued
word immediately. In four traced runs of the diagnostic peer test, three
completed both reattachments. In the failed run the RT read kick 1, the
AP read status ``0x109`` and wrote kick 0, and the RT consumed kick 0
before the AP wrote W1C ``0x109``. This cleared the acknowledgement for
both kicks. Linux timed out, the trace contained no subsequent AP WCOMP
for ``stop``, and both FIFOs were empty at the failed channel discovery.
AP IRQ status was ``0x100``. Compare the same ordering on hardware using
an instruction or bus trace to establish whether silicon retains the
second bit-3 event. The completion replay option handles bit 11 and
leaves bit 3 unchanged.

For a hardware comparison of completion coalescing, have the RT core
queue five WCOMP writes before the AP services its IRQ. Record MB_FIFO_CSR,
MB_IRQ_STAS and the IRQ line on the AP before servicing the interrupt,
after three RMSG reads and one RCOMP read, and immediately after writing
one to the pending TX completion bit. Observe whether the fifth unread
word triggers another interrupt without a new write. Use software to
capture destructive FIFO reads once; debugger watches should only sample
status and counts. This distinguishes the two current completion modes.

The D33x `watchdog address table
<https://aicdoc.artinchip.com/topics/ic/base_addr/d33x/WDOG_base_addr-d33x.html>`__
places R_WDOG at ``0x09000000``. The protected PRCM register at offset
``0x20c`` selects a 32 kHz source and controls the module clock, APB
clock and reset. The RT CLIC source and watchdog expiry reset scope
remain unverified. The SDK Linux ``artinchip-wri-v20.c`` distinguishes RT
watchdog reset at WRI flag bit 6 from AP watchdog reset at bit 10. A board
trace should capture CLIC pending at the IRQ threshold and the WRI flags
and both domains' restart entries after expiry. The AP watchdog is the only
instance modeled.

.. _D33x NAND boot description: https://aicdoc.artinchip.com/topics/ic/brom/common/brom-common-spi-nand-boot-2-d33x.html
