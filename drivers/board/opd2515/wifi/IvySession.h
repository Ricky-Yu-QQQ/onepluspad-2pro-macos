// SPDX-License-Identifier: BSD-2-Clause-Patent
// ICNSS2 cold start and optional mission-mode request. One serialized, offline session per fresh QRTR client port, never a live radio.
#pragma once
#include "IvyConfig.h"

namespace ivy::wlan {

struct Peer {
    uint32_t node, server, client;
};

// Caller-owned, off stack and disjoint from the input volume. alor.dtsi:1634–1638 gives the middle IPCRTR intent.
// The posted addresses are simulated IOVAs. Nothing in this session maps RAM or dereferences a firmware address.
struct Storage {
    uint8_t packet[0x2000];
    uint8_t phy[Files::phyBytes], aux[Files::auxBytes];
};

class Session {
public:
    enum class Step { Register, HostCap, Capability, Device, Regdb, Board, Phy, Aux, Trace, WaitInit,
                      Calibrate, WaitDone, Complete, Configure, Enable, Mission, Stopped };
    Session(Peer peer, Host host, FatVolume &volume, Storage &buffers, uint64_t phy, uint64_t aux)
        : endpoint(peer), inputs(host), fat(volume), ram(buffers), phyAddress(phy), auxAddress(aux) {}

    Step step() const { return current; }
    bool finished() const { return current == Step::Complete || current == Step::Mission; }
    bool waiting() const { return pending != 0; }

    // Carry only the observed firmware inputs across the cold-start boundary. The host still
    // supplies its CE and MSI windows, and Memory validates the complete layout before use.
    bool handoff(Windows &windows) const {
        if (current != Step::Complete) return false;
        windows.firmwareCaps = capabilities;
        windows.phy = phyAddress;
        windows.aux = files.aux.size ? auxAddress : 0;
        return true;
    }
    // The owner cancels on service withdrawal, disconnect, failed send or an abandoned transcript.
    void cancel() { current = Step::Stopped; pending = 0; }

    // Return QMI bytes at packet + QCOM_QRTR_HEADER. The owner retains this packet until sent or cancelled.
    uint32_t next() {
        using namespace sm8750wifi;
        if (pending || current == Step::WaitInit || current == Step::WaitDone ||
            finished() || current == Step::Stopped) return 0;
        QmiWriter w;
        auto begin = [&](uint16_t mid) {
            pending = mid;
            qmiBegin(w, ram.packet + QCOM_QRTR_HEADER, sizeof ram.packet - QCOM_QRTR_HEADER, kQmiRequest, ++tx, mid);
        };
        switch (current) {
        case Step::Register: begin(kWlfwIndRegister); indications(w); break;
        case Step::HostCap: begin(kWlfwHostCap); inputs.capabilities(w); break;
        case Step::Capability: begin(kWlfwCap); break;
        case Step::Device: begin(kWlfwDeviceInfo); break;
        case Step::Regdb:
        case Step::Board:
        case Step::Trace: {
            const auto kind = current == Step::Trace ? File::Trace : current == Step::Board ? File::Board : File::Regdb;
            const auto &f = download();
            begin(kind == File::Trace ? kWlfwQdssDownload : kWlfwBdfDownload);
            chunk(w, kind, board, f.size, part, [&](uint32_t offset, uint8_t *dest, uint32_t n) {
                return !fat_read(&fat, &f, offset, dest, n);
            });
            break;
        }
        case Step::Phy:
        case Step::Aux: {
            const bool a = current == Step::Aux;
            const auto &f = a ? files.aux : files.phy;
            if (fat_read(&fat, &f, 0, a ? ram.aux : ram.phy, f.size)) { cancel(); return 0; }
            begin(a ? kWlfwAuxUcInfo : kWlfwM3Info);
            wlfwUcode(w, a ? auxAddress : phyAddress, f.size);
            break;
        }
        case Step::Configure: pending = kWlfwWlanCfg; return configBytes;
        case Step::Enable: begin(kWlfwWlanMode); inputs.mode(w, Host::Mission); break;
        case Step::Calibrate: begin(kWlfwWlanMode); inputs.mode(w, Host::Calibration); break;
        default: return 0;
        }
        uint32_t n = qmiEnd(w);
        if (!n) cancel();
        return n;
    }

