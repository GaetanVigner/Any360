# XamGetSystemVersion survey (static; the state columns are as of the survey, before this lot)

## Method and limits

- Listings rebuilt from the recompiler comments, resynced on labels and `ctx.lr`. Every gate `bl` and compare word was decoded in the image and matches (91/91). Across all `bl`, only forza2 (9) and simpsons (229, hand-written comments in its generated code) differ from the image, none at a gate site.
- Raw image scan: in each of the 15 modules that import the thunk, the number and addresses of `b`/`bl` words targeting it equal those in the listings (so no caller missed by the recompiler).
- Indirect use: no data word and no `lis`+`addi`/`ori` pair holds a thunk address. A `lis`+`lwz` scan of the import variable slot gave 6 hits (farcry3, mirrorsedge); all were inspected and are object-field loads through a reloaded register. Calls through pointers built any other way are not covered.
- r3 is consumed only by the compare at all 91 sites (CFG walk including calls and returns): the value is never returned, stored or passed on. The one derived value is helper H.
- Run-time lookup: `li r4,642` + XexGetModuleHandle + XexGetProcedureAddress exists in burnoutparadise (both modules) and forza2, but the module is **xboxkrnl.exe** (ordinal 642 there is XInputdFFGetDeviceInfo), not xam: not a system version lookup. The `li rN,642` in farcry3 and mirrorsedge reaches no XexGetProcedureAddress by direct calls (indirect calls not followed). A computed xam ordinal cannot be excluded. The XboxKrnlVersion variable was not analysed (outside this task).
- "Reachable" = imports found on each side of the branch, following direct calls to depth 3. `bctrl` targets are described in the family list, not followed. Static reachability, not proof the game calls the wrapper at run time.
- Not analysed: codbo default_mp.xex and farcry3 UplayBrowser.xex (no generated code or image; headers read, their gates are UNKNOWN). Split-Second DEFAULT.XEX and SKIPPER.DLL: zero XamGetSystemVersion calls in their generated code.

## Thresholds

| threshold | decodes to | families |
|---|---|---|
| 0x20096B00 | 2.0.2411.0 | A |
| 0x200A3200 | 2.0.2610.0 | B1, B2 |
| 0x200A3F00 | 2.0.2623.0 | C |
| 0x200CE900 | 2.0.3305.0 | D1, D2 |
| 0x200ED800 | 2.0.3800.0 | D3 |
| build >= 0x08A1 (value & 0x00FFFF00 vs 0x0008A100) | build 2209 (2.0.2209.0 = 0x2008A100) | E1, E2, H |

## Families

- **A** privilege check. below: XamUserGetSigninState on the user (all 4 when index is 255); state 1 -> writes 0, returns 1245; else XamUserCheckPrivilege. at/above: XamUserCheckPrivilege only.
- **B1** XNet startup. below: NetDll_XNetStartup. at/above: XexGetModuleHandle("xam.xex") + XexGetProcedureAddress(80 = NetDll_XNetStartupEx), call it with the title XDK version; lookup failure -> NetDll_XNetStartup.
- **B2** WSA startup. below: NetDll_WSAStartup. at/above: same lookup with ordinal 36 = NetDll_WSAStartupEx; failure -> NetDll_WSAStartup.
- **C** gamer tile. below: XamParseGamerTileKey + XamReadTileToTexture. at/above: XexLoadImage("xam.xex",9) + XexGetProcedureAddress(765 = XamReadTileToTextureEx), call (12,...); failure -> the below path.
- **D1** XSessionGetDetails wrapper. below: ERROR_FUNCTION_FAILED (1627), no message. at/above: XamSessionRefObjByHandle, XMsgStartIORequest(app 251, 0xB001D), ObDereferenceObject.
- **D2** XSessionMigrateHost wrapper. below: ERROR_FUNCTION_FAILED (1627), no message. at/above: XamSessionRefObjByHandle, XMsgStartIORequest(app 251, 0xB001E), ObDereferenceObject.
- **D3** XSessionModifySkill wrapper. below: ERROR_FUNCTION_FAILED (1627), no message. at/above: XamSessionRefObjByHandle, XMsgStartIORequest(app 251, 0xB001F), ObDereferenceObject.
- **E1** XMP override (get state then set). below: critical section + cached flag; XMsg 0x7001B (XMPGetPlaybackController) then 0x7001A (XMPSetPlaybackController); 1627 if already overridden. at/above: XMsgStartIORequestEx(app 250, 0x7001A) with words (2,0,1) only.
- **E2** XMP override restore. below: critical section; 1627 if the flag is 0; else 0x7001A with words (2, 0 or 4 from the saved state, 0). at/above: 0x7001A with words (2,4,0).
- **H** helper "build < 2209" (returns 1 below, 0 at/above); no branch word in its image targets it; its only stored address is its .pdata entry.

