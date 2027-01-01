// SPDX-License-Identifier: BSD-2-Clause-Patent
// piano's audio DSP (ADSP, LPASS), which runs the charger firmware. UniXNU-sheng's AdspProbe.cpp (SM8550, hardware-verified there;
// UPSTREAM) with SM8750's addresses and two changes: the secure calls go through Sm8750Scm (Adreno830, MIT: the SM8750 wait-queue
// protocol, verified there for the GPU's PAS), and there is a console line at every stage.
//
// The bring-up is sheng's: our SMP2P item, the doorbells, the AOSS load_state "adsp", the lcx/lmx proxy votes, the DTB image (PAS 36)
// and the DSP image (PAS 1), "ready" on SMP2P, then GLINK and the IPC router. A DSP that is running already is left alone.
//
// Devicetree facts (piano's live DT, out/inputs/sm8750-boot.dtb): remoteproc@6800000 (qcom,sm8750-adsp-pas), firmware
// qcom/sm8750/piano/adsp.mdt and adsp_dtb.mdt (from modem_a image/, split into .bNN), carveouts adspslpi 0xb8200000 + 0x5780000 and
// q6-adsp-dtb 0x9ed80000 + 0x80000 (both outside XNU's RAM window at 0x8c0000000); proxy power domains lcx and lmx and the AOSS
// load_state "adsp"; SMEM 0x81d00000 + 0x200000 with TCSR mutex 3 (hwlock@1f40000, stride 0x1000); smp2p-adsp items 443 (in) and 429
// (out), remote pid 2, entries "master-kernel" (bit 0 stop) and "slave-kernel" (fatal 0, ready 1, handover 2, stop ack 3); IPCC
// mailbox@406000: LPASS client 3 with signal 0 GLINK and 2 SMP2P, AOP client 0 signal 0; GLINK items 478 (descriptor), 479 (our FIFO),
// 480 (the DSP's FIFO); AOSS message RAM 0xc300000 + 0x400. PAS ids 1 and
// 36 (0x24) as Linux's SM8750 ADSP resource and sheng.
//
// Design (sheng's): one kernel thread owns every step and all protocol state. The thread waits on an event with a deadline for each
// step (QMP 1 s per phase, RPMh 100 ms, DSP ready 5 s); afterwards it sleeps until a doorbell's interrupt, a client's send or a
// reply's deadline. No lock is held across a wait. Clients (Sm8750Adsp.h) register channels and queue sends from any thread; their
// callbacks run on this thread. SMEM is read only inside the APPS partitions and the global one (other partitions may be closed to
// the HLOS: a whole-SMEM read on the 13T faulted).
//
// Bring-up steps (Sm8750AdspStage 3..18) are announced with "step N (...): begin" before they touch anything and "step N done" after,
// and every secure call has a line before and after it, so a hang names its access.
#include <IOKit/IOLib.h>
#include <LogLine.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <kern/clock.h>
#include <libkern/crc.h>
#include <sys/errno.h>
#include <stdarg.h>
#define SM8750_SCM_LOCK_KERNEL 1
#include <Sm8750ScmLock.h>
#include <Sm8750RpmhVote.h>
extern "C" {
boolean_t pmap_valid_address(uint64_t addr);
void erhai_adsp_charger_transport_lost(void);
void erhai_adsp_publish_irq(bool attached, uint32_t spi);
// Resolve ArmCpu SPI exports as direct kernel imports (same pattern as Sm8750Video and Sm8750Gpu).
IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                           uint32_t *readback, uint64_t *router);
IOReturn armcpu_spi_set_enabled(uint32_t intid, bool enabled);
void sm8750_rpmh_adsp_handover(void);
extern volatile uint32_t sm8750_aoss_qmp_owner;
uint32_t sm8750_soccp_dstate(void);
int sm8750_sdam_read8(uint16_t ppid, uint8_t reg, uint8_t *val);
int sm8750_sdam_write8(uint16_t ppid, uint8_t reg, uint8_t val);
kern_return_t sm8750_rpmh_proxy_arc(uint32_t voter, uint32_t addr, uint32_t level);
#include "CmdDbCopy.h"
#include "QcomMdt.h"
#include "QcomQmp.h"
#include "QcomSmem.h"
#include "QcomSmp2p.h"
#include "Sm8750Scm.h"
#include "Sm8750Adsp.h"
#include "AdspHealth.h"
#include "AdspRails.h"
#include "ErhaiAdspBoard.h"
#include <arm64/sm8750_ipcc.h>
}

#include "AdspQmp.h"
#include "AdspDoorbells.h"
#include "AdspEdges.h"
#if defined(XNU_SOC_SM8845)
#include "AlorSoccp.h"
#endif

namespace {
// IPCC (inter-processor doorbells; Linux drivers/mailbox/qcom-ipcc.c): a doorbell id is client << 16 | signal.
constexpr uint32_t kIpccConfig = 0x08, kIpccClearOnRecvRd = 1u << 0;
constexpr uint32_t kIpccSend = 0x0c, kIpccRecvId = SM8750_IPCC_RECV_ID;
constexpr uint32_t kIpccRecvEnable = 0x14, kIpccRecvDisable = 0x18, kIpccRecvClear = SM8750_IPCC_RECV_SIGNAL_CLEAR;
constexpr uint32_t kIpccNone = SM8750_IPCC_NO_PENDING_IRQ;
constexpr uint32_t kIpccIntid = SM8750_IPCC_INTID, kIpccSpi = kIpccIntid - 32u;
constexpr uint64_t kSmem = ERHAI_ADSP_SMEM, kSmemSize = ERHAI_ADSP_SMEM_SIZE, kMutex = ERHAI_ADSP_MUTEX;
constexpr uint64_t kIpcc = ERHAI_ADSP_IPCC, kAoss = ERHAI_ADSP_AOSS;
static_assert(kIpcc == SM8750_IPCC_PHYS, "IPCC window must match the XNU sleep path");
constexpr uint64_t kAdspBase = ERHAI_ADSP_IMAGE_BASE, kAdspSize = ERHAI_ADSP_IMAGE_SIZE;
constexpr uint64_t kDtbBase = ERHAI_ADSP_DTB_BASE, kDtbSize = ERHAI_ADSP_DTB_SIZE;
constexpr uint32_t kPasAdsp = 1, kPasDtb = 36, kItemCrash = 423, kItemGaugeAuth = 418;
constexpr uint32_t kFatal = 1u << 0, kReady = 1u << 1, kHandover = 1u << 2;
// Six channels: IPCRTR and the board's power channel, then the clients' (Sm8750AdspContract.h).
constexpr unsigned kClients = SM8750_ADSP_CHANNELS, kQueue = 16;
static_assert(kClients <= QCOM_GLINK_MAX_CHANNELS, "a GLINK channel per client slot");
constexpr uint32_t kSlowCallbackMs = 20;
constexpr uint32_t kReplyTrackMs = 2000;

int gCurrent;   // the step begun last

struct Window {IOMemoryMap *map; volatile uint8_t *va;};
bool mapWindow(Window &w, uint64_t base, uint64_t size, IOOptionBits cache = kIOMapInhibitCache) {
    if (w.va) return true;
    IODeviceMemory *memory = IODeviceMemory::withRange(base, size);
    w.map = memory ? memory->map(kIOMapAnywhere | cache) : nullptr;
    if (memory) memory->release();
    w.va = w.map ? reinterpret_cast<volatile uint8_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}
void unmap(Window &w) {if (w.map) w.map->release(); w = {};}
uint32_t rd(const Window &w, uint64_t at) {return *reinterpret_cast<volatile uint32_t *>(w.va + at);}
void wr(const Window &w, uint64_t at, uint32_t value) {*reinterpret_cast<volatile uint32_t *>(w.va + at) = value; __asm__ volatile("dsb sy" ::: "memory");}

// ---- status and log ----
volatile int32_t gStage, gSlaveBits = -1;
volatile uint32_t gRestarts;
char gText[96];   // the firmware that failed, the crash reason or the channels nobody serves

void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    erhai_log::vlogf("ErhaiAdsp: ", fmt, ap);
    va_end(ap);
}
void recordStage(int value) {
    __atomic_store_n(&gStage, value, __ATOMIC_RELEASE);
    say("step %d done: %s", value, sm8750_adsp_stage_name(value));
}
void stage(int value) {
    recordStage(value);
    sm8750_adsp_publish_health();
}
void fail(int step, int error) {
    __atomic_store_n(&gStage, -step, __ATOMIC_RELEASE);
    sm8750_adsp_publish_health();
    say("FAILED at step %d (%s): error %d%s%s", step, sm8750_adsp_stage_name(step), error, gText[0] ? ", " : "", gText);
}
// A step that touches hardware is announced before it starts.
void begin(int step, const char *detail) {
    gCurrent = step;
    say("step %d (%s): begin%s%s", step, sm8750_adsp_stage_name(step), detail[0] ? ": " : "", detail);
}
void note(const char *prefix, const char *text) {
    size_t at = 0;
    for (; prefix[at] && at < sizeof gText - 1; ++at) gText[at] = prefix[at];
    for (size_t i = 0; text[i] && at < sizeof gText - 1; ++i) gText[at++] = text[i];
    gText[at] = 0;
}

Window gSmemW, gMutex, gIpcc, gAoss;
QcomSmem gSmem;
QcomSmemPartition gPart;
QcomSmp2p gP2p;
AdspEdges gEdges;
volatile uint32_t gPending;
bool gDoorbellsOn;
volatile uint64_t gIrqCount, gIrqWakeups, gIrqFallbackTimeouts;

struct Message {
    uint32_t length;
    uint8_t data[SM8750_ADSP_MAX_MESSAGE];
#if defined(XNU_SOC_SM8845)
    AdspSession session;
#endif
};
}  // namespace

struct Sm8750AdspChannel {
    char name[QCOM_GLINK_NAME];
    uint32_t intent_size, intent_count;
    int initiator;
    Sm8750AdspClient client;
    void *context;
    uint8_t *storage;
    QcomGlinkChannel *glink;
    Message *queue;  // kQueue slots
    AdspQueue tx;
};

