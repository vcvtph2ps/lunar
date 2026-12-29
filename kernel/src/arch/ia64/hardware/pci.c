#include <arch/ia64/io.h>
#include <common/assert.h>
#include <common/hardware/pci.h>

uint32_t pci_device_read_u32(pci_device_access_t* access, uint16_t offset) {
    assert(access != nullptr);
    assert((offset & 0xfffc) == offset);

    if(access->ecam_window == nullptr && access->segment != 0) {
        arch_panic("PCI: Attempted to read from device with no ECAM window\n");
    }

    return arch_io_mem_read_u32(((uintptr_t) access->ecam_window) + offset);
}

void pci_device_write_u32(pci_device_access_t* access, uint16_t offset, uint32_t value) {
    assert(access != nullptr);
    assert((offset & 0xfffc) == offset);

    if(access->ecam_window == nullptr && access->segment != 0) {
        arch_panic("PCI: Attempted to write to device with no ECAM window\n");
    }

    arch_io_mem_write_u32(((uintptr_t) access->ecam_window) + offset, value);
}
