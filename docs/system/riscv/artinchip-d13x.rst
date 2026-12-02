ArtInChip D133CBV-QFN88-V1-0 and D13x Demo88 NAND
=================================================

The experimental ``artinchip-d13x-demo88-nand`` and ``artinchip-d13x-d133cbv-nor``
machines run on the RV32 system target. Both supply 8 MiB of PSRAM at
``0x40000000`` to the same D13x SoC.
The SoC contains one ``thead-e907fd`` hart, the SRAM and reset ROM
windows, the machine-mode CLIC, the 4 MHz core timer, and eight UARTs.

The NOR machine corresponds to the `D133CBV-QFN88-V1-0
<https://aicdoc.artinchip.com/topics/product/d133cbv-v1-0.html>`_ and uses
the Luban-Lite ``d13x_demo88-nor_rt-thread_helloworld_defconfig``.

Build and test
--------------

Build both ArtInChip machines from the same source tree::

  ../configure --target-list=riscv32-softmmu,riscv64-softmmu
  ninja
  ./run ./pyvenv/bin/meson test --no-rebuild --num-processes 1 \
    func-riscv32-thead_e907fd func-riscv32-artinchip_d13x \
    qtest-riscv32/artinchip-d13x-test \
    func-riscv64-artinchip_d21x qtest-riscv64/artinchip-d21x-test

The E907FD test exercises double-precision arithmetic, ``sync.i``,
machine-mode ``ecall`` and the 13 packed DSP operations observed in the
SDK ELFs. The Demo88 test delivers an edge-triggered
software interrupt through ``mtvt`` and preempts it with a higher-level
timer interrupt through ``mtvec``. It checks the ``ipush`` frame layout,
the ``ipop`` restoration of registers and interrupt levels, the outermost
``sp``/``mscratch`` exchange and the clearing of the edge pending bit.
The NAND boot test builds a small AICP image with its own SPL payload.
It checks the ROM's boot-source argument and private-data pointer, then
repeats the handoff and nested-interrupt checks after a QMP system reset.
It also covers an OOB-marked bad first block, a relocated page table and
rejection of a mismatched final page checksum.
The device tests cover the last word of SRAM, GTC clock gating and reset,
SYSCFG trim fields, and delivery of a QSPI NAND transfer interrupt to CLIC.
They also check USB0 clock and reset, OHCI interrupt routing to CLIC, and
the POR flag, W1C and watchdog reset flag retention in WRI.
The graphics test fills PSRAM with the GE, scans it out through the DE and
LVDS, and checks both GE completion and DE VBlank at CLIC.
The DVP v1.1 at ``0x18830000`` uses CMU offset ``0x890`` and CLIC source
57. QTest injects a BT.656 pixel stream and compares the NV12 planes
written to PSRAM. It also checks line and frame completion, interrupt
acknowledgement, rejection of an MMIO destination, and module reset.
The model shares the D21x digital capture path and exposes the D13x
version value. Camera pad routing, QoS arbitration and stock SDK
capture remain unverified. The optional host video input preserves a
partially received frame across migration.
The SDMC test checks both controllers' reset and missing-card response
timeout interrupt paths.
The VE tests check the v3.0 JPEG register window, IRQ enable polarity,
error status and W1C at CLIC source 61. With libjpeg enabled, they compare
the decoded RGBA pixels and preserved stride padding in PSRAM. The touch
test reads the GT911 product ID over I2C2 and raises CLIC source 68 with
a QMP input event on PA.11.
The NOR tests check the SPI NOR boot parameter and private-data pointer,
SPL checksum rejection and the handoff after QMP reset. The GPAI test
checks clock gating, FIFO readout, the interrupt at CLIC source 92
and reset.

Luban-Lite firmware
-------------------

The reference SDK is ``boa-z/luban-lite`` at commit
``90a740fe9c1b663ea52ec3f7e1af35acde200aea``. Use the
``d13x_demo88-nand_rt-thread_helloworld_defconfig`` or
``d13x_demo88-nand_baremetal_bootloader_defconfig``. Apply the defconfig
with ``scons --apply-def=<config>`` and build with ``scons``, or use the
corresponding existing ``images/d13x.elf``.

Load an ELF using the generic loader::

  ./qemu-system-riscv32 -M artinchip-d13x-demo88-nand -display none \
    -serial stdio -monitor none -device loader,file=d13x.elf,cpu-num=0