namespace {
Sm8750AdspChannel gClients[kClients];
uint32_t gClientCount;
IOLock *gClientLock;
Sm8750AdspHealth gPublished;  // under gClientLock
char gCrash[80];
AdspLinkTrack gLinkTrack;
volatile uint32_t gSlowCallbacks;
thread_t gThread;

// The client lock, made once whoever comes first (a client kext may register before Sm8750Power starts the DSP).
IOLock *clientLock() {
    IOLock *lock = __atomic_load_n(&gClientLock, __ATOMIC_ACQUIRE);
    if (lock) return lock;
    IOLock *fresh = IOLockAlloc(), *expected = nullptr;
    if (!fresh) return nullptr;
    if (__atomic_compare_exchange_n(&gClientLock, &expected, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return fresh;
    IOLockFree(fresh);
    return expected;
}
uint64_t nowMs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000;
}

// Only the DSP thread touches this bookkeeping. GPR's control commands (type 1) have replies; the continuously queued PCM
// READ/WRITE commands (type 4) must not keep the shared GLINK poll fast. Wire facts: Sm8750Audio/Sm8750Gpr.c and AudioSequence.c.
// These records observe successful publishes and matching receives; they never change a packet or a client's timeout/decision.
struct ReplyWait {Sm8750AdspChannel *channel; uint32_t token, port, opcode, answer; uint64_t sent;};
ReplyWait gReplyWait[kQueue];
uint32_t replyWord(const uint8_t *p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
bool replyHeader(const uint8_t *data, uint32_t length, uint32_t &header, uint32_t &size) {
    if (length < 24) return false;
    const uint32_t w = replyWord(data);
    header = ((w >> 4) & 15u) * 4; size = w >> 8;
    return !(w & 15u) && header >= 24 && header <= size && size <= length;
}
bool firstSpfQueued, firstSpfPublished;
unsigned spfTxEvents, spfLastValid, spfLastFit, spfLastAsked;
int spfLastResult;
bool isSpfQuery(const Sm8750AdspChannel *c, const uint8_t *data, uint32_t length) {
    return length >= 24 && !strcmp(c->name, "adsp_apps") && replyWord(data + 20) == 0x01001021;
}
void logReplyExpiredDiag(uint32_t opcode, uint32_t token, uint32_t port);
void replySent(Sm8750AdspChannel *c, const uint8_t *data, uint32_t length) {
    uint32_t header, size;
    if (strcmp(c->name, "adsp_apps") || !replyHeader(data, length, header, size) ||
        (replyWord(data + 4) & 0xffffu) != 0x0302u) return; // APPS -> ADSP
    const uint32_t opcode = replyWord(data + 20), token = replyWord(data + 16), port = replyWord(data + 8);
    if ((opcode >> 24) != 1) return;
    ReplyWait *free = nullptr;
    const uint64_t now = nowMs();
    for (auto &r : gReplyWait) {
        if (r.channel && now - r.sent >= kReplyTrackMs) r.channel = nullptr;
        if (r.channel == c && r.token == token && r.port == port) return; // a retry cannot renew a lost reply's fast budget
        if (!r.channel && !free) free = &r;
    }
    if (!free) return;
    uint32_t answer = 0x02001005u; // BASIC_RESULT includes the original opcode
    switch (opcode) {
    case 0x0100100cu: answer = 0x02001001u; break; // MEM_MAP
    case 0x0100100fu: answer = 0x02001002u; break; // PRM_REQUEST
    case 0x01001010u: answer = 0x02001003u; break; // PRM_RELEASE
    case 0x01001021u: answer = 0x02001007u; break; // GET_SPF_STATE
    }
    *free = {c, token, port, opcode, answer, now};
}
void replyReceived(Sm8750AdspChannel *c, const uint8_t *data, uint32_t length) {
    uint32_t header, size;
    if (strcmp(c->name, "adsp_apps") || !replyHeader(data, length, header, size) ||
        (replyWord(data + 4) & 0xffffu) != 0x0203u) return; // ADSP -> APPS
    const uint32_t opcode = replyWord(data + 20), token = replyWord(data + 16), port = replyWord(data + 12);
    for (auto &r : gReplyWait) {
        if (r.channel != c || r.token != token || r.port != port) continue;
        if (opcode == 0x02001005u) {
            if (size - header < 8 || replyWord(data + header) != r.opcode) continue;
        } else if (opcode != r.answer || size - header < 4) continue;
        r.channel = nullptr;
        return;
    }
}
uint32_t expireAndNextReplyMs(uint64_t now) {
    uint32_t nearest = UINT32_MAX;
    for (auto &r : gReplyWait) {
        if (!r.channel) continue;
        const uint64_t elapsed = now - r.sent;
        if (elapsed >= kReplyTrackMs) {
            const uint32_t op = r.opcode, tok = r.token, pt = r.port;
            r.channel = nullptr;
            logReplyExpiredDiag(op, tok, pt);
            continue;
        }
        const uint32_t left = uint32_t(kReplyTrackMs - elapsed);
        if (left < nearest) nearest = left;
    }
    return nearest;
}
// The DSP worker owns the live fields. Only its completed report crosses threads.
// The QRTR getters do not take the router lock.
void publishHealthLocked() {
    auto &h = gPublished;
    h = {};
    h.version = SM8750_ADSP_HEALTH_VERSION;
    h.stage = gStage;
    const int32_t bits = gSlaveBits;
    const uint32_t slave = bits < 0 ? 0 : (uint32_t)bits;
    h.fatal = (slave & kFatal) != 0;
    h.fatal_reports = gRestarts;
    h.link_generation = gLinkTrack.generation;
    h.dsp_up = adsp_health_dsp_up(h.stage, slave,
        gEdges.dsp.started && gEdges.dsp.bus.version_agreed && !gEdges.dsp.bus.broken, sm8750_qrtr_link_up());
#if defined(XNU_SOC_SM8845)
    for (unsigned i = 0; i < gClientCount; ++i) {
        const AdspQueue &q = gClients[i].tx;
        if (q.edge != &gEdges.soccp) continue;
        h.soccp_pmic = q.connected;
        h.charger_generation = q.powerGeneration;
        break;
    }
#else
    h.charger_pd = sm8750_qrtr_charger_pd(&h.charger_generation);
#endif
    strlcpy(h.crash, gCrash, sizeof h.crash);
}

uint8_t *allocIntent(uint32_t size) {return static_cast<uint8_t *>(IOMallocData(size));}
void freeIntent(uint8_t *data, uint32_t size) {IOFreeData(data, size);}
void intentEvent(void *, const QcomGlinkChannel *c, uint16_t cmd, uint16_t rcid,
                 uint32_t size, uint32_t granted, const char *reason) {
    static unsigned logged;
    if (logged >= 16) return;
    ++logged;
    say("[glink-intent] ev=%s ms=%llu ch=%s lcid=%u rcid=%u asked=%u intent_size=%u granted=%u reason=%s",
        cmd == QCOM_GLINK_RX_INTENT_REQ ? "intent-req" : "intent-ack", (unsigned long long)nowMs(),
        c ? c->name : "unknown", c ? c->lcid : 0, rcid, size, c ? c->intent_size : 0, granted, reason);
}

void wake(uint32_t bits) {
    __atomic_fetch_or(&gPending, bits, __ATOMIC_RELEASE);
    thread_wakeup_prim((event_t)(uintptr_t)&gPending, FALSE, THREAD_AWAKENED);
}

// Primary interrupt context (ArmCpu.cpp, before EOI): must not allocate, sleep or log.
// Mirrors Linux qcom_ipcc_irq_fn() (drivers/mailbox/qcom-ipcc.c): read RECV_ID, clear via
// RECV_SIGNAL_CLEAR, classify by client/signal and wake the receive thread.
void ipccPrimaryIrq(void *) {
    if (!gIpcc.va) return;
    __atomic_fetch_add(&gIrqCount, 1u, __ATOMIC_RELAXED);
    uint32_t bits = 0;
    for (;;) {
        const uint32_t id = rd(gIpcc, kIpccRecvId);
        if (id == kIpccNone) break;
        const uint32_t event = ipccEvent(id);
        if (!event) wr(gIpcc, kIpccRecvDisable, id); // mask unexpected firmware-enabled signal
        bits |= event;
        wr(gIpcc, kIpccRecvClear, id);
    }
    if (bits) wake(bits);
}


// Fallback hardware check used only when a bounded deadline expires without an interrupt.
uint32_t pollHardware() {
    uint32_t bits = 0;
    if (gDoorbellsOn) {
        for (unsigned n = 0; n < 32; ++n) {
            const uint32_t id = rd(gIpcc, kIpccRecvId);
            if (id == kIpccNone) break;
            wr(gIpcc, kIpccRecvClear, id);
            bits |= ipccEvent(id);
        }
        if (gEdges.pending()) bits |= kEvGlink;
    }
    return bits;
}

// Blocks until the IPCC interrupt or a client send wakes this thread; ms == 0 waits without a timer
// unless a tracked control command has a pending reply deadline.
uint32_t waitEvents(uint32_t ms) {
    const uint32_t replyLeft = expireAndNextReplyMs(nowMs());
    uint32_t waitMs = ms;
    if (replyLeft != UINT32_MAX && (!waitMs || replyLeft < waitMs)) waitMs = replyLeft;

    uint32_t bits = __atomic_exchange_n(&gPending, 0, __ATOMIC_ACQ_REL);
    if (gEdges.pending()) bits |= kEvGlink;
    if (bits) return bits;

    if (waitMs) {
        uint64_t deadline;
        clock_interval_to_deadline(waitMs, kMillisecondScale, &deadline);
        assert_wait_deadline((event_t)(uintptr_t)&gPending, THREAD_UNINT, deadline);
    } else {
        assert_wait((event_t)(uintptr_t)&gPending, THREAD_UNINT);
    }
    bits = __atomic_exchange_n(&gPending, 0, __ATOMIC_ACQ_REL);
    if (gEdges.pending()) bits |= kEvGlink;
    if (bits) {
        clear_wait(current_thread(), THREAD_AWAKENED);
        return bits;
    }
    const wait_result_t r = thread_block(THREAD_CONTINUE_NULL);
    bits = __atomic_exchange_n(&gPending, 0, __ATOMIC_ACQ_REL);
    if (gEdges.pending()) bits |= kEvGlink;
    if (r == THREAD_AWAKENED || bits) {
        __atomic_fetch_add(&gIrqWakeups, 1u, __ATOMIC_RELAXED);
        return bits;
    }
    // Bounded deadline expired without an interrupt: count once, inspect IPCC/GLINK once,
    // and remain interrupt-driven.
    const uint64_t n = __atomic_add_fetch(&gIrqFallbackTimeouts, 1u, __ATOMIC_RELAXED);
    bits = pollHardware();
    if ((n & (n - 1)) == 0)
        say("irq: timeout fallback #%llu (bits %#x irqs %llu wakeups %llu)",
            (unsigned long long)n, bits,
            (unsigned long long)__atomic_load_n(&gIrqCount, __ATOMIC_RELAXED),
            (unsigned long long)__atomic_load_n(&gIrqWakeups, __ATOMIC_RELAXED));
    expireAndNextReplyMs(nowMs());
    return bits ? bits : (kEvAop | kEvSmp2p | kEvGlink);
}

void ring(uint32_t client, uint32_t signal) {wr(gIpcc, kIpccSend, ipccId(client, signal));}
void kickAop(void *) {ring(kClientAop, kSignalGlinkQmp);}
void kickGlink(void *) {ring(kClientLpass, kSignalGlinkQmp);}
void kickSmp2p() {ring(kClientLpass, kSignalSmp2p);}

// ---- SMEM helpers (allocation under the TCSR hardware mutex) ----
bool lockSmem() {
    // The mutex is held only for the few writes of one allocation by whichever processor has it; it is tried a bounded number of times.
    for (unsigned i = 0; i < 1000; ++i) {
        wr(gMutex, 0, 1);
        if (rd(gMutex, 0) == 1) return true;
        IODelay(10);
    }
    return false;
}
void unlockSmem() {wr(gMutex, 0, 0);}
int allocItemIn(const QcomSmemPartition &part, uint16_t item, uint32_t size) {
    if (!lockSmem()) return -16;
    const int rc = qcom_smem_alloc(&gSmem, &part, item, size);
    unlockSmem();
    return rc == QcomSmemExists ? 0 : rc;
}
volatile uint32_t *smpItem(const QcomSmemPartition &part, uint16_t id) {
    return qcom_smem_words(&gSmem, &part, id, QCOM_SMP2P_ITEM_BYTES);
}

void readCrashReason(char *out, size_t capacity) {
    QcomSmemPartition global;
    uint32_t at = 0, size = 0;
    out[0] = 0;
    if (qcom_smem_partition(&gSmem, QCOM_SMEM_HOST_GLOBAL, QCOM_SMEM_HOST_GLOBAL, &global) ||
        qcom_smem_find(&gSmem, &global, kItemCrash, &at, &size) || !size)
        return;
    size_t n = 0;
    for (; n < capacity - 1 && n < size; ++n) {const char c = (char)gSmemW.va[at + n]; if (!c) break; out[n] = c >= 32 && c < 127 ? c : '.';}
    out[n] = 0;
}
void noteCrash() {
    char text[80];
    readCrashReason(text, sizeof text);
    if (text[0]) {note("crash: ", text); say("crash reason: %s", text);}
    strlcpy(gCrash, text, sizeof gCrash);
}

// 0, or the window that did not map.
int mapAll() {
    if (!mapWindow(gSmemW, kSmem, kSmemSize)) return 1;
    if (!mapWindow(gMutex, kMutex, 0x1000)) return 2;
    if (!mapWindow(gIpcc, kIpcc, SM8750_IPCC_SIZE)) return 3;
    if (!mapWindow(gAoss, kAoss, 0x1000)) return 4;
    gSmem = {gSmemW.va, (uint32_t)kSmemSize};
    return 0;
}

// What the boot stages left, reads only: the partition we share with the DSP, and whether the DSP runs already.
bool findDsp() {
    if (qcom_smem_partition(&gSmem, QCOM_SMEM_HOST_APPS, AdspPid, &gPart)) return false;
    QcomSmp2p view = {};
    if (!adsp_boot_input(&gSmem, &gPart, &view, &gSlaveBits)) return true;
    note("", "cannot confirm an idle DSP");
    return false;
}

void service(uint32_t bits);
void watchSoccp();

// ---- RPMh proxy votes ----
// Two rails, false when cmd-db lacks either.
bool rails(const char *first, Sm8750CmdDbArc &a, const char *second, Sm8750CmdDbArc &b) {
    uint8_t *db = sm8750CmdDbCopy();
    const bool found = !sm8750_cmd_db_arc(db, first, &a) && !sm8750_cmd_db_arc(db, second, &b);
    sm8750CmdDbFree(db);
    return found;
}
Sm8750CmdDbArc gLcx, gLmx;
AdspProxy gProxy;

// Apps RSC DRV-2 writes go through XNU's unified RPMh transport (sm8750_rpmh_write_batch).
int writeBatch(const uint32_t *addresses, const uint32_t *values, unsigned count, const char *why) {
    if (!count || count > 3) return -22;
    sm8750_rpmh_cmd batch[3];
    for (unsigned i = 0; i < count; ++i) batch[i] = {addresses[i], values[i], 1u};
    const int kr = sm8750_rpmh_write_batch(0u, batch, count);
    const int rc = kr == 0 ? 0 : kr == 6 ? -16 : kr == 49 ? -60 : -5;
    say("rsc: %s count %u value0 %u value1 %u via sm8750_rpmh_write_batch rc %d (kr %d)",
        why, count, values[0], count > 1 ? values[1] : 0, rc, kr);
    return rc;
}

int vote(uint32_t lcx, uint32_t lmx, const char *why) {
    const uint32_t addresses[] = {gLcx.addr, gLmx.addr};
    const uint32_t values[] = {lcx, lmx};
    return writeBatch(addresses, values, 2, why);
}

// ---- secure world calls (Sm8750Scm: INTERRUPTED, WAITQ_SLEEP polled, EBUSY) ----
Sm8750Scm gScm;
IOLock *gScmLock;
uint64_t nowUs(void *) {uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time(), &ns); return ns / 1000;}
void sleepUs(void *, uint32_t us) {if (us >= 1000) IOSleep(us / 1000); else IODelay(us);}
// The kernel-wide secure-call lock (package/include/Sm8750ScmLock.h, docs/scm-lock.md): Sm8750Gpu's word, imported (Sm8750Power.json
// names Sm8750Gpu as a library). Taken after our own SCM mutex around every yielding request, and once around each image's PAS
// sequence (startImage), so no other kext's secure call runs between init_image and auth_and_reset.
SM8750_SCM_KERNEL_LOCK(gScmShared, Sm8750ScmTagPower, "Sm8750Power");
void scmLock(void *) {IOLockLock(gScmLock); sm8750_scm_kernel_take(&gScmShared);}
void scmUnlock(void *) {sm8750_scm_kernel_give(&gScmShared); IOLockUnlock(gScmLock);}
const Sm8750ScmOps gScmOps = {nullptr, Sm8750ScmSmcInstruction, nowUs, sleepUs, scmLock, scmUnlock, nullptr, nullptr};
// A secure call with a line before it (and a moment for the console) and one after it: a call the secure world does not return from
// leaves the first line last in the log.
template <typename F> bool secure(const char *what, F call) {
    say("smc: %s: calling", what);
    IOSleep(20);
    Sm8750SmcResult r = {};
    const uint64_t t0 = nowUs(nullptr);
    const Sm8750ScmStatus status = call(&r);
    const uint64_t us = nowUs(nullptr) - t0;
    say("smc: %s: %s (status %d, x0 %lld, x1 %#llx, %u SMCs: %u interrupted, %u wait-queue, %u busy; %llu us)", what,
        status == Sm8750ScmOk ? "ok" : "FAILED", (int)status, (long long)r.x0, (unsigned long long)r.x1, r.calls, r.interrupted, r.waitq,
        r.busy, (unsigned long long)us);
    return status == Sm8750ScmOk;
}
bool shutdownPas(uint32_t pas) {
    char what[32];
    snprintf(what, sizeof what, "PAS %u shutdown", pas);
    return secure(what, [&](Sm8750SmcResult *out) { return Sm8750ScmPasShutdown(&gScm, pas, out); });
}

void cleanToPoc(const void *start, size_t length) {
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const uintptr_t line = static_cast<uintptr_t>(4) << ((ctr >> 16) & 15);
    for (uintptr_t a = reinterpret_cast<uintptr_t>(start) & ~(line - 1); a < reinterpret_cast<uintptr_t>(start) + length; a += line)
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

// ---- a firmware image: parsed from its file, metadata handed over, segments written into the carveout ----
struct Image {  // plain data, zero at start: the two live in static storage (a few KiB of header table each, kept off the stack)
    void *file;
    uint64_t size;
    QcomMdtImage mdt;
    IOBufferMemoryDescriptor *meta;
    uint32_t pas;  // set only after PAS init_image succeeds
};
Image gDtbImage, gAdspImage;
int fileRead(void *context, uint64_t offset, void *to, size_t length) {return sm8750_fw_read(context, offset, to, length);}
void release(Image &image) {
    if (image.file) sm8750_fw_close(image.file);
    if (image.meta) image.meta->release();
    image.file = nullptr; image.meta = nullptr; image.pas = 0;
}
int openImage(Image &image, const char *name) {
    int rc = sm8750_fw_open(name, &image.file, &image.size);
    if (rc) {image.file = nullptr; return rc;}
    rc = qcom_mdt_parse(&image.mdt, image.size, fileRead, image.file);
    return rc ? 1000 - rc : 0;
}
// The metadata (ELF and program headers, then the hash segment) in physically contiguous memory, cleaned to the point of coherency.
int prepareMetadata(Image &image, uint64_t *phys) {
    const uint64_t bytes = qcom_mdt_metadata_size(&image.mdt);
    image.meta = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, (IOOptionBits)kIODirectionInOut | (IOOptionBits)kIOMemoryPhysicallyContiguous, bytes,
                                                                 0xfffffffffffff000ull);
    if (!image.meta || image.meta->prepare() != kIOReturnSuccess) return -12;
    uint8_t *va = static_cast<uint8_t *>(image.meta->getBytesNoCopy());
    if (qcom_mdt_metadata(&image.mdt, fileRead, image.file, va, bytes)) return -5;
    cleanToPoc(va, bytes);
    *phys = image.meta->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
    say("metadata: %llu bytes at %#llx (%s image, cleaned)", (unsigned long long)bytes, (unsigned long long)*phys,
        image.mdt.relocatable ? "a relocatable" : "a fixed");
    return *phys && !(*phys & 0xfff) ? 0 : -14;
}
// Stores of 8 aligned bytes (bytes at the ends), no memcpy/bzero: the copy works on every mapping type and uses no DC ZVA.
void copyOut(volatile uint8_t *to, const uint8_t *from, uint64_t n) {
    while (n && (reinterpret_cast<uintptr_t>(to) & 7)) {*to++ = *from++; --n;}
    for (; n >= 8; n -= 8, to += 8, from += 8) {
        uint64_t v;
        memcpy(&v, from, 8);
        *reinterpret_cast<volatile uint64_t *>(to) = v;
    }
    while (n--) *to++ = *from++;
}
void zeroOut(volatile uint8_t *to, uint64_t n) {
    while (n && (reinterpret_cast<uintptr_t>(to) & 7)) {*to++ = 0; --n;}
    for (; n >= 8; n -= 8, to += 8) *reinterpret_cast<volatile uint64_t *>(to) = 0;
    while (n--) *to++ = 0;
}
int loadSegments(Image &image, uint64_t base, uint64_t size) {
    Window region = {};
    // A relocatable image is mapped only as far as mem_setup declared it (its span), a fixed one as the whole carveout.
    const uint64_t span = image.mdt.relocatable ? qcom_mdt_span(&image.mdt) : size;
    if (span < size) size = span;
    say("carveout %#llx + %#llx: mapping write-combined", (unsigned long long)base, (unsigned long long)size);
    if (!mapWindow(region, base, size, kIOMapWriteCombineCache)) return -12;
    constexpr size_t kChunk = 256 * 1024;
    uint8_t *bounce = static_cast<uint8_t *>(IOMallocData(kChunk));
    int rc = bounce ? 0 : -12;
    unsigned written = 0;
    for (unsigned i = 0; !rc && i < image.mdt.count; ++i) {
        const QcomMdtSegment &s = image.mdt.segment[i];
        uint64_t at = 0;
        if (!s.load) continue;
        if (qcom_mdt_place(&image.mdt, i, base, size, &at)) {rc = -7; break;}
        volatile uint8_t *to = region.va + at;
        for (uint64_t done = 0; !rc && done < s.file_size;) {
            const size_t n = s.file_size - done < kChunk ? (size_t)(s.file_size - done) : kChunk;
            if (sm8750_fw_read(image.file, s.file_offset + done, bounce, n)) {rc = -5; break;}
            copyOut(to + done, bounce, n);
            done += n;
        }
        if (!rc && s.memory_size > s.file_size) zeroOut(to + s.file_size, s.memory_size - s.file_size);
        written++;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (bounce) IOFreeData(bounce, kChunk);
    unmap(region);
    say("carveout: %u segments written, unmapped (%d)", written, rc);
    return rc;
}

// One image: metadata, init_image, mem_setup (relocatable images), segments, auth_and_reset, each its own step (firstStep .. +4).
// Returns 0 when started, negative on a failure. startImage holds the secure-call lock across it.
// A negative firstStep is an image outside the DSP's steps (the SoCCP): the same calls, without the step bookkeeping.
void beginOf(int first, int offset, const char *name) {if (first >= 0) begin(first + offset, name);}
void stageOf(int first, int offset) {if (first >= 0) recordStage(first + offset);}
int startImageHeld(Image &image, const char *name, uint32_t pas, uint64_t base, uint64_t size, int firstStep) {
    char what[64];
    uint64_t phys = 0;
    int rc;
    beginOf(firstStep, 0, name);
    if (!size || base % 4096 || size % 4096 || qcom_mdt_span(&image.mdt) > size) return -22;
    for (uint64_t off = 0; off < size; off += 4096) {
        if (!pmap_valid_address(base + off)) continue;
        say("refusing firmware write to XNU-managed page %#llx", (unsigned long long)(base + off));
        return -22;
    }
    if ((rc = prepareMetadata(image, &phys))) return rc;

    stageOf(firstStep, 0);
    beginOf(firstStep, 1, name);
    snprintf(what, sizeof what, "PAS init_image (%s, PAS %u)", name, pas);
    if (!secure(what, [&](Sm8750SmcResult *r) {return Sm8750ScmPasInitImage(&gScm, pas, phys, r);})) return -1;
    image.pas = pas;
    stageOf(firstStep, 1);
    if (image.mdt.relocatable) {
        beginOf(firstStep, 2, name);
        const uint64_t span = qcom_mdt_span(&image.mdt);
        snprintf(what, sizeof what, "PAS mem_setup (%s, %#llx + %#llx)", name, (unsigned long long)base, (unsigned long long)span);
        if (!secure(what, [&](Sm8750SmcResult *r) {return Sm8750ScmPasMemSetup(&gScm, pas, base, span, r);})) return -2;
        stageOf(firstStep, 2);
    } else {
        if (firstStep >= 0) say("step %d (%s): not needed, a fixed image", firstStep + 2, sm8750_adsp_stage_name(firstStep + 2));
    }
    beginOf(firstStep, 3, name);
    if ((rc = loadSegments(image, base, size))) return rc;
    stageOf(firstStep, 3);
    beginOf(firstStep, 4, name);
    snprintf(what, sizeof what, "PAS auth_and_reset (%s, PAS %u)", name, pas);
    if (!secure(what, [&](Sm8750SmcResult *r) {return Sm8750ScmPasAuthAndReset(&gScm, pas, r);})) return -3;
    stageOf(firstStep, 4);
    return 0;
}
int startImage(Image &image, const char *name, uint32_t pas, uint64_t base, uint64_t size, int firstStep) {
    sm8750_scm_kernel_take(&gScmShared);
    const int rc = startImageHeld(image, name, pas, base, size, firstStep);
    sm8750_scm_kernel_give(&gScmShared);
    if (firstStep >= 0) sm8750_adsp_publish_health();
    return rc;
}

// ---- events ----
uint32_t gSlave;
uint32_t gSlaveChanges, gHandoverAgain;
void serviceSmp2p() {
    if (!gP2p.out) return;
    if (!gP2p.in) gP2p.in = smpItem(gPart, AdspPeerItem);
    if (!gP2p.in) return;
    uint32_t value = 0, changed = 0;
    if (qcom_smp2p_service(&gP2p, "slave-kernel", &value, &changed)) kickSmp2p();
    // The piano ADSP raises handover again after every power collapse (kernel.md §2.5, K:9adeb3213d24), so the bits may change often:
    // the first 16 changes are logged, then every 64th; fatal and ready changes always are (below).
    const bool newSample = value != gSlave;
    if (newSample && (++gSlaveChanges <= 16 || gSlaveChanges % 64 == 0)) say("slave-kernel bits %#x (change %u)", value, gSlaveChanges);
    gSlave = value;
    gSlaveBits = (int32_t)value;
    const bool fatal = (changed & value & kFatal) != 0;
    if (fatal) {
        erhai_adsp_charger_transport_lost();
        // Every DSP crash puts the charger back on its defaults (Ubuntu #3: a sensor-framework loop restarted the ADSP about 8
        // times a minute; natively nothing serves the sensors' files). Nothing here restarts it: the count and the reason are logged.
        gRestarts = gRestarts + 1;
        say("the DSP reports a FATAL error (%u since the start)", gRestarts);
        noteCrash();
    }
    // Invalid SMP2P input clears the sample without changing the peer's last[].
    if (newSample || fatal) sm8750_adsp_publish_health();
    if ((changed & ~value & kReady) && gStage >= Sm8750AdspReady) say("the DSP is no longer ready (slave-kernel %#x)", value);
    if ((changed & value & kHandover) && gProxy.phase == AdspProxy::HandedOver && ++gHandoverAgain <= 3)
        say("handover raised again (%u; a DSP power collapse): ignored, it is one-shot per DSP boot", gHandoverAgain);
    if ((value & kHandover) && gProxy.handover()) {
        sm8750_rpmh_adsp_handover();
        say("handover: the DSP holds its own votes now");
        vote(0, 0, "proxy votes off at handover");
    }
}
void logReplyExpiredDiag(uint32_t opcode, uint32_t token, uint32_t port) {
    static unsigned logged;
    if (logged >= 8) return;
    ++logged;
    serviceSmp2p();
    char crash[80];
    readCrashReason(crash, sizeof crash);
    const uint32_t txH = gEdges.dsp.bus.tx.head ? *gEdges.dsp.bus.tx.head : 0xffffffffu;
    const uint32_t txT = gEdges.dsp.bus.tx.tail ? *gEdges.dsp.bus.tx.tail : 0xffffffffu;
    const uint32_t rxH = gEdges.dsp.bus.rx.head ? *gEdges.dsp.bus.rx.head : 0xffffffffu;
    const uint32_t rxT = gEdges.dsp.bus.rx.tail ? *gEdges.dsp.bus.rx.tail : 0xffffffffu;
    say("ADSP reply timeout #%u: op=%#x tok=%u port=%#x slave=%#x tx=%u/%u rx=%u/%u broken=%u crash=\"%s\"",
        logged, opcode, token, port, gSlave, txH, txT, rxH, rxT, gEdges.dsp.bus.broken, crash);
}

void applyClients();
void pumpSends();
uint32_t gUnknownSeen, gReturnsSeen, gReturnRetrySeen, gReturnLogs;
bool gReturnsLogged, gReturnRecoveryLogged;
void recordDspPoll(bool agreed) {
    if ((gEdges.dsp.bus.broken != 0) != (gLinkTrack.broken != 0)) {
        adsp_link_broken(&gLinkTrack, gEdges.dsp.bus.broken != 0);
        if (gEdges.dsp.bus.broken) {
            erhai_adsp_charger_transport_lost();
            say("GLINK: the transport is broken (link generation %u)", gLinkTrack.generation);
        }
    }
    const uint32_t retired = gEdges.dsp.bus.done_retried + gEdges.dsp.bus.reply_retried;
    const uint32_t returns = gEdges.dsp.bus.done_deferred + gEdges.dsp.bus.reply_deferred + retired;
    const bool changed = returns != gReturnsSeen || gEdges.dsp.bus.retry_pending != gReturnRetrySeen;
    if (!gReturnsLogged || (changed && (gReturnLogs < 8 || !(returns & 63u))) || (!gReturnRecoveryLogged && retired)) {
        say("GLINK returns: done %u deferred/%u retired, replies %u/%u, tx-full %u, retry %u [sens-ab2:rx-return-debt]",
            gEdges.dsp.bus.done_deferred, gEdges.dsp.bus.done_retried, gEdges.dsp.bus.reply_deferred, gEdges.dsp.bus.reply_retried, gEdges.dsp.bus.tx_blocked,
            gEdges.dsp.bus.retry_pending);
        gReturnsLogged = true; gReturnsSeen = returns; gReturnRetrySeen = gEdges.dsp.bus.retry_pending;
        if (retired) gReturnRecoveryLogged = true;
        ++gReturnLogs;
    }
    if (!agreed && gEdges.dsp.bus.version_agreed) say("GLINK: version agreed (features %#x)", gEdges.dsp.bus.features);
    if (gEdges.dsp.bus.unknown_opens != gUnknownSeen) {
        gUnknownSeen = gEdges.dsp.bus.unknown_opens;
        if (strncmp(gText, "crash: ", 7)) note("open: ", gEdges.dsp.bus.unknown_names);
    }
    if (gEdges.dsp.bus.version_agreed && gStage >= Sm8750AdspReady && gStage < Sm8750AdspGlink) recordStage(Sm8750AdspGlink);
    if (gEdges.dspChannelUp() && gStage >= Sm8750AdspGlink && gStage < Sm8750AdspChannelUp) recordStage(Sm8750AdspChannelUp);
}
void serviceGlink() {
    const bool agreed = gEdges.dsp.bus.version_agreed;
    gEdges.poll(gSmem);
    if (gEdges.dsp.started) recordDspPoll(agreed);
    // A bound send checks the session after all events in this poll.
    sm8750_adsp_publish_health();
    pumpSends();
}
void service(uint32_t bits) {
    if (bits & (kEvSmp2p | kEvGlink | kEvSend)) {
        serviceSmp2p();
        watchSoccp();
    }
    if (bits & (kEvGlink | kEvSend)) {applyClients(); serviceGlink();}
    sm8750_qrtr_poll();   // server changes a client's open asked for (Sm8750Qrtr.c)
}
// Runs events until done() holds or ms pass; returns done().
template <typename F> bool waitUntil(uint32_t ms, F done) {
    uint64_t deadline;
    clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
    while (!done()) {
        const uint64_t now = mach_absolute_time();
        if (now >= deadline) return done();
        uint64_t left = 0;
        absolutetime_to_nanoseconds(deadline - now, &left);
        service(waitEvents((uint32_t)(left / 1000000) + 1));
    }
    return true;
}

int loadState(bool on) {
    QcomQmp q;
    qcom_qmp_init(&q, reinterpret_cast<volatile uint32_t *>(gAoss.va), 0x400, kickAop, nullptr);
    const auto waitFree = [](volatile uint32_t *owner) {
        if (assert_wait((event_t)(uintptr_t)owner, THREAD_UNINT) != THREAD_WAITING) return;
        if (!__atomic_load_n(owner, __ATOMIC_ACQUIRE)) clear_wait(current_thread(), THREAD_AWAKENED);
        else thread_block(THREAD_CONTINUE_NULL);
    };
    return adspQmpMessage(q, adspLoadMessage(on), &sm8750_aoss_qmp_owner, waitFree,
        [](volatile uint32_t *owner) { thread_wakeup_prim((event_t)(uintptr_t)owner, FALSE, THREAD_AWAKENED); },
        [](uint32_t ms, auto done) { return waitUntil(ms, done); });
}

// ---- client glue (DSP thread side) ----
// No lock is held across these: a client's callback may queue sends (gClientLock, taken and dropped inside) and nothing else waits.
void timed(uint64_t since, const char *name) {
    const uint64_t ms = nowMs() - since;
    if (ms > kSlowCallbackMs) sm8750_adsp_slow_callback(name, (uint32_t)ms);
}
void clientState(void *context, QcomGlinkChannel *, int up) {
    Sm8750AdspChannel *c = static_cast<Sm8750AdspChannel *>(context);
    if (c->tx.dsp(gEdges)) {
        if (!up) for (auto &r : gReplyWait) if (r.channel == c) r.channel = nullptr;
        adsp_link_channel(&gLinkTrack, (unsigned)(c - gClients), up);
        // IPCRTR publishes once its callback has updated the router.
        if (strcmp(c->name, "IPCRTR")) sm8750_adsp_publish_health();
    } else {
        IOLockLock(gClientLock);
        c->tx.powerState(up != 0);
        publishHealthLocked();
        IOLockUnlock(gClientLock);
    }
    say("channel %s %s", c->name, up ? "up" : "down");
    if (c->client.state) {
        const uint64_t t = nowMs();
        c->client.state(c->context, up);
        timed(t, c->name);
    }
}
void clientReceive(void *context, QcomGlinkChannel *, const uint8_t *data, uint32_t length) {
    Sm8750AdspChannel *c = static_cast<Sm8750AdspChannel *>(context);
    if (c->tx.dsp(gEdges)) replyReceived(c, data, length);
    else if (!c->tx.connected) return;
    if (c->client.receive) {
        const uint64_t t = nowMs();
        c->client.receive(c->context, data, length);
        timed(t, c->name);
    }
}
void applyClients() {
    const QcomGlinkClient glue = {clientState, clientReceive};
    IOLockLock(gClientLock);
    for (unsigned i = 0; i < gClientCount; ++i) {
        Sm8750AdspChannel &c = gClients[i];
        if (c.tx.edge->active() && !c.glink)
            c.glink = qcom_glink_channel(&c.tx.edge->bus, c.name, c.intent_size, c.intent_count, c.storage, &glue, &c, c.initiator);
    }
    IOLockUnlock(gClientLock);
}
// One message per channel per round, so a busy channel (a client's) never holds the charger's behind it in the shared FIFO.
void pumpSends() {
    uint32_t blocked = 0;
    for (bool progress = true; progress;) {
        progress = false;
        const unsigned registered = __atomic_load_n(&gClientCount, __ATOMIC_ACQUIRE);
        for (unsigned i = 0; i < registered; ++i) {
            Sm8750AdspChannel &c = gClients[i];
            if ((blocked >> i) & 1 || !c.tx.edge->active() || !c.glink) continue;
            IOLockLock(gClientLock);
            Message *m = c.tx.count ? &c.queue[c.tx.head] : nullptr;
            IOLockUnlock(gClientLock);
            if (!m) continue;
            // Only this thread takes messages off the queue, so m stays valid while the lock is dropped for the send.
#if defined(XNU_SOC_SM8845)
            const bool send = m->session.current();
#else
            const bool send = true;
#endif
            // Retire an obsolete head even on a closed channel. A blocked live
            // send stays queued and must pass the same check on its next turn.
            if (send) {
                if (!c.glink->up) continue;
                const int rc = qcom_glink_send(&c.tx.edge->bus, c.glink, m->data, m->length);
                if (!firstSpfPublished && isSpfQuery(&c, m->data, m->length)) {
                    unsigned valid = 0, fit = 0;
                    for (const auto &intent : c.glink->remote) {
                        valid += intent.valid;
                        fit += intent.valid && !intent.busy && intent.size >= m->length;
                    }
                    const unsigned asked = c.glink->intent_asked;
                    if (!spfTxEvents || rc != spfLastResult || valid != spfLastValid || fit != spfLastFit || asked != spfLastAsked) {
                        if (spfTxEvents < 8 || rc == QcomGlinkOk)
                            say("SPF GLINK send rc %d token %u remote-valid %u free-fit-after-send %u intent-asked %u",
                                rc, replyWord(m->data + 16), valid, fit, asked);
                        ++spfTxEvents;
                        spfLastResult = rc; spfLastValid = valid; spfLastFit = fit; spfLastAsked = asked;
                    }
                    firstSpfPublished = rc == QcomGlinkOk;
                }
                if (rc != QcomGlinkOk) {blocked |= 1u << i; continue;}
                if (c.tx.dsp(gEdges)) replySent(&c, m->data, m->length);
            }
            IOLockLock(gClientLock);
            c.tx.head = (c.tx.head + 1) % kQueue;
            c.tx.count--;
            IOLockUnlock(gClientLock);
            progress = true;
        }
    }
}

// ---- the bring-up ----
bool enableDoorbells() {
    // Mirror Linux qcom_ipcc_probe(): disable clear-on-read so clears are explicit via RECV_SIGNAL_CLEAR.
    const uint32_t cfg = rd(gIpcc, kIpccConfig);
    if (cfg & kIpccClearOnRecvRd) wr(gIpcc, kIpccConfig, cfg & ~kIpccClearOnRecvRd);
    // Mask our signals and clear pending boot-era doorbells before attaching the level-high SPI.
    for (const auto &route : kDoorbells) wr(gIpcc, kIpccRecvDisable, route.id);
    for (unsigned n = 0; n < 32; ++n) {
        const uint32_t id = rd(gIpcc, kIpccRecvId);
        if (id == kIpccNone) break;
        if (!ipccEvent(id)) wr(gIpcc, kIpccRecvDisable, id);
        wr(gIpcc, kIpccRecvClear, id);
    }
    uint32_t readback = 0;
    uint64_t router = 0;
    const IOReturn rc = armcpu_spi_attach(kIpccIntid, false, ipccPrimaryIrq, nullptr, &readback, &router);
    // Group 1 (bit 0), enabled (bit 1), level-triggered (bit 2 == 0).
    if (rc != kIOReturnSuccess || (readback & 0x7u) != 0x3u) {
        if (rc == kIOReturnSuccess) armcpu_spi_set_enabled(kIpccIntid, false);
        say("irq: SPI %u (INTID %u) attach failed rc %#x readback %#x", kIpccSpi, kIpccIntid, unsigned(rc), readback);
        erhai_adsp_publish_irq(false, kIpccSpi);
        return false;
    }
    for (const auto &route : kDoorbells) wr(gIpcc, kIpccRecvEnable, route.id);
    gDoorbellsOn = true;
    erhai_adsp_publish_irq(true, kIpccSpi);
    return true;
}

// name: the image that did not open.
int openPair(Image &dtb, Image &adsp, const char *&name) {
    int rc = openImage(dtb, name = "adsp_dtb");
    if (rc) return rc;
    if ((rc = openImage(adsp, name = "adsp"))) release(dtb);
    return rc;
}
int openFirmware(Image &dtb, Image &adsp, const char *&name) {
    static const uint32_t pauses[] = {1, 2, 4, 8, 16, 30, 30, 30};
    for (unsigned i = 0;; ++i) {
        const int rc = openPair(dtb, adsp, name);
        if (!rc) return 0;
        if (rc != ENOENT && rc != ENXIO && rc != EIO) return rc;  // found but unusable
        if (i == sizeof pauses / sizeof pauses[0]) return rc;
        if (!i) say("firmware not readable yet (%s: %d); trying again for about two minutes", name, rc);
        if (gDoorbellsOn) waitUntil(pauses[i] * 1000, [] { return false; });
        else IOSleep(pauses[i] * 1000);
    }
}

bool start() {
    const char *name = "";
    Image &dtb = gDtbImage, &adsp = gAdspImage;
    begin(Sm8750AdspFirmware, "modem_a (else modem_b) image/ through NativeUfs, read only");
    int rc = openFirmware(dtb, adsp, name);
    if (rc) {note("fw: ", name); fail(Sm8750AdspFirmware, rc); return false;}
    say("firmware: %llu KiB, %u segments; DTB image %u segments", (unsigned long long)(adsp.size >> 10), adsp.mdt.count, dtb.mdt.count);
    stage(Sm8750AdspFirmware);

    // Our SMP2P item, before the DSP starts (it looks for it at boot).
    begin(Sm8750AdspSmp2p, "SMEM item 429 under TCSR mutex 3 (0x1f43000)");
    rc = -EBUSY;
    if (lockSmem()) {
        rc = adsp_prepare_master(&gSmem, &gPart, &gP2p, &gSlaveBits);
        unlockSmem();
    }
    if (rc) {
        fail(Sm8750AdspSmp2p, rc); release(dtb); release(adsp); return false;
    }
    stage(Sm8750AdspSmp2p);
    begin(Sm8750AdspDoorbells, "IPCC: receive LPASS SMP2P/GLINK and AOP, ring LPASS SMP2P");
    if (!gDoorbellsOn && !enableDoorbells()) {fail(Sm8750AdspDoorbells, -5); release(dtb); release(adsp); return false;}
    kickSmp2p();
    stage(Sm8750AdspDoorbells);

    begin(Sm8750AdspLoadState, "AOSS QMP 0xc300000: open, then {class: image, res: load_state, name: adsp, val: on}");
    rc = loadState(true);
    if (rc) {fail(Sm8750AdspLoadState, rc); release(dtb); release(adsp); return false;}
    say("qmp: the AOP took the message");
    stage(Sm8750AdspLoadState);

    const auto abortStart = [&](int step, int error) {
        fail(step, error);
        gProxy.abortStart(dtb, adsp, shutdownPas, release, [] {
            vote(0, 0, "proxy votes off after a failure");
        }, [] {
            if (int result = loadState(false)) say("qmp: ADSP load_state off failed (%d)", result);
        });
        return false;
    };

    begin(Sm8750AdspRails, "cmd-db lcx.lvl/lmx.lvl via the kernel's RPMh transport");
    uint32_t lcx, lmx;
    if (!rails("lcx.lvl", gLcx, "lmx.lvl", gLmx) || !adspStartLevel(gLcx, lcx) || !adspStartLevel(gLmx, lmx)) {
        return abortStart(Sm8750AdspRails, -2);
    }
    say("cmd-db: lcx.lvl at %#x (%u levels, request %u), lmx.lvl at %#x (%u levels, request %u)", gLcx.addr, gLcx.count,
        gLcx.vlvl[lcx], gLmx.addr, gLmx.count, gLmx.vlvl[lmx]);
    gProxy.phase = AdspProxy::Held;  // even a timed-out vote may take effect
    if ((rc = vote(lcx, lmx, "proxy votes for the DSP start"))) return abortStart(Sm8750AdspRails, rc);
    stage(Sm8750AdspRails);

    // The DSP's devicetree image first, as its own authenticated image, then the DSP image.
    rc = startImage(dtb, "DTB", kPasDtb, kDtbBase, kDtbSize, Sm8750AdspDtbMeta);
    if (rc) return abortStart(gCurrent, rc);
    rc = startImage(adsp, "DSP", kPasAdsp, kAdspBase, kAdspSize, Sm8750AdspMeta);
    if (rc) return abortStart(gCurrent, rc);
    begin(Sm8750AdspReady, "SMP2P slave-kernel ready (bit 1) or fatal (bit 0), at most 5 s");
    const uint64_t began = nowMs();
    const bool ready = waitUntil(5000, [] {return (gSlave & (kReady | kFatal)) != 0;});
    const uint64_t took = nowMs() - began;
    if (!ready || (gSlave & kFatal)) {
        noteCrash();
        return abortStart(Sm8750AdspReady, ready ? -5 : -60);
    }
    release(dtb);
    release(adsp);
    say("ready after %llu ms", (unsigned long long)took);
    stage(Sm8750AdspReady);
    return true;
}

bool startGlink() {
    const int rc = gEdges.dsp.open(gSmem, gPart, allocItemIn, false, kickGlink);
    if (rc) {fail(Sm8750AdspGlink, rc); return false;}
    gEdges.dsp.bus.intent_alloc = allocIntent;
    gEdges.dsp.bus.intent_free = freeIntent;
    gEdges.dsp.bus.intent_event = intentEvent;
    say("GLINK: our FIFO %u bytes", SmemGlink::txBytes);
    applyClients();
    serviceGlink();
    return true;
}

#if defined(XNU_SOC_SM8845)
AlorSoccp gSoccp;
void kickSoccp() { ring(kClientSoccp, kSignalSmp2p); }
void watchSoccp() {
    const bool up = gSoccp.state == AlorSoccp::Attached;
    gSoccp.step(nowMs, kickSoccp);
    if (up && gSoccp.state != AlorSoccp::Attached) {
        if (gEdges.soccp.active()) qcom_glink_disconnect(&gEdges.soccp.bus);
        say("soccp: early peer lost");
    }
}
void attachSoccp() {
    if (!lockSmem()) {say("soccp: SMEM busy"); return;}
    const bool prepared = gSoccp.prepare(gSmem);
    unlockSmem();
    if (!prepared) {
        say("soccp: %s", gSoccp.state == AlorSoccp::Absent ? "no partition" :
                        gSoccp.state == AlorSoccp::Busy ? "AP master occupied" : "no clean ready indication");
        return;
    }
    kickSoccp();  // announce the idle master before requesting a fresh pong
    watchSoccp(); // arm the ping deadline before the worker's outer wait deadline
    waitUntil(AlorSoccp::timeoutMs, [] {
        watchSoccp();
        return gSoccp.state != AlorSoccp::Waiting;
    });
    say("soccp: early peer %s", gSoccp.state == AlorSoccp::Attached ? "attached" :
                               gSoccp.state == AlorSoccp::Timeout ? "timed out" : "unavailable");
    if (gSoccp.state != AlorSoccp::Attached) return;
    auto &edge = gEdges.soccp;
    const int rc = edge.open(gSmem, gSoccp.part, allocItemIn, true, [](void *) { ring(kClientSoccp, kSignalGlinkQmp); });
    if (rc) {say("soccp: GLINK unavailable (%d)", rc); return;}
    watchSoccp();  // the peer might have restarted while we acquired the two SMEM items
    if (!edge.active()) return;
    edge.bus.intent_alloc = allocIntent;
    edge.bus.intent_free = freeIntent;
    applyClients();
    serviceGlink();
}
#else
// ---- SM8750 single-image SoCCP ----
// The bootloader leaves an early SoCCP image running in D0 with no bus vote of its own; it reaches DDR through aggre2 and the
// system NoC. The vendor's image, soccp.mbn from the device's own firmware partition (read as the DSP's images are), parks itself
// in D3 once started through PAS 51. The kernel holds the SoCCP's path to DDR and the boot chain's bus votes in the sleep set until
// a suspend's entry reads D3 (sm8750_rpmh_soccp_gate in sm8750_rpmh.h): that read is the gate, so this code only starts the image
// and says how it went. Facts as Linux's erhai remoteproc qcom_q6v5_pas.c (the SM8750 SoCCP) and sm8750.dtsi have them: PAS 51,
// the carveout soccp_mem, the CX and MX proxy domains while it starts, SMP2P with remote pid 19 over SMEM items 617 (in) and 616
// (out), IPCC client 46, a start that waits at most 5 s; the D-state bits 2 D0, 4 D1, 8 D3. Runs on the DSP thread: the firmware
// reads and the secure calls are its own.
constexpr uint32_t kPasSoccp = 51, kSoccpPid = 19, kSoccpItemIn = 617, kSoccpItemOut = 616, kClientSoccp = 46;
constexpr uint32_t kSoccpD3 = 1u << 3, kSoccpStartMs = 5000, kSoccpPollMs = 10;
constexpr uint64_t kSoccpBase = ERHAI_ADSP_SOCCP_BASE, kSoccpSize = ERHAI_ADSP_SOCCP_SIZE;
constexpr uint16_t kSdamPpid = ERHAI_ADSP_SDAM_PPID;
constexpr uint8_t kSoccpMark = ERHAI_ADSP_SOCCP_SDAM_OFFSET;   // 0: the board names no byte
Image gSoccpImage;
QcomSmp2p gSoccpP2p;
QcomSmemPartition gSoccpPart;
bool gSoccpWatch;
uint32_t gSoccpBits;
Sm8750CmdDbArc gCx, gMx;
const char *soccpDstateName(uint32_t v) {
    return v == 0xffffffffu ? "not read" : v & kSoccpD3 ? "D3" : v & 4u ? "D1" : v & 2u ? "D0" : "unknown";
}

// CX and MX at their highest level while the image starts (Linux's proxy power domains), beside the other votes on DRV-2.
bool soccpProxy(bool on) {
    if (!on) {
        if (!gCx.count) return true;
        const kern_return_t cx = sm8750_rpmh_proxy_arc(kPasSoccp, gCx.addr, 0), mx = sm8750_rpmh_proxy_arc(kPasSoccp, gMx.addr, 0);
        say("soccp: CX/MX proxy votes taken back (kr %d, %d)", cx, mx);
        gCx = {}; gMx = {};
        return !cx && !mx;
    }
    if (!rails("cx.lvl", gCx, "mx.lvl", gMx)) {
        gCx = {}; gMx = {};
        say("soccp: cx.lvl/mx.lvl not found in cmd-db: no proxy votes, the start goes on at the rails' current levels");
        return false;
    }
    const uint32_t cx = gCx.count - 1, mx = gMx.count - 1;
    const kern_return_t krc = sm8750_rpmh_proxy_arc(kPasSoccp, gCx.addr, cx), krm = sm8750_rpmh_proxy_arc(kPasSoccp, gMx.addr, mx);
    say("soccp: CX/MX proxy votes for the start: cx.lvl %#x level %u (kr %d), mx.lvl %#x level %u (kr %d)", gCx.addr, cx, krc,
        gMx.addr, mx, krm);
    return !krc && !krm;
}

// SMP2P with the SoCCP, polled (its doorbell is not taken): our item made before the start, as Linux's smp2p does at its probe;
// returns the slave-kernel bits seen so far (fatal 0, ready 1, handover 2), 0 before the SoCCP has made its item.
uint32_t serviceSoccpSmp2p(const QcomSmemPartition &part) {
    if (!gSoccpP2p.out) return 0;
    if (!gSoccpP2p.in) gSoccpP2p.in = smpItem(part, kSoccpItemIn);
    if (!gSoccpP2p.in) return 0;
    uint32_t value = 0, changed = 0;
    if (qcom_smp2p_service(&gSoccpP2p, "slave-kernel", &value, &changed)) ring(kClientSoccp, kSignalSmp2p);
    return value;
}

// After the start, at every SMP2P event (each system wake drains them): a change of the SoCCP's slave-kernel bits (fatal 0, ready 1,
// handover 2), with the D-state then. Linux takes the same bits as interrupts; an image that crashed or started again shows here.
void watchSoccp() {
    if (!gSoccpWatch) return;
    const uint32_t bits = serviceSoccpSmp2p(gSoccpPart);
    if (bits == gSoccpBits) return;
    const uint32_t now = sm8750_soccp_dstate();
    say("soccp: slave-kernel %#x -> %#x, D-state %#x (%s)%s", gSoccpBits, bits, now, soccpDstateName(now),
        bits & ~gSoccpBits & kFatal ? ": FATAL" : "");
    gSoccpBits = bits;
}

// Names the image in the one byte that lives across a reset while it starts: its metadata carries every segment's hash. 0: none.
uint8_t soccpDigest(const Image &image) {
    if (!kSoccpMark) return 0;
    const uint64_t bytes = qcom_mdt_metadata_size(&image.mdt);
    uint8_t *meta = static_cast<uint8_t *>(IOMallocData(bytes));
    if (!meta) return 0;
    uint32_t crc = 0;
    if (!qcom_mdt_metadata(&image.mdt, fileRead, image.file, meta, bytes)) crc = crc32(0, meta, bytes);
    IOFreeData(meta, bytes);
    return uint8_t(crc ^ crc >> 8 ^ crc >> 16 ^ crc >> 24);
}
void soccpMark(uint8_t digest) {if (kSoccpMark) (void)sm8750_sdam_write8(kSdamPpid, kSoccpMark, digest);}

// Every outcome ends in one line that starts "soccp: result:", with the load's result and how long D3 took. The start only saves power
// asleep, and some firmware versions stop the whole tablet in it: the boot after one that never got past it leaves that image alone.
void startSoccp(bool serviceDsp) {
    const uint32_t before = sm8750_soccp_dstate();
    if (before != 0xffffffffu && (before & kSoccpD3)) {
        say("soccp: result: already in D3 (D-state %#x), nothing loaded; the kernel withdraws its votes asleep", before);
        return;
    }
    Image &image = gSoccpImage;
    int rc = openImage(image, "soccp");
    if (rc) {
        release(image);
        say("soccp: result: image/soccp.mbn not readable (%d), nothing loaded; the early image stays in %s (D-state %#x) and the "
            "kernel keeps its votes asleep", rc, soccpDstateName(before), before);
        return;
    }
    say("soccp: image/soccp.mbn, %llu bytes, %u segments (%s); the early image is in %s (D-state %#x)", (unsigned long long)image.size,
        image.mdt.count, image.mdt.relocatable ? "relocatable" : "fixed", soccpDstateName(before), before);
    const uint8_t digest = soccpDigest(image);
    uint8_t mark = 0;
    if (digest && !sm8750_sdam_read8(kSdamPpid, kSoccpMark, &mark) && mark == digest) {
        release(image);
        say("soccp: result: an earlier boot stopped while this image (%#x) started, nothing loaded; the kernel keeps its votes asleep", mark);
        return;
    }
    QcomSmemPartition &part = gSoccpPart;
    const bool smp2p = !qcom_smem_partition(&gSmem, QCOM_SMEM_HOST_APPS, kSoccpPid, &part) &&
        !allocItemIn(part, kSoccpItemOut, QCOM_SMP2P_ITEM_BYTES);
    auto *out = smp2p ? smpItem(part, kSoccpItemOut) : nullptr;
    if (out && !qcom_smp2p_init_out(&gSoccpP2p, out, 0, kSoccpPid, nullptr)) {
        (void)qcom_smp2p_add_entry(&gSoccpP2p, "master-kernel");
        ring(kClientSoccp, kSignalSmp2p);
        say("soccp: SMP2P item %u (master-kernel) made for pid %u", kSoccpItemOut, kSoccpPid);
    } else {
        say("soccp: no SMEM partition or item for SMP2P with pid %u: the image starts without it", kSoccpPid);
    }
    (void)soccpProxy(true);
    soccpMark(digest);
    rc = startImage(image, "SoCCP", kPasSoccp, kSoccpBase, kSoccpSize, -1);
    release(image);
    if (rc) {
        soccpMark(0);
        (void)soccpProxy(false);
        const uint32_t now = sm8750_soccp_dstate();
        say("soccp: result: PAS %u start FAILED (%d); the SoCCP is in %s (D-state %#x) and the kernel keeps its votes asleep",
            kPasSoccp, rc, soccpDstateName(now), now);
        return;
    }
    // D3, a fatal report or kSoccpStartMs after auth_and_reset, whichever comes first.
    const uint64_t started = nowMs();
    uint32_t now = sm8750_soccp_dstate(), bits = serviceSoccpSmp2p(part);
    while (!(now & kSoccpD3) && !(bits & kFatal) && nowMs() - started < kSoccpStartMs) {
        if (serviceDsp) service(waitEvents(kSoccpPollMs));
        else IOSleep(kSoccpPollMs);
        bits = serviceSoccpSmp2p(part);
        now = sm8750_soccp_dstate();
    }
    const uint64_t took = nowMs() - started;
    gSoccpBits = bits;   // watchSoccp from here on
    gSoccpWatch = true;
    soccpMark(0);
    (void)soccpProxy(false);
    if (now & kSoccpD3)
        say("soccp: result: started through PAS %u, in D3 %llu ms after auth_and_reset (D-state %#x, SMP2P slave-kernel %#x); the "
            "kernel withdraws its votes asleep from the next suspend", kPasSoccp, (unsigned long long)took, now, bits);
    else
        say("soccp: result: started through PAS %u but %s %llu ms after auth_and_reset (D-state %#x, SMP2P slave-kernel %#x%s); the "
            "kernel keeps its votes asleep and reads the D-state again at each suspend", kPasSoccp, soccpDstateName(now),
            (unsigned long long)took, now, bits, bits & kFatal ? ", FATAL" : "");
}

#endif

void adspThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "erhai-adsp");
    __atomic_store_n(&gThread, current_thread(), __ATOMIC_RELEASE);
    if (const int window = mapAll()) {fail(Sm8750AdspMapped, window); return;}
    stage(Sm8750AdspMapped);
#if defined(XNU_SOC_SM8845)
    if (!enableDoorbells()) {fail(Sm8750AdspDoorbells, -5); return;}
    attachSoccp();
#endif
    const bool usable = findDsp();
    if (usable) stage(Sm8750AdspSurveyed);
    else fail(Sm8750AdspSurveyed, -114);
    const bool dsp = usable && start() && startGlink();
#if defined(XNU_SOC_SM8845)
    if (!dsp && gSoccp.state != AlorSoccp::Attached) return;
#else
    startSoccp(dsp);   // whether or not the DSP came up: the SoCCP's image is its own
    if (!dsp) return;
#endif
    // Interrupt-driven loop: wait without a periodic poll timer unless a TX retry or tracked
    // control reply carries a bounded deadline.
    for (;;) {
        bool pending = gEdges.retry();
        IOLockLock(gClientLock);
        for (unsigned i = 0; i < gClientCount; ++i)
            pending |= gClients[i].tx.edge->active() && gClients[i].tx.count != 0;
        IOLockUnlock(gClientLock);
        service(waitEvents(pending ? 1000 : 0) | (pending ? kEvSend : 0));
    }
}

bool gStarted;
}  // namespace