## Every comparison

| title / module | function | XamGetSystemVersion bl | compare | branch (addr) | threshold | family | call sites of the function |
|---|---|---|---|---|---|---|---|
| burnoutparadise / burnoutupdate | sub_88677680 | 88677698 | 886776A4 cmplw | bge 886776A8 | 0x20096B00 | A | 13 |
| burnoutparadise / burnoutupdate | sub_88677710 | 88677738 | 88677744 cmplw | blt 88677748 | 0x200A3F00 | C | 1 |
| burnoutparadise / burnoutupdate | sub_886A2190 | 886A21B0 | 886A21BC cmplw | blt 886A21C0 | 0x200A3200 | B2 | 1 |
| burnoutparadise / burnoutupdate | sub_886A24B0 | 886A24D4 | 886A24E0 cmplw | blt 886A24E4 | 0x200A3200 | B1 | 1 |
| burnoutparadise / burnoutupdate | sub_886C0EB0 | 886C0EBC | 886C0ECC cmplw | bge 886C0ED0 | masked 8A100 | E1 | 1 |
| burnoutparadise / burnoutupdate | sub_886C0F88 | 886C0F94 | 886C0FA4 cmplw | bge 886C0FA8 | masked 8A100 | E2 | 1 |
| burnoutparadise / burnoutupdate | sub_88887688 | 888876B0 | 888876BC cmplw | bge 888876C0 | 0x200CE900 | D2 | 2 |
| burnoutparadise / default | sub_825A8CB0 | 825A8CC8 | 825A8CD4 cmplw | bge 825A8CD8 | 0x20096B00 | A | 13 |
| burnoutparadise / default | sub_825A8D40 | 825A8D68 | 825A8D74 cmplw | blt 825A8D78 | 0x200A3F00 | C | 1 |
| burnoutparadise / default | sub_825D3EE8 | 825D3F08 | 825D3F14 cmplw | blt 825D3F18 | 0x200A3200 | B2 | 1 |
| burnoutparadise / default | sub_825D4218 | 825D423C | 825D4248 cmplw | blt 825D424C | 0x200A3200 | B1 | 1 |
| burnoutparadise / default | sub_825F2C10 | 825F2C1C | 825F2C2C cmplw | bge 825F2C30 | masked 8A100 | E1 | 1 |
| burnoutparadise / default | sub_825F2CE8 | 825F2CF4 | 825F2D04 cmplw | bge 825F2D08 | masked 8A100 | E2 | 1 |
| burnoutparadise / default | sub_827B7B60 | 827B7B88 | 827B7B94 cmplw | bge 827B7B98 | 0x200CE900 | D2 | 2 |
| codbo / default | sub_824A0030 | 824A003C | 824A004C cmplw | bge 824A0050 | masked 8A100 | E1 | 1 |
| codbo / default | sub_824A0108 | 824A0114 | 824A0124 cmplw | bge 824A0128 | masked 8A100 | E2 | 1 |
| codbo / default | sub_824CF600 | 824CF618 | 824CF624 cmplw | bge 824CF628 | 0x20096B00 | A | 12 |
| codbo / default | sub_8253E988 | 8253E9AC | 8253E9B8 cmplw | blt 8253E9BC | 0x200A3200 | B1 | 1 |
| codbo / default | sub_8253EBC8 | 8253EBE8 | 8253EBF4 cmplw | blt 8253EBF8 | 0x200A3200 | B2 | 1 |
| codbo / default | sub_82540730 | 82540758 | 82540764 cmplw | bge 82540768 | 0x200CE900 | D2 | 4 |
| codbo / default | sub_82540DE8 | 82540E0C | 82540E18 cmplw | bge 82540E1C | 0x200CE900 | D1 | 2 |
| codbo / default | sub_82541738 | 82541760 | 8254176C cmplw | bge 82541770 | 0x200ED800 | D3 | 1 |
| crackdown / default | sub_82744760 | 82744778 | 82744784 cmplw | bge 82744788 | 0x20096B00 | A | 1 |
| crackdown / default | sub_827449C0 | 827449E8 | 827449F4 cmplw | blt 827449F8 | 0x200A3F00 | C | 1 |
| crackdown / default | sub_829292F8 | 8292931C | 82929328 cmplw | blt 8292932C | 0x200A3200 | B1 | 1 |
| crackdown / default | sub_82929528 | 82929548 | 82929554 cmplw | blt 82929558 | 0x200A3200 | B2 | 1 |
| crackdown / default | sub_82A6EAC0 | 82A6EACC | 82A6EADC cmplw | bge 82A6EAE0 | masked 8A100 | E1 | 1 |
| crackdown / default | sub_82A6EB98 | 82A6EBA4 | 82A6EBB4 cmplw | bge 82A6EBB8 | masked 8A100 | E2 | 1 |
| fable2 / default | sub_82CBC160 | 82CBC178 | 82CBC184 cmplw | bge 82CBC188 | 0x20096B00 | A | 9 |
| fable2 / default | sub_82CBC220 | 82CBC248 | 82CBC254 cmplw | blt 82CBC258 | 0x200A3F00 | C | 2 |
| fable2 / default | sub_82CF6C78 | 82CF6C84 | 82CF6C94 cmplw | bge 82CF6C98 | masked 8A100 | E1 | 1 |
| fable2 / default | sub_82CF6D50 | 82CF6D5C | 82CF6D6C cmplw | bge 82CF6D70 | masked 8A100 | E2 | 1 |
| fable2 / default | sub_82CF99B8 | 82CF99DC | 82CF99E8 cmplw | blt 82CF99EC | 0x200A3200 | B1 | 1 |
| fable2 / default | sub_82CFA970 | 82CFA990 | 82CFA99C cmplw | blt 82CFA9A0 | 0x200A3200 | B2 | 1 |
| farcry3 / default | sub_82390688 | 823906A8 | 823906B4 cmplw | blt 823906B8 | 0x200A3200 | B2 | 1 |
| farcry3 / default | sub_82390A08 | 82390A2C | 82390A38 cmplw | blt 82390A3C | 0x200A3200 | B1 | 1 |
| farcry3 / default | sub_8362D5B8 | 8362D5D0 | 8362D5DC cmplw | bge 8362D5E0 | 0x20096B00 | A | 8 |
| farcry3 / default | sub_8362D648 | 8362D670 | 8362D67C cmplw | blt 8362D680 | 0x200A3F00 | C | 1 |
| farcry3 / default | sub_836E9988 | 836E9994 | 836E99A4 cmplw | bge 836E99A8 | masked 8A100 | E1 | 1 |
| farcry3 / default | sub_836E9A60 | 836E9A6C | 836E9A7C cmplw | bge 836E9A80 | masked 8A100 | E2 | 1 |
| farcry3 / default | sub_83C62198 | 83C621C0 | 83C621CC cmplw | bge 83C621D0 | 0x200CE900 | D2 | 2 |
| forza2 / default | sub_823E4FD0 | 823E4FF0 | 823E4FFC cmplw | blt 823E5000 | 0x200A3200 | B2 | 1 |
| forza2 / default | sub_823E6690 | 823E669C | 823E66AC cmplw | bge 823E66B0 | masked 8A100 | E1 | 2 |
| forza2 / default | sub_823E6768 | 823E6774 | 823E6784 cmplw | bge 823E6788 | masked 8A100 | E2 | 1 |
| forza2 / default | sub_8240C8C8 | 8240C8E0 | 8240C8EC cmplw | bge 8240C8F0 | 0x20096B00 | A | 6 |
| forza2 / default | sub_82753D30 | 82753D54 | 82753D60 cmplw | blt 82753D64 | 0x200A3200 | B1 | 1 |
| gta4 / default | sub_829A1640 | 829A1658 | 829A1664 cmplw | bge 829A1668 | 0x20096B00 | A | 3 |
| gta4 / default | sub_829B38A8 | 829B38B4 | 829B38C4 cmplw | bge 829B38C8 | masked 8A100 | E1 | 1 |
| gta4 / default | sub_829B3980 | 829B398C | 829B399C cmplw | bge 829B39A0 | masked 8A100 | E2 | 1 |
| gta4 / default | sub_829C3FE8 | 829C4008 | 829C4014 cmplw | blt 829C4018 | 0x200A3200 | B2 | 1 |
| gta4 / default | sub_829C4390 | 829C43B4 | 829C43C0 cmplw | blt 829C43C4 | 0x200A3200 | B1 | 1 |
| gta4 / default | sub_829C6088 | 829C60AC | 829C60B8 cmplw | bge 829C60BC | 0x200CE900 | D1 | 1 |
| gta4 / default | sub_829C61B8 | 829C61E0 | 829C61EC cmplw | bge 829C61F0 | 0x200CE900 | D2 | 1 |
| mirrorsedge / default | sub_829C26F8 | 829C271C | 829C2728 cmplw | blt 829C272C | 0x200A3200 | B1 | 1 |
| mirrorsedge / default | sub_829F9BB0 | 829F9BC8 | 829F9BD4 cmplw | bge 829F9BD8 | 0x20096B00 | A | 14 |
| mirrorsedge / default | sub_82B56D28 | 82B56D48 | 82B56D54 cmplw | blt 82B56D58 | 0x200A3200 | B2 | 1 |
| mirrorsedge / default | sub_82B58AE0 | 82B58B08 | 82B58B14 cmplw | bge 82B58B18 | 0x200ED800 | D3 | 1 |
| mirrorsedge / default | sub_82B5A218 | 82B5A224 | 82B5A234 cmplw | bge 82B5A238 | masked 8A100 | E1 | 1 |
| mirrorsedge / default | sub_82B5A2F0 | 82B5A2FC | 82B5A30C cmplw | bge 82B5A310 | masked 8A100 | E2 | 1 |
| nfsmw / default | sub_826D5A08 | 826D5A14 | 826D5A24 subfc | subfc/subfe | masked 8A100 | H | 0 (.pdata only) |
| nfsmw / default | sub_826D66F8 | 826D6704 | 826D6714 cmplw | bge 826D6718 | masked 8A100 | E1 | 47 |
| nfsmw / default | sub_826D67D0 | 826D67DC | 826D67EC cmplw | bge 826D67F0 | masked 8A100 | E2 | 47 |
| simpsons / default | sub_82431890 | 824318A8 | 824318B4 cmplw | bge 824318B8 | 0x20096B00 | A | 11 |
| simpsons / default | sub_82431C70 | 82431C98 | 82431CA4 cmplw | blt 82431CA8 | 0x200A3F00 | C | 0 (.pdata only) |
| simpsons / default | sub_8266F500 | 8266F524 | 8266F530 cmplw | blt 8266F534 | 0x200A3200 | B1 | 1 |
| simpsons / default | sub_8266F828 | 8266F848 | 8266F854 cmplw | blt 8266F858 | 0x200A3200 | B2 | 1 |
| simpsons / default | sub_82B78540 | 82B7854C | 82B7855C subfc | subfc/subfe | masked 8A100 | H | 0 (.pdata only) |
| simpsons / default | sub_82B794B8 | 82B794C4 | 82B794D4 cmplw | bge 82B794D8 | masked 8A100 | E1 | 2 |
| simpsons / default | sub_82B79590 | 82B7959C | 82B795AC cmplw | bge 82B795B0 | masked 8A100 | E2 | 2 |
| sonic06 / default | sub_82827610 | 8282761C | 8282762C cmplw | bge 82827630 | masked 8A100 | E1 | 1 |
| sonic06 / default | sub_828276E8 | 828276F4 | 82827704 cmplw | bge 82827708 | masked 8A100 | E2 | 1 |
| sonic06 / default | sub_82827958 | 82827978 | 82827984 cmplw | blt 82827988 | 0x200A3200 | B2 | 1 |
| splitsecond / splitsecond1 | sub_888B9CE0 | 888B9D04 | 888B9D10 cmplw | blt 888B9D14 | 0x200A3200 | B1 | 1 |
| splitsecond / splitsecond1 | sub_888B9ED0 | 888B9EF0 | 888B9EFC cmplw | blt 888B9F00 | 0x200A3200 | B2 | 1 |
| splitsecond / splitsecond1 | sub_888BB038 | 888BB060 | 888BB06C cmplw | bge 888BB070 | 0x200CE900 | D2 | 2 |
| splitsecond / splitsecond1 | sub_888BB878 | 888BB884 | 888BB894 cmplw | bge 888BB898 | masked 8A100 | E1 | 3 |
| splitsecond / splitsecond1 | sub_888BB950 | 888BB95C | 888BB96C cmplw | bge 888BB970 | masked 8A100 | E2 | 5 |
| splitsecond / splitsecond1 | sub_888FA720 | 888FA738 | 888FA744 cmplw | bge 888FA748 | 0x20096B00 | A | 4 |
| svr2009 / default | sub_8226F5E0 | 8226F604 | 8226F610 cmplw | blt 8226F614 | 0x200A3200 | B1 | 1 |
| svr2009 / default | sub_82592E48 | 82592E60 | 82592E6C cmplw | bge 82592E70 | 0x20096B00 | A | 24 |
| svr2009 / default | sub_825F2CD8 | 825F2CF8 | 825F2D04 cmplw | blt 825F2D08 | 0x200A3200 | B2 | 1 |
| svr2009 / default | sub_825F47B0 | 825F47BC | 825F47CC cmplw | bge 825F47D0 | masked 8A100 | E1 | 2 |
| svr2009 / default | sub_825F4888 | 825F4894 | 825F48A4 cmplw | bge 825F48A8 | masked 8A100 | E2 | 1 |
| svr2009 / default | sub_8277BDC0 | 8277BDE8 | 8277BDF4 cmplw | bge 8277BDF8 | 0x200CE900 | D2 | 1 |
| tdu / default | sub_82639DC8 | 82639DEC | 82639DF8 cmplw | blt 82639DFC | 0x200A3200 | B1 | 1 |
| tdu / default | sub_8263A100 | 8263A120 | 8263A12C cmplw | blt 8263A130 | 0x200A3200 | B2 | 1 |
| tdu / default | sub_82693850 | 82693868 | 82693874 cmplw | bge 82693878 | 0x20096B00 | A | 10 |
| tdu / default | sub_82693C30 | 82693C58 | 82693C64 cmplw | blt 82693C68 | 0x200A3F00 | C | 0 (.pdata only) |
| tdu / default | sub_826FC170 | 826FC17C | 826FC18C subfc | subfc/subfe | masked 8A100 | H | 0 (.pdata only) |
| tdu / default | sub_826FCFF0 | 826FCFFC | 826FD00C cmplw | bge 826FD010 | masked 8A100 | E1 | 2 |
| tdu / default | sub_826FD0C8 | 826FD0D4 | 826FD0E4 cmplw | bge 826FD0E8 | masked 8A100 | E2 | 2 |

