ArtInChip peripheral coverage
=============================

The inventory below covers D12x, D12P, D13x, D21x and D33x.
The D21x and D33x reference inventories are
the Luban ``target/d211/common/module.csv`` and ``target/d33x/common/module.csv`` tables
and their DTSI files. The D12x, D13x and D12P references are the Luban-Lite
``bsp/artinchip/sys/<soc>/include/aic_*.h`` headers, clock and reset tables,
and board pinmux sources. SoC instances and signals are checked independently
of SDK board defaults and package pin availability.

The SDK snapshots used for the audit were Luban D21x ``42fe3bc9e26f``,
Luban D33x ``c7d8dde7c800`` and Luban-Lite ``90a740fe9c1b``.

D12x Demo68 NOR
---------------

The :doc:`artinchip-d12x` board chapter lists MMIO addresses, IRQ routes,
supported operations and open hardware comparisons. The Demo68
``d12x_demo68-nor_rt-thread_helloworld_defconfig`` provides the SDK baseline.

.. list-table:: D12x validation and outstanding comparisons
   :header-rows: 1

   * - Path
     - Exercised in QEMU
     - Outstanding comparison
   * - NOR cold boot
     - Replacement ROM to original PBP, SPL and RT-Thread, with primary,
       backup and rejected-image cases.
     - Physical BROM handoff, populated board flash and SFDP dump, secure boot.
   * - QSPI, XSPI and SDMC
     - NOR and SD storage through SDK drivers. QTest covers Zbit JEDEC
       ID and SFDP, indirect OPI PSRAM lanes, QSPI1 internal DMA and SDMC
       module clock gating.
     - XSPI power-on mode registers, dual-chip mode commands and odd-length
       parallel transfers on silicon.
   * - Clock, reset and GPIO
     - QTest covers selected CMU clock and reset paths, GPIO debounce,
       IRQ and module reset. Watchdog QTest checks separate gates, the
       CMU write lock and the interrupt and reset deadlines after migration.
     - AHBCFG register and reset values, alternate pad functions and power modes.
   * - Display and video
     - SDK scanout; QTest covers DE line interrupts and JPEG paths in a
       build with libjpeg.
     - Frame CRC, single-frame behavior and dithering.
   * - Codec and DMIC
     - QTest checks codec clocks, the playback counter, IRQ and mono/stereo
       DMA. A WAV test checks distinct stereo frames at 48 kHz and verifies
       repeat-last and zero output on underrun. A D-Bus probe verifies
       nonzero mono and stereo DMIC samples at 16 kHz through DMA.
     - SDK workload with known input to compare sample rate and channel order.
   * - SPI ENC
     - QTest checks SDK ciphertext against unaligned writes, reads and QSPI0
       XIP, plus protection interrupt, clock and reset behavior. The SDK v1.x
       HAL probe decrypts the fixture through QSPI0 PIO and XIP.
     - Encrypted boot media and physical protection and key provisioning.
   * - CIR
     - QTest drives PC6, samples PC7 and observes FIFO, carrier, packet
       completion, repeat, interrupt and reset behavior. The receive filter
       rejects glitches and preserves pending qualification across migration.
       SDK HAL configures NEC and RC5 timing and transmits test pulses.
     - SDK NEC and RC5 receive/decode with a real remote and board-level timing.
   * - UART, CAN and TSEN
     - SDK console, CAN loopback and TSEN reads.
     - Ninth-bit-aware RS485 transport and physical timing.

SDK and release validation, 9 December 2026
-------------------------------------------

The RV32 and RV64 builds used for this run enabled the ArtInChip VE JPEG
backend. The local run did not enable AVC. The platform selection passed
305 QTest cases across five SoC families. The Demo68 suite passed all ten
functional cases with the stock NOR image, the SDK cross toolchain and
mtools. The separate D12x and D126 WAV checks and the D12x D-Bus DMIC
probe passed. Physical DMIC input and the other board comparisons remain
listed in :doc:`artinchip-d12x`.

