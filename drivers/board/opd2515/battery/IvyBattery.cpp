// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read the built-in QBG on the stock SoCCP edge. The charger remains entirely firmware-owned.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <libkern/c++/OSSymbol.h>
#include <Sm8750AdspContract.h>
#include "IvyGauge.h"
#include "PowerSource.h"

class IvyBattery : public IOService {
    OSDeclareDefaultStructors(IvyBattery)
    IOLock *lock = nullptr;
    thread_call_t work = nullptr;
    Sm8750AdspChannel *channel = nullptr;
    ivy::Gauge gauge = {};

    static uint64_t nowMs() {
        uint64_t ns;
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        return ns / 1000000;
    }

    // Lock held. The registration callback can arrive before channel is returned.
    void signal() {
        if (channel && !gauge.stopped && !gauge.paused) thread_call_enter(work);
    }
    static void link(void *ctx, int up) {
        auto &self = *static_cast<IvyBattery *>(ctx);
        IOLockLock(self.lock);
        self.gauge.link(up != 0);
        self.signal();
        IOLockUnlock(self.lock);
    }
    static void receive(void *ctx, const uint8_t *data, uint32_t length) {
        auto &self = *static_cast<IvyBattery *>(ctx);
        IOLockLock(self.lock);
        if (self.gauge.receive(data, length, nowMs())) self.signal();
        IOLockUnlock(self.lock);
    }
    static void dispatch(thread_call_param_t ctx, thread_call_param_t) {
        static_cast<IvyBattery *>(ctx)->run();
    }

    // The callout is serialized. Every state change and timer arm is under the same
    // lock. Only this callout publishes. Never hold the messaging lock over IOKit.
    void run() {
        using ivy::Gauge;
        Gauge::Work request = {};
        IOLockLock(lock);
        for (;;) {
            const auto now = nowMs();
            const auto job = gauge.next(now, request);
            if (job == Gauge::Park) break;
            if (job == Gauge::Delay) {
                uint64_t deadline;
                clock_interval_to_deadline(request.delayMs, kMillisecondScale, &deadline);
                thread_call_enter_delayed(work, deadline);
                break;
            }
            if (job == Gauge::Send) {
                if (sm8750_adsp_send(channel, request.bytes, request.length)) gauge.refused(now);
                continue;
            }
            if (job == Gauge::Clear) {
                IOLockUnlock(lock);
                erhaipower::invalidate();
                IOLockLock(lock);
                continue;
            }
            const PbmState snapshot = gauge.battery;
            IOLockUnlock(lock);
            bool critical = false;
            const bool ok = erhaipower::publish(this, snapshot, {}, {}, now, &critical);
            IOLockLock(lock);
            if (gauge.finish(request, ok, critical)) {
                IOLockUnlock(lock);
                erhaipower::reportEmergency();
                IOLockLock(lock);
            }
        }
        IOLockUnlock(lock);
    }

public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        lock = IOLockAlloc();
        if (!lock) return false;
        work = thread_call_allocate_with_options(dispatch, this, THREAD_CALL_PRIORITY_KERNEL, THREAD_CALL_OPTIONS_ONCE);
        if (!work) { IOLockFree(lock); lock = nullptr; return false; }
        static const Sm8750AdspClient client = {link, receive};
        // qcom_glink_native.c:1838-1839 uses five 1 KiB nonempty intents for an
        // endpoint without qcom,intents. Battery replies are 24 or 528 bytes.
        auto *ch = sm8750_adsp_channel("PMIC_RTR_SOCCP_APPS", 1024, 5, 0, &client, this);
        if (!ch) {
            thread_call_free(work);
            IOLockFree(lock);
            lock = nullptr;
            return false;
        }
        retain(); // kernel-lifetime channel registration, as in ErhaiPower
        setProperty("IOPlatformSleepAction", 80000u, 32);
        setProperty("IOPlatformWakeAction", 80000u, 32);
        IOLockLock(lock);
        channel = ch;
        signal();
        IOLockUnlock(lock);
        registerService();
        return true;
    }

    IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *a, void *b, void *c, void *d) override {
        const bool sleep = name && name->isEqualTo("IOPlatformSleepAction");
        if (lock && (sleep || (name && name->isEqualTo("IOPlatformWakeAction")))) {
            IOLockLock(lock);
            if (!gauge.stopped) {
                gauge.sleep(sleep);
                if (sleep) thread_call_cancel(work);
                else signal();
            }
            IOLockUnlock(lock);
            return kIOReturnSuccess;
        }
        return IOService::callPlatformFunction(name, wait, a, b, c, d);
    }

    void stop(IOService *provider) override {
        if (lock) {
            IOLockLock(lock);
            gauge.stop();
            IOLockUnlock(lock);
            thread_call_cancel_wait(work);
            erhaipower::invalidate();
        }
        IOService::stop(provider);
    }
};
OSDefineMetaClassAndStructors(IvyBattery, IOService)