### Titles per family

- A: burnoutparadise, codbo, crackdown, fable2, farcry3, forza2, gta4, mirrorsedge, simpsons, splitsecond, svr2009, tdu
- B1: burnoutparadise, codbo, crackdown, fable2, farcry3, forza2, gta4, mirrorsedge, simpsons, splitsecond, svr2009, tdu
- B2: burnoutparadise, codbo, crackdown, fable2, farcry3, forza2, gta4, mirrorsedge, simpsons, sonic06, splitsecond, svr2009, tdu
- C: burnoutparadise, crackdown, fable2, farcry3, simpsons, tdu
- D1: codbo, gta4
- D2: burnoutparadise, codbo, farcry3, gta4, splitsecond, svr2009
- D3: codbo, mirrorsedge
- E1: burnoutparadise, codbo, crackdown, fable2, farcry3, forza2, gta4, mirrorsedge, nfsmw, simpsons, sonic06, splitsecond, svr2009, tdu
- E2: burnoutparadise, codbo, crackdown, fable2, farcry3, forza2, gta4, mirrorsedge, nfsmw, simpsons, sonic06, splitsecond, svr2009, tdu
- H: nfsmw, simpsons, tdu

The XDK version passed by B1/B2 above the threshold equals the title's XDK build (static library table), e.g. crackdown 0x2012C200, codbo 0x202D6A00.