The firmware candidate was packaged from 11 existing SDK build outputs
with the three SDK revisions listed above. The candidate manifest SHA-256
is ``d4f09ccf7df8a61ec97007c5d69b2adc81408fa0feda119f6a1119ea4481dd23``.
Each archive was decoded and checked against the pinned raw image hash.
The local release selection covered D12P (1 case), D12x (6), D13x (2),
D21x (4) and D33x (5). The first D21x Linux run collided with a second
invocation using the same scratch directory. A rerun with a separate
build root passed both Linux cases. These results cover the emulator boot
paths and fixtures, including the replacement ROM and the DDR replay
paths where documented.

The hosted workflow reached the SDK release gate on both architectures
and failed because the release repository, tag and manifest digest were
unset. Distribution approval for the vendor PBP and other linked or
packed binary inputs is still open. The candidate is retained locally.
The release procedure is in :doc:`artinchip`.

.. _artinchip-governance-regression:

Data-path and governance regression, 2 December 2026
----------------------------------------------------

Compared with ``eaab21ce0d``, the four board QTest files went from 11,651
to 11,475 lines. Five D33x DDR cases moved into a dedicated executable.
Two new cases reject mismatched replay policy; a third check resumes the
existing training case after migration. All eight freestanding Boot ROM
profiles rebuilt byte-for-byte identically across the AICP layout change.

RV32 and RV64 built with the normal multimedia backends. Across both
targets the ArtInChip selection passed 16 QTest programs, 276 subtests.
This includes 35 D12P, 47 D13x, 72 D21x and 74 D33x board cases plus the
seven separate D33x DDR cases and shared-device programs. Device-specific
SDK comparisons and the outstanding real-board captures are recorded in
:doc:`artinchip-d33x` and :doc:`artinchip-d21x`.

The normal-build functional run passed 5/5 D12P and 16/16 D13x cases.
The D21x suite passed 21/21 with the extra two host/guest ROM table-row
checks. The first D33x full run passed 23/24. The diagnostic RT peer
echoed all 40 first-session messages, then failed to rediscover the
channel after detach and attach. Three independent repetitions completed
all 44 echoes. Four further trace-enabled runs produced three passes and
one failure. In the failing trace, two RCOMP acknowledgements reached
the same AP status bit before the SDK's final W1C. The AP never wrote the
STOP word. See :doc:`artinchip-d33x` for the silicon comparison.

The subsequent full D33x run using the binary with the new Mailbox
tracepoints passed 24/24, including both reconnects. D12P and D13x were
rerun with the same source revision. The last runs of the four suites
therefore passed 66/66 without skips. The earlier failed trace remains
relevant when investigating a successful detach with a missing channel.

Eight fresh D33x boots using the SDK kernel and diagnostic CAN device tree
passed ``/linuxrc`` and completed the SocketCAN test. The intermittent init
stall remains unexplained. The independent T-Head functional suites passed
30 cases, RISC-V CSR QTest passed two, GT911 on i.MX25 passed seven and
W25N01GV on SiFive U passed eleven.

The ASan/UBSan build with leak detection passed 239 cases in seven QTest
programs. Its missing AVC backend removes one registered case each from
D21x and D33x. Dedicated D13x libjpeg and virtual-clock comparisons and
the D21x NAND address traces are in the respective board chapters. Normal
QMP shutdown and an invalid-drive startup error on each of the four SoCs
produced no leak report in these runs.

Peripheral inventory
--------------------

**Missing** means no device mapping for the indicated IP or instance.
**Register** means register state is available without the complete data path.
**QTest** means that the described modeled path has device-level coverage.
**SDK** means a vendor driver exercised the indicated path in QEMU. The
machine chapters specify what the tests measured and where a diagnostic DTB
was used. Real-board comparison for these paths remains unverified.