    // WifiQrtr routes by local port. Check the sender too, including on indications with no matching transaction.
    void receive(Peer from, const uint8_t *bytes, uint32_t length) {
        using namespace sm8750wifi;
        if (current == Step::Stopped || finished() || endpoint.node != from.node ||
            endpoint.server != from.server || endpoint.client != from.client) return;
        QmiMessage m{};
        if (!bytes || !qmiParse(bytes, length, m)) { cancel(); return; }
        if (m.type == kQmiResponse && (!pending || m.transaction != tx || m.message != pending)) return;
        if (m.type != kQmiResponse && m.type != kQmiIndication) return;
        if (length != kQmiHeaderBytes + m.length) { cancel(); return; }
        // Other subscriptions have different mandatory tags, e.g. DRIVER_ASYNC_DATA (service .c:7912–7949).
        if (m.type == kQmiIndication && m.message != kWlfwInitDoneInd && m.message != kWlfwCalDoneInd &&
            m.message != kWlfwReadyInd) return;
        if (!fields(m)) { cancel(); return; }
        if (m.type == kQmiIndication) {
            indicate(m);
        } else {
            pending = 0;
            uint16_t result;
            // Linux qmi.h:81–82. Only a defined failure can skip a rejected optional file.
            if (!qmiResult(m, &result, nullptr) || result > 1 || !advance(m, result == kQmiResultSuccess)) cancel();
        }
        if (current == Step::WaitInit && initialized) current = Step::Calibrate;
        if (current == Step::WaitDone && calibrated && ready) current = Step::Complete;
    }

private:
    friend class Link;  // binds the exact peer and transmits the caller's packet in place
    const Peer endpoint;
    Host inputs;
    FatVolume &fat;
    Storage &ram;
    const uint64_t phyAddress, auxAddress;
    uint64_t capabilities = 0;
    Step current = Step::Register;
    Files files{};
    uint32_t board = 0, part = 0;
    uint16_t pending = 0, tx = 0;
    bool mandatory = false, initialized = false, calibrated = false, ready = false;

    // Called only at the drained cold boundary. Encode while the caller's version and layout
    // are still in scope. Only next() can arm a reply, and Link blocks it until the send succeeds.
    uint32_t configBytes = 0;
    bool stageConfig(const Memory &mem, const char *version, const int *milliC) {
        using namespace sm8750wifi;
        if (current != Step::Complete || !mem.matches(capabilities, phyAddress, files.aux.size ? auxAddress : 0))
            return false;
        QmiWriter w;
        qmiBegin(w, ram.packet + QCOM_QRTR_HEADER, sizeof ram.packet - QCOM_QRTR_HEADER,
                 kQmiRequest, uint16_t(tx + 1), kWlfwWlanCfg);
        configuration(w, mem, version);
        configBytes = qmiEnd(w);
        if (!configBytes) return false;
        inputs.sample(milliC);
        ++tx;
        current = Step::Configure;
        return true;
    }

    const FatFile &download() const {
        return current == Step::Board ? files.bdf : current == Step::Regdb ? files.regdb : files.trace;
    }

    // qmi_encdec.c:58,629–646. Only the result is mandatory on these responses. No mandatory indication fields.
    // The shared reader returns the first match, so exclude duplicate tags and incomplete trailing fields first.
    static bool fields(const sm8750wifi::QmiMessage &m) {
        uint32_t seen[8]{};
        for (uint32_t pos = 0; pos < m.length;) {
            if (m.length - pos < 3) return false;
            const uint8_t *p = m.tlvs + pos;
            const auto tag = p[0];
            if (tag < 0x10 && (m.type != sm8750wifi::kQmiResponse || tag != sm8750wifi::kQmiTlvResult)) return false;
            auto &word = seen[tag / 32];
            const auto bit = 1u << (tag % 32);
            if (word & bit) return false;
            word |= bit;
            const uint32_t n = p[1] | (uint32_t(p[2]) << 8);
            pos += 3 + n;
            if (pos > m.length) return false;
        }
        return true;
    }

