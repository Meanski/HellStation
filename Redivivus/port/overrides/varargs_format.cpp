// Two generated wide-string formatters walk their `...` arguments by treating the va_list
// as a pointer into the caller's stack (`*(uint16_t**)__va`, then `ppArgCur[1]`). That is
// how MSVC's x86 va_list works, and it holds on i686 Linux, but not on the EE: its ABI
// keeps a different va_list, so on the PS2 the formatters never see their arguments.
// Seen as magic item names drawn as a literal "%1 %2" (the item-name formats are
// positional, "%0 %1 %2"). These replacements read the arguments with va_arg and do
// what the generated bodies do.
//
//   D2Client::UI::Inv::wsprintf (Inv.cpp; built as wsprintfA by the platform header's
//     macro): copies each string argument (until a null one) into a slot of 200
//     characters, handles the optional "a<n>n<m>:" gender/number prefix of the format
//     with INV_ExtractTextBetweenBrackets, copies the rest of the format to the
//     destination and has INV_SubstituteFormatToken replace %0, %1, ... in turn.
//   D2Lang::Unicode::UNISYS::UNICODE_FormatWideString (UNISYS.cpp): printf-style %d %u
//     %s %% into at most nMaxChars characters. Kept quirks: every %-spec consumes an
//     argument (%% too); a null or empty %s appends nothing and ends the formatting.
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "Redivivus/port/platform.h"

extern "C" {
__thiscall uint16_t* hs_vf_find(uint16_t* text, uint16_t ch) __asm__("_ZN6D2Lang7Unicode6UNISYS20UNICODE_FindWideCharEPtt");
__fastcall uint16_t* hs_vf_copy(uint16_t* dst, uint16_t* src) __asm__("_ZN6D2Lang7Unicode6UNISYS21STRING_CopyWideStringEPtS2_");
__fastcall uint16_t* hs_vf_put(uint16_t* dst, uint16_t* src, size_t n) __asm__("_ZN6D2Lang7Unicode6UNISYS29WSTRING_PutWideCharIntoBufferEPtS2_j");
__fastcall void hs_vf_substitute(uint16_t* text, int32_t index, uint16_t* with) __asm__("_ZN8D2Client13_SkillHelpers25INV_SubstituteFormatTokenEPtiS1_");
__fastcall void hs_vf_brackets(uint16_t* text, short* open) __asm__("_ZN8D2Client2UI3Inv30INV_ExtractTextBetweenBracketsEPtPs");

void hs_inv_wsprintf(uint16_t* dst, uint16_t* fmt, ...) __asm__("_ZN8D2Client2UI3Inv9wsprintfAEPtS2_z");
void hs_unicode_format(int32_t max, uint16_t* dst, uint16_t* fmt, ...) __asm__("_ZN6D2Lang7Unicode6UNISYS24UNICODE_FormatWideStringEiPtS2_z");
}

namespace {
constexpr int kSlots = 10, kSlotChars = 200;  // the generated body's 2000-character array
}

void hs_inv_wsprintf(uint16_t* dst, uint16_t* fmt, ...) {
    if (!fmt) return;
    static uint16_t args[kSlots][kSlotChars];  // 4 KB: kept off the EE's small thread stacks
    std::memset(args, 0, sizeof args);
    int n = 0;
    va_list ap;
    va_start(ap, fmt);
    for (uint16_t* a = va_arg(ap, uint16_t*); a && n < kSlots; a = va_arg(ap, uint16_t*)) hs_vf_copy(args[n++], a);
    va_end(ap);

    uint16_t* colon = hs_vf_find(fmt, u':');
    if (colon) {
        uint16_t ms[6] = {u'[', u'm', u's', u']', 0, 0};
        uint16_t* p = hs_vf_find(fmt, u'a');
        int ai = p && p < colon ? p[1] - u'0' : -1;
        p = hs_vf_find(fmt, u'n');
        int ni = p && p < colon ? p[1] - u'0' : -1;
        if (ai >= kSlots || ni >= kSlots) ai = ni = -1;  // the generated body doesn't check
        if (ai != -1) {
            if (ni == -1) {
                hs_vf_brackets(args[ai], (short*)ms);
            } else {
                uint16_t form[6] = {};
                if (args[ni][0] == u'[') {
                    hs_vf_put(form, args[ni], 4);       // "[xx]" names the form
                    hs_vf_copy(args[ni], args[ni] + 4); // the rest is the noun
                } else {
                    hs_vf_copy(form, ms);
                }
                if (args[ai][0] == u'[') hs_vf_brackets(args[ai], (short*)form);
            }
        } else if (ni != -1) {
            hs_vf_copy(args[ni], args[ni] + 4);
        }
        fmt = colon + 1;
    }
    hs_vf_copy(dst, fmt);
    for (int i = 0; i < n; i++) hs_vf_substitute(dst, i, args[i]);
}

void hs_unicode_format(int32_t max, uint16_t* dst, uint16_t* fmt, ...) {
    if (!fmt || !dst || max <= 0) return;
    va_list ap;
    va_start(ap, fmt);
    int n = 0;
    auto put = [&](uint16_t c) -> bool {
        if (n >= max - 1) return false;
        dst[n++] = c;
        return true;
    };
    dst[0] = 0;
    for (; *fmt; fmt++) {
        if (*fmt != u'%') {
            if (!put(*fmt)) break;
            continue;
        }
        uint16_t spec = fmt[1];
        if (spec == 0) { put(u'%'); break; }
        fmt++;
        if (spec == u'd' || spec == u'u') {
            int v = va_arg(ap, int);
            char num[16];
            std::snprintf(num, sizeof num, spec == u'd' ? "%d" : "%u", v);
            bool ok = true;
            for (const char* c = num; *c && ok; c++) ok = put((uint16_t)*c);
            if (!ok) break;
        } else if (spec == u's') {
            uint16_t* s = va_arg(ap, uint16_t*);
            if (!s || !*s) break;  // as the generated body: nothing more is formatted
            bool ok = true;
            for (; *s && ok; s++) ok = put(*s);
            if (!ok) break;
        } else if (spec == u'%') {
            (void)va_arg(ap, int);  // the generated body steps its argument cursor here too
            if (!put(u'%')) break;
        } else {
            hs_log("unicode format: unknown spec %%%c, written as is", spec < 128 ? (char)spec : '?');
            if (!put(u'%') || !put(spec)) break;
        }
    }
    dst[n] = 0;
    va_end(ap);
}