.. list-table::
   :header-rows: 1
   :widths: 12 16 18 22 16 16

   * - Subsystem
     - D12x
     - D21x
     - D33x
     - D13x
     - D12P
   * - Serial
     - UART0–3. QTest UART0 DMA and RS485 registers. SDK UART1 console.
     - QTest UART0–7 DMA. SDK UART0 console and UART4 transfers.
     - QTest AP UART0–7 and RT UART0–1 DMA, clock and reset.
     - QTest UART0–7. SDK UART0 console.
     - QTest UART0–4 DMA and reset. SDK UART0 console.
   * - Flash and SD
     - QSPI0/1 and SDMC0/1. QSPI0 XIP, QSPI1 internal DMA. SDK NOR, Zbit
       SFDP probe and SDMC1 file I/O.
     - QSPI0–3 and SDMC0–2. SDK QSPI0 NAND and SDMC1 FS I/O. The
       executable D21x NAND ROM loads the stock SPL using ready DDR.
     - QSPI0–3, RT SPI and SDMC0–2. QTest flash FIFO DMA on both
       domains and QSPI0 NOR IDMA, including short and out-of-RAM
       transfers. Stock Demo NAND Linux reads and writes SDMC1. Stock
       Demo NOR cold boot and Falcon restart preserve the JFFS2 data.
       The dedicated Falcon NOR image mounts SquashFS and restarts
       directly from SPL with its saved arguments.
       Stock Demo MMC boots through SDMC0 to ext4, preserves a file after
       QMP reset, and takes the direct Falcon SPL-to-Linux path.
       A corrupt primary SPL header on NOR or eMMC selects the backup.
       NAND can recover a relocated AICP table in a later candidate block.
       QTest covers SDMC clock updates and long IDMA descriptor chains.
       RT SPI CPU interrupt routing is unverified.
     - SDK QSPI0 NAND/NOR. QTest QSPI0–3 FIFO DMA and SDMC0/1.
       SDMC2 wiring is unverified.
     - SDK QSPI0 NOR and SDMC1 file I/O. QTest QSPI0–5 FIFO DMA,
       interrupts and SDK reset groups.
   * - External RAM
     - XSPI OPI two-chip PSRAM. Original PBP cold boot, indirect lane I/O,
       mode-register migration and LUT-controlled XIP.
     - DDRC and PHY register state and configuration handshakes. Vendor
       PBP DDR initialization remains incomplete.
     - DDRC DFI handshake. Diagnostic DDR PHY training replay for stock
       128 MiB Demo132 and 256 MiB Demo NAND. Demo maps up to 2048 MiB
       external DDR, with QTest covering the mapping and functional
       tests covering the ROM load bounds.
     - SDK NAND and NOR PBP boot to MSH. Shared XSPI APS3208K model.
       QTest ID, mode-register transfers, mapped PSRAM, errors and reset.
     - SDK PBP2, XSPI and PSRAM on D126FxR NOR boot. QTest LUT
       and mapped data path.
   * - PWM and timers
     - Four ordinary PWM channels with selected GPIO pad routes and a
       watchdog. QTest PWM pinmux, watchdog gates, migration and WRI reset
       reason.
     - Partial support. Six EPWM v1.0, three CAP and two QEP channels,
       ordinary PWM and six EPWM fault inputs. EPWM can trigger PSADC.
     - Partial support. Six EPWM, three CAP, ten QEP, AP XPWM0–7,
       RT PWM0–3 and GPT0–3. XPWM has FIFO DMA and GPT has pinmuxed
       trigger and compare signals. All ten QEP channels can select EPWM
       A/B outputs as encoder and index inputs. QEP pad routing covers
       channel 0.
     - Partial support. Twelve EPWM v1.1, six CAP and ten QEP channels,
       ordinary PWM and six EPWM fault inputs. GPIO exposes EPWM and
       ordinary PWM outputs, and EPWM can trigger PSADC.
     - Partial support. Three EPWM v1.2, two CAP, two QEP and eight
       XPWM v1.1 channels. XPWM has FIFO DMA. EPWM and QEP pad routing
       requires confirmation.
   * - ADC and sensors
     - ADCIM, GPAI, RTP v1.0 and THS v2.0. SDK temperature reads. QTest THS
       conversion, overtemperature reset and WRI boot reason.
     - ADCIM, TSEN, PSADC and GPAI. SDK PSADC and GPAI samples. GPAI
       uses a diagnostic DTB. QTest GPAI conversion and IRQ. RTP v1.0
       sampling, FIFO, IRQ and migration.
     - ADCIM, GPAI FIFO DMA and THS thresholds. SDK GPAI and THS reads.
       RTP v2.0 sampling, FIFO, IRQ, DMA and migration. Additional
       hardware triggers are missing.
     - ADCIM, GPAI, PSADC and TSEN. SDK ADC reads. RTP v1.0 sampling,
       FIFO, IRQ and migration.
     - ADCIM, GPAI and TSEN. RTP v2.1 sampling, FIFO, IRQ, DMA and
       migration. Additional hardware triggers are missing.
   * - Audio
     - Shared codec with D12x playback FIFO IRQ and bidirectional DMA port
       14. QTest mono/stereo DMA, WAV playback and D-Bus PCM input.
     - I2S0/1 partial. Codec data path and DMA.
     - SDK codec playback. QTest ADC and DMIC DMA and I2S0–2 PCM
       loopback over DMA. SAI missing.
     - SDK codec playback and DMIC capture. QTest I2S0 PCM DMA loopback,
       clock gating, CLIC and reset. I2S1 clock, reset and pin routing
       remain unverified.
     - QTest I2S0 PCM DMA loopback, clock gating, CLIC and reset.
       On-chip codec playback over DMA, verified against a host WAV
       capture. Board JY6311 and SDK playback remain unverified.
   * - Display and input
     - DE, GE and parallel RGB with GT911 on Demo68. SDK scanout on the
       480×272 panel. QTest line IRQ, color correction and gamma.
     - QTest DE/LVDS, GE and DVP. SDK LVDS framebuffer. LCD RGB/DBI
       and MIPI DSI/CSI missing.
     - SDK ARTVG, DE Port 0, DSI0/D-PHY0 and EK79007AD. Demo LCD0
       24-bit RGB QTest scanout and visible SDK touch calibration.
       Demo LVGL renders and responds to touch with an SDK ARTVG module
       and experimental clipping. The stock NAND build omits the driver.
       Stock Demo MMC draws LVGL pixels with its built-in ARTVG driver
       and experimental clipping. Its kernel omits the GT9XX driver.
       ARTVG CSC3 reads three-plane YUV420P, 422P and 444P. SDK libartvg
       and DRM verify YUV420P scanout with a diagnostic kernel.
       QTest covers DVP v2.1 NV12, strided RGB24 and mid-frame migration. Port 1,
       DSI1/D-PHY1, LCD1, DBI, LVDS TX/RX, CSI, DSI RX, DIT and TVE
       are missing.
     - QTest DE/LVDS, parallel RGB, GE and DVP v1.1 pixel DMA. RGB
       timing generation, DBI and MIPI DSI/CSI missing.
     - DE/GE and MIPI DSI. QTest covers DVP v2.2 NV12 capture DMA and
       mid-frame migration. The D12P SDK HAL captures two consecutive NV16
       frames into separate buffers. LCD RGB/DBI is missing.
   * - Video engine
     - VE JPEG with the v3.0 register layout and version register ``0x400``.
       QTest PNG byte counter. SDK framebuffer with JPEG support enabled.
     - Partial VE JPEG and AVC. General H.264 coverage is incomplete.
     - VE v5.1 SDK PNG, JPEG and selected AVC streams through MPP, with
       QTests for the strided PNG output limit, truncated input, invalid
       Deflate blocks and scanline filters, and I_PCM multislice and
       an SDK DMA-BUF-to-DRM test.
     - QTest VE JPEG. General AVC coverage is incomplete.
     - VE v3.0 model. General AVC coverage is incomplete.
   * - Communication
     - Two classic CAN controllers and CIR. SDK CAN loopback. QTest CIR
       RX/TX and pulse timing through pinmux.
     - GMAC0/1, two classic CAN controllers, USB host and UDC. SDK GMAC0
       networking. CIR and PBUS missing.
     - Three GMACs, four M_CAN instances, USB host and UDC. QTest CAN FD.
       QTest covers DMU PIO, both RX FIFOs, TX and TX-event DMA on all
       four controllers. SDK Linux SocketCAN sends and receives Classical
       CAN and CAN FD through AP1 DMA. The SDK TX-event stride disagrees
       with the non-timestamped event size. DMU interrupt and CLIC routes
       remain open.
       PBUS and RT CIR are missing.
     - GMAC0, two classic CAN controllers, USB host and UDC. GMAC1, CIR
       and PBUS missing.
     - USB host and UDC. CAN FD v1.0 TX/RX, filtering and CLIC covered
       by QTest. The SDK HAL checks internal and external loopback.
       RT-Thread exchanges mixed traffic with SocketCAN and receives
       its own externally transmitted FD frame in LBME/SACK mode.
       DMA and CIR remain open.
   * - System and security
     - DMA v1.2, DCE, SPI ENC, SID, CMU, SYSCFG v1.2, MTOP and AXICFG v1.1.
       QTest checksum, encrypted QSPI data path and bus accounting.
       AHBCFG is missing.
     - DMA and CE data paths, SID, CMU. MTOP and SPI ENC missing.
     - DMA0/1 and RT DMA, AXICFG register state, MTOP DMA accounting,
       CE and SID. RT AXICFG, RT WDT and SPI ENC missing.
     - DMA, SID and CMU. QTest CE AES. MTOP, AXICFG, AHBCFG and SPI ENC
       missing.
     - DMA, SID and CMU. AXICFG register state. DCE, MTOP, AHBCFG
       and SPI ENC missing.
   * - Processor domains
     - E907F, 96-source CLIC and 4 MHz CORET.
     - C906, PLIC and CLINT.
     - Dual C907 and experimental E907. SDK Linux and a diagnostic E907
       peer exchange 44 RPMsg echoes across three attachments. Original
       E907 interrupt-stack initialization and stock RPMsg recovery remain open.
     - E907FD, CLIC and CORET.
     - E907F, CLIC and CORET.