extern "C" void erhai_adsp_irq_counters(uint64_t *irqs, uint64_t *wakeups, uint64_t *fallbacks) {
    if (irqs) *irqs = __atomic_load_n(&gIrqCount, __ATOMIC_RELAXED);
    if (wakeups) *wakeups = __atomic_load_n(&gIrqWakeups, __ATOMIC_RELAXED);
    if (fallbacks) *fallbacks = __atomic_load_n(&gIrqFallbackTimeouts, __ATOMIC_RELAXED);
}

extern "C" int erhai_adsp_vrm_enable(const char *resource, uint32_t millivolts) {
    if (!resource) return -22;
    uint8_t *db = sm8750CmdDbCopy();
    Sm8750CmdDbEntry vrm;
    int rc = sm8750_cmd_db_find(db, resource, Sm8750CmdDbSlaveVrm, &vrm);
    sm8750CmdDbFree(db);
    if (rc) return rc;
    const uint32_t base = vrm.addr;
    const uint32_t address[] = {base, base + 8, base + 4};
    const uint32_t data[] = {millivolts, 7, 1};
    // Preserve programmable system regulators when millivolts is zero.
    const unsigned first = millivolts ? 0 : 1;
    rc = writeBatch(address + first, data + first, 3 - first, resource);
    return rc;
}