The official RT-Thread ELF prints its startup banner, completes the
first context switch and initializes the audio codec, the 1024 by 600
LVDS framebuffer and the GE command queue. Use NAND boot for filesystem
and persistence tests.

To attach an existing W25N01GV image to the native QSPI0 bus, add::

  -drive if=none,format=raw,id=nand,file=nand.raw \
  -device w25n01gv,bus=qspi0,drive=nand

The backend expects 65,536 physical pages of 2,048 data bytes and 64
spare bytes each. The board accepts this geometry as a test device.
The flash model persists program and erase operations to a writable
backend.

Preparing a physical NAND image
-------------------------------

The packaged SDK ``.img`` is an AIC.FW upgrade container. The importer
is provided by the `artinchip-flash Demo88 branch
<https://github.com/boa-z/artinchip-flash/tree/feat/demo88-image-import>`__.
The importer wrapper locates a sibling ``artinchip-flash`` checkout or uses
``ARTINCHIP_FLASH_DIR``. Import the complete Demo88 2 KiB/128 KiB image
from the QEMU source directory::

  sdk=/path/to/luban-lite
  images=$sdk/output/d13x_demo88-nand_rt-thread_helloworld/images
  python3 scripts/artinchip-d13x-nand.py "$sdk" \
    "$images/d13x_demo88-nand_page_2k_block_128k_v1.0.0.img" demo88-oob.raw

The importer checks the target partition layout and payload CRCs and
uses the SDK packer to build the burner layout. It appends 64 erased
OOB bytes per page and creates a new output file. The command takes the
SDK checkout for its packer and board configuration and the ``.img``
for all firmware content.

To generate a burner image directly from the SDK build artifacts, stage
them and run the packer with ``--burner``::

  sdk=/path/to/luban-lite
  stage=$(mktemp -d)
  images=$sdk/output/d13x_demo88-nand_rt-thread_helloworld/images
  cp -a "$images/." "$stage/"
  python3 "$sdk/tools/scripts/mk_image.py" --burner \
    --config "$stage/image_cfg.json" --datadir "$stage"

Append 64 erased spare bytes to each page of the resulting burner image::

  burner=$stage/burner/d13x_demo88-nand_page_2k_block_128k_v1.0.0.bin
  python3 - "$burner" demo88-oob.raw <<'PY'
  import sys

  with open(sys.argv[1], 'rb') as burner, open(sys.argv[2], 'xb') as nand:
      for _ in range(65536):
          page = burner.read(2048)
          if len(page) != 2048:
              raise ValueError('truncated NAND image')
          nand.write(page + b'\xff' * 64)
      if burner.read(1):
          raise ValueError('unexpected trailing data in burner image')
  PY

SPI NAND cold boot
------------------

Use the packaged replacement ROM with a physical NAND image populated
from the SDK burner layout::

  ./qemu-system-riscv32 -M artinchip-d13x-demo88-nand,boot-nand=on -display none \
    -serial stdio -monitor none \
    -drive if=none,format=raw,id=nand,file=demo88-oob.raw \
    -device w25n01gv,bus=qspi0,drive=nand

For ROM development, rebuild it with the SDK toolchain from the QEMU
source directory::

  make -C roms/artinchip BUILD_DIR=/tmp \
      /tmp/artinchip-d13x-nand-rom.bin /tmp/artinchip-d13x-nor-rom.bin

For a custom NAND ROM, omit ``boot-nand=on`` and add
``-bios /tmp/artinchip-d13x-nand-rom.bin``. Omitting both ROM options leaves
the machine available for direct boot with the generic loader.

The ROM checks the first two OOB bytes of each SPL candidate block in
the order used by the SDK NAND writer in ``nand_fwc_spl.c``. It reads the
AICP page table from the first good block and follows its physical page
addresses through QSPI0. It checks page and image checksums, loads the
SDK SPL to PSRAM and passes the SPI NAND boot source and private data.
A corrupt table in the selected block terminates boot. This path expects
unsigned and unencrypted boot images and the W25N01GV geometry. The default
boot path provides PSRAM at reset. The official SPL prints ``tinySPL (full)``
and reports a power-on reset. It initializes EHCI and OHCI, reads the default
FIT image from NAND, verifies its FDT CRC32 and starts the stock RT-Thread firmware.
The firmware reaches the ``aic />`` prompt without any guest driver
changes. The first cold boot may spend time converting the raw ``data``
partition to NFTL format.

