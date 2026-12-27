ENTRY(ProbeStart)
SECTIONS {
  . = 0x70000;
  .probe : { KEEP(*(.probe_entry)) *(.text*) *(.rodata*) }
  .unwanted : { *(.data*) *(.bss*) *(.got*) *(.rela*) *(.iplt*) }
  ASSERT(SIZEOF(.unwanted) == 0, "probe has writable globals or fixups")
  ASSERT(SIZEOF(.probe) <= 0x4000, "probe would exceed guarded code window")
  /DISCARD/ : { *(.comment*) *(.note*) *(.eh_frame*) }
}
