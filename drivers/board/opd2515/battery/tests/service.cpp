// SPDX-License-Identifier: BSD-2-Clause-Patent
// Actual driver, publisher and codec with an emulated channel, platform actions and timer.
#include "IvyBattery.cpp"
#include "PowerSource.cpp"
#include <cassert>
#include <cstring>

struct Sm8750AdspChannel {
    Sm8750AdspClient client;
    void *ctx;
    uint8_t last[24];
    unsigned count;
} peer;

extern "C" Sm8750AdspChannel *sm8750_adsp_channel(const char *name, uint32_t size, uint32_t intents,
                                                  int initiator, const Sm8750AdspClient *client, void *context) {
    assert(!strcmp(name, "PMIC_RTR_SOCCP_APPS") && size == 1024 && intents == 5 && !initiator);
    peer.client = *client;
    peer.ctx = context;
    peer.client.state(context, 1); // registration races the UP callback
    return &peer;
}
extern "C" int sm8750_adsp_send(Sm8750AdspChannel *ch, const void *data, uint32_t length) {
    assert(ch == &peer && (length == 16 || length == 24));
    memcpy(peer.last, data, length);
    const auto op = pbat_le32(peer.last + 8);
    assert(op == 0x30 || op == 0x32 || op == 0x301 || op == 0x10000);
    ++peer.count;
    return 0;
}

static IvyBattery service;
static void power(bool sleep) {
    const OSSymbol key(sleep ? "IOPlatformSleepAction" : "IOPlatformWakeAction");
    assert(!service.callPlatformFunction(&key, false, nullptr, nullptr, nullptr, nullptr));
}
static void answer(int value) {
    uint8_t data[24] = {};
    memcpy(data, peer.last, 12);
    memcpy(data + 12, peer.last + 16, 4);
    pbat_put32(data + 16, value);
    peer.client.receive(peer.ctx, data, sizeof data);
}
static void interrupted() {
    IOPMPowerSource::onUpdate = nullptr;
    peer.client.state(peer.ctx, 0);
}
static void sample(int soc) {
    for (int v : {soc, 3800000, 200000, 2500, soc * 800, 0, 0, 0}) {
        answer(v);
        dispatchDue();
    }
}

int main() {
    IOService provider;
    assert(service.start(&provider) && service.registered_);
    dispatchDue();
    assert(peer.count == 1 && call.due == uptime + 2500);
    power(true);
    assert(!call.due);
    uptime += 32400000;
    answer(42);
    assert(!call.due && peer.count == 1);
    power(false);
    dispatchDue();
    assert(peer.count == 2);
    IOPMPowerSource::onUpdate = interrupted;
    sample(200);
    assert(!getPMRootDomain()->emergencies);
    if (call.due) dispatchDue();
    assert(!call.due && peer.count == 9);
    using erhaipower::published;
    assert(published && published->psProperty("TelemetryValid") == kOSBooleanFalse);
    peer.client.state(peer.ctx, 1);
    dispatchDue();
    sample(7300);
    assert(published->psProperty("TelemetryValid") == kOSBooleanTrue);
    assert(pbat_le32(peer.last + 8) == 0x10000 && call.due == uptime + 500);
    uptime += 500;
    dispatchDue();
    assert(call.due == uptime + 4500);
    power(true);
    assert(!call.due);
    power(false);
    dispatchDue();
    const unsigned count = peer.count;
    service.stop(&provider);
    answer(15);
    peer.client.state(peer.ctx, 1);
    power(false);
    assert(!call.due && peer.count == count && published->psProperty("TelemetryValid") == kOSBooleanFalse);
}
