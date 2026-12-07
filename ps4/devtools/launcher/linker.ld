/* Flat payload layout: code first (entry function at offset 0), then read-only data. No writable sections:
   the payload keeps all state on the stack (see launcher.c). Converted with llvm-objcopy -O binary. */
ENTRY(payload_main)
SECTIONS
{
    . = 0;
    .text : { *(.text.start) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.data .data.*) *(.bss .bss.*) *(.dynamic) *(.got*) *(.interp) }
}