Shared implementations and SoC wiring
-------------------------------------

The five SoCs reuse the ArtInChip QSPI, DMA, GPIO, codec, GE and VE models.
QSPI instances select bit mode, XIP, dedicated DMA or SPI ENC through
properties and links. The D12x DMA uses the v1.2 register layout, while
D12P and D33x use v3 descriptor formats. Review descriptor and handshake
semantics before sharing DMA wiring. GE has optional RGB bilinear
filtering. VE register layout and the guest-visible version register are
separate choices that both need review when reusing a VE configuration.

D12x, D12P and D13x share the XSPI implementation. D12x supplies an
interleaved PSRAM window and models two independent single-channel mode
register banks. Its QTest also verifies the four-byte ID required by the
vendor PBP. The other SoCs provide their own window geometry, chip ID,
clock and reset wiring. The SDK selects XSPI v1.1 on D12x and D12P and v1.0
on D13x.

The SDK selects audio v1.1 on D13x, v1.2 on D12x and v1.3 on D12P.
The D13x and D12P machines currently select the shared QEMU codec's
``v11`` property, which selects a register subset and exposes version
``0x101``. Keep that guest-visible D12P behavior until the SDK v1.3
register differences can be verified. D12x enables the playback FIFO IRQ
separately and connects CLIC 54.

