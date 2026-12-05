// The hsaudio.irx RPC interface, shared by the IOP module and the EE backend.
#pragma once

#define HSA_SID 0x48534131  // "HSA1"
#define HSA_HEADER 64                       // command words; data starts here (64-byte aligned for DMA)
#define HSA_RPC_BUFFER (HSA_HEADER + 16 * 1024)  // per call: up to 16 KiB of ADPCM

#define HSA_FILL_ONE_SHOT 0xFFFFFFFFu  // HSA_FILL's a[1]: no ring; each op's last block ends its voice (flag 1)
enum {
    HSA_INIT = 1,
    HSA_WRITE = 2,
    HSA_PARAMS = 3,
    HSA_KEY = 4,
    HSA_STATUS = 5,
    HSA_READ = 6,
    HSA_FILL = 7,  // a[0] ops (at most 3), a[1] the ring's blocks, then (from, to, bytes, first block) each: SPU2 to SPU2, or silence when from is 0; a[14] silent bytes to follow each copy in the same write (0: none)
};

// The disc read cache (disc.c): its own server, so a read waiting on the drive
// doesn't hold up audio.
#define HSD_SID 0x48534431  // "HSD1"
#define HSD_HEADER 64
#define HSD_RPC_BUFFER (HSD_HEADER + 32 * 1024)  // up to 32 KiB a read
enum {
    HSD_FIND = 1,
    HSD_READ = 2,
};

// The sprite decode cache (l2.c): its own server too.
#define HSL_SID 0x48534c31  // "HSL1"
#define HSL_HEADER 64
#define HSL_KEY_WORDS 8
#define HSL_RPC_BUFFER (HSL_HEADER + 32 * 1024)
enum {
    HSL_PUT = 1,
    HSL_GET = 2,
    HSL_INFO = 3,
    HSL_GET_DIRECT = 4,  // the entry DMA'd straight to the caller's buffer (l2.c)
    HSL_CONFIG = 5,      // a[8] bytes to leave free, a[9] the pool's most, before the pool exists; replies a[0] pool bytes, a[1] largest free piece, a[2] free in all
};
