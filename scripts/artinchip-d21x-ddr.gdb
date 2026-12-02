define d21x-handshake
  printf "PC=%#lx PIR=%#x PGSR0=%#x\n", $pc, *(unsigned int *)0x18500004, *(unsigned int *)0x18500010
  printf "DDRC STAT=%#x DFIMISC=%#x DFISTAT=%#x SWCTL=%#x SWSTAT=%#x\n", *(unsigned int *)0x18400004, *(unsigned int *)0x184001b0, *(unsigned int *)0x184001bc, *(unsigned int *)0x18400320, *(unsigned int *)0x18400324
end

define d21x-lanes
  printf "ZQ0 control and status\n"
  x/4wx 0x18500180
  printf "DX0 and DX1 status\n"
  x/2wx 0x185001c4
  x/2wx 0x18500204
  printf "DX0 and DX1 BDLR0..4 and LCDLR0..2\n"
  x/8wx 0x185001cc
  x/8wx 0x1850020c
  printf "DX0GTR, DX1GTR and ACBDLR\n"
  x/wx 0x185001f0
  x/wx 0x18500230
  x/wx 0x18500034
end

define d21x-stage
  thbreak *$arg0
  continue
  if $pc != $arg0
    python raise gdb.GdbError('Unexpected stop before the requested PBP stage')
  end
  d21x-handshake
end

define d21x-ddr-linux
  d21x-stage 0x10551c
  d21x-stage 0x105526
  d21x-lanes
  d21x-stage 0x10556a
  d21x-stage 0x1055c8
  d21x-stage 0x1055d4
  d21x-lanes
end

define d21x-ddr-rtthread
  d21x-stage 0x1055b4
  d21x-stage 0x1055be
  d21x-lanes
  d21x-stage 0x105602
  d21x-stage 0x105660
  d21x-stage 0x10566c
  d21x-lanes
end

define d21x-clock-result
  thbreak *$arg0
  continue
  if $pc != $arg0
    python raise gdb.GdbError('Unexpected stop before the clock callback returned')
  end
  printf "PC=%#lx callback result=%#x ROM date bytes:\n", $pc, (unsigned int)$a0
  x/10cb 0x60
end