## XEX header requirement

No named XEX2 optional header key is a "minimum system version". Keys present across the modules (names from ReXGlue rex/system/util/xex2_info.h):

- 0x000002FF RESOURCE_INFO (16 modules)
- 0x000003FF FILE_FORMAT_INFO (19 modules)
- 0x00004304 UNKNOWN: not in that header, meaning not established (2 modules)
- 0x00010001 ORIGINAL_BASE_ADDRESS (1 modules)
- 0x00010100 ENTRY_POINT (19 modules)
- 0x00010201 IMAGE_BASE_ADDRESS (19 modules)
- 0x000103FF IMPORT_LIBRARIES (19 modules)
- 0x00018002 CHECKSUM_TIMESTAMP (19 modules)
- 0x000183FF ORIGINAL_PE_NAME (18 modules)
- 0x000200FF STATIC_LIBRARIES (19 modules)
- 0x00020104 TLS_INFO (16 modules)
- 0x00020200 DEFAULT_STACK_SIZE (16 modules)
- 0x00020401 DEFAULT_HEAP_SIZE (1 modules)
- 0x00030000 SYSTEM_FLAGS (17 modules)
- 0x00030100 SYSTEM_FLAGS_32 (named in layer/sys/src/xam.cpp comment) (1 modules)
- 0x00040006 EXECUTION_INFO (19 modules)
- 0x00040201 TITLE_WORKSPACE_SIZE (3 modules)
- 0x00040310 GAME_RATINGS (19 modules)
- 0x00040404 LAN_KEY (19 modules)
- 0x000405FF XBOX360_LOGO (19 modules)
- 0x000407FF ALTERNATE_TITLE_IDS (2 modules)

