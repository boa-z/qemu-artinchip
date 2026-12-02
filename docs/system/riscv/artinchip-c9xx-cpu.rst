.. _artinchip-c9xx-cpu:

T-Head C906 and C907FD CPU validation
=====================================

This page records downstream TCG validation for ``thead-c906`` and
``thead-c907fd``. The initial comparison uses ArtInChip branch commit
``3b60eeaeac``. The follow-up uses ArtInChip baseline ``247e285967`` on
upstream ``3c061218fc``. The changes and test sources are AI-assisted
downstream work. QEMU's upstream contribution policy is in
:doc:`../../devel/code-provenance`.

CPU model evidence
------------------

* **C906** uses RV64GC with U and S modes, Sv39 and T-Head MAEE. The
  openC906 user manual documents ``mvendorid=0x5b7`` and zero for
  ``marchid`` and ``mimpid``. The model uses the privileged 1.11 QEMU
  baseline and retains QEMU's Zfh implementation for half precision.
  CPU model expansion already filtered out Zfa due to its minimum
  privileged version, so the redundant default was removed.
* **C906 virtual memory and PMP** follow the openC906 user manual,
  sections 5.2.2.2 and 6.1. Missing A on a load or D on a store is a page
  fault. This build uses the existing Svade path in both MAEE states.
  PMP uses the existing 4 KiB granularity setting. The manual allows
  8 or 16 PMP entries. The public RTL selects 8, while the QEMU model
  retains 16 pending evidence for the ArtInChip integration. SATP holds
  a 28-bit PPN and a 16-bit ASID in both MAEE states, as implemented
  in ``aq_cp0_prtc_csr.v``. The generic RV64 SATP retains its 44-bit PPN.
* **C907FD** uses RV64IMAFDC, U and S modes, privileged 1.12, Sv39/Sv48,
  and the standard Svpbmt, Svinval, Svnapot, Smepmp, Sscofpmf and Sstc
  paths. The ID ``marchid=0x8000000009180e00``, F/D, Zfh, Zfa, Zfbfmin,
  cache-block extensions and the HPM mask agree with the RV64 C907FD
  defaults in the XuanTie QEMU reference. The dedicated test verifies
  the ID, F/D arithmetic, a PMP CSR and base Sv39 selection. The SDK
  toolchain's ``-mcpu=c907fd`` target additionally reports Zicbop.

C907FD declared capabilities
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The XuanTie simulator's RV64 C907 and C907FD initializers supply
reference-model evidence for these defaults. The Luban SDK DTS and
XuanTie GCC 14.3 compiler target supply platform and toolchain evidence.
The probes listed here test QEMU behavior. Silicon behavior still needs
direct measurement for the cases described below.

* **Base, identification and floating point.** RV64IMAFDC, U/S modes,
  privileged 1.12, ``mvendorid=0x5b7``, the C907FD ``marchid`` and zero
  ``mimpid`` follow the reference model. F/D arithmetic, Zfh and Zfa FP
  operations, and Zfbfmin conversions are exercised on ``virt``.
* **Bit manipulation, compressed instructions and hints.** Zba, Zbb,
  Zbc, Zbkc, Zbs, Zcb, Zkt, Zawrs, Zicond, Zicsr, Zifencei, Zihintntl
  and Zihintpause match the reference defaults. The Zbs probe exercises
  register and immediate operations on bit 63. The SDK compiler target
  lists ``b`` while the reference model leaves ``misa.B`` clear. The
  model continues to declare the individual extensions. Zkt describes
  hardware data-independent instruction latency, which TCG probes
  cannot establish.
* **Cache-block instructions.** Zicbom and Zicboz match the reference
  model. The Luban SDK DTS specifies a 64-byte CBOM block. The SDK
  compiler also lists Zicbop, which is absent from the reference model's
  explicit extension list. QEMU uses its existing prefetch hint behavior
  and reports Zicbop in CPU model expansion and the generated ``virt``
  device tree, which also reports a 64-byte CBOP block.
* **Vendor instructions.** XTheadBa, XTheadBb, XTheadBs, XTheadCmo,
  XTheadCondMov, XTheadFMemIdx, XTheadMac, XTheadMemIdx, XTheadMemPair
  and XTheadSync match the reference model. The SDK toolchain also lists
  XTheadFmv, whose instruction specification limits it to RV32.
* **Translation and protection.** Sv39, Sv48, Svpbmt, Svnapot, Svinval,
  PMP and Smepmp use existing QEMU paths. Probes exercise a four-level
  walk, PBMTE changes with ``SFENCE.VMA``, reserved PBMT encodings and
  the Smepmp rule-locking-bypass transition and reset.