The D12x and D12P SoC files repeat child creation, clock links and GPIO
links around QOM and qdev helpers. The address and IRQ descriptors differ.
D12P also carries DMA and reset metadata and device-specific setup. The
board files own the flash selection, display panel, touch wiring and boot
defaults. Keep existing QOM child names, MMIO windows, IRQ routes, machine
names, boot defaults and migration fields when refactoring this wiring.
Use the five board QTests and pinned cold boots as the regression baseline.

Instance differences to resolve
-------------------------------

The D12P SDK assigns QSPI2/4 resets to the QSPI0 CMU register and QSPI3/5
resets to QSPI1. Its clock driver uses distinct CMU offsets for each
instance. QEMU models these two reset groups from the SDK table. Real
hardware reset wiring requires confirmation. For D33x GPT,
the SDK declares GPT0 (PLIC 56) as clockevent and GPT1 as clocksource.
The stock Demo132 kernel uses the RISC-V timer and has the SDK GPT
driver disabled. For D13x, the SDK SoC header lists GMAC1 at
``0x10290000`` (CLIC 40) and SDMC2 at ``0x10460000`` (CLIC 48).
Its clock IDs only describe GMAC0 and SDMC0/1. The missing clock and
reset assignments and board pin routes prevent validation of those
extra instances.

The D21x ordinary PWM at ``0x19240000`` uses PLIC source 90 and CMU
offset ``0x0990``. Its channel windows begin at offset ``0x300`` and use
different clock, compare and action registers from PWMCS. The Demo128
Linux DTS leaves this controller disabled. Driver validation requires an
enabled device tree or an SDK image with the ordinary PWM test.