extern "C" int32_t sm8750_smem_gauge_auth_info(void *out, uint32_t capacity) {
    QcomSmemPartition global;
    uint32_t at = 0, size = 0;
    if (qcom_smem_partition(&gSmem, QCOM_SMEM_HOST_GLOBAL, QCOM_SMEM_HOST_GLOBAL, &global) ||
        qcom_smem_find(&gSmem, &global, kItemGaugeAuth, &at, &size))
        return -1;
    auto *bytes = static_cast<uint8_t *>(out);
    for (uint32_t n = 0; n < capacity && n < size; n += 4) {
        const uint32_t word = qcom_smem_read32(&gSmem, at + n);
        for (uint32_t k = 0; k < 4 && n + k < capacity && n + k < size; ++k) bytes[n + k] = uint8_t(word >> (8 * k));
    }
    return int32_t(size);
}

extern "C" Sm8750AdspChannel *sm8750_adsp_channel(const char *name, uint32_t intent_size, uint32_t intent_count, int initiator,
                                                const Sm8750AdspClient *client, void *context) {
    IOLock *lock = clientLock();
    if (!lock || !name || !name[0] || strlen(name) >= QCOM_GLINK_NAME || !client || !intent_size || intent_size > 0x10000 ||
        !intent_count || intent_count > QCOM_GLINK_MAX_LOCAL_INTENTS)
        return nullptr;
    SmemGlink *edge = gEdges.route(name);
    if (!edge) return nullptr;
    uint8_t *storage = static_cast<uint8_t *>(IOMallocData((vm_size_t)intent_size * intent_count));
    Message *queue = static_cast<Message *>(IOMallocData(sizeof(Message) * kQueue));
    IOLockLock(lock);
    // Keep two slots for the router and power service regardless of registration order.
    bool taken = false;
    unsigned others = 0;
    for (unsigned i = 0; i < gClientCount; ++i) {
        taken |= !strncmp(gClients[i].name, name, sizeof gClients[i].name);
        others += !AdspEdges::reserved(gClients[i].name);
    }
    const bool room = adsp_channel_room(gClientCount, others, AdspEdges::reserved(name), kClients);
    Sm8750AdspChannel *c = !taken && room && storage && queue ? &gClients[gClientCount] : nullptr;
    if (c) {
        bzero(c, sizeof *c);
        c->tx.edge = edge;
        strlcpy(c->name, name, sizeof c->name);
        c->intent_size = intent_size; c->intent_count = intent_count; c->initiator = initiator;
        c->client = *client; c->context = context; c->storage = storage; c->queue = queue;
        __atomic_store_n(&gClientCount, gClientCount + 1, __ATOMIC_RELEASE);
    }
    IOLockUnlock(lock);
    if (!c) {
        if (storage) IOFreeData(storage, (vm_size_t)intent_size * intent_count);
        if (queue) IOFreeData(queue, sizeof(Message) * kQueue);
        say("channel %s: not registered (%s)", name, taken ? "the name is taken" : "no slot or no memory");
        return nullptr;
    }
    wake(kEvSend);
    return c;
}

