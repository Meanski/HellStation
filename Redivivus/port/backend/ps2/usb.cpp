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
