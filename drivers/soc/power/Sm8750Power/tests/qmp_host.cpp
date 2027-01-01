// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "AdspQmp.h"
#include <cassert>
#include <cstring>

static constexpr uint32_t up = 0xffff, down = 0xffff0000, box = 64;
static constexpr char message[] = "{class: image, res: load_state, name: adsp, val: on}";
struct Aop {
    uint32_t ram[256] = {}, owner = Sm8750ScmTagA830;
    unsigned take = 0, give = 0, kicks = 0, waits = 0;
    QcomQmp q = {};

    Aop(bool open) {
        ram[0] = 0x4d41494c;
        ram[1] = 1;
        ram[3] = up;
        ram[5] = ram[9] = ram[10] = ram[11] = ram[12] = open ? up : down;
        ram[13] = 104;
        ram[14] = box * 4;
        memset(ram + box + 1, 0xad, 104);
        qcom_qmp_init(&q, ram, sizeof ram, kick, this);
    }
    static void kick(void *p) {
        auto &a = *static_cast<Aop *>(p);
        assert(a.owner == Sm8750ScmTagPower);
        ++a.kicks;
        if (a.ram[box]) {
            assert(a.ram[box] == 100);
            char expected[100] = {};
            memcpy(expected, message, sizeof message);
            assert(!memcmp(a.ram + box + 1, expected, 100) && a.ram[box + 26] == 0xadadadad);
        }
    }
    int send(int stall = 0) {
        uint32_t before[256];
        memcpy(before, ram, sizeof before);
        int rc = adspQmpMessage(q, message, &owner,
            [&](volatile uint32_t *word) {
                assert(word == &owner && *word == Sm8750ScmTagA830 && !kicks && !waits && !give);
                assert(!memcmp(before, ram, sizeof ram));
                if (++take == 2) *word = 0;  // a spurious wake does not transfer ownership
            },
            [&](volatile uint32_t *word) {
                assert(word == &owner && !*word);
                ++give;
            },
            [&](unsigned ms, auto done) {
                assert(owner == Sm8750ScmTagPower && ms == 1000 && !done() && !give);
                ++waits;
                if (stall == q.state) return false;
                switch (q.state) {
                case QcomQmpLinkWait: assert(ram[9] == up && ram[11] == down); ram[10] = up; break;
                case QcomQmpChannelWait: assert(ram[11] == up); ram[5] = up; break;
                case QcomQmpAckWait: assert(ram[6] == up); ram[12] = up; break;
                case QcomQmpSending: assert(ram[box] == 100); ram[box] = 0; break;
                default: assert(false);
                }
                assert(done());
                return true;
            });
        assert(!owner && take == 2 && give == 1);
        return rc;
    }
};

int main() {
    Aop warm(true), cold(false), invalid(false), busy(true), slow(true);
    assert(warm.send() == 0 && warm.waits == 1 && warm.kicks == 1);
    assert(cold.send() == 0 && cold.waits == 4 && cold.kicks == 4);
    invalid.ram[13] = 103;
    assert(invalid.send() == QcomQmpBadDescriptor && !invalid.waits && !invalid.kicks);
    busy.ram[box] = 100;
    assert(busy.send() == QcomQmpBusy && !busy.kicks && !busy.waits);
    assert(busy.ram[box] == 100 && busy.ram[box + 1] == 0xadadadad);
    assert(slow.send(QcomQmpSending) == -60 && !slow.ram[box] && slow.kicks == 1);
    assert(slow.ram[9] == up && slow.ram[11] == up);
    for (int stage = QcomQmpLinkWait; stage <= QcomQmpAckWait; ++stage) {
        Aop lost(false);
        if (stage == QcomQmpLinkWait) lost.ram[11] = 0;
        assert(lost.send(stage) == -60);
        assert(lost.kicks == lost.waits + 1 && lost.q.state == QcomQmpIdle);
        assert(lost.ram[9] == down && lost.ram[11] == (stage == QcomQmpLinkWait ? 0 : down));
        lost.ram[10] = lost.ram[12] = up; // delayed ACK after our failed transaction
        assert(!lost.ram[box] && lost.ram[9] == down);
    }
}
