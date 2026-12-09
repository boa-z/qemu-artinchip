ArtInChip platform maintenance
==============================

The ArtInChip machines in this fork share device models across five SoC
families. The board chapters describe their SDK configurations, boot media,
and tested peripheral paths. See :doc:`artinchip-coverage` for the inventory.

Family and board names
----------------------

Use the SoC family in source and Kconfig names. Under ``hw/riscv/``, put
the CPU, address map, interrupt wiring, and integrated peripherals in
``artinchip_<family>.c``. Put the machine registrations, RAM configuration,
flash and other board devices, and boot options in
``artinchip_<family>_boards.c``. Put the SoC state and public declarations
under ``include/hw/riscv/``.

.. list-table:: Platform files by SoC family
   :header-rows: 1

   * - Family and target
     - SoC source
     - Board source
     - Kconfig
   * - D12P (RV32)
     - ``artinchip_d12p.c``
     - ``artinchip_d12p_boards.c``
     - ``ARTINCHIP_D12P``
   * - D12x (RV32)
     - ``artinchip_d12x.c``
     - ``artinchip_d12x_boards.c``
     - ``ARTINCHIP_D12X``
   * - D13x (RV32)
     - ``artinchip_d13x.c``
     - ``artinchip_d13x_boards.c``
     - ``ARTINCHIP_D13X``
   * - D21x (RV64)
     - ``artinchip_d21x.c``
     - ``artinchip_d21x_boards.c``
     - ``ARTINCHIP_D21X``
   * - D33x (RV64)
     - ``artinchip_d33x.c``
     - ``artinchip_d33x_boards.c``
     - ``ARTINCHIP_D33X``

Use ``artinchip-<family>-<board>`` for machine names. Include the medium
when it identifies a distinct board configuration. Use the board identity
from the hardware documentation and SDK configuration. The D13x NOR SDK
configuration uses D133CBV-QFN88-V1-0 with an RTL8201F PHY. The D33x
Demo132 model has its own 128 MiB RAM and board configuration, while the
D33x Demo model supports the distinct NAND, NOR and eMMC SDK configurations.

.. list-table:: Machine names for existing commands
   :header-rows: 1
   :widths: 44 56

   * - Previous ``-M`` value
     - Current ``-M`` value
   * - ``artinchip-d126-demo124-nor``
     - ``artinchip-d12p-d126-demo124-nor``
   * - ``artinchip-d12x-demo68-nor``
     - ``artinchip-d12x-demo68-nor``
   * - ``artinchip-demo88-nand``
     - ``artinchip-d13x-demo88-nand``
   * - ``artinchip-d133cbv-nor``
     - ``artinchip-d13x-d133cbv-nor``
   * - ``artinchip-d213-evb``
     - ``artinchip-d21x-d213ecv-demo``
   * - ``artinchip-d33x-demo132-nand``
     - ``artinchip-d33x-demo132-nand``
   * - ``artinchip-d33x-demo``
     - ``artinchip-d33x-demo``

Use the current values in scripts and launch configurations. The four
replaced names are removed from the machine registry. The machine options,
device types, bus names, instance paths, RAM IDs, and VMState names used by
the boards retain their existing spellings, including historical names in
RAM IDs. The machine QOM types follow the new names. The abstract D13x
machine parent is now ``artinchip-d13x-board-machine``. Cross-revision
migration of a renamed machine and loading its old saved VM state are
unverified. The I2S migration QTest covers migration between processes
running the current build.

Boot ROM and SDK assets
-----------------------

From the QEMU source root, run ``make -C roms/artinchip BUILD_DIR=/absolute/path``
to build the profiles below. The Makefile produces an ELF and a raw binary
for each profile. Set ``CROSS_COMPILE`` to select a GCC and objcopy prefix
with support for the RV32 ILP32 and RV64 LP64 ABIs. The default is
``riscv64-unknown-elf-``. Pass the raw binary to ``-bios`` where the board
chapter calls for a replacement ROM.