The carrier read here is the import library table, key **0x000103FF**: per library record, u32 size, 20-byte digest, u32 id (+24), u32 version (+28), u32 version_min (+32), u16 name index, u16 count. xam.xex and xboxkrnl.exe carry identical values in every module. Cross-check: static library table (key 0x000200FF) gives the XDK build. That the console refuses to start a title below version_min is background knowledge, not verified here. Execution info (0x00040006) holds title versions.

| title | module | version (raw) | version_min (raw) | XDK (XAPILIB) |
|---|---|---|---|---|
| burnoutparadise | DEFAULT.XEX | 0x201A3D00 (2.0.6717.0) | 0x201A3D00 (2.0.6717.0) | 2.0.6534.1 |
| burnoutparadise | BURNOUTUPDATE.XEX | 0x201A3D00 (2.0.6717.0) | 0x201A3D00 (2.0.6717.0) | 2.0.6534.1 |
| codbo | default.xex | 0x202D6A00 (2.0.11626.0) | 0x2022FB00 (2.0.8955.0) | 2.0.11626.0 |
| codbo | default_mp.xex | 0x202D6A00 (2.0.11626.0) | 0x2022FB00 (2.0.8955.0) | 2.0.11626.0 |
| crackdown | Default.xex | 0x2012C200 (2.0.4802.0) | 0x2011C800 (2.0.4552.0) | 2.0.4802.0 |
| fable2 | default.xex | 0x201DDD00 (2.0.7645.0) | 0x201CCB00 (2.0.7371.0) | 2.0.7645.0 |
| farcry3 | default.xex | 0x2052B500 (2.0.21173.0) | 0x203CD600 (2.0.15574.0) | 2.0.21173.0 |
| farcry3 | UplayBrowser.xex | 0x2052B500 (2.0.21173.0) | 0x203CD600 (2.0.15574.0) | 2.0.21173.0 |
| forza2 | default.xex | 0x2012C200 (2.0.4802.0) | 0x2011C800 (2.0.4552.0) | 2.0.4802.2 |
| gta4 | default.xex | 0x201A1B00 (2.0.6683.0) | 0x201A1B00 (2.0.6683.0) | 2.0.6274.3 |
| mirrorsedge | default.xex | 0x201DDD00 (2.0.7645.0) | 0x201A3D00 (2.0.6717.0) | 2.0.7645.0 |
| nfsmw | default.xex | 0x20085700 (2.0.2135.0) | 0x20074500 (2.0.1861.0) | 2.0.2135.1 |
| simpsons | default.xex | 0x20168600 (2.0.5766.0) | 0x20168600 (2.0.5766.0) | 2.0.5632.0 |
| sonic06 | default.xex | 0x200DC900 (2.0.3529.0) | 0x200B2A00 (2.0.2858.0) | 2.0.3529.0 |
| splitsecond | DEFAULT.XEX | 0x20247000 (2.0.9328.0) | 0x2022FB00 (2.0.8955.0) | 2.0.9328.9 |
| splitsecond | SKIPPER.DLL | 0x20247000 (2.0.9328.0) | 0x2022FB00 (2.0.8955.0) | 2.0.9328.9 |
| splitsecond | SPLITSECOND1.DLL | 0x20247000 (2.0.9328.0) | 0x2022FB00 (2.0.8955.0) | 2.0.9328.9 |
| svr2009 | default.xex | 0x201DDD00 (2.0.7645.0) | 0x201A3D00 (2.0.6717.0) | 2.0.7645.0 |
| tdu | default.xex | 0x200B6800 (2.0.2920.0) | 0x200B2A00 (2.0.2858.0) | 2.0.2920.0 |

