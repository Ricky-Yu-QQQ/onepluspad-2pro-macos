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

struct Levels : Mailbox {
  enum Fault { None, Dup, NoProgress, ShortPage, BadCount, Change, Denied, Zero, Overflow } fault = None;
  uint32_t version = 0x40000, total = 8, sustained = 1000, perf = 3, selected = UINT32_MAX;
  bool indexed = true;

  void respond()
  {
    const auto message = decodeHeader(word(kHeader)).message;
    auto result = ram + kPayload / 4;
    assert(result[0] == 1);
    const auto start = result[1];
    result[0] = 0;
    word(kLength) = 8;
    if (message == kDomainAttributes) {
      result[1] = kDomSetLevel | (indexed ? kDomLevelIndexing : 0u);
      result[2] = 0;
      result[3] = sustained;
      result[4] = perf;
      word(kLength) += 16;
    } else if (message == kLevelGet) {
      result[1] = selected;
      word(kLength) += 4;
    } else if (message == kLevelSet) {
      selected = start;
    } else {
      assert(message == kDescribeLevels && start == (calls - 2) * 4 && start < total);
      const unsigned nr = total - start > 4 ? 4 : total - start;
      result[1] = nr | ((total - start - nr) << 16);
      word(kLength) += 4;
      for (unsigned i = 0; i < nr; ++i) {
        const uint32_t id = start + i;
        const uint32_t stride = version >= 0x40000 ? 5 : 3;
        auto e = result + 2 + stride * i;
        e[0] = total - id;
        e[1] = 0;
        e[2] = 0xcccc0007;
        if (stride == 5) {
          e[3] = (total - id) * 100;
          e[4] = id * 2;
        }
        word(kLength) += stride * 4;
      }
      if (!start) return;
      switch (fault) {
        case None: break;
        case Dup: result[2] = total; result[11] = 4; break;
        case NoProgress: result[1] = (total - start) << 16; break;
        case ShortPage: word(kLength) -= 4; break;
        case BadCount: result[1] |= 0x1000; break;
        case Change: result[1] += 1u << 16; break;
        case Denied: result[0] = uint32_t(-3); word(kLength) = 8; break;
        case Zero: result[indexed ? 5 : 2] = 0; break;
        case Overflow: result[2] = UINT32_MAX; break;
      }
    }
  }
  int describe(Domain &d)
  {
    calls = 0;
    reply = [](Mailbox &m) { static_cast<Levels &>(m).respond(); };
    Channel ch = connect();
    return describeDomain(ch, version, 1, d);
  }
};

static void test_levels()
{
  Domain d{};
  Levels m;
  m.total = 32;
  assert(m.describe(d) == 0 && m.calls == 9 && d.count == 32 && d.sustained == 9);
  auto ch = m.connect();
  for (unsigned i = 0; i < d.count; ++i) {
    const auto &l = d.levels[i];
    assert(l.khz == (i + 1) * 100 && l.key == (31 - i) * 2 && l.latencyUs == 7);
    int index;
    assert(levelSet(ch, d, 1, i) == 0 && m.selected == l.key);
    assert(levelGet(ch, d, 1, index) == 0 && index == int(i));
  }
  m.total = 33;
  assert(m.describe(d) == kErrShort && !d.count);
  m.total = 11;
  m.fault = Levels::Dup;
  assert(m.describe(d) == 0 && m.calls == 4 && d.count == 7);
  assert(indexOfKey(d, 8) < 0 && indexOfKey(d, 16) < 0);
  for (auto f : {Levels::NoProgress, Levels::ShortPage, Levels::BadCount, Levels::Change, Levels::Zero,
                 Levels::Denied}) {
    m.fault = f;
    assert(m.describe(d) == (f == Levels::Denied ? -3 : kErrShort) && !d.count);
  }
  m.indexed = false;
  for (auto f : {Levels::Zero, Levels::Overflow}) {
    m.fault = f;
    assert(m.describe(d) == kErrShort && !d.count);
  }
  m.fault = Levels::None;
  assert(m.describe(d) == 0 && d.count == 11 && !d.indexing);
  assert(d.levels[2].khz == 999 && d.levels[2].key == 3);
  m.perf = 0;
  assert(m.describe(d) == 0 && d.levels[10].khz == 11);
  m.perf = 3;
  m.version = 0x30000;
  m.indexed = true;
  assert(m.describe(d) == 0 && !d.indexing && d.levels[2].khz == 1000);
  m.indexed = false;
  m.sustained = UINT32_MAX;
  assert(m.describe(d) == kErrShort && !d.count);
}

int main()
{
  test_levels();
  test_transport();
  test_timeouts();
}
