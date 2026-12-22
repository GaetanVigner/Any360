# N1: naming the non-title code the ports found (2026-12-22)

The ports of Forza Motorsport 2, GTA IV, Sonic '06 and Far Cry 3 listed code that is not the title's own but sits in
no named range. This pass names it, ranges it and enters it in the database, with its evidence. Data and tooling only:
no game run, no title build, no Ghidra. Method as in
[2026-12-22-middleware-recognition](../2026-12-22-middleware-recognition/NOTES.md): the strings a function's code
refers to (lis/addi pairs into the decrypted image), and functions identical to another title's (14 instructions or
more, mnemonics only) counted only when the shape is rare (3 copies or fewer in every title), so compiler idioms do
not count. Each window becomes a range with `tools/library_ranges.py` over `titles/<title>/library_evidence.json`:
first to last proven function, so the counts are a floor.

## Ranges added

| library | version | title | ranges | functions (proven) | evidence | confidence |
|---|---|---|---|---:|---|---|
| Kynapse (AI, Kynogon) | not established (Sonic '06 and Fable II carry the `Kaim::` namespace, Crackdown not) | sonic06 | 0x82679400-0x826DBE60 | 1,679 (729) | 'Kynogon Spatial graph', 'CPathFinder::FindNextMove::ASTAR', CFleeAgent / CShootAgent / CHierarchicalGraphManager names; 586 functions identical to Crackdown's Kynapse, 371 to Fable II's | high |
| | | fable2 | 0x82E68EE8-0x82EDCF48 | 1,807 (421) | 'Kynogon Mesh', 'Kynogon AiMesh Array', agent names; 385 identical to Sonic's, 264 to Crackdown's | high |
| | | crackdown | 0x82A02C80-0x82A495C8 (was 0x82A06D00-0x82A3DEC0) | 1,200 (596) | the earlier strings plus 576 functions identical to Sonic's, 257 to Fable II's: the code on both sides of the earlier range (Kynapse's parameter readers, 'MaxCollisionTestsPerFrame', 'NbReservedSoundsCombat') | high |
| Quazal Rendez-Vous (OnlineCore + Rendez-Vous client and services) | Ubisoft build ('Copyright (c) 1998-2009 Quazal Technologies Inc, 2009-2012 Ubisoft Entertainment') | farcry3 | 0x83B6AB98-0x83C2FDC0, 0x83C459A8-0x83C60798, 0x83C72D08-0x83C75510 | 6,251 (291) | source paths '.../technology-group/online/RendezVous/OnlineCore/src/...' and '.../RendezVous/Core/src/Client/...', Job*:: names; 162 functions identical to Split/Second's Net-Z. Around the earlier zlib 1.2.5 (Rendez-Vous' compression) and Xbox Live ranges | high (name), medium (extent: 5% proven) |
| Quazal Net-Z | not in the image | splitsecond | 0x88D33368-0x88D7D288, 0x88D818D8-0x88D9D330, 0x88DA0B80-0x88DB11E0 | 2,873 (368) | 'contrib\Quazal\NetZ\include\xenon\ObjDup/...', DuplicatedObject / StationConnection / RMC messages; 148 identical to Far Cry 3's. Around the two zlib 1.2.3 copies it links | high |
| libcurl | not established (messages of the 7.1x line: 'CURLOPT_CONV_ callback options', 'Curl_ipv4_resolve_r failed') | farcry3 | 0x83C7D5F8-0x83C93448 | 226 (11) | its messages ('Re-using existing connection! (#%ld) with host', 'NTLM send, close instead of sending', SOCKS5 errors) | high (name), medium (extent) |
| FMOD Ex | 4.28.00 ('contrib/FmodEx/42800/src/...') | splitsecond | 0x88B40C30-0x88C13620 | 2,541 (186) | FMOD Ex source paths and unit names; 123 identical to SvR 2009's FMOD Ex 4.12, 61 to Forza 2's | high |
| FMOD Ex + FMOD event system | not in the image (shares code with 4.12 and 4.28) | forza2 | 0x826592F8-0x826AE5E8 | 1,263 (457) | '..\src\fmod_eventsystemi.cpp', 'FMOD Xenon Output', 'FMOD XMA Codec'; 298 identical to SvR 2009's FMOD, 62 to Split/Second's | high |
| MGS XTS title-server client (Xts.WebServices) | build 'RDMGSLTNT07.ShipSpring07.Main.27' | forza2 | 0x82762280-0x827B5BD0 | 2,536 (115) | 'E:\BuildMeister\Enlistments\RDMGSLTNT07.ShipSpring07...', 'Xts.WebServices.*', TSTransportClient / TSConnection / TickerClient / TransactionLog messages. Its end (0x827B1000-0x827B5BD0) is the title's own generated proxies 'Xts.Titles.Forza2.WebServices.*' (Auction, Lbqt, Photo, Feed), counted with the client. No other title has it (Fable II's twins near 0x82EE0000 are Fable II Pub Games' GameHost, Split/Second's are its own game code) | high (name), medium (extent) |
| zlib | 1.2.3 | gta4 | 0x827FFBB8-0x827FFF58, 0x82803AB0-0x828071D0, 0x828087F0-0x82809220 (exact) | 23 (9) | inflate 0x82803DC0 with zlib 1.2.3's messages, functions identical to the other titles' zlib 1.2.3 (Crackdown, TDU, Fable II, Mirror's Edge, Split/Second, CoD BO), inflate_fast 0x828087F0 and inflate_table 0x82808CC8 (no string; inflate calls it three times, so that window is taken exact). The game's XML parser ('content', 'value', 'int_array') sits between | high |

Categories (`tools/library_progress.py`): FMOD under `FMOD`; Kynapse, Quazal, libcurl and XTS under `other
middleware`; GTA IV's zlib under `libpng / zlib`. `db/platform_functions.json` middleware after the refresh:
sonic06 other 1,679; fable2 other 1,807; crackdown other 1,875 -> 2,128; farcry3 other 6,477; splitsecond FMOD 2,541,
other 2,873; forza2 FMOD 1,263, other 2,536.

Checked: Sonic '06 has its Havok 3.x, CRI Audio and Lua 5.0 ranges already (middleware recognition pass). The 12
virtuals the Sonic port listed (0x8251C8E0 ... 0x82699FF0) are partly Sonicteam's own Kynapse integration
(`Sonicteam::KynapseControl`, `KynapseRunnerTask` ...; 0x8251C000-0x82532000, game code) and partly Kynapse itself
(0x82699FF0, 0x8269A060, now in the range). The port's candidate block 0x82738000-0x82827A18 holds no function
identical to the other titles' Kynapse: Kynapse is at 0x82679400-0x826DBE60.

## Names entered in the database

- `layer/sys/native.json`: the 50 D3D render / sampler state getters (`D3DDevice_GetRenderState_*`,
  `D3DDevice_GetSamplerState_*`, `D3D_GetHiZControlBit2/3/5`) that Crackdown binds to Any360's
  `d3d_state` fields (layer/xdk/include/any360/xdk/d3d_state.h; every handler's field checked to exist). They were in
  db/xdk_seed.json as `todo`, so tools/native_recognise.py counted them as bound functions with no native name: 50 of
  Forza 2's 59 and of Sonic's 63. db/xdk.json: XDK 240 -> 290 native.
- `db/xdk_seed.json`: 71 title addresses added to those getters (Forza 2's and Sonic's addresses recognised by
  native_recognise, exact or layout matches), and Fable II's bound copies of strncpy (0x822CD828), D3D_TextureDimensions
  (0x821FAA08), D3DDevice_SetRenderState_AlphaBlendEnable (0x821DC600), D3DDevice_SetRenderState_ZWriteEnable
  (0x8226B018), D3DDevice_SetIndices (0x822225C8) and Mirror's Edge's D3D dirty words (0x82815D78): the handlers bound
  there are the ones Crackdown binds at those names.
- Two candidate CRT names (not native): `vector constructor iterator (candidate)` (GTA IV 0x82120220, 304 call sites;
  Crackdown, NFSMW, Sonic, TDU) and `vector destructor iterator (candidate)` (GTA IV 0x82120268): MSVC's `??_H` / `??_I`
  shapes (or their EH variants `??_L` / `??_M`), linked at the start of .text.

Left unnamed in native_recognise's list: Burnout Paradise's launcher (DEFAULT.XEX) copies of `_stricmp`, `memcpy`,
`memset`, `memcpy_s`, copy_forward and the XAudio I3DL2 reverb: the seed keeps one address per title and holds the game
module's (BURNOUTUPDATE.XEX) copy; `CrtCtypeNative` / `CrtParseNative` stand for several functions (isxxx, the strtol
family), so they get no single name.

## Not a library (stays game code)

- Forza 2 0x82804000-0x8282FFC0 ("~537 functions with twins in six titles"): static initialisers. 415 of the 431
  shared functions are one 15-instruction shape (load a string, call the string constructor 0x821D2820, register its
  destructor with atexit 0x82413C50), with the title's own names ('StartRace', 'WatchReplay', 'LiveryLua'); Crackdown
  has 102 copies of the same shape. The other 16 are XAPI enumerator / mutex helpers already counted elsewhere.
- GTA IV's 232 shared functions: 210 are shapes repeated within GTA IV and the other titles (constructors and
  destructors that set a vtable, guarded function-local statics, `bl` + `atexit` pairs): compiler idioms, the same
  mnemonics, different code. Of the rest: the vector constructor / destructor iterators (named above as candidates),
  0x827A3808 (49 instructions: an aligned allocator with an allocation hook, 64-byte alignment and a type byte before
  the block; identical in Crackdown 0x82742380, Forza 2, SvR 2009, TDU: a RAD Game Tools `radmalloc`-like allocator,
  candidate only, not named), and small constructors.
- Far Cry 3's `storm::echo::*` (Ubisoft Storm, peer-to-peer sessions, 0x83AA8000-0x83B67000): non-title, but Ubisoft's
  own library known only by its namespace and in one title; not ranged.
- Split/Second's FMOD DSP names around 0x885B0000 ('FMOD Chorus' ...) sit in the game's audio code (BlackRock's
  Tonic engine): not ranged.

Scratch (not in the repository): F:\Crackdown\scratch\fn-handler\n1 (scripts/spec.py, n1gen.py, apply.py and the
helpers, new_evidence.json, the library_ranges outputs r_<title>.txt). Scans from the middleware pass's cache
(F:\Crackdown\scratch\middleware\cache, current with the generated code).

Tests: tools/test_library_progress.py, test_inventory_modules.py, test_coverage_blockers.py, test_xdk_crt.py,
test_xaudio_bindings.py passed. Only Python tools' data changed, so layer\sys\test.ps1 was not run.
