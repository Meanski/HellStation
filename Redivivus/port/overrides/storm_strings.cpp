// Storm's bounded string copy and append (SStrCopy, SStrPack in 3rdparty/Storm/Source/SSTR.cpp)
// as their x86 originals: they read the source a byte at a time through 32-bit loads
// (`*(uint32_t*)p` with p unaligned) and store four bytes at a time to wherever the
// destination happens to be. x86 doesn't care and PCSX2 reads and writes through it;
// a real EE raises an address error. The first boot on a console stopped there, in
// SStrPack called from Fog's log-folder path (FILETOOLS_GetUserMyDocumentsDiabloIIGameLogsFolder,
// a misaligned store, PORTING_LOG 2026-12-04). Same results, byte by byte.
// SStrLen aligns its scan before reading words, so it stays.
#include <cstdint>
#include <cstring>

namespace Storm::Source::SSTR {

// Copy at most nBufferOutputLength - 1 characters and terminate; the number copied.
uint32_t __stdcall SStrCopy(char* szBufferOutput, char* szBufferInput, int32_t nBufferOutputLength) {
    if (!szBufferOutput || !szBufferInput || !nBufferOutputLength) return 0;
    uint32_t room = (uint32_t)nBufferOutputLength - 1, n = 0;
    while (n < room && szBufferInput[n]) { szBufferOutput[n] = szBufferInput[n]; n++; }
    szBufferOutput[n] = '\0';
    return n;
}

// Append to the string in szText, the whole no longer than nBufferLength - 1
// characters; the length of the result. 0x7fffffff means "unbounded": the original
// leaves the buffer's last byte alone then.
uint32_t __stdcall SStrPack(char* szText, char* szSource, uint32_t nBufferLength) {
    if (!szText || !szSource || !nBufferLength) return 0;
    uint32_t room = nBufferLength - 1;
    if (nBufferLength != 0x7fffffffu) szText[room] = '\0';
    uint32_t n = 0;
    while (n < room && szText[n]) n++;
    for (uint32_t i = 0; n < room && szSource[i]; i++) szText[n++] = szSource[i];
    szText[n] = '\0';
    return n;
}

}  // namespace Storm::Source::SSTR