The test image uses the SDK burner layout with 64 erased spare bytes
inserted after each 2 KiB page. Raw burner conversion does not generate
NFTL metadata for partitions the device upgrader writes through NFTL.
The guest detects this and converts the FAT image on first boot.
The importer preserves the FIT bytes in the complete production image.
When regenerating a burner from build outputs, the reference SDK rebuilds
the FIT with a fresh timestamp. Apart from that timestamp, the two NAND
backends were byte-identical. With the imported image, a file written to
``/data`` was recovered after starting a new QEMU process with the same
NAND backend.

While the guest polls an active DMA transfer, the QSPI controller refreshes its
DMA request lines. An asserted request wakes the event loop if the DMA
virtual timer is overdue, preventing the full RX FIFO from stalling
while the guest waits for transfer completion. Instruction counting is
optional. To retain writes across QEMU processes, use a writable image
without ``snapshot=on``.

Four cold boots with independent copies of the original burner image
completed the first FAT remap and listed ``/data/readme.txt`` without
instruction counting or a QSPI timeout. The first-boot remaps took about
one minute on the test host. Before refreshing the DMA requests, three
of four comparable boots stalled with a full receive FIFO and an
overdue DMA timer.

At the prompt, ``version`` prints Luban-Lite 1.3.3, ``ls /rodata`` lists
``lvgl_data`` and ``ls /data`` lists the packaged JPEGs and ``readme.txt``.
Write a marker and unmount the data volume::

  echo demo88-stock-nand-persistence /data/qemu-check.txt
  umount /data

Quit QEMU and cold-start it with the same NAND file. The stock firmware
mounts the existing volume without a second remap, and
``cat /data/qemu-check.txt`` prints the marker. This procedure was tested
with the SDK's unmodified Demo88 NAND RT-Thread image.

SPI NOR cold boot
-----------------

Build the Luban-Lite ``d13x_demo88-nor_baremetal_bootloader_defconfig``
and ``d13x_demo88-nor_rt-thread_helloworld_defconfig`` in that order.
Use the SDK burner image or import the complete AIC.FW container::

  sdk=/path/to/luban-lite
  flash=/path/to/artinchip-flash
  images=$sdk/output/d13x_demo88-nor_rt-thread_helloworld/images
  python3 "$flash/tools/artinchip-demo88-image.py" --media nor "$sdk" \
    "$images/d13x_demo88-nor_v1.0.0.img" demo88-nor.raw

Attach the resulting 16 MiB image to QSPI0 CS0::

  ./qemu-system-riscv32 -M artinchip-d13x-d133cbv-nor,boot-nor=on -display none \
    -serial stdio -monitor none -audio driver=none \
    -drive if=none,format=raw,id=nor,file=demo88-nor.raw \
    -device w25q128,bus=qspi0,drive=nor

The functional ROM reads the PBP header directly from flash offset zero
over QSPI0. It follows the loader offset within the first 512 KiB, checks
both unsigned AIC image checksums, and copies the SPL to PSRAM. The SDK
image loads SPL at ``0x406c0000`` and enters it at ``0x406c0100`` with
the SPI0 NOR boot parameter ``0x44`` and the private-data pointer. SPL
reads the FIT at flash offset ``0xc0000`` and enters RT-Thread at
``0x40000000``. The test image mounts FAT at ``/rodata`` and LittleFS at
``/data``. The W25Q128 model supports the SDK's JEDEC-ID fallback and 4 KiB
erase operations.

The unmodified image remounts LittleFS after QMP reset and preserves a
file across separate QEMU processes. The SDK reports 0 MiB from the
default SID fuse values. The board provides 8 MiB at the D13x PSRAM base.

The optional stock-firmware functional test accepts the imported NOR image
via an absolute path. It checks the SPL and FIT handoff, reads
``/data/readme.txt`` from the RT-Thread shell and runs the SDK's DMA memory
copy and nonzero pattern fill tests. It then verifies boot and file reads
after both a QMP reset and the shell's watchdog-backed ``reboot`` command.
QEMU opens the image with a temporary snapshot::

  QEMU_TEST_D133CBV_NOR=/path/to/demo88-nor.raw \
    meson test -C build --print-errorlogs func-riscv32-artinchip_d13x

Original PBP cold boot
----------------------