.. list-table:: Boot ROM profiles
   :header-rows: 1

   * - Target binary
     - Medium and boot path
   * - ``artinchip-d12p-nor-rom.bin``
     - QSPI NOR, PBP2 and SDK SPL
   * - ``artinchip-d12x-nor-rom.bin``
     - QSPI NOR, PBP resource validation and SDK SPL for Demo68
   * - ``artinchip-d13x-nand-rom.bin``
     - QSPI NAND, AICP table and SDK SPL, with optional vendor PBP
   * - ``artinchip-d13x-nor-rom.bin``
     - QSPI NOR, SDK SPL, with optional vendor PBP
   * - ``artinchip-d21x-nand-rom.bin``
     - QSPI NAND, AICP checks and SDK SPL using board-initialized DDR
   * - ``artinchip-d21x-nand-pbp-rom.bin``
     - QSPI NAND, SRAM staging and entry into the vendor PBP for diagnosis
   * - ``artinchip-d33x-nand-rom.bin``
     - QSPI NAND, PBP2 and SDK SPL for Demo132 or Demo
   * - ``artinchip-d33x-nor-rom.bin``
     - QSPI NOR, PBP2 and SDK SPL for Demo
   * - ``artinchip-d33x-mmc-rom.bin``
     - SDMC0 eMMC, PBP2 and SDK SPL for Demo

The packaged D12x binary supplies the ROM for ``boot-nor=on`` on Demo68.
The two packaged D13x binaries in ``pc-bios/`` supply the default ROMs
for ``boot-nand=on`` and ``boot-nor=on``. On D21x, ``boot-nand=on``
defaults to the host-side model in ``hw/riscv/artinchip_d21x_boot.c``.
Pass an explicit D21x binary with ``-bios`` to execute the NAND reads on
the guest CPU. See :doc:`artinchip-d21x` for firmware results, the vendor
ROM callback boundary and the D213 JTAG capture procedure.

Use ``scripts/artinchip-d13x-nand.py`` and ``scripts/artinchip-d33x-nand.py``
to prepare the corresponding NAND fixtures. The D13x wrapper still invokes
``tools/artinchip-demo88-image.py`` in the external PBP ROM project. The
``QEMU_TEST_*`` asset variable names and the SDK board, firmware and image
names retain their existing spellings. See the board chapters for their
expected byte layout and geometry.

Device models and validation
----------------------------

Place peripherals by subsystem under ``hw/``. Reuse the existing model
when the register interface matches and express the SoC's instance count,
addresses, IRQs and clock wiring in the SoC file. For example, the shared
ArtInChip capture model supplies eCAP and CAP variants. Select distinct
models where the register or DMA protocol differs, as with D12P's CAN FD
controller and D33x's Bosch M_CAN. Keep PHY choice, panel wiring, and boot
media in the board file.

Keep reusable CPU and QEMU fixes on ``feat/qemu-common`` above ``master``.
Rebase ``feat/artinchip`` onto that branch for SoCs, boards, ROMs, and board
tests. Use an independent target such as RISC-V ``virt`` for CPU probes or
x86 ``q35`` for the shared EHCI and PPM tests. Use board QTests for bus and
device wiring and functional tests with SDK images for reset-to-firmware
and guest-visible behavior. Keep downstream AI-assisted changes on this
fork. See ``UPSTREAM.md`` for the branch workflow and provenance inventory.

Experimental paths and acceptance criteria
------------------------------------------

Select an experiment explicitly when collecting evidence and include its
options, board profile, media revision and guest changes in the result.
The machine chapters give the launches and register-level observations.

.. list-table:: Evidence and outstanding comparisons
   :header-rows: 1
   :widths: 19 39 42

   * - Path
     - Evidence exercised in QEMU
     - Evidence needed to change the default
   * - D33x DDR replay
     - Vendor PBP2 issues the DDR3 936 MHz requests. The opt-in sequence
       supplies synthetic completion and lane results and reaches SPL.
     - Record ZQ, lane status, completion ordering and recovery on matching
       memory configurations. Keep the default pending where evidence ends.
   * - D33x Mailbox completion replay
     - FIFO and interrupt QTests exercise W1C after a partial drain. Replay
       retains completion for each unread notification.
     - Queue five completion-generating words, drain four, acknowledge and
       inspect both endpoints before consuming the last word on silicon.
   * - ARTVG affine clipping
     - The SDK submits out-of-crop samples. The experimental path preserves
       destination pixels. The LVGL operation aliases output and background.
     - Compare independent source, background and destination buffers at
       negative and odd crop boundaries on hardware; record individual pixels.
   * - D33x three-hart and remoteproc
     - The diagnostic RT peer services timer and Mailbox interrupts. SDK
       Linux exercises RPMsg with that peer. The stock RT image stops at its
       first interrupt under the observed NAND boot conditions.
     - Compare PRCM release address, PM/main execution order and both stack
       pointers before MIE and at vector entry on the board.
   * - Replacement ROM and direct SPL launches
     - D13x can execute the original PBP with ``run-pbp``. D21x has separate
       ready-DDR and vendor-PBP paths. D33x direct SPL supplies an entry
       context for driver diagnostics. Each has a different starting state.
     - Retire a host path only after the executable ROM passes the same
       good and malformed media corpus and boots the same stock releases.
       D213 clock callback selection and training still need capture.

