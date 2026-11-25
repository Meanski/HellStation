// PS2 backend: deleting on the memory card.
//
// Through newlib, unlink() is ps2sdk's fioRemove (FILEIO RPC 6) to the BIOS's
// FILEIO module, and on mc0: it makes a folder instead (an empty folder where
// the file was, or a new one for a missing path; both report success). Seen in
// PCSX2 2.8.2 running the BIOS's own FILEIO and MCMAN (PORTING_LOG,
// 2026-11-25), so expected on a console too; whether the RPC number or the
// module is at fault wasn't settled. libmc's mcDelete talks to MCSERV and deletes properly
// (a file, or an empty folder). Only for card paths: libmc is set up (mcInit)
// on a disc boot, the only boot whose files are on the card.
#include "Redivivus/port/platform.h"

#include <cerrno>
#include <libmc.h>

extern "C" int hs_ps2_card_delete(const char* path) {
    if (__builtin_strncmp(path, "mc0:", 4) != 0) { errno = EINVAL; return -1; }
    char name[256];
    const char* rest = path + 4;
    int n = __builtin_snprintf(name, sizeof name, "%s%s", *rest == '/' ? "" : "/", rest);
    if (n < 0 || n >= (int)sizeof name) { errno = ENAMETOOLONG; return -1; }
    int result = -1;
    if (mcDelete(0, 0, name) < 0) { errno = EIO; return -1; }
    mcSync(0, nullptr, &result);
    if (result < 0) {
        errno = result == -4 ? ENOENT : EACCES;  // -4: no such file; else not empty, or the card
        return -1;
    }
    return 0;
}