Consequence: a console meeting version_min takes the at/above side of every gate, except nfsmw's build-2209 gates (version_min 1861 < 2209). With 0, Any360 takes the below side everywhere.

## Calls newly reachable at/above, and their Any360 state (db/system_calls.json "any360")

| family | call / message | db any360 |
|---|---|---|
| B1 | XexGetModuleHandle | native |
| B1 | XexGetProcedureAddress | native |
| B1 | NetDll_XNetStartupEx | native |
| B2 | XexGetModuleHandle | native |
| B2 | XexGetProcedureAddress | native |
| B2 | NetDll_WSAStartupEx | native |
| C | XexLoadImage | native |
| C | XexGetProcedureAddress | native |
| C | XexUnloadImage | native |
| C | XamReadTileToTextureEx | todo |
| D1 | XamSessionRefObjByHandle | native |
| D1 | XMsgStartIORequest | native |
| D1 | ObDereferenceObject | native |
| D1 | XSessionGetDetails | stub |
| D2 | XamSessionRefObjByHandle | native |
| D2 | XMsgStartIORequest | native |
| D2 | ObDereferenceObject | native |
| D2 | XSessionMigrateHost | stub |
| D3 | XamSessionRefObjByHandle | native |
| D3 | XMsgStartIORequest | native |
| D3 | ObDereferenceObject | native |
| D3 | XSessionModifySkill | stub |

