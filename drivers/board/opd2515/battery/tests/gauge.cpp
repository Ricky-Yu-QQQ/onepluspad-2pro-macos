// SPDX-License-Identifier: BSD-2-Clause-Patent
// A real SoCCP codec and AppleSmartBattery publisher, with one synthetic awake clock.
#include "IvyGauge.h"
#include "PowerSource.cpp"
#include <cassert>
#include <cstring>

using ivy::Gauge;
struct Fixture {
    Gauge g = {};
    Gauge::Work job = {};
    uint64_t time = 42;
    uint8_t reply[24] = {};

    Gauge::Job next() { return g.next(time, job); }
    void up() { g.link(true); assert(next() == Gauge::Clear); }

    bool answer(int value, unsigned delta = 0) {
        assert(job.length == 24 && pbat_le32(job.bytes) == 32778);
        const auto op = pbat_le32(job.bytes + 8);
        assert((op == 0x301 || op == 0x30 || op == 0x32) && !pbat_le32(job.bytes + 20));
        memcpy(reply, job.bytes, 12);
        pbat_put32(reply + 12, pbat_le32(job.bytes + 16));
        pbat_put32(reply + 16, value);
        time += delta;
        return g.receive(reply, sizeof reply, time);
    }
    void read() {
        for (int value : {200, 3650000, 311000, 2210, 160000, 0, 0, 0}) {
            assert(next() == Gauge::Send);
            assert(answer(value, 2));
            assert(!g.receive(reply, sizeof reply, time));  // duplicate
        }
        assert(next() == Gauge::Publish);
    }
    void countRequest() {
        assert(next() == Gauge::Send && job.length == 16 && pbat_le32(job.bytes + 8) == 0x10000);
    }
    bool count(unsigned delta) {
        uint8_t response[528] = {};
        pbat_put32(response, 32778);
        pbat_put32(response + 4, 1);
        pbat_put32(response + 8, 0x10000);
        pbat_put32(response + 40, 63);
        pbat_put32(response + 524, 32);
        time += delta;
        return g.receive(response, 528, time);
    }
};

static void cadence()
{
    Fixture f;
    assert(f.next() == Gauge::Park);
    f.up();
    f.read();
    assert(!pagani_bm_has(&f.g.battery, PbmCycles));
    f.countRequest();
    assert(f.count(499));
    assert(f.next() == Gauge::Delay && f.job.delayMs == 4501);
    f.time += 4501;
    f.read();
    assert(pagani_bm_has(&f.g.battery, PbmCycles) && f.g.battery.value[PbmCycles] == 63);
    assert(f.next() == Gauge::Delay && f.job.delayMs == 5000);
    f.g.sleep(true);
    f.time += 9 * 3600 * 1000;
    assert(f.next() == Gauge::Park);
    f.g.sleep(false);
    assert(f.next() == Gauge::Clear);
    f.read();
    f.countRequest();
    assert(!f.count(500));
    assert(f.next() == Gauge::Delay && f.job.delayMs == 4500);
    f.time += 4500;
    assert(!f.count(1));
    f.read();
    assert(f.next() == Gauge::Delay);
}

static void blocked()
{
    Fixture f;
    f.up();
    assert(f.next() == Gauge::Send);
    assert(f.next() == Gauge::Delay && f.job.delayMs == 2500);
    // Transport accepted but did not obtain an intent before expiry. No overlapping GET.
    f.time += 2500;
    assert(f.next() == Gauge::Clear && f.next() == Gauge::Park);
    f.g.sleep(true);
    f.g.sleep(false);
    assert(f.next() == Gauge::Clear && f.next() == Gauge::Park);
    assert(f.answer(111, 9000));
    f.read();
    assert(f.g.battery.value[PbmCapacity] == 200);
    f.countRequest();
    f.g.sleep(true);
    assert(!f.count(50) && f.next() == Gauge::Park);
    f.g.sleep(false);
    assert(f.next() == Gauge::Clear);
    f.read();
    assert(f.next() == Gauge::Delay);

    f.g.link(false);
    assert(f.next() == Gauge::Clear && f.next() == Gauge::Park);
    f.up();
    assert(f.next() == Gauge::Send);
    f.g.sleep(true);
    assert(f.next() == Gauge::Park);
    assert(f.answer(7777));
    f.g.sleep(false);
    assert(f.next() == Gauge::Clear && f.next() == Gauge::Send);
    f.g.refused(f.time);  // never queued, so there cannot be a late response
    assert(f.next() == Gauge::Clear && f.next() == Gauge::Delay);
    f.time += f.job.delayMs;
    assert(f.next() == Gauge::Send && f.answer(1, 2500)); // reply wins race with the timer
    assert(f.next() == Gauge::Clear);
    f.read();
    assert(f.g.battery.value[PbmCapacity] == 200);
}

static void interruptedPublication()
{
    using namespace erhaipower;
    IOService owner;
    for (unsigned transition = 0; transition < 5; ++transition) {
        Fixture f;
        f.up();
        f.read();
        bool critical = false;
        const bool ok = publish(&owner, f.g.battery, {}, {}, f.time, &critical);
        assert(ok && critical && !getPMRootDomain()->emergencies);
        if (transition == 0) f.g.link(false);
        if (transition == 1) { f.g.link(false); f.g.link(true); }
        if (transition == 2) f.g.sleep(true);
        if (transition == 3) f.g.stop();
        if (f.g.finish(f.job, ok, critical)) reportEmergency();
        if (transition < 4) {
            assert(!getPMRootDomain()->emergencies);
            if (transition == 2) f.g.sleep(false);
            if (transition == 3) {
                f.g.link(true);
                assert(f.next() == Gauge::Park);
            } else assert(f.next() == Gauge::Clear);
            invalidate();
        } else assert(getPMRootDomain()->emergencies == 1);
    }
}

int main() {
    cadence();
    blocked();
    interruptedPublication();
}
