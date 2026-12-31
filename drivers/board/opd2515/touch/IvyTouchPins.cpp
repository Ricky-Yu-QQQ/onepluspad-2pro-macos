// SPDX-License-Identifier: BSD-2-Clause-Patent
// Stock Ivy enables Goodix HBP. Observe what firmware left on SE4 without attempting a transfer.
#include <IOKit/IOService.h>
#include <TouchSpi.h>
#include "IvyTouchBoard.h"
#include "IvyTouchPins.h"

class IvyTouchPins : public IOService {
    OSDeclareDefaultStructors(IvyTouchPins)
public:
    bool start(IOService *provider) override;
};

OSDefineMetaClassAndStructors(IvyTouchPins, IOService)

bool IvyTouchPins::start(IOService *provider)
{
    using namespace ivy;
    if (!IOService::start(provider)) return false;
    Sample data[Count]{};
    if (!snapshot<sm8750touch::Pin>(pins, sm8750tlmm::activeReservedRanges(), data)) {
        IOService::stop(provider);
        return false;
    }
    const char *const names[Count] = {"MISO", "MOSI", "CLK", "CS", "IRQ", "RESET"};
    for (unsigned i = 0; i < Count; ++i) {
        const Sample &s = data[i];
        char value[128];
        snprintf(value, sizeof value, "gpio%u ctl=0x%x io=0x%x intr=0x%x mux=%u egpio-away=%u ap-irq=%u",
                 pins[i], s.control, s.io, s.interrupt, s.function(), unsigned(s.egpioAway()),
                 unsigned(sm8750irq::tlmm::foreignEnabled(s.interrupt)));
        setProperty(names[i], value);
    }
    setProperty("ResetDrivenHigh", data[Reset].outputHigh());
    setProperty("IrqPadLow", !(data[Irq].io & 1u));
    registerService();
    return true;
}