* **Timers and performance monitoring.** Sstc, Sscofpmf and programmable
  HPM counters 3 through 31 match the reference model. The probes
  exercise the endpoint counter CSRs and freezing through
  ``mcountinhibit``. Event encodings and overflow behavior on silicon
  remain to be measured.

Sources are the `openC906 manual and RTL at b0c06eb1
<https://github.com/T-head-Semi/openc906/tree/b0c06eb1f8b3bae663bd8b87eac89ff48e68a57f>`__,
the `XuanTie model at 0258f62b
<https://github.com/XUANTIE-RV/qemu/blob/0258f62b9436e72a8d6710f924ff09b6e54d4abf/target/riscv/cpu.c>`__,
and ArtInChip Luban SDK boot configurations for ``CONFIG_CPU_C906``
and ``CONFIG_CPU_C907``.

MM and memory types
-------------------

``MXSTATUS.MM`` is bit 15 and ``SXSTATUS.MM`` maps the same state. The
openC906 manual section 16.1.7.1 and ``aq_cp0_ext_csr.v`` give reset
value 1 and allow writes through both views. C907FD retains its
existing reset value, as in the XuanTie simulator. The D33x vendor
PBP2 also performs an unaligned store to SRAM early in boot.

MM controls scalar RAM accesses at runtime. MM=0 requires natural
alignment. MM=1 permits unaligned RAM access and retains alignment
checks for strongly ordered mappings. OpenC906 ``aq_lsu_ag.v``
describes separate alignment checks before and after translation.
The translated check now runs on a TLB fill as well as a TLB hit.
Ordinary RISC-V CPUs continue to select scalar alignment from
Zicclsm, and the T-Head models continue to expose their runtime CSR.

``MXSTATUS.MAEE`` is bit 21. C906 implements it as writable in MXSTATUS
and read-only in SXSTATUS, independently of MM. The standalone model
resets MAEE to 0 per the manual. The public ``aq_cp0_ext_csr.v`` resets
it to 1. ``x-thead-maee-reset=on`` selects that reset behavior, and
``artinchip-d21x-d213ecv-demo`` sets it as its board default. In testing, the
stock D213 Linux NAND image stalled after ``Starting kernel`` with
MAEE reset to 0. The board default restored the Linux shell and UBIFS
root mount. C907FD continues to use standard PTEs and reads MAEE as
zero regardless of MXSTATUS writes. MXSTATUS and SXSTATUS on both models
report the current privilege level in the read-only PM field.

C906 instruction and cache controls
-----------------------------------

``MXSTATUS.THEADISAEE`` and ``MXSTATUS.UCME`` are writable and mirrored
read-only in SXSTATUS. Both fields reset to one following the pinned
``aq_cp0_ext_csr.v`` RTL. The manual lists zero for both. Stock D213
RT-Thread explicitly sets THEADISAEE and MM during startup. The
standalone MAEE reset choice is independent of these fields.

In C906, THEADISAEE disables vendor instruction decoding when clear.
UCME controls U-mode access to ``th.dcache.cva``, ``th.dcache.civa``,
``th.dcache.cval1`` and ``th.icache.iva`` according to
``aq_idu_id_decd.v``. The C906 decoder reserves ``th.dcache.iva`` for
S and M. The cache operations still have TCG's existing modeled effects.
The C907FD model retains its existing control readback and instruction
permissions pending C907FD-specific evidence.

C906 and C907FD memory attributes
---------------------------------

C906 MAEE selects the vendor Sv39 PTE format with a 28-bit PPN and bit 63
for strongly ordered memory. A change to MAEE flushes the TLB so that
the new PTE interpretation takes effect. The manual's memory model and
``aq_mmu_ptw.v`` select the PTE attributes only for a translated access
with MAEE enabled. Otherwise, C906 gets the attributes from SysMap, a
platform-defined table with up to eight 4 KiB-aligned ranges and a
strongly ordered default outside those ranges.

In ``aq_mmu_utlb.v``, SO selects the strongly ordered path, suppresses
cacheability and prevents instruction fetch. The RTL forces the buffer
attribute high when SO is clear. This is separate from checking physical
PMP permissions. C907FD uses the standard PBMT encoding and PBMTE
control. PBMT=PMA uses physical attributes, while PBMT=NC and PBMT=IO
request different ordering and caching semantics and encoding 3 faults.
These encodings do not specify the physical address map of either SoC.