Add ``run-pbp=on`` to either flash boot command to exercise the PBP in the
SDK image. For example, use these machine options with the corresponding
flash backend shown above::

  -M artinchip-d13x-d133cbv-nor,boot-nor=on,run-pbp=on
  -M artinchip-d13x-demo88-nand,boot-nand=on,run-pbp=on

The replacement ROM verifies the outer AIC image, its embedded PBP and
the Private Data records. It stages the AIC image in SRAM and calls the
original PBP at ``0x30044000`` with the boot-source word and a pointer to
Private Data. The PBP uses the XSPI controller to reset and identify the
emulated APS3208K dies, check PSRAM contents and enable the memory window.
It then loads tinySPL over QSPI. The NOR path uses DMA descriptors written
by the PBP. The NAND path uses the PBP's page-table traversal and the ROM's
QSPI NAND page service. TinySPL loads the SDK FIT and passes control to
RT-Thread.

This experimental path implements the observed callback addresses for the
SDK PBP. It supports unsigned, unencrypted images using the SDK's additive
integrity check for tinySPL. The SPI encryption, secure-boot and MD5 ROM
services are outside its scope. The PSRAM controller models transactions,
readback and window enablement. Silicon timing margins and the D133CBV
package's physical SID fuse values require hardware measurements.
The shared CE at ``0x10020000`` uses CMU register ``0x418`` and CLIC
source 33. QTest verifies actual AES output, interrupt acknowledgement,
clock gating and reset. The tested PBP images use the ROM's additive
integrity service for tinySPL.

To exercise the original PBP, FIT and MSH on both media across consecutive
resets, provide both imported SDK images to the functional tests::

  QEMU_TEST_D133CBV_NOR=/path/to/demo88-nor.raw \
  QEMU_TEST_D133CBV_NAND=/path/to/demo88-oob.raw \
    meson test -C build --print-errorlogs func-riscv32-artinchip_d13x

QMP resets currently clear CORET ``MTIME`` while retaining ``MTIMECMP``.
The stock SDK adds a tick period to a nonzero compare value, so MSH can
be delayed on a warm boot until the counter reaches the retained value.

The D13x SoC shares the existing CAN, ADCIM, TSEN and PSADC models.
The stock NOR functional test runs ``test_psadc -n 1`` from RT-Thread
and checks that an interrupt-driven conversion returns the configured
12-bit PSADC sample code. Use QMP to change an individual channel while
the guest runs. For example, set the reference board's PSADC6 input::

  {"execute":"qom-set","arguments":{"path":"/machine/soc/psadc",
  "property":"channel6-sample-code","value":1973}}

The next conversion selects the input by its queue node. Channels
without an override use the ``sample-code`` device property. QTest
checks that both PSADC queues deliver distinct channel tags and sample
codes through DMA to PSRAM, with PSADC and DMA interrupts at the CLIC.
The GPAI V1.0 model handles CPU-driven single and periodic sampling,
FIFO samples, high and low threshold alarms, and interrupt delivery to
CLIC. Threshold alarms use the programmed hysteresis and can discard
samples before they enter the FIFO. The model starts periodic sampling
with both alarms inactive. It uses a nominal 24 MHz acquisition clock.
Each channel defaults to midscale, and ``channel0-sample-code`` through
``channel7-sample-code`` on ``/machine/soc/gpai`` accept 12-bit values via
QMP. Changes affect subsequent conversions. Continuous analog inputs
and GPAI DMA are unmodeled. See the
`D13x GPAI register reference
<https://aicdoc.artinchip.com/topics/ic/gpai/gpai-register-d13x.html>`__.

SD card
-------

Attach a FAT-formatted card image on the board's SDMC1 bus::

  -drive if=none,format=raw,id=sd,file=sd.raw \
  -device sd-card,bus=sdmc1,drive=sd

The default firmware mounts the card asynchronously at ``/sdcard``.
Wait for ``SD Card initialization complete`` before opening files.
With a host-created ``HOST.TXT`` on the card, the tested commands are::

  cat /sdcard/HOST.TXT
  echo demo88-sd-write /sdcard/GUEST.TXT
  umount /sdcard

After QEMU exits, ``mtype -i sd.raw ::GUEST.TXT`` reads the marker from
the image. This verifies SDMC1 data transfers and persistence across the
guest and host on the default NAND firmware. A QMP ``system_reset``
also reran the packaged ROM and the stock SPL, and the guest read back
the same SD card marker after reboot.

LVGL and touch
--------------

