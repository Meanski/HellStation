// PS2 backend: game data on a USB stick (mass:), for running the ELF from uLaunchELF
// with the user's MPQs beside it. A loader's (OPL's) disc emulation hung at boot on the
// console (PORTING_LOG 2026-12-04), so this reads the stick with ps2sdk's own drivers
// instead: USBD for the port, BDM and its mass-storage driver for the stick, BDMFS
// FATFS for the file system, and iomanX, which carries the BIOS file manager's calls to
// them, so the port's ordinary file I/O (newlib through FILEIO) reaches "mass:" as it
// does host: and cdrom0:. The modules are embedded in the ELF (bin2c, cmake/port.cmake)
// and loaded from memory; a launcher that left a working mass: (its own drivers still
// on the IOP) is used as it is.
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <kernel.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <sifrpc.h>

#include "Redivivus/port/platform.h"

extern "C" {
extern unsigned char hs_iomanX_irx[], hs_usbd_irx[], hs_bdm_irx[], hs_bdmfs_fatfs_irx[], hs_usbmass_bd_irx[];
extern unsigned int size_hs_iomanX_irx, size_hs_usbd_irx, size_hs_bdm_irx, size_hs_bdmfs_fatfs_irx, size_hs_usbmass_bd_irx;
}

namespace {
bool data_there(const char* dir) {
    char path[160];
    snprintf(path, sizeof path, "%s/d2data.mpq", dir);
    int64_t size = 0;
    return hs_file_stat(path, nullptr, &size, nullptr) == 0 && size > 0;
}
int load(const char* name, unsigned char* irx, unsigned int size) {
    int ret = 0;
    int id = SifExecModuleBuffer(irx, size, 0, nullptr, &ret);
    hs_log("usb: %s loaded (id %d, result %d)", name, id, ret);
    return id;
}
}  // namespace

// Make dir (e.g. "mass:/HELLSTATION") readable; true once its d2data.mpq is there.
// USB enumeration takes a second or two after the drivers load.
extern "C" bool hs_ps2_usb_mount(const char* dir) {
    if (data_there(dir)) {
        hs_log("usb: %s already readable (the launcher's drivers)", dir);
        return true;
    }
    SifInitRpc(0);
    sbv_patch_enable_lmb();
    load("iomanX", hs_iomanX_irx, size_hs_iomanX_irx);
    load("usbd", hs_usbd_irx, size_hs_usbd_irx);
    load("bdm", hs_bdm_irx, size_hs_bdm_irx);
    load("bdmfs_fatfs", hs_bdmfs_fatfs_irx, size_hs_bdmfs_fatfs_irx);
    load("usbmass_bd", hs_usbmass_bd_irx, size_hs_usbmass_bd_irx);
    for (int i = 0; i < 100; i++) {  // up to 10 s
        if (data_there(dir)) {
            hs_log("usb: %s readable after %d ms", dir, i * 100);
            return true;
        }
        hs_sleep_ms(100);
    }
    hs_log("usb: no d2data.mpq in %s after 10 s", dir);
    return false;
}

// A check of the stick's reads against the same file over host: (a ps2link boot with
// usb-data): random offsets, sizes and buffer alignments, the bytes compared. The first
// game over USB decoded a sprite with a garbage size (876 MB asked), which the same
// game over the network never did.
#include <fcntl.h>
#include <unistd.h>
#include <cstdlib>
extern "C" void hs_ps2_usb_check(const char* dir) {
    char a[160], b[160];
    snprintf(a, sizeof a, "%s/d2char.mpq", dir);
    snprintf(b, sizeof b, "host:data/d2char.mpq");
    int fa = open(a, O_RDONLY), fb = open(b, O_RDONLY);
    if (fa < 0 || fb < 0) {
        hs_log("usb check: can't open both (%d, %d)", fa, fb);
        if (fa >= 0) close(fa);
        if (fb >= 0) close(fb);
        return;
    }
    off_t size = lseek(fa, 0, SEEK_END);
    static uint8_t bufA[70000], bufB[70000];
    uint32_t seed = 12345, bad = 0, bytes = 0;
    uint32_t t0 = hs_ticks_ms();
    for (int i = 0; i < 200; i++) {
        seed = seed * 1103515245u + 12345u;
        uint32_t n = 1 + (seed >> 8) % 65536;
        seed = seed * 1103515245u + 12345u;
        off_t at = (off_t)((seed >> 4) % (uint32_t)(size - n));
        seed = seed * 1103515245u + 12345u;
        uint32_t skew = (seed >> 16) % 64;
        memset(bufA, 0xAA, sizeof bufA);
        memset(bufB, 0x55, sizeof bufB);
        lseek(fa, at, SEEK_SET);
        lseek(fb, at, SEEK_SET);
        int ra = read(fa, bufA + skew, n), rb = read(fb, bufB + skew, n);
        bytes += n;
        if (ra != rb || ra != (int)n || memcmp(bufA + skew, bufB + skew, n)) {
            uint32_t first = 0;
            while (first < n && bufA[skew + first] == bufB[skew + first]) first++;
            if (++bad <= 8)
                hs_log("usb check: read %d at %lld, %u bytes into +%u: got %d and %d, first difference at %u",
                       i, (long long)at, (unsigned)n, (unsigned)skew, ra, rb, (unsigned)first);
        }
    }
    close(fa);
    close(fb);
    hs_log("usb check: %u of 200 reads differ (%u KiB in %u ms, both ways)", (unsigned)bad, (unsigned)(bytes >> 10),
           (unsigned)(hs_ticks_ms() - t0));
}