The physical address still selects a QEMU memory region for routing
and device access constraints. A translated MAEE page with SO=0 uses
ordinary scalar alignment rules even when its physical address routes to
MMIO. A translated MAEE page with SO=1 requires alignment and disallows
instruction fetch. For untranslated accesses and accesses with MAEE
disabled, QEMU still approximates the physical alignment attribute using
the backing memory region. The reference RTL's SysMap constants describe
that integration. The ArtInChip map requires its own attribute evidence
before replacing this fallback. Standard PMP permission checks and the
device's supported access sizes still apply.
The existing ``riscv-thead-sysmap`` register device is mapped only in the
D33x real-time core's address space. Its registers do not implement the
C906/C907FD physical memory attributes.

Findings with wider applicability
----------------------------------

* **XThead scalar memory accesses.** The indexed integer, indexed FP
  and memory-pair specifications define exceptions by reference to
  the corresponding standard scalar instruction. The baseline did
  not apply the scalar alignment policy to these translators. An
  indexed load from misaligned RAM with MM cleared succeeds on the
  baseline and traps with cause 4 in the updated build. The probes
  also check causes 6, 13 and 15, unchanged load destinations and
  base registers on faults, and the first pair store's memory effect
  when the second element faults. The spec allows separate pair
  transactions and requires both load results before destination
  writeback. These translator findings apply to any model using the
  extensions. See the `XuanTie extension specification at 5a75db26
  <https://github.com/XUANTIE-RV/xuantie-extension-spec/tree/5a75db2696881a812a04e6e00347d3920dae03f2>`__.
* **Incrementing addressing.** The same specification defines a
  signed five-bit displacement and does not reserve ``rs1=x0`` when
  the load destination differs. The baseline writes the TCG read-only
  zero operand as the updated base. Setting VA 0 to writable RAM
  makes the four load/store and increment-before/after combinations
  directly testable. The negative displacement probe also checks
  sign extension without depending on a signed left shift in C.
* **First access to an alignment-sensitive page.** With the XThead
  scalar alignment fix alone, a misaligned access to a freshly mapped
  C906 MAEE strongly ordered page succeeds. The legacy fill callback
  sets ``TLB_CHECK_ALIGNED`` only in the new entry, and the slow path
  assumes the fill has already checked the current access. The new
  probe checks both cold and warm TLBs and expects cause 4 with the
  original address in ``mtval``. This is useful when auditing other
  consumers of TCG's conditional alignment flag. The architecture
  change uses the existing ``tlb_fill_align`` callback.
* **Upstream MAEE design.** The 2024 discussion considered exposing
  MAEE and then chose to expose ``th.sxstatus`` with MAEE clear so
  kernels can select standard PTEs. Upstream commit ``fd53ee268d``
  implements that interface. This branch's C906 MAEE remains useful
  for stock downstream firmware. Generalizable translator and TLB
  behavior can be researched independently of the MAEE implementation.
  See the `qemu-devel discussion
  <https://lists.gnu.org/archive/html/qemu-devel/2024-02/msg00775.html>`__.
* **CSR state that changes instruction legality.** A C906 probe executes
  the same instruction address after changing THEADISAEE or UCME. The
  previous model returned fixed readback values and left decoding
  enabled. Including the control state in the translation-block key lets
  TCG use the right translation after each CSR write. An optional VMState
  subsection carries the disabled state across migration. The same-build
  probe migrates both controls while clear and verifies them on the
  destination. The subsection's absent-field default follows the old
  model's enabled state. Other cores' CMO permissions require evidence
  from their respective decoders.
* **Zicbop discovery.** The prefetch encodings already execute through
  the ``ori x0`` hint path. The prior C907FD model executes them but omits
  the extension from CPU model expansion. The SDK compiler target and the
  probe distinguish ISA discovery from executing the hint encodings.

Reproducing the validation
--------------------------

From a build configured with ``riscv64-softmmu,riscv32-softmmu`` and
an RV64 bare-metal GCC and assembler on ``PATH``::

  ninja qemu-system-riscv64 qemu-system-riscv32 qemu-img \
      tests/qtest/artinchip-d21x-test tests/qtest/artinchip-d33x-test
  ./run ./pyvenv/bin/meson test --no-rebuild --print-errorlogs \
      func-riscv64-thead_c9xx func-riscv64-thead_c907fd \
      func-riscv64-opensbi func-riscv64-migration func-riscv32-thead_e907fd \
      qtest-riscv64/artinchip-d21x-test qtest-riscv64/artinchip-d33x-test