    static bool optional(const sm8750wifi::QmiMessage &m, uint8_t tag, unsigned width, uint64_t *out = nullptr) {
        uint32_t n;
        return !sm8750wifi::qmiFind(m, tag, &n) || sm8750wifi::qmiScalar(m, tag, width, out);
    }

    // ICNSS2 main.c:2118–2140,6755 and qmi.c:2749–2762,2769–2837. Asynchronous events may precede the
    // final download or calibration response. Require all three cold markers and the matching acknowledgements.
    void indicate(const sm8750wifi::QmiMessage &m) {
        using namespace sm8750wifi;
        if (m.message == kWlfwInitDoneInd) {
            const bool finalCode = pending && (current == Step::Aux || (current == Step::Phy && !files.aux.size));
            if (!finalCode && current != Step::Trace && current != Step::WaitInit) return;
            if (!optional(m, 0x10, 4) || !optional(m, 0x11, 2) || !optional(m, 0x12, 8)) cancel();
            else initialized = true;
        } else if ((current == Step::Calibrate && pending == kWlfwWlanMode) || current == Step::WaitDone) {
            if (m.message == kWlfwCalDoneInd) {
                if (!optional(m, 0x10, 8)) cancel();
                else calibrated = true;
            } else if (m.message == kWlfwReadyInd) ready = true;
        }
    }

    bool select(const sm8750wifi::QmiMessage &m) {
        // ICNSS2 qmi.c:835–845,894–896. This offline check also enforces an explicit REGDB requirement
        // (wlan_firmware_service_v01.c:2843–2882). ICNSS2 main.c:1454–1461 ignores the REGDB return value.
        uint64_t caps = 0, required = 0;
        if (!sm8750wifi::qmiReadU32(m, 0x11, &board) || !optional(m, 0x1a, 8, &caps) ||
            !optional(m, 0x23, 1, &required) || required > 1) return false;
        capabilities = caps;
        mandatory = required != 0;
        if (!files.open(fat, board, caps & 4) || (mandatory && !files.regdb.size)) return false;
        if (phyAddress < iova || phyAddress > ipa - sizeof ram.phy) return false;
        if (!files.aux.size) return true;
        return auxAddress >= iova && auxAddress <= ipa - sizeof ram.aux &&
               (phyAddress + sizeof ram.phy <= auxAddress || auxAddress + sizeof ram.aux <= phyAddress);
    }

    // ICNSS2 main.c:1303–1410,1454–1505. A rejected optional file ends that download immediately.
    bool advance(const sm8750wifi::QmiMessage &m, bool ok) {
        using namespace sm8750wifi;
        if (!ok && current != Step::Trace && (current != Step::Regdb || mandatory)) return false;
        switch (current) {
        case Step::Register: {
            uint64_t status = 0;
            if (!optional(m, 0x10, 8, &status) || (status & 1)) return false;  // ALREADY_REGISTERED
            current = Step::HostCap;
            break;
        }
        case Step::HostCap: current = Step::Capability; break;
        case Step::Capability:
            if (!select(m)) return false;
            current = Step::Device;
            break;
        case Step::Device: {
            uint64_t address;
            uint32_t size;
            if (!qmiReadU64(m, 0x10, &address) || !address || !qmiReadU32(m, 0x11, &size) ||
                size < 0x200000 || address > UINT64_MAX - size) return false;  // ICNSS2 qmi.c:68,376–401
            current = files.regdb.size ? Step::Regdb : Step::Board;
            break;
        }
        case Step::Regdb:
        case Step::Board:
        case Step::Trace:
            if (ok && ++part <= (download().size - 1) / kWlfwMaxDataBytes) break;
            part = 0;
            current = current == Step::Regdb ? Step::Board : current == Step::Board ? Step::Phy : Step::WaitInit;
            break;
        case Step::Phy:
            if (files.aux.size) { current = Step::Aux; break; }
            [[fallthrough]];
        case Step::Aux: current = files.trace.size ? Step::Trace : Step::WaitInit; break;
        case Step::Calibrate: current = Step::WaitDone; break;
        // ICNSS2 qmi.c:1736–1753,1930–1983,3698–3706. CFG and MODE both require success.
        case Step::Configure: current = Step::Enable; break;
        case Step::Enable: current = Step::Mission; break;
        default: return false;
        }
        return true;
    }
};

}  // namespace ivy::wlan
