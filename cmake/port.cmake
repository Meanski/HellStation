# HellStation port builds (-DREDIVIVUS_PORT=ON): the generated tree on a
# non-Windows target, over the Win32 shim in Redivivus/port/.
#
# CMakeLists.txt calls three functions from here at fixed points:
#   hs_port_sources(<list>)   which hand-written upstream files a port replaces
#   hs_port_flags(<target>)   the compile environment game code sees
#   hs_port_link(<target>)    shim, backend and system libraries
# Everything else about the port lives in this file.

set(HS_PORT_DIR "${D2_ROOT}/Redivivus/port")
if(NOT HS_PORT_BACKEND)
    set(HS_PORT_BACKEND sdl)
endif()

# mingw-w64's Win32 API headers: declarations only, a build dependency
# (Debian: mingw-w64-i686-dev). Searched after the target's own headers.
find_path(HS_MINGW_INCLUDE NAMES windows.h winsock2.h
    PATHS "$ENV{HS_MINGW_INCLUDE}" /usr/i686-w64-mingw32/include /usr/share/mingw-w64/include /opt/mingw-w64/include
    NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
if(NOT HS_MINGW_INCLUDE)
    message(FATAL_ERROR "REDIVIVUS_PORT needs mingw-w64's headers (mingw-w64-i686-dev); set HS_MINGW_INCLUDE")
endif()

# Upstream's hand-written support that is Windows/PE specific. Each has a port
# counterpart under Redivivus/port/ (or is not needed there), named alongside.
set(HS_PORT_REPLACED
    "${D2_ROOT}/Redivivus/d2_link_support.s"   # port/link_data.cpp (generated)
    "${D2_ROOT}/Redivivus/d2_crash.cpp"        # port crash handler (signals)
    "${D2_ROOT}/Redivivus/d2_patch.cpp"        # port/patches.cpp (linker --wrap)
)

function(hs_port_sources var)
    set(srcs ${${var}})
    list(REMOVE_ITEM srcs ${HS_PORT_REPLACED})
    if(HS_PORT_BACKEND STREQUAL "ps2")
        # x87 inline asm; port/win32/crt_impl_portable.cpp carries the rest.
        list(REMOVE_ITEM srcs "${D2_ROOT}/Redivivus/d2_crt_impl.cpp")
    endif()
    set(${var} ${srcs} PARENT_SCOPE)
endfunction()

set(HS_GAME_DEFS -D_WIN32 -DHELLSTATION_PORT)
if(HS_PORT_BACKEND STREQUAL "ps2")
    # int32_t is int on every platform the tree was built for (d2_platform.h
    # overloads on int32_t vs LONG); the EE's GCC makes it long.
    list(APPEND HS_GAME_DEFS -U__INT32_TYPE__ -D__INT32_TYPE__=int
        -U__UINT32_TYPE__ "-D__UINT32_TYPE__=unsigned int"
        -U__INT_LEAST32_TYPE__ -D__INT_LEAST32_TYPE__=int
        -U__UINT_LEAST32_TYPE__ "-D__UINT_LEAST32_TYPE__=unsigned int")
endif()
# -fvisibility=hidden: the game's and the shim's Win32 names (socket, select,
# send, ...) must never be exported, or host libraries that call the POSIX
# function of the same name would bind to the stdcall Win32 one.
# -ffunction-sections/-fdata-sections + --gc-sections: d2_enums.h gives every TU
# its own copy of thousands of static const enum constants (16.6 MB of .rodata
# on the EE at -O0) and the tree carries code no port reaches; the linker drops
# whatever nothing references.
set(HS_GAME_FLAGS -fshort-wchar -fvisibility=hidden -ffunction-sections -fdata-sections "-I${HS_PORT_DIR}/include" "SHELL:-idirafter ${HS_MINGW_INCLUDE}")

function(hs_port_flags target)
    # BEFORE: the prelude has to precede d2_platform.h's forced include.
    target_compile_options(${target} BEFORE INTERFACE
        "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${HS_PORT_DIR}/prelude.h>")
    target_compile_options(${target} INTERFACE
        "$<$<COMPILE_LANGUAGE:CXX>:${HS_GAME_DEFS};${HS_GAME_FLAGS}>")
endfunction()

# Overrides: generated functions a port replaces with hand-written ones, because
# the generated body is wrong for a non-VC8 compiler or carries a Blizzard bug
# upstream patches at runtime on x86 (docs/port/overrides.md has the why and the
# retire condition for each). After the module library is built, the generated
# definition is weakened in the archive so the definition in
# Redivivus/port/overrides/ wins at link; file-statics the override needs are
# renamed and globalized. Format: module|symbol to weaken|old=new static, ...
set(HS_PORT_OVERRIDES
    "D2gfx|-|_ZN7D2DDraw8Renderer10DirectDraw23DirectDrawFunctionTableE=hs_dropped_ddraw,_ZN7D2Glide8Renderer5Glide18GlideFunctionTableE=hs_dropped_glide,_ZN10D2Direct3D8Renderer21Direct3DFunctionTableE=hs_dropped_d3d,_ZN5D2Gdi8Renderer8Windowed21WindowedFunctionTableE=hs_renderer_table"
    "D2CMP|_ZN5D2CMP7Pallete20PALETTE_LoadFromFileEPci"
    # lvlprest.txt's 461 KiB table kept packed, rows unpacked as asked for (overrides/lvlprest_compact.cpp).
    "D2Common|_ZN8D2Common8DATATBLS7LvlTbls20TXT_LvlPrest_GetLineEi"
    "D2Common|_ZN8D2Common8DATATBLS7LvlTbls30TXT_LvlPrest_FindLineByLevelIdEj"
    # Variadic formatters that read va_list as an x86 stack pointer (overrides/varargs_format.cpp).
    "D2Client|_ZN8D2Client2UI3Inv9wsprintfAEPtS2_z"
    "D2Lang|_ZN6D2Lang7Unicode6UNISYS24UNICODE_FormatWideStringEiPtS2_z"
    "D2CMP|_ZN5D2CMP7Pallete22PALETTE_GetItemPaletteEii"
    "D2CMP|_ZN5D2CMP3SRC7GfxHash26GFXHASH_CalcDirectionIndexEP13D2GfxDataStrcPjP23D2CelFileCacheEntryStrc"
    # The palette loader reads its .pl2 in order into its tables (overrides/palette_load_pieces.cpp).
    "D2Win|_ZN5D2Win3Src12D2WinPalette25D2WINPAL_LoadPaletteFilesEPcS2_|_ZL21gnPaletteIndexCounter=hs_D2Win_gnPaletteIndexCounter,_ZL21gPaletteTransposeBase=hs_D2Win_gPaletteTransposeBase,_ZL18gPaletteMenuInGame=hs_D2Win_gPaletteMenuInGame,_ZL19gPaletteAct1Outdoor=hs_D2Win_gPaletteAct1Outdoor,_ZL12gPaletteAct2=hs_D2Win_gPaletteAct2,_ZL13gPaletteUnits=hs_D2Win_gPaletteUnits,_ZL22gPaletteDataMenuInGame=hs_D2Win_gPaletteDataMenuInGame,_ZL27MostLikelyCurrentPalletePtr=hs_D2Win_MostLikelyCurrentPalletePtr,_ZL16gPaletteDataBase=hs_D2Win_gPaletteDataBase,_ZL12gPaletteAct5=hs_D2Win_gPaletteAct5"
    # The sprite cache's control block, for emptying it at an act change (overrides/act_change_flush.cpp).
    "D2CMP|-|_ZL24D2GfxMemoryStrc_0089db60=hs_D2CMP_GfxMemory,_ZL15gSpriteCacheLru=hs_D2CMP_gSpriteCacheLru"
    "D2Client|-|_ZL24gnSoundBufferBytesLoaded=hs_D2Client_gnSoundBufferBytesLoaded"
    # The players' sprite-preload status table, marked loaded (overrides/sprite_precache_off.cpp).
    "D2Client|-|_ZL23gaSpriteLoadStatusTable=hs_D2Client_gaSpriteLoadStatusTable"
    # Storm's string copy and append, byte by byte: the originals load and store words
    # through unaligned pointers, an address error on a real EE (overrides/storm_strings.cpp).
    # The start-up settings struct is pack(1) with words at odd offsets: its reader and
    # owner, with byte stores and an aligned struct (overrides/ini_config_aligned.cpp).
    "Game|_ZN4Game4Main22MISC_GetValueFromD2IniEP15D2IniConfigStrc"
    "Game|_ZN4Game4Main18PreInitApplicationEiPPc|_ZN4Game4MainL62CLIENT_CheckIfApplicationModeIsInCommandLineAndSetItToArgumentEPjPc=hs_Game_CLIENT_CheckAppMode"
    # The COF packs copied to aligned records at load (overrides/cof_aligned.cpp).
    "D2Client|-|_ZN8D2Client6Engine3GfxL25GFX_LoadAndHashCofArchiveEPcP14D2CofCacheStrc=hs_D2Client_GFX_LoadAndHashCofArchive,_ZN8D2Client6Engine3GfxL24GFX_AsyncLoadUnitSpritesEiP10D2UnitStrci=hs_D2Client_GFX_AsyncLoadUnitSprites,_ZL18gnCofCacheMemUsage=hs_D2Client_gnCofCacheMemUsage"
    # The string tables' key lookup, without misaligned reads (overrides/strtable_lookup.cpp).
    "D2Lang|-|_ZN6D2Lang8StrTable8strtableL24STRTABLE_FindStringByKeyEPPtPhS3_P24D2StringTableTblFileStrc=hs_D2Lang_STRTABLE_FindStringByKey"
    # The sprite cache's DC6 frame finder, without its misaligned word read (overrides/dc6_frames.cpp).
    "D2CMP|-|_ZN5D2CMP3SRC11SpriteCacheL26SPRITECACHE_FindFrameBlockEP13D2GfxDataStrcPhP20D2CelDecodeStateStrc=hs_D2CMP_SPRITECACHE_FindFrameBlock"
    # What a sprite request would read, worked out ahead of the game (overrides/sprite_async.cpp).
    "D2CMP|-|_ZN5D2CMP3SRC11SpriteCacheL22SPRITECACHE_FindOrLoadEPcP13D2GfxDataStrc=hs_D2CMP_SPRITECACHE_FindOrLoad,_ZN5D2CMP3SRC11SpriteCacheL19SPRITECACHE_LoadDC6EPcP13D2GfxDataStrcS2_=hs_D2CMP_SPRITECACHE_LoadDC6,_ZN5D2CMP3SRC11SpriteCacheL19SPRITECACHE_LoadDCCEPcS2_P13D2GfxDataStrc=hs_D2CMP_SPRITECACHE_LoadDCC,_ZL14gaGfxHashTable=hs_D2CMP_gaGfxHashTable"
    # MPQ block decryption a word at a time at any address (overrides/storm_decrypt.cpp).
    "Storm|-|_ZN5Storm6Source5SFileL13SFILE_DecryptEjPjj=hs_Storm_SFILE_Decrypt,_ZL21g_pStormMpqCryptTable=hs_Storm_CryptTable"
    # Sector decompression from an aligned copy (overrides/storm_decompress.cpp).
    "Storm|_ZN5Storm6Source5SComp15SCompDecompressEPjS2_S2_jj"
    "Storm|_ZN5Storm6Source4SSTR8SStrCopyEPcS2_i"
    "Storm|_ZN5Storm6Source4SSTR8SStrPackEPcS2_j"
    "Storm|-|_ZN5Storm6Source4SMemL29SMemCalculateAllocationLayoutEjPiS2_S2_S2_=hs_Storm_SMemCalculateAllocationLayout,_ZL11DebugMemory=hs_Storm_DebugMemory,_ZL13ProtectMemory=hs_Storm_ProtectMemory"
    "D2CMP|_ZN5D2CMP3SRC8LRUCache15LRUCACHE_UnlinkEP18D2LRUCacheNodeStrcP14D2LRUCacheStrc|_ZN5D2CMP3SRC8LRUCacheL18LRUCACHE_PopOldestEP14D2LRUCacheStrc=hs_D2CMP_LRUCACHE_PopOldest"
    "Storm|-|_ZN5Storm6Source5SFileL21SFILE_SearchHashTableEP13D2ArchiveStrcscPc=hs_Storm_SFILE_SearchHashTable,_ZN5Storm6Source5SFileL10SFILE_HashEiPc=hs_Storm_SFILE_Hash"
    "Storm|-|_ZN5Storm6Source5SFileL26SFILE_HandleAsyncReadErrorEP18D2StormAsyncOpStrc=hs_Storm_HandleAsyncReadError,_ZL26lpCriticalSection_00779068=hs_Storm_StreamCs,_ZL14ghAsyncIOEvent=hs_Storm_ghAsyncIOEvent"
    "D2Sound|-|_ZL22gpWavFileCacheListHead=hs_D2Sound_gpWavFileCacheListHead,_ZL21gpaSoundEffectBuffers=hs_D2Sound_gpaSoundEffectBuffers"
    "D2Launch|-|_ZL27gaCharSelScreenSlotControls=hs_D2Launch_gaCharSelScreenSlotControls,_ZL25g_nCharSelNavigationIndex=hs_D2Launch_g_nCharSelNavigationIndex,_ZL24gnCharSelScreenSlotCount=hs_D2Launch_gnCharSelScreenSlotCount"
    "D2Client|-|_ZL21pSpellsClassSkilltree=hs_D2Client_pSpellsClassSkilltree,_ZL18gpInvMercBodyImage=hs_D2Client_gpInvMercBodyImage,_ZL25WaypointWayGateBackGround=hs_D2Client_WaypointWayGateBackGround"
    # The controller (overrides/controller_world.cpp, controller_panels.cpp): hotkey labels
    # become pad glyphs; the hotkeys, the popup's icons, the body slots, the belt, the
    # skill tree's tab and the waypoint list are read.
    "D2Client|_ZN8D2Client2UI8SpellSel27SPELLSEL_DrawKeyBindingTextEiiii|_ZL23gSpellSelectionSkillIDs=hs_D2Client_gSpellSelectionSkillIDs,_ZL26gSpellSelLeftSkillBindings=hs_D2Client_gSpellSelLeftSkillBindings,_ZL27gSpellSelRightSkillBindings=hs_D2Client_gSpellSelRightSkillBindings,_ZL19gSpellSelGridRegion=hs_D2Client_gSpellSelGridRegion,_ZL19nSkillTreeActiveTab=hs_D2Client_nSkillTreeActiveTab"
    "D2Client|-|_ZL13gaNpcShopTabs=hs_D2Client_gaNpcShopTabs,_ZL20CurrentInventoryPage=hs_D2Client_CurrentInventoryPage,_ZL16gaNpcShopButtons=hs_D2Client_gaNpcShopButtons,_ZL20gaNpcShopButtonTable=hs_D2Client_gaNpcShopButtonTable,_ZL14NPCButtonArray=hs_D2Client_NPCButtonArray,_ZL25CurrentNpcButtonSelection=hs_D2Client_CurrentNpcButtonSelection"
    "D2Client|-|_ZL28gaPlayerBodySlotScreenCoords=hs_D2Client_gaPlayerBodySlotScreenCoords,_ZL16gnBeltPanelState=hs_D2Client_gnBeltPanelState,_ZL26WaypointCurrentSelectedAct=hs_D2Client_WaypointCurrentSelectedAct,_ZL36MaximumAmountOfWaypointInSelectedAct=hs_D2Client_MaximumAmountOfWaypointInSelectedAct,_ZL19gaStatScreenButtons=hs_D2Client_gaStatScreenButtons"
)

# Wraps: generated functions the port interposes on rather than replaces. Before
# the module's archive is built, the definition in one object file is renamed to
# hs_orig_<symbol>; every caller outside that object then reaches the wrapper in
# Redivivus/port/overrides/, which calls hs_orig_<symbol>.
# Format: module|source file (tree-relative)|symbol
set(HS_PORT_WRAPS
    "Fog|Source/Fog/Src/AsyncData.cpp|_ZN3Fog3Src9AsyncData31STRUCT_AllocAsyncData_Line0x128EP17D2PoolManagerStrcPcijjPvP23D2AsyncDataCallbackStrciS4_i"
    "Fog|Source/Fog/Source/SFile.cpp|_ZN3Fog6Source5SFile22ERRORMANAGER_FReadFileEP13D2MPQFileStrcPvjPjP11_OVERLAPPEDP26D2StormAsyncCompletionStrci"
    "Storm|3rdparty/Storm/Source/SMem.cpp|_ZN5Storm6Source4SMem9SMemAllocEjPcjj"
    "Storm|3rdparty/Storm/Source/SMem.cpp|_ZN5Storm6Source4SMem8SMemFreeEPvPcim"
    "Storm|3rdparty/Storm/Source/SMem.cpp|_ZN5Storm6Source4SMem11SMemReAllocEPjjPcij"
    "D2Win|Source/D2Win/Src/D2WinArchive.cpp|_ZN5D2Win3Src12D2WinArchive13IMAGE_LoadDC6EPci"
    "D2Win|Source/D2Win/D2WinAnimImage.cpp|_ZN5D2Win14D2WinAnimImageEiiiiP3DC6iPFiP12D2ControlMsgEP19FORMS_AnimFrameStrcjPFvPvE"
    # The same function as i686 names it: there the callbacks' stdcall is part of the
    # mangled type. Without this entry the Linux build deferred the class art and never
    # installed the draw that loads it (tools/port/check-wraps.sh now fails such a miss).
    "D2Win|Source/D2Win/D2WinAnimImage.cpp|_ZN5D2Win14D2WinAnimImageEiiiiP3DC6iPU7stdcallFiP12D2ControlMsgEP19FORMS_AnimFrameStrcjPU7stdcallFvPvE"
    "D2CMP|Source/D2CMP/SRC/SpriteCache.cpp|_ZN5D2CMP3SRC11SpriteCache20GFX_InitCelDataCacheEP17D2PoolManagerStrcjjj"
    "D2CMP|Source/D2CMP/SRC/SpriteCache.cpp|_ZN5D2CMP3SRC11SpriteCache16GFX_InitLRUCacheEP17D2PoolManagerStrcj"
    "D2CMP|Source/D2CMP/SRC/SpriteCache.cpp|_ZN5D2CMP3SRC11SpriteCache27SPRITECACHE_GetOrLoadSpriteEP13D2GfxDataStrcii"
    "D2Client|Source/D2Client/GAME/Game/Game.cpp|_ZN8D2Client4GAME4Game15CLIENT_AllocActEhiij"
    "D2CMP|Source/D2CMP/SRC/Codec.cpp|_ZN5D2CMP3SRC5Codec25CODEC_DecompressAllFramesEPjP17D2PoolManagerStrciPhP20D2CelDecodeStateStrciiS2_Pc"
    "Fog|Source/Fog/Memory.cpp|_ZN3Fog6Memory5AllocEP17D2PoolManagerStrcjPci"
    "Fog|Source/Fog/Memory.cpp|_ZN3Fog6Memory17AllocClientMemoryEjPcii"
    "Fog|Source/Fog/Memory.cpp|_ZN3Fog6Memory17AllocServerMemoryEP17D2PoolManagerStrcjPcii"
    "Fog|Source/Fog/Memory.cpp|_ZN3Fog6Memory19ReAllocServerMemoryEP17D2PoolManagerStrcPvjPcii"
    "Fog|Source/Fog/Memory.cpp|_ZN3Fog6Memory16FreeClientMemoryEPvPcii"
    "Fog|Source/Fog/Memory.cpp|_ZN3Fog6Memory16FreeServerMemoryEP17D2PoolManagerStrcPvPcii"
    "Fog|Source/Fog/Memory.cpp|_ZN3Fog6Memory14FreeMemoryPoolEP17D2PoolManagerStrc"
    "D2Hell|Source/D2Hell/D2HellRoot.cpp|_ZN6D2Hell25D2FILE_AllocAndLoadD2FileEP17D2PoolManagerStrcPcPjS2_i"
    "D2gfx|Source/D2gfx/D2GFX.cpp|_ZN5D2gfx5D2GFX14D2GFX_EndSceneEv"
    "D2Client|Source/D2Client/UI/Draw.cpp|_ZN8D2Client2UI4Draw7DRAW_UIEP14D2GameViewStrc"
    "D2Client|Source/D2Client/UI/Draw.cpp|_ZN8D2Client2UI4Draw12InitializeUIEv"
    "D2Client|Source/D2Client/UI/ui.cpp|_ZN8D2Client2UI2ui21UI_LoadAllPanelAssetsEv"
    "D2Client|Source/D2Client/GAME/Select.cpp|_ZN8D2Client4GAME6Select25SELECT_UpdateSelectedUnitEv"
    "D2Client|Source/D2Client/Cursor.cpp|_ZN8D2Client6Cursor10DrawCursorEv"
    "D2Client|Source/D2Client/Sound/SoundHdr.cpp|_ZN8D2Client5Sound8SoundHdr19SOUNDHDR_SetGlobal4Ej"
    "D2Client|Source/D2Client/Sound/SoundHdr.cpp|_ZN8D2Client5Sound8SoundHdr13SOUNDHDR_InitEj"
    "D2Sound|Source/D2Sound/Src/D2SoundFast.cpp|_ZN7D2Sound3Src11D2SoundFast17SOUND_LoadWavFileEPc"
    "D2Sound|Source/D2Sound/Src/D2SoundFast.cpp|_ZN7D2Sound3Src11D2SoundFast21SOUND_PlaySoundEffectEPh"
    "D2Sound|Source/D2Sound/Src/D2SoundSmp.cpp|_ZN7D2Sound3Src10D2SoundSmp30SOUNDSMP_LoadWavDataIntoBufferEP14D2SoundSmpStrcPij"
    "D2Sound|Source/D2Sound/Src/D2SoundSmp.cpp|_ZN7D2Sound3Src10D2SoundSmp26SOUNDSMP_OpenAndStreamFileEPPiPcii"
    "D2Client|Source/D2Client/Sound/SoundHdr.cpp|_ZN8D2Client5Sound8SoundHdr22SOUNDHDR_LoadSoundFileEiii"
    # Not a definition: SFile.cpp's calls to WaitForSingleObject (overrides/storm_stream_pace.cpp).
    "Storm|3rdparty/Storm/Source/SFile.cpp|WaitForSingleObject"
    "Fog|Source/Fog/Src/AsyncData.cpp|WaitForSingleObject"
    # Not a definition: SFile.cpp's calls to PKWARE explode, timed and rationed for the
    # background readers (overrides/storm_decompress.cpp).
    "Storm|3rdparty/Storm/Source/SFile.cpp|_ZN5Storm9_3rdparty6PKWARE7explode7explodeEPFjPvPjS3_EPFvS3_S4_S3_EP11TDcmpStructS3_"
    # A sprite leaving the cache's hash, noted so a request found there once needn't be
    # looked up again by the background loader's look-ahead (overrides/sprite_async.cpp).
    "D2CMP|Source/D2CMP/SRC/GfxHash.cpp|_ZN5D2CMP3SRC7GfxHash20GFX_UnlinkCacheEntryEP17D2PoolManagerStrcPvP18D2GfxHashEntryStrc"
    "D2CMP|Source/D2CMP/SRC/GfxHash.cpp|_ZN5D2CMP3SRC7GfxHash21GFXHASH_InitHashTableEPv"
    # An overlay's length answered from memory after the first ask (overrides/overlay_frames.cpp).
    "D2Client|Source/D2Client/Engine/GfxUtil.cpp|_ZN8D2Client6Engine7GfxUtil28GFXUTIL_GetOverlayFrameDelayEP10D2UnitStrcP17D2GfxUnknown_0xa8"
    # Not a definition: Codec.cpp's calls to memset (overrides/dcc_clear.cpp).
    "D2CMP|Source/D2CMP/SRC/Codec.cpp|memset"
    # No sprite preloading on a small-RAM target (overrides/sprite_precache_off.cpp).
    "D2Client|Source/D2Client/Engine/Gfx.cpp|_ZN8D2Client6Engine3Gfx17GFX_InitCofSystemEi"
    "D2Client|Source/D2Client/Engine/Gfx.cpp|_ZN8D2Client6Engine3Gfx27ANIM_ResetMonsterFrameCacheEP10D2UnitStrc"
    # The world draw, marked: sprite requests made inside it may be read in the background (overrides/sprite_async.cpp).
    "D2Client|Source/D2Client/GAME/View.cpp|_ZN8D2Client4GAME4View9ViewDraw2EP14D2GameViewStrc"
    # A long warp of the player empties the caches as an act change does (overrides/act_change_flush.cpp).
    "D2Client|Source/D2Client/UNIT/CUnit.cpp|_ZN8D2Client4UNIT5CUnit29CLIENT_TeleportUnitToPositionEP10D2UnitStrciii"
    # Which rooms hold tile libraries, so unused ones can go at an act change (overrides/tile_library_trim.cpp).
    "D2Common|Source/D2Common/Drlg/Drlg.cpp|_ZN8D2Common4Drlg23DRLGROOMEX_InitTileDataEP12D2RoomExStrc"
    "D2Common|Source/D2Common/Drlg/DrlgRoom.cpp|_ZN8D2Common4Drlg8DrlgRoom25DRLGROOMEX_FreeDrlgRoomExEP12D2RoomExStrc"
    # Not a definition: D2WinFont.cpp's calls to D2GFX_DrawSolidRectEx, the box behind every
    # tooltip (overrides/controller_overlay.cpp notes where the last one went).
    "D2Win|Source/D2Win/Src/D2WinFont.cpp|_ZN5D2gfx5D2GFX21D2GFX_DrawSolidRectExEiiiimj"
)

function(hs_port_apply_wraps)
    foreach(entry IN LISTS HS_PORT_WRAPS)
        string(REPLACE "|" ";" parts "${entry}")
        list(GET parts 0 module)
        list(GET parts 1 source)
        list(GET parts 2 symbol)
        set(obj "${CMAKE_BINARY_DIR}/CMakeFiles/${module}.dir/${source}${CMAKE_CXX_OUTPUT_EXTENSION}")
        add_custom_command(TARGET ${module} PRE_LINK
            COMMAND "${CMAKE_OBJCOPY}" "--redefine-sym=${symbol}=hs_orig_${symbol}" "${obj}"
            COMMENT "port wrap: ${symbol}" VERBATIM)
        string(APPEND HS_OVERRIDE_TEXT_${module} "// wrap ${entry}\n")
        set(HS_OVERRIDE_TEXT_${module} "${HS_OVERRIDE_TEXT_${module}}" PARENT_SCOPE)
        set(HS_WRAP_MODULES ${HS_WRAP_MODULES} ${module} PARENT_SCOPE)
    endforeach()
endfunction()

function(hs_port_apply_overrides)
    hs_port_apply_wraps()
    list(APPEND HS_OVERRIDE_MODULES ${HS_WRAP_MODULES})
    if(NOT CMAKE_OBJCOPY)
        message(FATAL_ERROR "port overrides need objcopy")
    endif()
    foreach(entry IN LISTS HS_PORT_OVERRIDES)
        string(REPLACE "|" ";" parts "${entry}")
        list(GET parts 0 module)
        list(GET parts 1 symbol)
        list(LENGTH parts n)
        if(symbol STREQUAL "-")  # nothing to weaken: only globalize the statics below
            set(cmds)
        else()
            set(cmds COMMAND "${CMAKE_OBJCOPY}" "--weaken-symbol=${symbol}" "$<TARGET_FILE:${module}>")
        endif()
        if(n GREATER 2)
            list(GET parts 2 statics)
            if(statics)
                string(REPLACE "," ";" statics "${statics}")
                foreach(pair IN LISTS statics)
                    string(REPLACE "=" ";" names "${pair}")
                    list(GET names 0 from)
                    list(GET names 1 to)
                    list(APPEND cmds COMMAND "${CMAKE_OBJCOPY}" "--redefine-sym=${from}=${to}" "$<TARGET_FILE:${module}>"
                                     COMMAND "${CMAKE_OBJCOPY}" "--globalize-symbol=${to}" "$<TARGET_FILE:${module}>")
                endforeach()
            endif()
        endif()
        if(cmds)
            add_custom_command(TARGET ${module} POST_BUILD ${cmds} COMMENT "port override: ${entry}" VERBATIM)
        endif()
        list(APPEND HS_OVERRIDE_MODULES ${module})
        string(APPEND HS_OVERRIDE_TEXT_${module} "// ${entry}\n")
    endforeach()
    # A stamp source per module whose content is its override entries: changing
    # the table rebuilds that archive, which re-runs the POST_BUILD steps above.
    list(REMOVE_DUPLICATES HS_OVERRIDE_MODULES)
    foreach(module IN LISTS HS_OVERRIDE_MODULES)
        set(stamp "${CMAKE_BINARY_DIR}/hs_overrides_${module}.cpp")
        file(WRITE "${stamp}.in" "// Generated by cmake/port.cmake: port overrides applied to ${module}.\n${HS_OVERRIDE_TEXT_${module}}")
        configure_file("${stamp}.in" "${stamp}" COPYONLY)
        target_sources(${module} PRIVATE "${stamp}")
    endforeach()
endfunction()

function(hs_port_link target)
    hs_port_apply_overrides()
    if(HS_PORT_BACKEND STREQUAL "ps2")
        # The DCC sprite decoder is most of a busy frame once the sprite cache is
        # full (PORTING_LOG, 2026-11-19), and its bit reader is a call per field
        # under the EE's -fno-inline. Nothing patches a function in this file,
        # so it gets inlining and -O2 even in an -Os build.
        set_property(SOURCE "${D2_ROOT}/Source/D2CMP/SRC/Codec.cpp" APPEND PROPERTY
            COMPILE_OPTIONS -O2 -finline -finline-small-functions)
        # Storm's decompressors (Huffman, ADPCM, implode): every streamed sound
        # effect is unpacked by them on Storm's I/O thread, most of that
        # thread's work in a town with four ambience streams, and it now runs
        # above the main thread (PORTING_LOG, 2026-11-27). Nothing patches a
        # function in this file.
        set_property(SOURCE "${D2_ROOT}/3rdparty/Storm/Source/SComp.cpp" APPEND PROPERTY
            COMPILE_OPTIONS -O2 -finline -finline-small-functions)
        # The software drawing and what feeds it: tiles, sprite blits, the light map,
        # the view's visibility tests, and the unpacker of imploded files. A fight on
        # the console is 50-64 ms of work a frame with nothing over 4% (PORTING_LOG,
        # 2026-12-06, later); these files are about a quarter of it. -O2 for all;
        # inlining only where nothing is wrapped or renamed.
        foreach(src Source/D2CMP/SRC/FastCmp.cpp Source/D2CMP/SRC/CelCmp.cpp Source/D2Client/Draw/LightMap.cpp
                    Source/D2gfx/D2GfxHelperStrc.cpp 3rdparty/Storm/3rdparty/PKWARE/explode.cpp)
            set_property(SOURCE "${D2_ROOT}/${src}" APPEND PROPERTY COMPILE_OPTIONS -O2 -finline -finline-small-functions)
        endforeach()
        foreach(src Source/D2gfx/D2GFX.cpp Source/D2Client/GAME/View.cpp Source/D2Client/GAME/Draw.cpp)
            set_property(SOURCE "${D2_ROOT}/${src}" APPEND PROPERTY COMPILE_OPTIONS -O2)
        endforeach()
        # The port's own code in a frame's path: 15-20% of a fight's work on the console
        # (the loader's bookkeeping, the controller overlay's glyphs a pixel a call,
        # locks, the exact-size allocator, the GS path). Hand-written: nothing patches
        # these by symbol, so they get -O2 and inlining.
        foreach(src overrides/controller_overlay.cpp overrides/sprite_async.cpp overrides/dcc_timing.cpp
                    overrides/dc6_frames.cpp overrides/fog_exact_alloc.cpp overrides/renderer_ps2.cpp
                    overrides/storm_decompress.cpp backend/ps2/video.cpp backend/ps2/memory.cpp
                    backend/ps2/memcpy.cpp backend/posix/threads.cpp win32/sync.cpp)
            set_property(SOURCE "${HS_PORT_DIR}/${src}" APPEND PROPERTY COMPILE_OPTIONS -O2 -finline -finline-small-functions)
        endforeach()
        # The SPU2 ADPCM encoder: every sample the game plays goes through it
        # (15% of the EE in a fight). Nothing patches it.
        set_property(SOURCE "${HS_PORT_DIR}/backend/ps2/audio.cpp" APPEND PROPERTY
            COMPILE_OPTIONS -O2 -finline -finline-small-functions -funroll-loops)
    endif()
    # The Win32 layer: compiled in the game's environment so every signature
    # matches the SDK declaration the game was compiled against.
    file(GLOB_RECURSE HS_WIN32_SOURCES CONFIGURE_DEPENDS "${HS_PORT_DIR}/win32/*.cpp")
    # Overrides go into the executable as objects: in an archive they'd never be
    # pulled, because the weakened generated definition already satisfies callers.
    file(GLOB HS_OVERRIDE_SOURCES CONFIGURE_DEPENDS "${HS_PORT_DIR}/overrides/*.cpp")
    add_library(hs_overrides OBJECT ${HS_OVERRIDE_SOURCES})
    target_link_libraries(hs_overrides PRIVATE d2_flags)
    target_sources(${target} PRIVATE $<TARGET_OBJECTS:hs_overrides>)
    file(GLOB HS_PORT_TOP_SOURCES CONFIGURE_DEPENDS "${HS_PORT_DIR}/*.cpp")
    list(APPEND HS_WIN32_SOURCES ${HS_PORT_TOP_SOURCES})
    add_library(hs_win32 STATIC ${HS_WIN32_SOURCES})
    target_link_libraries(hs_win32 PRIVATE d2_flags)

    # The backend: plain target code (no Windows headers) behind port/platform.h.
    file(GLOB_RECURSE HS_BACKEND_SOURCES CONFIGURE_DEPENDS
        "${HS_PORT_DIR}/backend/${HS_PORT_BACKEND}/*.cpp" "${HS_PORT_DIR}/backend/posix/*.cpp"
        "${HS_PORT_DIR}/input/*.cpp")
    add_library(hs_backend STATIC ${HS_BACKEND_SOURCES})
    target_include_directories(hs_backend PRIVATE "${D2_ROOT}")
    target_compile_features(hs_backend PRIVATE cxx_std_17)
    target_compile_options(hs_backend PRIVATE -g -Wall -Wextra)

    if(HS_PORT_BACKEND STREQUAL "ps2")
        target_include_directories(hs_backend PRIVATE "$ENV{PS2DEV}/gsKit/include")
        target_link_directories(${target} PRIVATE "$ENV{PS2DEV}/gsKit/lib")
        # eedebug + libdebug: the crash report (backend/ps2/crash.cpp), about 39 KiB in all
        # (-ldebug: a bare "debug" is CMake's debug-configuration keyword).
        target_link_libraries(hs_backend PUBLIC gskit dmakit pad patches mc eedebug -ldebug pthread)
        # The SPU2 side of audio (backend/ps2/iop/): an IOP module built with
        # ps2sdk's IRX rules and embedded in the ELF, loaded from memory.
        set(HS_IRX_DIR "${HS_PORT_DIR}/backend/ps2/iop")
        add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/hsaudio_irx.c"
            COMMAND make -s -C "${HS_IRX_DIR}" "IOP_OBJS_DIR=${CMAKE_BINARY_DIR}/iop/"
                    "IOP_BIN=${CMAKE_BINARY_DIR}/hsaudio.irx"
            COMMAND bin2c "${CMAKE_BINARY_DIR}/hsaudio.irx" "${CMAKE_BINARY_DIR}/hsaudio_irx.c" hsaudio_irx
            DEPENDS "${HS_IRX_DIR}/hsaudio.c" "${HS_IRX_DIR}/disc.c" "${HS_IRX_DIR}/l2.c" "${HS_IRX_DIR}/hsaudio_rpc.h" "${HS_IRX_DIR}/imports.lst"
                    "${HS_IRX_DIR}/irx_imports.h" "${HS_IRX_DIR}/Makefile"
            COMMENT "IOP module: hsaudio.irx" VERBATIM)
        target_sources(hs_backend PRIVATE "${CMAKE_BINARY_DIR}/hsaudio_irx.c")
        # Game data on a USB stick (backend/ps2/usb.cpp): ps2sdk's own drivers, embedded.
        foreach(irx iomanX usbd bdm bdmfs_fatfs usbmass_bd)
            add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/hs_${irx}_irx.c"
                COMMAND bin2c "$ENV{PS2SDK}/iop/irx/${irx}.irx" "${CMAKE_BINARY_DIR}/hs_${irx}_irx.c" hs_${irx}_irx
                DEPENDS "$ENV{PS2SDK}/iop/irx/${irx}.irx"
                COMMENT "IOP module: ${irx}.irx (ps2sdk)" VERBATIM)
            target_sources(hs_backend PRIVATE "${CMAKE_BINARY_DIR}/hs_${irx}_irx.c")
        endforeach()
        option(HS_PS2_EXTENDED_RAM "PS2 bring-up: let the heap use PCSX2's 128 MB Extended RAM (off: stop at a retail 32 MB)" OFF)
        if(HS_PS2_EXTENDED_RAM)
            target_compile_definitions(hs_backend PRIVATE HS_PS2_EXTENDED_RAM)
        endif()
        # Memory work: cap the C heap (KiB) to find what a scene really needs,
        # fragmentation included, without leaving Extended RAM. 0 = no cap.
        set(HS_PS2_HEAP_LIMIT_KB 0 CACHE STRING "PS2: cap the C heap at this many KiB (0 = off)")
        if(HS_PS2_HEAP_LIMIT_KB)
            target_compile_definitions(hs_backend PRIVATE HS_PS2_HEAP_LIMIT_KB=${HS_PS2_HEAP_LIMIT_KB})
        endif()
        # Debugging: a timer-sampling profiler and memcpy/memset caller counts
        # (backend/ps2/profiler.cpp), logged every 250 frames.
        option(HS_PS2_PROFILE "PS2 debugging: sample the EE at vertical blank, count memcpy callers" OFF)
        if(HS_PS2_PROFILE)
            target_compile_definitions(hs_backend PRIVATE HS_PROFILE)
            # The memcpy/memset caller counts are their own switch: with the wraps linked in,
            # Storm's first compressed read from d2exp.mpq fails (2026-12-05, not understood).
            option(HS_PS2_PROFILE_MEM "PS2 debugging: count memcpy and memset callers too" OFF)
            if(HS_PS2_PROFILE_MEM)
                target_compile_definitions(hs_backend PRIVATE HS_PROFILE_MEM)
                target_link_options(${target} PRIVATE -Wl,--wrap=memcpy -Wl,--wrap=memset)
            endif()
        endif()
        # backend/ps2/crash.cpp checks every ReferThreadStatus call's status pointer.
        target_link_options(${target} PRIVATE -Wl,--wrap=ReferThreadStatus)
        # backend/ps2/crash.cpp times the main thread's calls to the IOP.
        target_link_options(${target} PRIVATE -Wl,--wrap=SifCallRpc)
        # backend/ps2/memory.cpp replaces libcglue's _sbrk; pull it before libc asks.
        target_link_options(${target} PRIVATE -Wl,-u,_sbrk)
    endif()
    if(HS_PORT_BACKEND STREQUAL "sdl")
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
        find_package(Threads REQUIRED)
        target_link_libraries(hs_backend PUBLIC PkgConfig::SDL2 Threads::Threads ${CMAKE_DL_LIBS})
    endif()

    target_link_libraries(${target} PRIVATE hs_win32 hs_backend)
    target_link_options(${target} PRIVATE -Wl,--gc-sections)
    if(REDIVIVUS_PORT_SANITIZE)
        # Every misaligned load the EE would fault on, reported once per site;
        # the run carries on so one run lists them all (UBSAN_OPTIONS=
        # halt_on_error=1 stops at the first).
        foreach(t ${target} hs_win32 hs_backend hs_overrides)
            target_compile_options(${t} PRIVATE -fsanitize=alignment,undefined)
        endforeach()
        # Static runtime: the build containers don't ship libubsan.so.
        target_link_options(${target} PRIVATE -fsanitize=alignment,undefined -static-libubsan)
    endif()
    # Every Win32 gap the link reports at once, not one at a time.
    target_link_options(${target} PRIVATE -Wl,--unresolved-symbols=report-all)
    # Nothing in the executable is for shared libraries to bind to.
    target_compile_options(hs_backend PRIVATE -fvisibility=hidden)
    if(HS_PORT_BACKEND STREQUAL "sdl")
        # The link-name trap: refuse a binary that binds a game call to an unreviewed host symbol.
        # Not in a sanitizer build: its static runtime imports libc (getpid, dlsym...), and the
        # game code it checks is the same as the plain build's, which runs the check.
        if(NOT REDIVIVUS_PORT_SANITIZE)
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND "${D2_ROOT}/tools/port/check-imports.sh" "$<TARGET_FILE:${target}>"
                WORKING_DIRECTORY "${D2_ROOT}" VERBATIM)
        endif()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${D2_ROOT}/tools/port/check-wraps.sh" i686-linux-gnu-nm "$<TARGET_FILE:${target}>"
            WORKING_DIRECTORY "${D2_ROOT}" VERBATIM)
        # Fixed addresses, like the PS2's ELF: crash reports map straight to file:line.
        set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE OFF)
        target_link_options(${target} PRIVATE -no-pie)
    else()
        set_target_properties(${target} PROPERTIES SUFFIX ".elf")
        # The EE link-name trap: fail if the port defines a symbol the toolchain's
        # libraries also define (Redivivus/port/include/hs_ps2_renames.h).
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${D2_ROOT}/tools/port/check-wraps.sh" mips64r5900el-ps2-elf-nm "$<TARGET_FILE:${target}>"
            WORKING_DIRECTORY "${D2_ROOT}" VERBATIM)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND sh -c "c=$(tools/port/ps2-collisions.sh '${CMAKE_BINARY_DIR}'); if [ -n \"$c\" ]; then echo \"symbol collisions with ps2sdk (add to hs_ps2_renames.h): $c\" >&2; exit 1; fi"
            WORKING_DIRECTORY "${D2_ROOT}" VERBATIM)
    endif()
endfunction()
