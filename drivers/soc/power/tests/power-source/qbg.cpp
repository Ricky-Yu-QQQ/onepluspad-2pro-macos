// SPDX-License-Identifier: BSD-2-Clause-Patent
// Link the real publisher to the same IOPMPowerSource mock as Erhai's test.
#include "../../PowerSource.cpp"
#include <cassert>
#include <cstring>

using namespace erhaipower;

static const OSDictionary *pack() {
    return dynamic_cast<const OSDictionary *>(published->psProperty("BatteryData"));
}
static uint64_t reading(const char *name) {
    const auto *number = dynamic_cast<const OSNumber *>(pack()->getObject(name));
    assert(number);
    return number->unsigned64BitValue();
}

int main() {
    IOService owner;
    auto b = PbmState{};
    b.layout = PbmLayoutSoccp;
    auto set = [&](int field, int32_t value) {
        b.valid |= pagani_bm_bit(field);
        b.value[field] = value;
    };
    set(PbmCapacity, 0);
    set(PbmVoltage, 4050000);
    set(PbmCurrent, -500000);
    set(PbmTemperature, 2520);
    set(PbmChargeCounter, 7800000);
    set(PbmUsbOnline, 0);
    set(PbmUsbVoltage, 5000000);
    set(PbmUsbCurrent, 900000);
    for (int field : {PbmCapacity, PbmVoltage, PbmCurrent, PbmTemperature, PbmChargeCounter,
                      PbmUsbOnline, PbmUsbVoltage, PbmUsbCurrent}) {
        auto bad = b;
        bad.valid &= ~pagani_bm_bit(field);
        assert(!publish(&owner, bad, {}, {}, 1));
    }
    for (int t : {-4000, -3995, -10000, 10000}) {
        auto bad = b;
        bad.value[PbmTemperature] = t;
        assert(!publish(&owner, bad, {}, {}, 1));
    }
    for (int s : {-1, 10001}) {
        auto bad = b;
        bad.value[PbmCapacity] = s;
        assert(!publish(&owner, bad, {}, {}, 1));
    }
    for (int field : {PbmChargeCounter, PbmVoltage, PbmUsbVoltage, PbmUsbOnline, PbmCurrent, PbmUsbCurrent}) {
        auto bad = b;
        bad.value[field] = INT32_MIN;
        assert(!publish(&owner, bad, {}, {}, 1));
    }
    assert(!published && !getPMRootDomain()->emergencies);

    set(PbmUsbOnline, 1);
    for (int soc : {9950, 10000}) {
        set(PbmCapacity, soc);
        assert(publish(&owner, b, {}, {}, 10));
        assert(published->isCharging() && published->externalConnected());
        assert(reading("StateOfCharge") == 100 && reading("AverageCurrent") == 500);
        assert(reading("RemainingCapacity") == 7800 && reading("DesignCapacity") == 8000);
        assert(!pack()->getObject("FullyCharged") && !published->psProperty("FullyCharged"));
        assert(!pack()->getObject("CycleCount"));
        assert(!published->psProperty("AdapterDetails") && !published->psProperty("AppleRawAdapterDetails"));
        const auto p = mapPower(b, {}, {}, 10);
        assert(!p.full && !p.contractKnown && !p.watts && !p.ma && !p.description);
        assert(p.systemPowerInMw == 4500 && p.batteryPowerMw == 2025 && p.systemLoadMw == 2475);
    }
    // OPLUS_CHARGER_COUNTER is in uAh. Keep the reported SOC independent.
    const struct { int uah; uint64_t mah; } readings[] = {
        {1500499, 1500}, {1500500, 1501}, {1500501, 1501}, {8400499, 8400},
    };
    for (const auto &[charge, mah] : readings) {
        set(PbmChargeCounter, charge);
        assert(publish(&owner, b, {}, {}, 11));
        assert(reading("RemainingCapacity") == mah && reading("AppleRawCurrentCapacity") == mah);
        const auto *raw = dynamic_cast<const OSNumber *>(published->psProperty("AppleRawCurrentCapacity"));
        assert(raw && raw->unsigned64BitValue() == mah && reading("StateOfCharge") == 100);
    }
    for (int charge : {8400500, 8400999, INT32_MAX}) {
        set(PbmChargeCounter, charge);
        assert(!publish(&owner, b, {}, {}, 12));
    }
    set(PbmChargeCounter, 7800000);
    uint8_t request[16], response[528] = {};
    ivy_cycle_request(request);
    assert(pbat_le32(request) == 32778 && pbat_le32(request + 4) == 1);
    assert(pbat_le32(request + 8) == 0x10000 && pbat_le32(request + 12) == 512);
    memcpy(response, request, 12);
    for (unsigned n : {0u, 28u, 33u, 516u}) {
        pbat_put32(response + 524, n);
        assert(!ivy_read_cycles(&b, response, 528));
    }
    pbat_put32(response + 524, 32);
    pbat_put32(response + 36, 7699);  // learned FCC is not the cycle count
    assert(!ivy_read_cycles(&b, response, 527) && !ivy_read_cycles(&b, response, 529));
    for (unsigned n : {0u, 4u, 8u}) {
        response[n] ^= 1;
        assert(!ivy_read_cycles(&b, response, 528));
        response[n] ^= 1;
    }
    pbat_put32(response + 40, UINT32_MAX);
    assert(!ivy_read_cycles(&b, response, 528) && !pagani_bm_has(&b, PbmCycles));
    for (unsigned n : {0u, 63u}) {
        pbat_put32(response + 40, n);
        assert(ivy_read_cycles(&b, response, 528));
        assert(publish(&owner, b, {}, {}, 2000) && reading("CycleCount") == n);
        pbat_put32(response + 524, 512);
    }
    b.valid &= ~pagani_bm_bit(PbmCycles);
    set(PbmCurrent, 250000);
    set(PbmUsbCurrent, -50000);
    assert(publish(&owner, b, {}, {}, 4000) && reading("CycleCount") == 63);
    auto p = mapPower(b, {}, {}, 4000);
    assert(!p.charging && p.batteryPowerMw == -1013 && !p.systemCurrentInMa);
    set(PbmUsbOnline, 0);
    set(PbmChargeCounter, 150000);
    set(PbmCapacity, 200);
    assert(publish(&owner, b, {}, {}, 6000));
    assert(published->atCriticalLevel() && getPMRootDomain()->emergencies == 1);
    invalidate();
    assert(!published->psProperty("AdapterDetails"));
    return 0;
}
