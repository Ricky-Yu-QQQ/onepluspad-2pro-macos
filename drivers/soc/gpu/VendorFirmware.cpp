// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "VendorFirmware.h"
#include "NativeAdrenoSha256.h"
#if !defined(XNU_SOC_SM8845)
#include "StockFirmware.h"
#endif
#include <libkern/c++/OSData.h>
#include <string.h>

Adreno830Firmware gpuFirmware[4];
static OSDictionary *owner;

IOReturn retainVendorFirmware(OSDictionary *files)
{
#if defined(XNU_SOC_SM8845)
    // OPD2515 pins are for offline checks. The live GPU path has not been qualified.
    (void)files;
    return kIOReturnUnsupported;
#else
    Adreno830Firmware images[4] = {};
    static_assert(sizeof(images) == sizeof(gpuFirmware));
    static_assert(sizeof(kFiles) / sizeof(kFiles[0]) == sizeof(images) / sizeof(images[0]));
    if (!files || files->getCount() != 4) return kIOReturnBadArgument;
    for (unsigned i = 0; i < 4; ++i) {
        const auto &spec = kFiles[i];
        auto *data = OSDynamicCast(OSData, files->getObject(spec.name));
        if (!data || data->getLength() != spec.length) return kIOReturnBadArgument;
        auto &image = images[i];
        image.bytes = static_cast<const uint8_t *>(data->getBytesNoCopy());
        image.length = spec.length;
        NativeAdrenoSha256::hash(image.bytes, spec.length, image.sha256);
        if (memcmp(image.sha256, spec.digest, sizeof(image.sha256))) return kIOReturnBadMedia;
    }
    OSDictionary *expected = nullptr;
    files->retain();
    if (!__atomic_compare_exchange_n(&owner, &expected, files, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        files->release();
        return kIOReturnExclusiveAccess;
    }
    memcpy(gpuFirmware, images, sizeof(images));
    return kIOReturnSuccess;
#endif
}

// Called only when creation of the worker failed, before a GPU access.
void releaseVendorFirmware()
{
    memset(gpuFirmware, 0, sizeof(gpuFirmware));
    OSDictionary *files = __atomic_exchange_n(&owner, nullptr, __ATOMIC_ACQ_REL);
    if (files) files->release();
}
