//
//  VoodooI2CPCIController.cpp
//  VoodooI2C
//
//  Created by Alexandre on 02/08/2017.
//  Copyright © 2017 Alexandre Daoud. All rights reserved.
//

#include "VoodooI2CPCIController.hpp"

#define super VoodooI2CController
OSDefineMetaClassAndStructors(VoodooI2CPCIController, VoodooI2CController);

void VoodooI2CPCIController::configurePCI() {
    auto pci_device = physical_device.pci_device;
    IOByteCount offset;
    UInt32 reg;

    /*
     * Make sure I2C Controller is in D0 power state. Some 10th gen firmwares
     * leave the controller disabled and macOS does not set the power state on
     * initial boot.
     * Based on PR #246 (credit @startpenghubingzhou and @phu54321)
     */
    if (pci_device->extendedFindPCICapability(kIOPCIPowerManagementCapability, &offset)) {
        IOLog("%s::%s Setting PCI Power state D0\n", getName(), physical_device.name);
        reg = pci_device->extendedConfigRead32(offset + 4);
        reg = (reg & ~kPCIPMCSPowerStateMask) | kPCIPMCSPowerStateD0;
        pci_device->extendedConfigWrite32(offset + 4, reg);
    }

    pci_device->enablePCIPowerManagement(kPCIPMCSPowerStateD3);
    pci_device->setBusMasterEnable(true);
    pci_device->setMemoryEnable(true);
}

IOReturn VoodooI2CPCIController::getACPIDevice() {
    // Get ACPI device path
    OSObject* acpi_path_object = physical_device.pci_device->copyProperty(kACPIDevicePathKey);
    OSString* acpi_path = OSDynamicCast(OSString, acpi_path_object);
    if (!acpi_path) {
        OSSafeReleaseNULL(acpi_path_object);
        return kIOReturnError;
    }

    // Get ACPI device
    IORegistryEntry* entry = IORegistryEntry::fromPath(acpi_path->getCStringNoCopy());
    acpi_path->release();

    physical_device.acpi_device = OSDynamicCast(IOACPIPlatformDevice, entry);
    if (!physical_device.acpi_device) {
        OSSafeReleaseNULL(entry);
        return kIOReturnError;
    }

    return kIOReturnSuccess;
}

IOReturn VoodooI2CPCIController::setPowerState(unsigned long whichState, IOService* whatDevice) {
    if (whatDevice != this)
        return kIOPMAckImplied;

    if (whichState == 0) {  // index of kIOPMPowerOff state in VoodooI2CIOPMPowerStates
        if (physical_device.awake) {
            physical_device.awake = false;
            unmapMemory();
            IOLog("%s::%s Going to sleep\n", getName(), physical_device.name);
        }
    } else {
        if (!physical_device.awake) {
            configurePCI();
            if (mapMemory() != kIOReturnSuccess)
                IOLog("%s::%s Could not map memory\n", getName(), physical_device.name);
            skylakeLPSSResetHack();

            physical_device.awake = true;
            IOLog("%s::%s Woke up\n", getName(), physical_device.name);
        }
    }
    return kIOPMAckImplied;
}

void VoodooI2CPCIController::skylakeLPSSResetHack() {
    writeRegister((LPSS_PRIV_RESETS_FUNC | LPSS_PRIV_RESETS_IDMA), (LPSS_PRIV + LPSS_PRIV_RESETS));
}

bool VoodooI2CPCIController::start(IOService* provider) {
    if (!super::start(provider)) {
        return false;
    }

    physical_device.pci_device = OSDynamicCast(IOPCIDevice, provider);

    if (getACPIDevice() != kIOReturnSuccess) {
        IOLog("%s::%s Could not get ACPI device for PCI provider\n", getName(), physical_device.name);
        return false;
    }

    configurePCI();

    if (mapMemory() != kIOReturnSuccess) {
        IOLog("%s::%s Could not map memory\n", getName(), physical_device.name);
        return false;
    }

    skylakeLPSSResetHack();

    /* Diagnostic: expose controller state in ioreg */
    setProperty("VI2C-pci-cmd", (UInt64)physical_device.pci_device->configRead16(kIOPCIConfigCommand), 32);
    setProperty("VI2C-pci-bar0", (UInt64)physical_device.pci_device->configRead32(kIOPCIConfigBaseAddress0), 32);
    setProperty("VI2C-ctl-comp-type", (UInt64)readRegister(0xfc /* DW_IC_COMP_TYPE */), 32);
    setProperty("VI2C-ctl-lpss-reset", (UInt64)readRegister(LPSS_PRIV + LPSS_PRIV_RESETS), 32);

    if (publishNub() != kIOReturnSuccess) {
        IOLog("%s::%s Could not publish nub\n", getName(), physical_device.name);
        return false;
    }

    registerService();

    return true;
}

void VoodooI2CPCIController::stop(IOService* provider) {
    OSSafeReleaseNULL(physical_device.acpi_device);
    super::stop(provider);
}