Configure with ``--enable-artinchip-ve-jpeg`` to require libjpeg for VE
and fail the build configuration if it is missing. The default detects
libjpeg automatically. Use ``--disable-artinchip-ve-jpeg`` to exercise
the missing-codec path. The ``artinchip_ve_jpeg_finish`` tracepoint
distinguishes the two cases. With the stock NOR logo, ASan/UBSan builds
reported status ``0x1`` with libjpeg and ``0x2`` with the codec absent.
The latter also printed an MPP decoder error. Both reached the startup
banner without answering a serial ``version`` probe in the observation
window, so codec availability alone does not explain the shell timeout.

To diagnose the shell timeout, pause the guest via QMP ``stop``, read
``xp /1gx 0x2000bff8`` (MTIME), ``xp /1gx 0x20004000`` (MTIMECMP)
and ``info registers`` via HMP, then resume with ``cont``. Divide the
signed counter difference by 4,000,000 for overdue time in seconds.
The NOR SDK's ``SysTick_Handler`` advances MTIMECMP from the previous
deadline by one tick. At 32.3 and 72.6 seconds into one instrumented
run, the comparator was already 9.04 and 36.32 seconds behind. The
interrupted PC remained in ``aic_udelay`` while samples repeatedly
landed in ``SysTick_Handler``. In a paired ordinary run the comparator
was within 1 ms of MTIME at these points and the shell started. This
identifies timer catch-up as a source of starvation on that host.
For a controlled comparison, add ``-icount shift=8,align=off,sleep=off``
to the same command line. With the same instrumented binary and firmware,
``test_vendor_nor_pbp_reset`` completed all three boots. MSH answered
``version`` on each boot. This comparison changes the
relationship between instruction execution and virtual time. Keep the
ordinary clock run when testing guest timing.

With libjpeg and the stock NAND firmware, the boot logo animation
finishes and the unmodified LVGL hub appears on the 1024 by 600 console.
The guest reads GT911 ID and panel dimensions on I2C2 at address ``0x5d``.
PA.10 drives reset and PA.11 carries the touch interrupt.

For a headless check, add ``-qmp unix:demo88.qmp,server=on,wait=off`` to
the NAND boot command. Connect a QMP client, send ``qmp_capabilities``,
and use ``screendump`` to capture the console. Once the hub appears,
the following QMP events press and release the dashboard icon at pixel
``(146, 151)``::

  {"execute":"input-send-event","arguments":{"events":[
    {"type":"abs","data":{"axis":"x","value":4672}},
    {"type":"abs","data":{"axis":"y","value":8246}},
    {"type":"btn","data":{"button":"left","down":true}}]}}
  {"execute":"input-send-event","arguments":{"events":[
    {"type":"btn","data":{"button":"left","down":false}}]}}

Allow the guest to service the press before sending the release. A second
``screendump`` shows the rendered dashboard. This interaction was tested
using both stock flash images. The NAND image was tested after its first
FAT remap.

Real-time control
-----------------

The v1.1 PWMCS has twelve EPWM, six CAP and ten QEP channels. EPWM A/B
outputs connect to PD pinmux and can feed CAP. EPWM also triggers the two
PSADC queues. EPWM, CAP and QEP use CLIC 25, 26 and 27 respectively.
Six muxed fault inputs drive the EPWM protection logic and CLIC 24.
In CAP PWM mode, writes to the period and compare shadow registers
(channel offsets ``0x10`` and ``0x14``) take effect at the end of the
current period. The CAP timer QTest changes both values while counting,
migrates before the boundary, checks the compare and period IRQs and
pauses the channel clock before a second update. The test covers the
counter and interrupt behavior. CAP PWM pad output and DMA remain open.
Ordinary PWM uses its own clock and reset and CLIC 90. QOUT and SDFM
remain pending. The SDK pin list identifies signals for these blocks,
while the channel register layouts and board routes need confirmation.

Digital microphone capture
--------------------------

With a FAT SD card attached, boot the stock RT-Thread image using a
PulseAudio monitor source selected with
``-audio driver=pa,in.name=SOURCE,in.voices=2,timer-period=1000``.
After the card mounts, run ``arecord dmic0 /sdcard/QDMIC.WAV``. The
SDK driver enables the DMIC output shift and uses a 32-bit DMA read for
each pair of 16-bit stereo samples. The NOR image was tested with
distinct tones of 437 Hz and 1207 Hz on the host source. The 16 kHz
recording preserved these frequencies in the left and right channels
respectively.

