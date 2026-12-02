define d33x-rt-sample
  info registers pc sp mscratch mstatus mcause mepc mtval
  printf "PRCM CLK_R_CPU and reset entry:\n"
  x/2wx 0x08020180
  printf "CLIC3 and CLIC7 pending, enable, attribute and control bytes:\n"
  x/4bx 0x2080100c
  x/4bx 0x2080101c
  printf "MTIMECMP and MTIME low/high words:\n"
  x/2wx 0x20004000
  x/2wx 0x2000bff8
end

document d33x-rt-sample
Sample the halted E907 for comparison across PM entry, RT entry, pre-MIE
and vector stops. Select the RT hart before calling. Record mintstatus and
the vendor mexstatus CSR separately if your debug server exposes them.
end