The ``thead_c9xx`` test loads small M-mode ELFs with the generic loader
on ``virt``. It can use ``QEMU_TEST_RISCV64_GCC``. The validation used
GCC 14.2 and binutils 2.44. Run ``func-riscv64-artinchip_d21x`` and
``func-riscv64-artinchip_d33x`` with the SDK fixtures documented in the
board chapters to cover the vendor firmware paths.

* Baseline ``3b60eeaeac`` passed 3 of the original 14 CPU probes. The
  C907FD Sv48/Svpbmt probe and both generic RV64 alignment probes passed.
  The updated suite adds CSR reset and privilege checks, SO selection
  on a translated device page, C906 and generic RV64 SATP probes, and
  C907FD Zbs. The C906 SATP probe fails on the preceding build without
  the PPN-width fix while the generic RV64 SATP probe passes on both.
  All 21 probes pass in the updated build. The reset probes repeat after
  QMP ``system_reset``.
* The D213 and D33x QTest suites passed 71 and 78 subtests respectively.
* The existing C907FD, E907FD, OpenSBI and generic RISC-V migration
  suites passed 1, 2, 5 and 3 subtests respectively.
* The upstream Milk-V Duo, RISC-V CSR and RISC-V IOMMU QTest suites
  passed 2, 2 and 11 subtests respectively.
* All 9 D213 and 19 D33x functional cases passed with the local SDK
  fixtures, including D213 RT-Thread/Linux NAND and D33x Demo/Demo132
  NAND, NOR, Falcon NOR and eMMC paths.

Follow-up validation
~~~~~~~~~~~~~~~~~~~~

* The RV32 and RV64 system emulators built on the same upstream baseline.
  The standalone ``virt`` suite passed all 27 cases. The six additional
  cases cover C906 CSR instruction gating and privilege, C906 live
  migration with both controls clear, and C907FD PMU, floating point,
  Smepmp and Zicbop. The existing C907FD Sv48/Svpbmt case also checks the
  reserved PBMT encoding. The C906 MAEE case verifies that an executable
  SO page faults with an instruction access fault and that clearing SO
  permits the same fetch. The C906 gating and C907FD Smepmp cases rerun
  after system reset. A ``virt`` DTB dump independently confirms Zicbop
  and the 64-byte CBOP block size.
* The separate C907FD, OpenSBI, generic migration and RISC-V CSR suites
  passed 1, 5, 3 and 2 subtests. Milk-V Duo and generic RISC-V IOMMU
  QTests passed 2 and 11. K230 DDR, watchdog, GSDMA and decompressor
  QTests passed 6, 7, 3 and 2. The existing RV32 E907FD regression suite
  passed 2 cases.
* D213 and D33x QTests passed 71 and 78 subtests, and the board functional
  suites passed all 9 and 19 cases with SDK fixtures. These include stock
  D213 Linux and RT-Thread NAND and D33x NAND, NOR, Falcon NOR and eMMC
  boots.
* Sphinx reported no diagnostics for this page. A strict full-tree check
  reports existing title underline warnings in the D126, D13x and D33x
  board chapters.

Remaining hardware questions
----------------------------

* C906 CMO address permission checks and cache effects, software TLB
  maintenance commands, MHRD, INSDE and CPUID still need review against
  the relevant core revision and board integration. C907FD THEADISAEE
  and UCME reset, write and permission behavior needs evidence specific
  to the application core.
* C906 MAEE covers the PPN and strongly ordered behavior. Cacheability,
  bufferability, shareability, full PA-width behavior, and the platform's
  system-map attributes need additional evidence and tests. The public
  RTL's PMU configuration selects eight programmable counters. ArtInChip
  counter count, event encodings, overflow delivery and the custom CSR
  aliases need hardware observations. The C906 manual and RTL describe
  MHPMCR/SHPMCR and their relationship to the PMD fields in MXSTATUS and
  SXSTATUS. Implementing just CSR readback would leave the corresponding
  counter-control behavior incomplete. C906 PMP WARL and physical-width
  behavior need dedicated observations.
* The C907FD Svpbmt test covers the page-table encoding and PBMTE
  control. A PTE with PBMT=IO does not feed the downstream MM alignment
  check for a RAM-backed mapping. The standard permits variation in
  unaligned-access behavior for that case. C907FD-specific PMU, FPU,
  PMP/Smepmp and memory-ordering corner cases remain to be measured.
  The SDK search found Andes PMA and the D33x real-time core SysMap.
  The application cores' region types and priority rules still need
  evidence before replacing the physical mapping approximation.
* Cross-build migration for the revised C906 configuration and direct
  comparisons with real C906/C907FD boards were outside this run.