USB mass storage in tinySPL
---------------------------

Attach a FAT-formatted disk to USB host 0::

  -drive if=none,format=raw,id=usb,file=usb.raw \
  -device usb-storage,bus=usb-bus.0,port=1,drive=usb

Send Ctrl+C at the tinySPL banner, then run ``aicupg fat udisk 0``.
With a test disk containing no upgrade files, both stock SPL variants
enumerated the high-speed device, registered ``/dev/sda`` and read
sectors through SCSI before reporting ``Open bootcfg.txt failed``.
This exercises USB Mass Storage reads in the bootloader. The stock NOR
RT-Thread configuration disables its runtime USB host driver.

USB0 role selection
~~~~~~~~~~~~~~~~~~~

SYSCFG ``USB0_CFG`` bit 0 selects device mode at reset. The SPL clears
the bit before enabling its USB host driver. Device mode uses the shared
ArtInChip UDC at ``0x10200000``, with CLIC source 34 and separate UDC and
PHY clocks. The `D13x USB register manual
<https://aicdoc.artinchip.com/topics/ic/usb-device/usbdev-register-d13x.html>`__
describes the register layout. QTest checks clock gating, UDC reset and
role switching. A PIO test uses the EHCI controller as a test-only USB
peer by driving its role input independently. It receives a USB SETUP
packet through the UDC RX FIFO and reads the EP0 response through the host.
It also verifies EP1 bulk and EP2 interrupt payloads, the shared
non-periodic TX FIFO space and flush, and CLIC source 34. The model stages
up to 1024 bytes of PIO transmit data per endpoint.
The D13x `address map
<https://aicdoc.artinchip.com/topics/product/memory-maps-d13x-d13x.html>`__
and `CMU register list
<https://aicdoc.artinchip.com/topics/ic/cmu/cmu-register-list-v1-d13x.html>`__
identify one USB host and PHY. The SDK SoC header additionally defines a
Host1 address and interrupts. Demo88 follows the published address map.

Support status
--------------

