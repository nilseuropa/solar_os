/* Native RISC-V providers register their private exception frames and run
 * static constructors explicitly after binding the versioned host services. */
SECTIONS
{
  .eh_frame : ALIGN(4)
  {
    __module_eh_start = .;
    KEEP(*(.eh_frame .eh_frame.*))
    LONG(0);
    __module_eh_end = .;
  }
}
INSERT AFTER .rodata;

SECTIONS
{
  .solaros_init_array : ALIGN(4)
  {
    __module_ctor_start = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array .ctors .ctors.*))
    __module_ctor_end = .;
  }
  .solaros_fini_array : ALIGN(4)
  {
    __module_dtor_start = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
    KEEP(*(.fini_array .dtors .dtors.*))
    __module_dtor_end = .;
  }
}
INSERT AFTER .data;