Keep driver diagnostics repeatable by recording any modified DT, loadable
module, direct kernel entry, and synthetic peer separately. A register map
establishes offsets. A driver run can establish which words it transfers;
silicon-specific timing, independent request pins or error recovery require
separate evidence. For example, the D12P SDK assigns request 30 while its
deassertion timing is still unknown. The D33x chapter describes the DMU
single-only and burst-only measurements and the eight-byte TX-event test.

Integration and release checks
------------------------------

The downstream GitHub workflow builds RV32 and RV64 and runs the ArtInChip
QTests and functional suites on pushes and pull requests for
``feat/artinchip``. The seven machine names are listed above. Board QTests
exercise board realization and peripheral wiring. The functional suites
can run without SDK assets and report the corresponding skips.

Run the cold-boot release checks with a build containing both RISC-V
system emulators and a manifest of the raw firmware backends::

    python3 scripts/artinchip-sdk-regression.py build firmware-manifest.json

Use ``--family d12x`` for a focused run. Without a family argument the
runner checks all five families, verifies each image's SHA-256, and fails
on a missing image, test skip, or failed case. Keep the unpacked images
beside the manifest under their canonical names. Use a RISC-V bare-metal
toolchain for the tests that build guest ROMs. For Demo68, enable the
JPEG backend and install mtools for the scanout and SD file tests.
Run one suite at a time per build directory because functional tests
reuse their scratch paths. Record the QEMU revision, manifest and test
output with the release. The manifest uses this layout::

    {
      "QEMU_TEST_D12X_NOR": {
        "path": "riscv32-d12x_nor.raw",
        "size": 16777216,
        "sha256": "e134cd85c2d3b4f76789172d8dc2779a6ab1f45bfe0ae9263d3c1b7bd0a8907c",
        "sdk_repo": "https://gitee.com/artinchip/luban-lite",
        "sdk_revision": "90a740fe9c1b663ea52ec3f7e1af35acde200aea",
        "defconfig": "d12x_demo68-nor_rt-thread_helloworld_defconfig",
        "conversion": "SDK tools/scripts/mk_image.py --burner at sdk_revision"
      }
    }

Use the asset keys in ``scripts/artinchip-sdk-regression.py`` for the
other boards. Run ``python3 scripts/artinchip-sdk-regression.py
release-dir inputs.json --pack`` to generate the manifest and Zstandard
archives. The pack input uses the same keys and SDK metadata with paths to
the built raw images. The packager calculates their sizes and hashes.
After reviewing the rights for the complete media, upload the manifest
and archives to a tagged release in the firmware asset repository. The
workflow downloads the manifest and archives for the relevant architecture,
verifies the pinned manifest hash and unpacks sparse disk images before
verifying the raw image hashes.

Set the QEMU repository variables ``ARTINCHIP_FIRMWARE_REPO`` to the
asset repository's ``owner/name``, ``ARTINCHIP_FIRMWARE_TAG`` to the
fixture release's tag, and ``ARTINCHIP_FIRMWARE_MANIFEST_SHA256`` to the
SHA-256 of the manifest file. If the asset repository is private, set
``ARTINCHIP_FIRMWARE_TOKEN`` to a credential with read-only contents
access to that repository. The SDK step runs for the development branch
on pushes or manual dispatch and fails if the asset settings are missing.
The workflow uploads test logs with a 14-day retention period. Keep SDK
backends in the asset repository and advance the tag and pinned manifest
hash together when updating fixtures.

Review changes to shared IP against every attached SoC,
including clock, reset, IRQ and DMA routing. Record guest-visible changes
to machine names, options and defaults in the board chapter. Cross-version
migration and saved-state compatibility require explicit source and
destination testing for the machine and versions concerned.

Sharing device and test code
----------------------------

The SoC owns clock authorization, reset groups and interrupt and DMA routing.
Use the bidirectional FIFO wiring helper when both pins belong to the same
peripheral. D33x RT UART and RT SPI reach different DMACs. Keep these routes
visible at their call sites. The protected PRCM and the AP CMU have different
write semantics. For PWMCS and ADC, check register layout, FIFO address and
request direction per revision before sharing configuration.

