// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "ErhaiBootBoard.h"
#include "../ButtonsLogic.h"

#define STATIC static
#define TRUE 1
#define FALSE 0
#define EFI_ERROR(s) ((s) != 0)
typedef unsigned EFI_STATUS;
typedef unsigned BOOLEAN;
typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uintptr_t UINTN;
enum { EFI_SUCCESS, EFI_UNSUPPORTED, EFI_DEVICE_ERROR, EFI_ACCESS_DENIED, EFI_INVALID_PARAMETER, EFI_TIMEOUT };

#if EXPECT_MAJOR == 8
enum { map = 0xc403000, owner = 0xc42a000, obs = 0xc4c0000, count = 8191, shift = 0 };
#else
enum { map = 0xc402000, owner = 0xc42d000, obs = 0xc440000, count = 1024, shift = 8 };
#endif

static unsigned major = EXPECT_MAJOR, features, calls, waits, writes, status = 1;
static unsigned maps[count], owners[count], reg, channel;
static UINT8 gpio[256] = { [4] = 0x10, [5] = 0x10, [0x41] = 1, [0x46] = 0x80 };
static void stall(unsigned us) { assert(us == 1); ++waits; }
static struct services { void (*Stall)(unsigned); } bs = { stall }, *gBS = &bs;

static void MmioWrite32(UINTN where, UINT32 value)
{
    assert(where >= obs && where < obs + count * 32 && !(where & 31));
    channel = (where - obs) / 32;
    assert(channel == 2 || channel == count - 1);
    reg = (value >> 4) & 255;
    assert(value == ((1u << 27) | (reg << 4)));
    assert(reg == 0x10 || (channel == count - 1 && (reg == 4 || reg == 5 || (reg >= 0x40 && reg <= 0x46))));
    ++writes;
}

static UINT32 MmioRead32(UINTN where)
{
    assert(!(where & 3));
    if (where == 0xc400000) return major << 28;
    if (where == 0xc400004) return features;
    ++calls;
    if (where >= map && where < map + count * 4) return maps[(where - map) / 4];
    if (where >= owner && where < owner + count * 4) return owners[(where - owner) / 4];
    assert(writes > 0);
    if (where == obs + channel * 32 + 8) return status;
    assert(where == obs + channel * 32 + 24 && status == 1);
    return channel == 2 ? 0xC0 : gpio[reg];
}

#include "../ErhaiButtonSpmi.h"

int main(void)
{
    UINT16 pon, down;
    assert(ERHAI_SPMI_MAJOR == EXPECT_MAJOR);
    assert(FindButtonChannels(&pon, &down) == EFI_UNSUPPORTED); // count zero
    features = ~0u;
    assert(FindButtonChannels(&pon, &down) == EFI_UNSUPPORTED);
#if EXPECT_MAJOR == 7
    features = 1025;
    assert(FindButtonChannels(&pon, &down) == EFI_UNSUPPORTED);
#endif
    features = 0x80000000u | count;
    major = 15 - EXPECT_MAJOR;
    assert(FindButtonChannels(&pon, &down) == EFI_UNSUPPORTED);
    assert(!calls && !writes);
    major = EXPECT_MAJOR;
    maps[2] = 0x13 << shift;
    maps[count - 1] = 0x18d << shift;
    maps[3] = maps[2];
    owners[2] = owners[3] = 1;
    assert(FindButtonChannels(&pon, &down) == EFI_ACCESS_DENIED);
    owners[2] = 0;
    maps[0] = maps[2];
    owners[count - 1] = 7;
    assert(FindButtonChannels(&pon, &down) == EFI_ACCESS_DENIED && !writes);
    owners[count - 1] = 0;
#if EXPECT_MAJOR == 8
    maps[4] = 0x1013; // distinguish a different bus from a new EE0 assignment
    maps[5] = 0x1300; // v7 encoding is invalid here
    assert(FindButtonChannels(&pon, &down) == EFI_SUCCESS && writes == 9);
    assert(pon == 2 && down == count - 1);
    for (unsigned i = 0; i < 7; ++i) {
        const unsigned off[] = {4, 5, 0x40, 0x41, 0x42, 0x43, 0x44};
        const unsigned bit[] = {1, 8, 1, 1, 1, 0x80, 1};
        gpio[off[i]] ^= bit[i];
        assert(FindButtonChannels(&pon, &down) == EFI_DEVICE_ERROR);
        gpio[off[i]] ^= bit[i];
    }
    gpio[0x46] = 0;
    assert(FindButtonChannels(&pon, &down) == EFI_DEVICE_ERROR);
    gpio[0x46] = 0x80;
    gpio[5] = 5;
    gpio[0x43] = 1;
    assert(FindButtonChannels(&pon, &down) == EFI_DEVICE_ERROR);
    gpio[0x43] = 0;
    status = 9;
    assert(FindButtonChannels(&pon, &down) == EFI_DEVICE_ERROR);
    status = 1;
#else
    assert(!writes);
#endif
    assert(FindButtonChannels(&pon, &down) == EFI_SUCCESS && pon == 2 && down == count - 1);
    const struct erhai_btn_board buttons = {
        ERHAI_INPUT_PON_POWER_BIT, ERHAI_INPUT_PON_VOL_UP_BIT, ERHAI_INPUT_PON_VOL_DOWN_BIT,
        ERHAI_INPUT_GPIO_VOL_DOWN_BIT, ERHAI_INPUT_GPIO_VOL_UP_BIT
    };
    UINT8 p, d;
    assert(SpmiObserverRead8(pon, 0x10, &p) == EFI_SUCCESS && p == 0xc0);
    assert(SpmiObserverRead8(down, 0x10, &d) == EFI_SUCCESS && d == 0);
    assert(erhai_buttons_decode(p, d, &buttons) == (ERHAI_BTN_POWER | ERHAI_BTN_VOL_BOTH));
    status = 3;
    assert(SpmiObserverRead8(pon, 0x10, &p) == EFI_DEVICE_ERROR);
    status = 0;
    assert(SpmiObserverRead8(down, 0x10, &d) == EFI_TIMEOUT && waits == 1000);
    assert(SpmiObserverRead8(8192, 0x10, &d) == EFI_INVALID_PARAMETER);
    printf("EFI SPMI v%u menu buttons OK\n", EXPECT_MAJOR);
    return 0;
}
