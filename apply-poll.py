#!/usr/bin/env python3
import re, sys, os
root = sys.argv[1] if len(sys.argv) > 1 else "."
d = os.path.join(root, "VoodooI2C/VoodooI2C/VoodooI2CController")
cpp = os.path.join(d, "VoodooI2CControllerDriver.cpp")
hpp = os.path.join(d, "VoodooI2CControllerDriver.hpp")
s = open(cpp).read()
h = open(hpp).read()
if "pollTransferStatus" in s:
    print("Ya aplicado, nada que hacer"); sys.exit(0)

# 1) transferencia por sondeo
old = re.compile(r"( *)nanoseconds_to_absolutetime\(1000000000, &abstime\);\n *clock_absolutetime_interval_to_deadline\(abstime, &deadline\);\n *sleep = command_gate->commandSleep\(&bus_device.command_complete, deadline, THREAD_INTERRUPTIBLE\);\n")
assert old.search(s), "No encuentro el bloque commandSleep"
new = """    if (is_interrupt_registered) {
        nanoseconds_to_absolutetime(1000000000, &abstime);
        clock_absolutetime_interval_to_deadline(abstime, &deadline);
        sleep = command_gate->commandSleep(&bus_device.command_complete, deadline, THREAD_INTERRUPTIBLE);
    } else {
        /* No PCI interrupt available: drive the transfer by polling the controller (up to ~1 s) */
        sleep = THREAD_TIMED_OUT;
        for (int i = 0; i < 20000; i++) {
            if (pollTransferStatus()) {
                sleep = THREAD_AWAKENED;
                break;
            }
            IODelay(50);
        }
    }
"""
s = old.sub(new, s, count=1)

# 2) funcion pollTransferStatus
func = """bool VoodooI2CControllerDriver::pollTransferStatus() {
    UInt32 status;

    if (!bus_device.awake)
        return true;

    status = readRegister(DW_IC_RAW_INTR_STAT);

    if (!readRegister(DW_IC_ENABLE) || !(status & ~DW_IC_INTR_ACTIVITY) || status == 0xFFFFFFFF)
        return false;

    status = readClearInterruptBits();

    if (status & DW_IC_INTR_TX_ABRT) {
        bus_device.command_error |= DW_IC_ERR_TX_ABRT;
        bus_device.status = STATUS_IDLE;
        bus_device.receive_outstanding = 0;
        writeRegister(0, DW_IC_INTR_MASK);
        return true;
    }

    if (status & DW_IC_INTR_RX_FULL)
        readFromBus();

    if (status & DW_IC_INTR_TX_EMPTY)
        transferMessageToBus();

    return ((status & DW_IC_INTR_STOP_DET) || bus_device.message_error) && (bus_device.receive_outstanding == 0);
}

"""
marker = "bool VoodooI2CControllerDriver::init(OSDictionary* properties) {"
assert marker in s, "No encuentro init()"
s = s.replace(marker, func + marker, 1)

# 3) start(): fallo de interrupcion no fatal
st = re.compile(r"    if \(startI2CInterrupt\(\) != kIOReturnSuccess\) \{\n(?:.*\n)*?        goto exit;\n    \}\n")
m = st.search(s)
assert m, "No encuentro el bloque startI2CInterrupt en start()"
diag = '        VI2C_DIAG("VI2C-fail-interrupt", 1);\n' if "VI2C_DIAG(" in m.group(0) else ""
blk = ("    if (startI2CInterrupt() != kIOReturnSuccess) {\n"
       "        /* Not fatal: fall back to polling transfers */\n" + diag +
       "        IOLog(\"%s::%s No interrupt available, using polling\\n\", getName(), bus_device.name);\n"
       "    }\n")
s = s[:m.start()] + blk + s[m.end():]

# 4) cabecera
ho = "    IOReturn prepareTransferI2C(VoodooI2CControllerBusMessage* messages, int* number);"
assert ho in h, "No encuentro prepareTransferI2C en el .hpp"
h = h.replace(ho, ho + "\n\n    /* Services the controller without an interrupt (polling fallback) */\n\n    bool pollTransferStatus();", 1)

open(cpp, "w").write(s)
open(hpp, "w").write(h)
print("Listo: parche aplicado")