static int queueMessage(Sm8750AdspChannel *c, const void *data, uint32_t length, uint32_t keep_free, AdspSession session) {
    if (!c || !data || !length) return -2;
    if (length > SM8750_ADSP_MAX_MESSAGE) return -1;
    IOLock *lock = clientLock();
    if (!lock) return -1;
    IOLockLock(lock);
    if (!c->tx.room(gEdges, kQueue, keep_free)) {IOLockUnlock(lock); return -1;}
    Message &m = c->queue[(c->tx.head + c->tx.count) % kQueue];
    memcpy(m.data, data, length);
    m.length = length;
#if defined(XNU_SOC_SM8845)
    m.session = session;
#else
    (void)session;
#endif
    c->tx.count++;
    const bool firstSpf = !firstSpfQueued && isSpfQuery(c, m.data, m.length);
    if (firstSpf) firstSpfQueued = true;
    const unsigned depth = c->tx.count;
    IOLockUnlock(lock);
    if (firstSpf) say("first SPF query accepted by ADSP queue, depth %u", depth);
    wake(kEvSend);
    return 0;
}

extern "C" int sm8750_adsp_send_keep(Sm8750AdspChannel *c, const void *data, uint32_t length, uint32_t keep_free) {
    return queueMessage(c, data, length, keep_free, {});
}