XexUnloadImage is at/above-only in family C (it runs only after a successful load). A: nothing new (XamUserGetSigninState disappears). E1/E2: nothing new (0x7001A is on both sides; 0x7001B and the critical section disappear). XMP messages have no row in system_calls.json; layer/sys/src/xam_messages.cpp answers 0x7001A and 0x7001B with Accept (success, nothing done). XSessionMigrateHost and XSessionModifySkill are also Accept there; XSessionGetDetails reads the local session table.

## Any360 observations that bear on raising the version

1. XexGetProcedureAddress on a system module resolves through `XamHost::procedure` (layer/sys/src/xam.cpp:1805). host/rexglue/src/system.cpp sets load_module and module_procedure but no `procedure` assignment was found in the layer, so the lookup returns STATUS_PROCEDURE_NOT_FOUND: families B and C would fall back to the below-path calls (by code reading; not run). Whether a title build binds this import to the layer or to ReXGlue was not checked.
2. E1 below path, taken today: XMsgInProcessCall 0x7001B passes two out pointers (stack +80/+84 of the wrapper); Accept writes neither, so the wrapper then reads an unwritten stack word and derives the saved flag from it. nfsmw sends 0x7001B through XMsgStartIORequest instead. Returning >= 2.0.2209 removes this message.
3. D families: today the session wrappers return 1627 without sending anything; above the threshold they reach the stubs.
4. layer/xdk/include/any360/xdk/xapi_kernel.h (XapiUserCheckPrivilege) already reimplements family A with the same threshold.

