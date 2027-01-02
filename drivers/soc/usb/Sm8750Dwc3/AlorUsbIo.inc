// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included in Sm8750Dwc3.cpp. A dedicated short-lived RAM boot, no power
// transitions or role switches. Never enter the Erhai monitor or cold path.
struct UsbBlock {
  IOBufferMemoryDescriptor *desc;
  void *ptr;
  uint64_t pa;
  bool prepared;
  bool allocate(uint32_t bytes) {
    desc = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, IOOptionBits(kIODirectionInOut) |
        IOOptionBits(kIOMemoryPhysicallyContiguous) | IOOptionBits(kIOMemoryMapperNone), bytes, 4096);
    if (!desc || desc->prepare() != kIOReturnSuccess) return false;
    prepared = true;
    IOByteCount span = 0;
    pa = desc->getPhysicalSegment(0, &span, kIOMemoryMapperNone);
    ptr = desc->getBytesNoCopy();
    if (!ptr || !pa || (pa & 4095u) || span < bytes) return false;
    bzero(ptr, bytes);
    return true;
  }
  void release() {
    if (prepared) desc->complete();
    OSSafeReleaseNULL(desc);
    *this = {};
  }
};

struct AlorIo {
  using Guard = Sm8750AppsSmmuGuard;
  UsbBlock arena, tables;
  Region gcc, tcsr, dwc, smmu;
  static constexpr uint64_t kTcsrPage = sm8750hw::kTcsrUsb2ClkRef & ~0xfffull;
  static constexpr uint64_t kGccPage = sm8750hw::kGcc + sm8750hw::kGccUsb30Bcr;

  bool prepare() {
    using namespace sm8750hw;
    return mapRegion(gcc, kGccPage, 4096) && mapRegion(tcsr, kTcsrPage, 4096) &&
           mapRegion(dwc, kDwc3 + 0xc000, 4096) && mapRegion(smmu, kSmmu, kSmmuBytes) &&
           arena.allocate(Layout::kBytes) && tables.allocate(alor::kUsbWindow.tableBytes());
  }
  void release() {
    arena.release();
    tables.release();
    OSSafeReleaseNULL(gcc.map);
    OSSafeReleaseNULL(tcsr.map);
    OSSafeReleaseNULL(dwc.map);
    OSSafeReleaseNULL(smmu.map);
  }
  bool readSurvey(uint64_t addr, uint32_t &v) {
    if (addr - kGccPage < 4096) v = rd32(gcc.va + (addr - kGccPage));
    else if (addr - kTcsrPage < 4096) v = rd32(tcsr.va + (addr - kTcsrPage));
    else if (addr - sm8750hw::kDwc3 - 0xc000 < 4096) v = coreRead(uint32_t(addr - sm8750hw::kDwc3));
    else return false;
    return true;
  }
  uint32_t coreRead(uint32_t off) { return rd32(dwc.va + (off - 0xc000)); }
  void coreWrite(uint32_t off, uint32_t v) { wr32(dwc.va + (off - 0xc000), v); }
  uint32_t smmuRead(uint32_t off) { return rd32(smmu.va + off); }
  void smmuWrite(uint32_t off, uint32_t v) { wr32(smmu.va + off, v); dsb(); }
  void barrier() { dsb(); }
  void delay(unsigned us) { IODelay(us); }
  uint64_t nowUs() {
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000;
  }
  uint8_t *dma() { return static_cast<uint8_t *>(arena.ptr); }
  void note(const char *, ...) {}
  unsigned sample(alor::RamLog &log, uint8_t *dst, unsigned cap) {
    // Same lock as a msgbuf resize in bsd/kern/subr_log.c. No MMIO,
    // logging, sleeping, or retaining a buffer pointer past the unlock.
    const uint64_t now = nowUs();
    bsd_log_lock_safe();
    const msgbuf *m = msgbufp;
    bool valid = m && m->msg_magic == MSG_MAGIC && m->msg_size > 0 && m->msg_size <= MAX_MSG_BSIZE;
    unsigned n = valid ? log.read(m->msg_bufc, uint32_t(m->msg_size), uint32_t(m->msg_bufx), now, dst, cap)
                       : log.read(nullptr, 0, 0, now, dst, cap);
    bsd_log_unlock();
    return n;
  }
};

alor::Session<AlorIo> ramUsb{};
void ramUsbThread(void *, wait_result_t) {
  auto &h = ramUsb.h;
  if (h.prepare() && ramUsb.begin(static_cast<uint64_t *>(h.tables.ptr), h.tables.pa, h.arena.pa)) {
    sm8750_dwc3_stage = 20;
    // First bring-up with GEVNTSIZ.INTMASK. Use the existing log work
    // interval for EP0 and bulk events too, only in this timed RAM image.
    while (ramUsb.service()) IOSleep(1);
  }
  const bool clean = ramUsb.end();
  if (clean) h.release();
  sm8750_dwc3_stage = -20;
  IOLog("Sm8750Dwc3: RAM log stopped, DMA memory %s\n", clean ? "released" : "retained");
}

bool startRamUsb(IOService *service) {
  auto *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
  auto *record = chosen ? OSDynamicCast(OSData, chosen->getProperty("erhai-ram-log")) : nullptr;
  bool requested = record && alor::logRequested(PE_boot_args(), record->getBytesNoCopy(), record->getLength());
  OSSafeReleaseNULL(chosen);
  static uint32_t claimed;
  if (!requested || __atomic_exchange_n(&claimed, 1u, __ATOMIC_ACQ_REL)) return false;
  thread_t thread;
  if (kernel_thread_start(ramUsbThread, nullptr, &thread) != KERN_SUCCESS) return false;
  thread_deallocate(thread);
  service->setProperty("sm8750-usb", 2, 32);
  service->registerService();
  return true;
}
