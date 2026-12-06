/* The ROM at 0, and while booting, the BIOS's variables at the start of the low work RAM (its stack is
   at the top). */
MEMORY
{
	rom (rx) : ORIGIN = 0x00000000, LENGTH = 512K
	low (rw) : ORIGIN = 0x00200000, LENGTH = 960K
}

SECTIONS
{
	.text : {
		KEEP(*(.vectors))
		*(.text .text.*)
		*(.rodata .rodata.*)
	} > rom
	.data : {
		*(.data .data.*)
	} > rom
	ASSERT(SIZEOF(.data) == 0, "the BIOS has no initialised variables")
	.bss (NOLOAD) : {
		___bss_start = .;
		*(.bss .bss.* COMMON)
		___bss_end = .;
	} > low
	/DISCARD/ : { *(.comment) *(.note*) }
}