#if defined(XNU_SOC_SM8845)
extern "C" int sm8750_adsp_send_session(Sm8750AdspChannel *c, const void *data, uint32_t length, uint32_t link, uint32_t power) {
    return queueMessage(c, data, length, 0, {true, link, power});
}
#endif

extern "C" int sm8750_adsp_send(Sm8750AdspChannel *c, const void *data, uint32_t length) {
    return sm8750_adsp_send_keep(c, data, length, 0);
}

extern "C" int sm8750_adsp_on_thread(void) {
    return current_thread() == __atomic_load_n(&gThread, __ATOMIC_ACQUIRE);
}

extern "C" void sm8750_adsp_wake(void) {wake(kEvSend);}

extern "C" uint64_t sm8750_adsp_now_ms(void) {return nowMs();}

extern "C" void sm8750_adsp_slow_callback(const char *who, uint32_t ms) {
    const uint32_t n = __atomic_add_fetch(&gSlowCallbacks, 1u, __ATOMIC_RELAXED);
    if (n <= 8 || (n & (n - 1)) == 0)
        say("%s: a client callback took %u ms on the DSP thread (the charger waited; %u so far)", who, ms, n);
}

extern "C" void sm8750_adsp_publish_health(void) {
    if (IOLock *lock = __atomic_load_n(&gClientLock, __ATOMIC_ACQUIRE)) {
        IOLockLock(lock);
        publishHealthLocked();
        IOLockUnlock(lock);
    }
}