The D33x GPT pin mux uses the function values from ``d33x-pinctrl-ic.dtsi``
and ``pinctrl-aic-v21-ic.c``. The PWMCS and CAP register guides document
period, compare and overflow events. The D13x CAP input selector covers
both outputs of all twelve EPWM channels. The D33x fault register guide
documents immediate output overrides and delayed output modes. The model
implements immediate protection. Delayed protection, electrical high-Z,
external sync routing and QEP input filter and watchdog remain open.
D12P lists EPWM DMA requests 24–26 and CAP requests 27–28. D33x lists
EPWM requests 64–69 and CAP requests 120, 122 and 123. These paths still
require FIFO and handshake modeling.

The `D33x QEP watchdog diagram
<https://aicdoc.artinchip.com/topics/ic/pwmcs/1610/pwmcs-qep-watchdog-timer-d33x.html>`_
shows SYS_CLK divided by 64 and a counter reset on QEP_CLK. Its text
describes timeout when the count exceeds the period, while the
`QEP register reference
<https://aicdoc.artinchip.com/topics/ic/pwmcs/1610/pwmcs-qep-register-d33x.html>`_
describes timeout on reaching the period. To distinguish these cases,
program a period of two, observe the second and third ticks with no
encoder input, clear the interrupt and record the next count and flag.
Then apply one encoder edge to observe restart. The interrupt clear
description does not establish whether a persistent timeout reasserts.

The D21x and D13x Luban-Lite Kconfig files select RTP v1.0 and the
D33x DTSI selects v2.0 (PLIC 149, DMA0 request 79). D12P selects v2.1,
with MMIO at ``0x18403000`` (CLIC 93, DMA request 49) instead of
``0x19252000``. Reuse across these versions requires checking the FIFO,
pressure-detection and sample-period register differences. DVP reuse has
a separate version boundary. D21x and D13x use v1.0 and v1.1, and D12P
selects v2.2 with a different capture register layout.

The D13x SDK lists SDFM0–3 on PA4–7 and PA12–15, with a PWMCS/SDFM
divider at CMU offset ``0x0240`` and an SDFM gate at ``0x087c``.
It lists QOUT0/1 A, B and Z signals on PD4–9. The PWMCS manual gives
QOUT clock gates at global offset ``0x2c`` and IRQ status at ``0x90``.
The channel register layout, SDFM sampling and DMA behavior, and QFN88
board routing still require evidence before implementing these paths.
The D12P audio HAL uses DMA request 35 for both playback and DMIC capture,
with separate FIFO addresses. JY6311 control is on I2C1 with the external
amplifier enabled through PE17. The D126 helloworld defconfig selects
the external JY6311 path, but disables I2S0 and the audio subsystem.

The Demo132 kernel configuration enables the DVP v2.1 driver and disables
ArtInChip MIPI DSI and LVDS transmit drivers. Its board DTS disables both
DVP and DSI1. The common DTSI links DSI1 to D-PHY1 but describes
D-PHY1 as an RX PHY. The PHY mode and display routing require separate
validation when enabling a second output.

D12P CAN FD uses a byte-addressed command and interrupt block at offsets
``0xa0``–``0xbf`` and separate transmit and receive windows. Its register
interface differs from the D33x Bosch M_CAN and its Message RAM. The
Luban-Lite D12P headers assign CAN FD CLIC source 106 and DMA request 30.
The SDK programs word bursts of up to 18 beats from the first RX or TX
word. Its DMAC register at offset ``0xd4`` enables both directions and
includes the eight header bytes in both thresholds. The SDK configures
RX for a fixed 16-byte payload. To establish how request 30 advances and
deasserts, capture 8-, 16- and 64-byte frames in both directions on a
D12P board. Use a distinct pattern per word and record the descriptor,
remaining byte count, frame window, DMAC, RCTRL and RTIF before transfer,
at DMA completion and after RREL or TPE. Compare a second frame while
delaying RREL to distinguish DMA completion from receive-buffer release.

The capture tests use a synthetic UYVY source and verify exact NV12
bytes in guest memory, frame buffer changes, error IRQ and reset.
The D12P v2.2 SDK HAL programs separate luma and chroma addresses.
The NV16 functional test checks both planes, stride padding and the
capture interrupt status. The D12P and D33x migration fixtures transfer
part of a frame, resume feeding bytes on the destination and compare the
completed frame in guest RAM. Physical sensor timing and continuity of an
external camera stream across host migration remain unverified.

