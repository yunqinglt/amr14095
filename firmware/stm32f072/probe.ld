ENTRY(Reset_Handler)
MEMORY {
    FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 60K
    RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 16K
}
/* Two 2 KiB erase pages on the STM32F072x8. No ELF section writes them. */
_settings_page0 = ORIGIN(FLASH) + LENGTH(FLASH);
_settings_page1 = _settings_page0 + 2K;
SECTIONS {
    .text : {
        KEEP(*(.vectors))
        *(.text*) *(.rodata*)
    } > FLASH
    .mailbox (NOLOAD) : { KEEP(*(.mailbox)) } > RAM
    .data : {
        . = ALIGN(4); _sdata = .;
        *(.data*)
        . = ALIGN(4); _edata = .;
    } > RAM AT> FLASH
    _sidata = LOADADDR(.data);
    .bss (NOLOAD) : {
        . = ALIGN(4); _sbss = .;
        *(.bss*) *(COMMON)
        . = ALIGN(4); _ebss = .;
    } > RAM
    /DISCARD/ : { *(.comment) *(.ARM.exidx*) *(.ARM.extab*) }
}
