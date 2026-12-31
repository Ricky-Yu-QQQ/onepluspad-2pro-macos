// SPDX-License-Identifier: BSD-2-Clause-Patent
// One outstanding SCMI request, with the exact size of the board's TX aperture.
#include "Scmi.h"
#include <cassert>
#include <initializer_list>

using namespace sm8750thermal::scmi;

struct Mailbox {
  uint32_t ram[kShmemBytes / 4]{};
  uint32_t calls = 0, value = 0, length = 8, status = kStatusFree, flip = 0;
  uint64_t now = 0, release = 0, latency = 0;
  void (*reply)(Mailbox &) = nullptr;

  uint32_t &word(unsigned offset)
  {
    assert(offset % 4 == 0 && offset < sizeof(ram));
    return ram[offset / 4];
  }
  static Mailbox &get(void *p) { return *static_cast<Mailbox *>(p); }

  Channel connect()
  {
    Channel c;
    c.io = {
      this,
      [](void *p, uint32_t off) {
        auto &m = get(p);
        if (off == kChanStatus && m.now >= m.release) m.word(off) = m.calls ? m.status : kStatusFree;
        return m.word(off);
      },
      [](void *p, uint32_t off, uint32_t v) { get(p).word(off) = v; },
      [](void *p, uint32_t v) {
        auto &m = get(p);
        m.value = v;
        m.calls++;
        assert(m.word(kChanStatus) == 0 && m.word(kChanFlags) == 0);
        m.release = m.now + m.latency;
        m.word(kHeader) ^= m.flip;
        if (m.reply) {
          m.reply(m);
        } else {
          m.word(kLength) = m.length;
          m.word(kPayload) = 0;
        }
      },
      [](void *p) { return get(p).now; },
      [](void *p, uint32_t us) { get(p).now += us; },
    };
    return c;
  }
};

static int32_t send(Channel &ch)
{
  return ch.call(kLevelGet, nullptr, 0, nullptr, nullptr);
}

static void test_transport()
{
  Mailbox m;
  Channel ch = m.connect();
#if defined(XNU_SOC_SM8845)
  static_assert(kShmemTx == 0x81f08100 && kMboxTx == 0x19980000 && kDoorbell == 0x104);
  static_assert(kShmemBytes == 128 && kMboxBytes == 768 && kPayloadWords == 25);
  assert(ch.freeWaitUs == 60000 && ch.replyWaitUs == 30000);
#else
  static_assert(kShmemTx == 0x17b4e000 && kMboxTx == 0x17830000 && kDoorbell == 0x104);
  static_assert(kShmemBytes == 512 && kPayloadWords == 121);
  assert(ch.freeWaitUs == 10000 && ch.replyWaitUs == 50000);
#endif
  for (unsigned i = 0; i <= 1024; ++i) {
    assert(send(ch) == 0);
    assert(m.value == (kPdp ? i + 1u : 1u));
    auto h = decodeHeader(m.word(kHeader));
    assert(h.protocol == 0x13 && h.message == kLevelGet);
    assert(h.token == ((i + unsigned(kPdp)) & 1023));
  }
  uint32_t data[kPayloadWords]{};
  assert(ch.call(kLevelSet, data, kPayloadWords + 1, nullptr, nullptr) < 0);
  assert(m.calls == 1025);
  assert(ch.call(kLevelSet, data, kPayloadWords, nullptr, nullptr) == 0);
  unsigned n = kPayloadWords;
  m.length = kShmemBytes - kHeader;
  assert(ch.call(kLevelGet, nullptr, 0, data, &n) == 0 && n == kPayloadWords - 1);
  for (uint32_t bad : {4u, 9u, kShmemBytes - kHeader + 4, UINT32_MAX}) {
    n = kPayloadWords;
    m.length = bad;
    assert(ch.call(kLevelGet, nullptr, 0, data, &n) == kErrShort && !n);
  }
  m.length = 8;
  m.flip = 1;
  assert(send(ch) == kErrWrongAnswer);
  m.flip = 1u << 18;
  assert(send(ch) == (kPdp ? kErrTimeout : kErrWrongAnswer));
  m = {};  // The channel is initially FREE; only the new reply has ERROR without FREE.
  m.status = kStatusError;
  assert(send(ch) == (kPdp ? kErrChannel : kErrTimeout));
  const unsigned calls = m.calls;
  assert(send(ch) == kErrBusy && calls == m.calls);
}

static void test_timeouts()
{
  Mailbox m;
  Channel ch = m.connect();
  m.release = ch.freeWaitUs;
  m.latency = ch.replyWaitUs;
  assert(send(ch) == 0 && m.now == ch.freeWaitUs + ch.replyWaitUs);
  m = {};
  m.release = ch.freeWaitUs + 1;
  assert(send(ch) == kErrBusy && m.now == ch.freeWaitUs && !m.calls);
  m = {};
  m.latency = ch.replyWaitUs + 1;
  assert(send(ch) == kErrTimeout && m.now == ch.replyWaitUs && m.calls == 1);
}

int main()
{
  test_transport();
  test_timeouts();
}