The standalone RTP and D126 codec QTests use the same build directory
as the Meson QTests. From the QEMU source directory run::

    python3 tests/qtest/artinchip_rtp.py /path/to/build --migration
    python3 tests/qtest/artinchip_codec.py /path/to/build

The D126 codec test checks 64 stereo PCM frames on the WAV backend,
in addition to clock gating, reset and DMA completion and error IRQs.

Validation snapshot
-------------------

The software data-path regression used both RISC-V system builds. The
board QTest binaries passed 35 D12P, 47 D13x, 72 D21x and 79 D33x cases.
The functional suites passed 5, 16, 19 and 24 cases respectively, including
the SDK and diagnostic paths distinguished in the machine chapters. The
standalone ARM GT911 fixture passed seven cases and the SiFive U NAND
fixture passed eleven. CPU functional coverage included 27 C9xx cases,
one C907FD case and two E907FD cases.

With ASan and UBSan enabled and leak detection disabled, the QEP, capture,
CAN and stand-alone NAND fixtures passed on their applicable targets.
The D33x board fixture passed 78 cases in this build, which omitted the
optional AVC backend. D12P SDK CAN FD and NV16 capture and the D33x
diagnostic hart mailbox passed under instrumentation. D13x NOR reset and
D21x guest ROM entry into the stock RT-Thread PBP also passed. Two instrumented
firmware runs exceeded a separate 300-second deadline. D13x Demo88 NOR
reached Luban-Lite and reported MJPEG decoder errors before the expected
shell prompt (this build also lacks the JPEG backend). D21x RT-Thread
reached NFTL remapping; a second run with a 480-second deadline reached
the same message without the shell prompt. Both shell tests passed in
the ordinary build.

* **PASS** PWMCS QTests on RV32 and RV64 cover timed PWM edges, dead
  time, FAULT, EPWM11-to-CAP, EPWM-to-PSADC DMA samples, CAP wrap and
  timer IRQs, QEP position and speed latches, XPWM FIFO DMA and D33x GPT
  pad trigger and compare. The migration cases cover pending dead time,
  capture, ordinary PWM, QEP and XPWM FIFO state. Run with
  ``meson test -C /path/to/build 'qtest-riscv*/artinchip-*'``.
  The earlier standard build passed 267 cases. Its ASan/UBSan build
  passed 265 cases, with leak detection disabled. Its configuration
  omits the D213 and D33x AVC tests.
* **PASS** On D12P, an SDK RT-Thread build enabling EPWM0, CAP0 and the
  capture sample exercised ``pwm`` and ``test_cap 0 3``. Select the
  internal EPWM0A input by writing 1 to ``0x11041034``. Two consecutive
  captures returned 1499 and 1500 samples with instruction counting.
  The SDK sample caches the driver's user-data pointer before the first
  read populates it. The second run reported the measured frequency and
  duty. Both the idle external input and the disabled generator yielded
  zero samples. Physical waveform comparison remains open.

* **PASS** RV32 and RV64 system builds and the four board QTest suites.
  With JPEG and AVC enabled, D126, D133CBV, D213 and D33x ran 35, 47,
  72 and 79 cases respectively.
  The tests include functional data transfers, CMU reset and interrupt
  paths. The D33x peripheral migration test covers in-flight GPT and
  other existing device state. The capture, CAN and I2S migration
  suites ran 13 more cases. The standalone RTP and codec tests passed.
* **PASS** The four board functional suites ran 62 cases, including stock
  D126 NOR, D133CBV NOR and NAND with repeat PBP boot, D213 stock Linux
  and RT-Thread NAND, and stock D33x Demo132 NAND, Demo NAND, Demo NOR,
  Falcon NOR and MMC with experimental DDR training. The Demo NAND
  case verifies visible touch calibration,
  Linux shell, stock LVGL process startup and UBIFS persistence across a QMP
  reset. It also verifies stock Linux reads and writes over SDMC1 and reads
  the written pattern back after reset. Visible stock LVGL output remains
  pending. With the experimental NOR ROM selection, the stock Demo NOR
  case verifies a Linux shell and JFFS2 readback after a QMP reset.
  The independent C9xx, C907FD and E907FD suites ran 30 cases.