extern "C" void sm8750_adsp_health(Sm8750AdspHealth *out) {
    if (!out) return;
    if (IOLock *lock = __atomic_load_n(&gClientLock, __ATOMIC_ACQUIRE)) {
        IOLockLock(lock);
        *out = gPublished;
        IOLockUnlock(lock);
        if (out->version) return;
    }
    // Allocation can fail before the worker or its publication lock exists.
    *out = {};
    out->version = SM8750_ADSP_HEALTH_VERSION;
    if (__atomic_load_n(&gStage, __ATOMIC_ACQUIRE) == -Sm8750AdspMapped) out->stage = -Sm8750AdspMapped;
}

// Unconditionally wake the ADSP thread on system resume to drain any GLINK FIFO
// messages whose IPCC doorbell was cleared in s2idle.
extern "C" void sm8750_adsp_wake_drain(void) {
    if (gStarted) wake(kEvGlink | kEvSmp2p | kEvAop);
}

extern "C" void sm8750_adsp_start(void) {
    if (gStarted) return;
    gStarted = true;
    gScmLock = IOLockAlloc();
    if (!clientLock() || !gScmLock) {fail(Sm8750AdspMapped, -12); return;}
    Sm8750ScmInit(&gScm, &gScmOps);
    gScm.budget_us = 30u * 1000u * 1000u;  // a large image's authentication takes longer than the default second
    sm8750_qrtr_start();                    // the router link registers before the DSP can open it
    thread_t thread = nullptr;
    if (kernel_thread_start(adspThread, nullptr, &thread) != KERN_SUCCESS) {fail(Sm8750AdspMapped, -7); return;}
    thread_deallocate(thread);
}

extern "C" const char *sm8750_adsp_stage_name(int stage) {
    static const char *const names[] = {"none", "windows mapped", "surveyed", "firmware opened", "SMP2P item", "doorbells",
                                        "AOSS load_state", "lcx/lmx votes", "DTB metadata", "DTB PAS init_image", "DTB PAS mem_setup",
                                        "DTB segments", "DTB PAS auth_and_reset", "DSP metadata", "DSP PAS init_image",
                                        "DSP PAS mem_setup", "DSP segments", "DSP PAS auth_and_reset", "DSP ready",
                                        "GLINK version agreed", "a channel up"};
    const int s = stage < 0 ? -stage : stage;
    return s < (int)(sizeof names / sizeof names[0]) ? names[s] : "?";
}
