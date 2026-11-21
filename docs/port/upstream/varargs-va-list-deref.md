# Draft upstream issue: variadic bodies read `va_list` as an x86 stack pointer

*For the owner to file at https://github.com/jaenster/redivivus/issues (template: generator bug).
Add the functions' addresses from the Ghidra DB before filing.*

**Functions:** `D2Client::UI::Inv::wsprintf` (`Source/D2Client/UI/Inv.cpp`) and
`D2Lang::Unicode::UNISYS::UNICODE_FormatWideString` (`Source/D2Lang/Unicode/UNISYS.cpp`).

**Emitted code (Inv.cpp):**

```cpp
va_list __va;
va_start(__va, wszFormat);
...
if (*(uint16_t**)__va) {
  ppwVarArgCursor = (uint16_t**)__va;
  pwArgSrc = *(uint16_t**)__va;
  do {
    ...
    pwArgSrc = ppwVarArgCursor[1];
    ppwVarArgCursor++;
```

`UNISYS.cpp` does the same (`pArgSave = *(uint16_t**)__va; ppArgCur = (uint16_t**)__va;`, then
`ppArgCur++; pArgSave = *ppArgCur;` per format spec).

Both treat the `va_list` object as a pointer to the arguments laid out on the caller's stack, which
is what MSVC's x86 `va_list` is (and i386 SysV's, so an i686 Linux build works). It isn't portable C++:
on any ABI where `va_list` is a struct or the variadic arguments arrive in registers (x86-64 SysV,
AArch64, MIPS EABI as on the PS2's EE) the bodies read garbage.

**Effect:** on a MIPS (PS2 EE) build every magic item name is drawn as its bare positional format,
e.g. `%1 %2` instead of "Stout Small Charm of Good Luck" (string 0x6b2 is `%0 %1 %2`), and
`UNICODE_FormatWideString`'s `%d`/`%s` output (death message, gold prompts, character-select expiry
text) is wrong the same way.

**Suggested generator fix:** when a function's body walks its variadic arguments, emit `va_arg`
(`va_arg(__va, uint16_t*)` for a pointer, `va_arg(__va, int)` for a number) instead of dereferencing
`__va`; `wsprintf` collects string arguments until a null one, `UNICODE_FormatWideString` takes one
argument per `%` spec (including `%%`).

**Workaround in HellStation:** `Redivivus/port/overrides/varargs_format.cpp` replaces both with
`va_arg` versions of the same logic.