* **PASS** In an earlier build, ASan and UBSan ran 231 board QTest cases
  and 13 additional capture, CAN and I2S migration cases. The standalone RTP and codec
  tests also passed with leak detection disabled.
  **SKIP** The two AVC cases requiring libavcodec and libavutil were
  excluded from that build and exercised by the ordinary build.
  **TIMEOUT** In the previous run, instrumented firmware tests on all four
  boards exceeded their time limits. These tests were not rerun in this
  validation snapshot.
* **PASS** D126 and D133CBV I2S0 migration QTests restored two pending
  PCM words and a frame timer. Both words reached the target receive FIFO
  in order. D133CBV also retained its audio divider.
* **SKIP** Physical-board comparisons, stock firmware data transfers on
  the new QSPI buses, I2S nodes and DVP, and D126 XPWM pad waveforms.
* **FAIL** Demo NAND stock LVGL reports that ``/dev/artvg`` is missing.
  **PASS** In a separate diagnostic, the SDK module loaded from a guest
  temporary filesystem and the explicit ARTVG clipping option let LVGL
  render. With DE line events enabled by the SDK driver, the standard MPP
  IPC server presented the Meter page at 1024×600. A GT911 swipe changed
  the selected page, verified from the resulting scanout pixels.

Shared touchscreen and flash validation
---------------------------------------

The GT911 and W25N01GV devices live on the shared branch. The ARM i.MX25
touchscreen fixture exercises five contacts and all four IRQ modes. The
SiFive U fixture exercises NAND commands, storage and migration. The
ArtInChip fixtures additionally exercise each board's controller and pin
connections. D213 verifies a repeated START and both I2C addresses after
driving the physical board GPIO registers.

With stock Luban-Lite on D13x NOR and D21x NAND, a five-position drag
at Y=479 produced X=840, 780, 720, 660 and 600 in the guest's I2C reads,
followed by a zero-contact report. A tap opened the instrument dashboard
on each board. Both guests acknowledged all eight reports, including
the tap and its release. D33x Demo Linux also exercises GT911 calibration
and an LVGL swipe through the vendor GT9xx driver.

In a separate D33x test, the unmodified Linux v6.6 Goodix module was
built against the SDK 6.6.28 kernel and loaded with a test device tree
using the mainline binding. The driver probed ID 911 at 1-005d. The IRQ
handler delivered X=500, Y=150, contact size one, BTN_TOUCH and a sync
to evdev, followed by tracking ID -1, button release and another sync.
This run used the stock root filesystem and the chip's configuration.

With D33x Demo NAND, SDK U-Boot identified Winbond ID ef aa 21, erased
two blocks and wrote 44 pages. SDK Linux 6.6.28 identified the 128 MiB
part with 2048+64-byte pages, attached UBI and mounted UBIFS. A file
written to the root filesystem survived sync, system reset and UBIFS
recovery in the same snapshot overlay. D21x SDK U-Boot 2021.10 erased
two blocks and wrote 28 pages before booting the Luban Linux 5.10 shell.
The independent NAND tests separately verify persistent image reopening.

From a build directory configured for both RISC-V system targets, run::

  ninja qemu-system-riscv32 qemu-system-riscv64
  ./run meson test --print-errorlogs \
      qtest-riscv32/artinchip-d12p-test qtest-riscv32/artinchip-d13x-test \
      qtest-riscv32/artinchip-i2s-migration-test \
      qtest-riscv32/artinchip-can-test qtest-riscv32/artinchip-capture-test \
      qtest-riscv64/artinchip-d21x-test qtest-riscv64/artinchip-d33x-test \
       qtest-riscv64/artinchip-d33x-ddr-test \
      qtest-riscv64/artinchip-can-test qtest-riscv64/artinchip-capture-test \
      func-riscv32-artinchip_d12p func-riscv32-artinchip_d13x \
      func-riscv64-artinchip_d21x func-riscv64-artinchip_d33x \
      func-riscv32-thead_e907fd func-riscv64-thead_c907fd \
      func-riscv64-thead_c9xx

Set the stock firmware and toolchain environment variables documented by
the machine chapters and ``tests/functional`` before running the functional
suites. The raw NAND and NOR images remain outside the QEMU checkout.
See :ref:`artinchip-c9xx-cpu` for the CPU-only results and hardware
questions.