.. list-table::
   :header-rows: 1

   * - Component
     - Status
   * - E907FD
     - RV32 IMAFDC and the existing applicable XThead extensions.
       The explicit ``ipush`` and ``ipop`` path and the ``mexstatus``
       stack swap are tested in machine mode. The packed DSP decoder
       covers the operations present in the reference ELFs. Other
       packed operations, ``mexstatus`` fields and TCM control are
       incomplete. The stack instruction
       behavior follows the XUANTIE-RV QEMU reference and needs hardware
       comparison, including the effect of clearing ``SPUSHEN`` and fault
       handling during stack accesses.
   * - CLIC and core timer
     - Machine-mode edge and level sources, priority, thresholds,
       hardware vectoring, and interrupt nesting. The tests cover a
       vectored edge interrupt, non-vectored timer nesting, and ``mnxti``
       tail chaining. The tail-chain path follows the XuanTie CLIC v0.8
       reference by selecting enabled non-vectored requests above both the
       saved interrupt level and the CLIC threshold. A write claims the
       request and clears a pending edge. The CSR updates ``mstatus.MIE``
       through CSR set and clear operations. The implementation covers
       machine mode.
   * - SRAM, PSRAM and reset ROM window
     - One MiB of SRAM at ``0x30040000`` and 8 MiB of PSRAM at
       ``0x40000000``, based on the SDK linker map. The reset ROM
       window accepts a raw image via ``-bios``. The optional PBP path
       enables PSRAM through XSPI after controller setup.
   * - UART0–7
     - ArtInChip DW8250 instances from ``0x18710000`` at 4 KiB intervals,
       with CLIC sources 76–83 and DMA ports 16–23. The stock firmware uses
       UART0 as its console. QTest checks DMA loopback in both directions
       and receiver interrupts on every UART, plus byte transfers through
       UART1's host backend. Serial backends follow the UART index. For
       example, ``-serial stdio -serial pty`` connects the console and
       UART1. The RS-485 transceiver's electrical behavior is outside the
       UART model.
   * - CMU, SYSCFG, SID, GPIO and GTC
     - Shared models with a SYSCFG v1.1 register table for Demo88.
       GTC gating, reset and counting are tested. CMU PLL registers,
       SID package identity and GPIO bank variants need further work.
   * - DMA, QSPI0 and SPI NAND
     - Common FIFO and DMA register paths at the native addresses.
       DMA v1.2 fills PSRAM with a repeating 32-bit pattern and signals
       completion through the CLIC.
       Demonstrated JEDEC ID and CLIC IRQ 44 with a W25N01GV backend.
       QSPI v1.1 internal DMA programs and reads NAND data through PSRAM
       and signals completion or a memory transaction error to CLIC.
       Bit mode reads NAND JEDEC ID with automatic chip select and with
       software chip select held across separate transmit and receive
       operations. Each phase accepts up to 32 bits in whole bytes.
       Sub-byte transfers and bit-clock timing are unimplemented.
       Burst timing, display modes and on-die ECC correction are
       unimplemented. The NAND model reports an ECC failure for unreadable
       pages and exposes backend OOB bytes to the guest.
   * - QSPI1–3
     - The controllers share the QSPI0 FIFO model. QSPI0–3 route DMA
       requests 10, 11, 8 and 9, respectively, and use CLIC sources 44,
       45, 42 and 43. QTest transfers NOR JEDEC IDs to PSRAM over DMA
       on each controller and checks completion IRQs, clock gating and
       individual CMU resets. The board attaches its boot flash to QSPI0.
   * - QSPI0 NOR memory window
     - With AXI access enabled, the window at ``0x60000000`` translates
       reads to SSI transactions on the selected NOR device. It uses
       the programmed opcode, address width, optional mode byte and
       dummy-byte count. QTest checks linear reads with standard and
       Quad I/O opcodes, four-byte addressing, PIO writes visible through
       the window, and clock and reset gating. A TCG regression runs
       compressed and uncompressed instructions directly from NOR and
       checks for their UART output. Wrapped AXI bursts and continuous-read
       opcode bypass are unimplemented.
   * - NAND boot chain
     - The functional ROM and official SPL cold-boot RT-Thread from the
       SDK FIT. The shell, FAT remap and persistence across QEMU processes
       are tested. The first-good-block lookup covers marked bad blocks
       and relocated SPL pages. The optional PBP path boots the vendor
       PBP using a limited replacement ROM ABI.
   * - USB0 and USB1
     - EHCI/OHCI host 0 at ``0x10210000``, wired to CLIC sources 35 and 36,
       and host 1 at ``0x10220000``, wired to sources 37 and 38.
       The NAND and NOR SPLs both read a USB Mass Storage disk. Clock,
       reset, OHCI interrupt routing and delivery of a pending EHCI port
       change interrupt are tested. USB0 device mode uses the shared UDC.
       Host 1 remains in host mode during USB0 role changes and uses
       separate host and PHY clocks and resets. QTest verifies that host 1
       writes a USB device descriptor and an OHCI frame number to PSRAM,
       and delivers transfer and frame interrupts. Attach devices to the
       host 1 bus with ``bus=usb-bus.1``.
   * - Display and Graphics Engines, LVDS
     - Shared DE and GE register paths and functional LVDS output. The
       reference RT-Thread firmware initializes the framebuffer and GE
       command queue. The tests verify RGB565 fill and scanout and both
       interrupt routes. The GE v1.1 packed RGB scaler uses bilinear
       interpolation with programmable 16-bit fractional phase and ratio.
       Tests check ARGB pixels in PSRAM, rotation, mirroring, edge clamping,
       and preservation of row padding. Interpolated components are rounded
       to the nearest integer. The blend test checks that GE writes mixed
       alpha to ARGB pixels and can force opaque output while preserving
       the blended RGB values. See the `D13x GE register manual
       <https://aicdoc.artinchip.com/topics/ic/ge/ge-register-d13x.html>`__.
       The stock LVGL hub and dashboard were captured
       using QMP at 1024 by 600.
   * - Video Engine
     - Partial v3.0 PNG and JPEG register windows, CMU clock/reset and
       interrupt routing. PNG clipping filters the source scanlines and
       writes the selected rectangle to the programmed destination.
       QTest checks pixels, stride padding, the output end address and
       interrupt completion. The Luban-Lite ``pic_crop_test`` command
       renders the rectangle into the UI framebuffer. Baseline JPEG decode
       into packed RGB uses libjpeg and renders the stock boot logo and
       LVGL images. Packed RGB supports power-of-two downscaling, rotation
       and mirroring. QTest checks combined scaling and rotation, the aligned
       output offset, stride padding and error status for a short stride.
       The Luban-Lite ``pic_test`` command scaled a 384 by 256 color test
       image by one half, rotated it clockwise and rendered the 128 by 192
       result through GE and DE.
       Packed RGB clipping supports an input rectangle and an independent
       framebuffer offset. The Luban-Lite ``pic_crop_test`` command renders
       the clipped pixels directly into the UI framebuffer. Combining
       clipping with scaling, rotation or mirroring remains unimplemented.
       JPEG encoding shares the libjpeg backend with D213. The Demo88
       QTest checks the v3.0 stream write pointer and IRQ. The Luban-Lite
       ``jpeg_encode_test`` command writes a JPEG to SD after a Guest SDK
       fix for unaligned stores in the JPEG header writer. AVC remains
       unimplemented.
   * - GT911 touchscreen
     - One absolute contact on I2C2 with reset and IRQ via GPIOA.
       QMP input opens the dashboard in the stock LVGL hub.
   * - SDMC0 and SDMC1
     - Shared register and descriptor layout from the SDK v1.x HAL.
       The stock RT-Thread image reads and writes FAT files on SDMC1.
       Clock, reset and missing-card interrupt routing are tested.
   * - GMAC0 Ethernet
     - The D133CBV NOR board uses the shared ArtInChip GMAC with a 100 Mbit/s
       RTL8201F at MDIO address 1. QTest reads the PHY IDs and checks TX and
       RX DMA between PSRAM and a socket backend, with interrupts at CLIC
       source 39. Receive tests also cover enabled address slots, unicast
       hash filtering, hash-or-perfect matching and inverse source filtering.
       VLAN receive filtering compares the full tag or its 12-bit VID,
       supports inverse matching and optional S-VLAN recognition, and
       sets the VLAN status bit in successful RX descriptors. QTest
       verifies filtering and preservation of the tag in the PSRAM payload.
       The `D13x MAC register manual
       <https://aicdoc.artinchip.com/topics/ic/mac/mac-register-d13x.html>`__
       describes the tag comparison fields. Untagged frames continue
       through the MAC address filter.
       Transmit DMA can remove, insert or replace the outer VLAN tag under
       control of the first enhanced descriptor or the MAC override.
       Tests check C-VLAN and S-VLAN bytes on the socket, descriptor
       writeback and the CLIC interrupt across separate DMA polls.
       VLAN hash filtering is unimplemented.
       With libslirp enabled, use ``-nic user,model=artinchip-gmac``
       for user networking.
       The reference NOR firmware configuration leaves Ethernet disabled.
       The `board documentation
       <https://aicdoc.artinchip.com/topics/product/d133cbv-v1-0.html>`__
       links the D133CBS reference schematic used for the PHY wiring.
   * - WRI, watchdog, RTC and I2C
     - WRI power-on, W1C and watchdog reset flags are tested. QTest checks
       RTC write protection, counter progression, the alarm interrupt at
       CLIC source 50 and its acknowledgement. I2C2 is tested with the GT911.
   * - Audio codec
     - The shared codec models the v1.1 PCM playback and digital input
       paths at ``0x18610000``. On stock Demo88 NOR RT-Thread, playing a
       WAV file from SD after the system settled produced the complete
       source PCM through QEMU's WAV backend. Stereo DMIC capture at 16 kHz
       preserved distinct test tones on the left and right channels.
       Playback run immediately after cold boot showed intermittent silence.
   * - I2S0
     - The shared controller at ``0x18600000`` uses the PLL_INT1 audio
       divider, CLIC source 52 and DMA request 12. QTest checks PCM
       loopback, module gating, interrupt delivery and reset.
       The I2S migration QTest also checks the restored divider and
       ordered reception of two queued words after migration.
       I2S1 routing and external audio remain unverified.
   * - Other peripherals
     - Unimplemented.

The addresses and register layout come from the SDK's D13x linker script,
``aic_soc.h``, ``core_rv32.h``, and the official ELF disassembly. The
XUANTIE-RV QEMU ``xuantie-qemu-9.0`` commit
``0258f62b9436e72a8d6710f924ff09b6e54d4abf`` is a behavior reference for
E907FD, CLIC v0.8 and core trap entry. The native Demo88 uses the CLIC at
``0x20800000`` and CORET at ``0x20004000``. The SDK's separate SmartL
configuration uses a different CPU peripheral window.

This machine and its tests are experimental fork code. See
:doc:`../../devel/code-provenance` for QEMU's upstream contribution policy.