The SoC realize functions currently span 299 lines (D12P), 678 (D13x),
683 (D21x) and 668 (D33x), including pin tables. Twelve UART, QSPI and
I2S wiring sites across those functions and their helpers now describe
the same pair of DMA requests once per instance. Further changes should
preserve the SoC's clock, interrupt and reset checks independently. For
example, the three D33x DMA instances have 12, 4 and 4 channels. GPAI v2.2
has separate interrupt enable and status registers; v1.0 packs them into
one register. The shared conversion path already supports both layouts.

DE, GE and ARTVG share pixel unpacking. DE v2.0, GE, ARTVG and VE share the
contiguous RAM check while retaining the IP's address width and command
validation. DVP uses memory-only transactions and its own plane constraints.
Host and guest NAND readers share the SDK AICP wire layout. The guest reader
accesses the controller and the D21x host reader accesses the block backend;
their transfer errors and reset contexts need separate tests. A useful next
cross-check is the same NAND corpus with relocated tables, truncated pages
and non-word-aligned image lengths in both paths.

Register device cases once per compatible layout, with a SoC fixture for its
MMIO, clocks and IRQs. Keep distinct assertions for each physical route.
The D33x DDR suite owns the APB, DFI, training and replay migration cases.
Shared QTest migration code checks both endpoints on success and exposes
the destination error on failure. SDK functional tests own reset-to-shell
and guest driver transactions. Record their asset set and skips explicitly.

Historical December 2026 regression results
-------------------------------------------

This snapshot predates the device-suite split and the DMA and graphics
changes. See :ref:`artinchip-governance-regression` for the later validation.

The test builds used upstream ``3c061218fcf3`` as the branch baseline.
Both RISC-V system targets built successfully. ``-machine help`` listed
the six ArtInChip machines above, and all four replaced names returned
``unsupported machine type``. The board suites passed with the SDK fixtures
described in the individual board chapters.

.. list-table:: Board test results
   :header-rows: 1

   * - Family
     - Board QTest cases
     - Functional cases and exercised boot paths
   * - D12P
     - 35
     - 5, stock NOR, SD card, invalid boot resources and SDK HAL probes
   * - D13x
     - 47
     - 16, stock NAND and NOR with PBP, plus synthetic boot and CLIC tests
   * - D21x
     - 72 with the AVC backend
     - 19, stock Linux and RT-Thread NAND, host and guest ROM boot,
       original PBP entry, corrupt image handling and direct boot
   * - D33x
     - 79 with the AVC backend
     - 22, Demo132 and Demo NAND, Demo NOR and Falcon NOR, eMMC,
       backup SPL, relocated NAND table and mixed-width hart tests

The full ``qtest-riscv32`` and ``qtest-riscv64`` suites yielded 42 passing
test programs and two CD-ROM programs with no applicable cases. RV32 and
RV64 OpenSBI tests passed eight cases and skipped two machines absent from
the build. The C9xx and C907FD functional suites passed 27 and one cases,
respectively. On x86_64, the EHCI and VGA suites passed six and seven cases.
Reverting each associated fix in a temporary build caused its new
regression case to fail.

During the naming migration all six original profiles rebuilt to
byte-identical binaries against the old
sources with the same compiler and profile options. The two packaged D13x
ROMs kept their original contents. The renamed NAND import commands each
produced a 138,412,032-byte backend from the SDK container. The Sphinx
documentation build passed with warnings treated as errors.

After adding the D21x profiles and D33x media recovery, all eight ROMs
produced identical binaries across two independent build directories.
The D33x SDK MPP application decoded 4096 bytes of PNG pixel data and
1024 bytes of JPEG luma matching their reference buffers. The media
QTests also exercised the optional AVC backend. The D21x hardware
capture and D33x training replay limits are recorded in the board chapters.

Use the Meson ``qtest-riscv32`` and ``qtest-riscv64`` suites for the device
checks. Run the ``func-riscv32-artinchip_*`` and ``func-riscv64-artinchip_*``
tests with the ``QEMU_TEST_*`` variables from the board chapters. D12P's SD
test requires ``mformat`` and ``mcopy``. D33x fixture tests require the SDK
images, SPL and ARTVG module for their respective cases. The full D33x
functional suite needed about nine minutes in this run. Allow enough time
when running under load, for example with Meson ``--timeout-multiplier 3``.

For hardware that still needs validation, see the limitations in the
board chapters and the :doc:`artinchip-coverage` matrix. The D21x legacy
PBP entry test does not exercise successful vendor DDR training. D33x
external DDR boot tests cover the SDK's 128 MiB and 256 MiB configurations.
