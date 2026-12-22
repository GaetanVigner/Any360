# Fable II library functions: inventory and porting queue (libinv, 2026-12-22)

Made by tools/library_inventory.py on branch libinv-dropped (not landed). Data: db/libs/*.json on that branch.

## Per library (Fable II)

| library | Fable II functions | DB entries | shared with another title | not ported | native | limit | 100x | Fable II static sites | Fable II measured ms/s |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| D3D runtime | 570 | 567 | 503 | 551 | 15 | 1 | 0 | 2,279 | 505.5 |
| D3DX / XGraphics | 4,272 | 3,959 | 3,870 | 3958 | 1 | 0 | 0 | 23,906 | 0.0 |
| CRT | 619 | 560 | 479 | 527 | 24 | 9 | 0 | 11,285 | 70.6 |
| XAPI | 312 | 299 | 279 | 297 | 2 | 0 | 0 | 2,117 | 193.0 |
| audio (XAudio, XMA) | 480 | 470 | 467 | 468 | 2 | 0 | 0 | 693 | 53.8 |
| Xbox Live and voice (XOnline, XHV) | 389 | 374 | 353 | 374 | 0 | 0 | 0 | 742 | 42.6 |
| libpng / zlib | 383 | 378 | 263 | 378 | 0 | 0 | 0 | 702 | 0.0 |
| Lua | 862 | 568 | 133 | 568 | 0 | 0 | 0 | 9,943 | 25.4 |
| Havok | 4,959 | 3,863 | 795 | 3862 | 1 | 0 | 0 | 10,481 | 2.1 |
| Bink | 105 | 104 | 81 | 104 | 0 | 0 | 0 | 244 | 0.0 |
| GameSpy SDK | 164 | 4 | 4 | 4 | 0 | 0 | 0 | 0 | 0.0 |
| Kynapse | 442 | 167 | 167 | 167 | 0 | 0 | 0 | 868 | 0.0 |

## Titles sharing each library (entries also present in the title)

- D3D runtime: burnoutparadise 175, codbo 167, crackdown 21, farcry3 166, forza2 18, gta4 145, mirrorsedge 486, nfsmw 19, simpsons 143, sonic06 19, splitsecond 193, svr2009 338, tdu 19
- D3DX / XGraphics: burnoutparadise 32, codbo 57, crackdown 438, farcry3 76, forza2 73, gta4 9, mirrorsedge 3739, nfsmw 58, simpsons 523, sonic06 389, splitsecond 1068, svr2009 339, tdu 26
- CRT: burnoutparadise 131, codbo 127, crackdown 122, farcry3 147, forza2 136, gta4 89, mirrorsedge 361, nfsmw 99, simpsons 145, sonic06 114, splitsecond 206, svr2009 336, tdu 119
- XAPI: burnoutparadise 81, codbo 121, crackdown 58, farcry3 129, forza2 59, gta4 73, mirrorsedge 245, nfsmw 59, simpsons 82, sonic06 44, splitsecond 104, svr2009 242, tdu 65
- audio (XAudio, XMA): burnoutparadise 55, codbo 11, crackdown 57, farcry3 4, forza2 55, gta4 44, mirrorsedge 264, nfsmw 41, simpsons 58, sonic06 50, splitsecond 13, svr2009 463, tdu 54
- Xbox Live and voice (XOnline, XHV): burnoutparadise 48, codbo 38, crackdown 74, farcry3 49, forza2 71, gta4 67, mirrorsedge 298, nfsmw 66, simpsons 72, sonic06 2, splitsecond 56, svr2009 309, tdu 79
- libpng / zlib: burnoutparadise 2, codbo 6, crackdown 18, farcry3 23, forza2 21, gta4 3, mirrorsedge 209, nfsmw 31, simpsons 23, sonic06 18, splitsecond 58, svr2009 255, tdu 5
- Lua: burnoutparadise 1, codbo 1, crackdown 6, farcry3 10, forza2 3, mirrorsedge 1, nfsmw 3, simpsons 5, sonic06 2, splitsecond 1, svr2009 128, tdu 1
- Havok: burnoutparadise 17, codbo 13, crackdown 179, farcry3 147, forza2 9, gta4 16, mirrorsedge 48, nfsmw 41, simpsons 574, sonic06 141, splitsecond 272, svr2009 30, tdu 287
- Bink: burnoutparadise 2, codbo 12, crackdown 9, farcry3 8, forza2 10, gta4 9, mirrorsedge 80, nfsmw 2, simpsons 2, sonic06 3, splitsecond 10, svr2009 10, tdu 8
- GameSpy SDK: mirrorsedge 3, svr2009 4
- Kynapse: crackdown 167, forza2 4, mirrorsedge 2, sonic06 159

## Top 50 not-ported Fable II library functions (measured own ms/s first, then static call sites)

| # | library | name or hash id | Fable II address | instr | rank source | other titles |
|---:|---|---|---|---:|---|---|
| 1 | D3D runtime | d3d:inline-fable2-8220BE78 (inlined) | 0x8220BE78 | 279 | 503.0 ms/s (profile) | - |
| 2 | XAPI | SwitchToThread | 0x82CBD098 | 14 | 133.9 ms/s (profile) | burnoutparadise, forza2, nfsmw, simpsons |
| 3 | XAPI | xapi:531e737f387e9ec1 (matched outside ranges) | 0x8221EB58 | 7 | 56.3 ms/s (profile) | codbo, farcry3, mirrorsedge, splitsecond, svr2009 |
| 4 | audio (XAudio, XMA) | audio:78ef5a00154314cc | 0x82CD7788 | 79 | 41.2 ms/s (profile) | svr2009 |
| 5 | CRT | crt:bedf76490ab0503f (matched outside ranges) | 0x821FE378 | 315 | 31.0 ms/s (profile) | mirrorsedge, svr2009 |
| 6 | Xbox Live and voice (XOnline, XHV) | xbox-live:25074eaabbac615d | 0x82CF7F28 | 386 | 15.1 ms/s (profile) | - |
| 7 | Xbox Live and voice (XOnline, XHV) | xbox-live:32a987613f1adfea | 0x82CF8618 | 328 | 11.4 ms/s (profile) | - |
| 8 | CRT | crt:d07330c2631224ba (matched outside ranges) | 0x821FE308 | 27 | 10.2 ms/s (profile) | burnoutparadise, crackdown, farcry3, forza2, gta4, nfsmw, simpsons, sonic06, splitsecond, svr2009 |
| 9 | CRT | crt:18fc942e2aba4d6f (matched outside ranges) | 0x821FE890 | 61 | 9.7 ms/s (profile) | mirrorsedge, svr2009 |
| 10 | audio (XAudio, XMA) | audio:c1fc43e25f724bed | 0x82CD42B8 | 71 | 8.8 ms/s (profile) | mirrorsedge, svr2009 |
| 11 | Lua | lua:2cef8c24f12ec9d3 | 0x82A2C9F8 | 142 | 7.4 ms/s (profile) | - |
| 12 | CRT | crt:b87ed901f49cd79a (matched outside ranges) | 0x821FE868 | 10 | 7.0 ms/s (profile) | codbo, farcry3, mirrorsedge, splitsecond, svr2009 |
| 13 | Lua | lua:5ed8abb7cc948baa | 0x82A2D590 | 51 | 6.3 ms/s (profile) | - |
| 14 | Lua | lua:8bdfdfbaf2e4976b | 0x82A2CC30, 0x82BCAC98 | 100 | 5.4 ms/s (profile) | svr2009 |
| 15 | Xbox Live and voice (XOnline, XHV) | xbox-live:22471e309632ade9 | 0x82CF7080 | 301 | 5.0 ms/s (profile) | - |
| 16 | audio (XAudio, XMA) | audio:a23b1c81efc42eff | 0x82CD8E38 | 59 | 3.8 ms/s (profile) | svr2009 |
| 17 | Lua | lua:399a45c72e9023cd | 0x82A2DAC0, 0x82BCBB40 | 125 | 3.8 ms/s (profile) | - |
| 18 | Xbox Live and voice (XOnline, XHV) | xbox-live:5c8715dac0a7d72e | 0x82CF8E70 | 22 | 3.4 ms/s (profile) | - |
| 19 | Xbox Live and voice (XOnline, XHV) | xbox-live:c64a1125a7b8a889 | 0x82CF8CA8 | 82 | 3.4 ms/s (profile) | - |
| 20 | CRT | crt:d46909604f38ab07 (matched outside ranges) | 0x82239F68 | 56 | 2.9 ms/s (profile) | farcry3, mirrorsedge, splitsecond, svr2009 |
| 21 | CRT | crt:3ef3f953fbb14705 (matched outside ranges) | 0x8219EC50 | 76 | 2.9 ms/s (profile) | farcry3, mirrorsedge, splitsecond, svr2009 |
| 22 | CRT | crt:b8e2b332985d63e2 (matched outside ranges) | 0x82293CD0 | 53 | 2.8 ms/s (profile) | farcry3, mirrorsedge, splitsecond, svr2009 |
| 23 | XAPI | xapi:ca2cd2344d65bcfa | 0x82CC2028 | 35 | 2.7 ms/s (profile) | mirrorsedge, svr2009 |
| 24 | D3D runtime | d3d:acd05a2e2e5e57d7 (matched outside ranges) | 0x821B7020 | 95 | 2.6 ms/s (profile) | mirrorsedge, svr2009 |
| 25 | Lua | lua:3e8e0271ca2799c2 | 0x82A2C778 | 84 | 2.5 ms/s (profile) | - |
| 26 | Xbox Live and voice (XOnline, XHV) | xbox-live:cf1dcd3c295bb9ca | 0x82CF8E38 | 13 | 2.3 ms/s (profile) | - |
| 27 | Havok | havok:41252408518504fa | 0x82DFC6A8 | 750 | 2.1 ms/s (profile) | - |
| 28 | Xbox Live and voice (XOnline, XHV) | xbox-live:6bd254f2d3a37f49 | 0x82CF6F28 | 85 | 2.0 ms/s (profile) | mirrorsedge |
| 29 | CRT | crt:7d1fac4d3e71b4af | 0x82CA3700 | 11 | 3210 static sites | mirrorsedge, svr2009 |
| 30 | Lua | lua:0bd769b6a1676186 | 0x82A1EC08, 0x82BC5EB0 | 37 | 1858 static sites | svr2009 |
| 31 | Lua | lua:7b0e41b16cb2cd7f (matched outside ranges) | 0x821E1548, 0x82229208 | 22 | 1809 static sites | svr2009 |
| 32 | D3DX / XGraphics | d3dx:352848420a7eea1c | 0x831034D8 | 144 | 1270 static sites | mirrorsedge |
| 33 | Lua | lua:e9be3e37b5f6df95 (matched outside ranges) | 0x822281F8, 0x822AF338 | 25 | 1024 static sites | svr2009 |
| 34 | Havok | havok:fbc5ffa9bbb63ca7 | 0x82D4ECA8 | 39 | 1001 static sites | - |
| 35 | D3DX / XGraphics | d3dx:04413de0af793b4f | 0x830FD318 | 14 | 880 static sites | crackdown, mirrorsedge, simpsons, sonic06, splitsecond |
| 36 | D3DX / XGraphics | d3dx:14721606df24a4a5 | 0x83123628 | 24 | 594 static sites | mirrorsedge, simpsons, splitsecond |
| 37 | XAPI | xapi:da4c4b65721089d9 | 0x82CBBB58 | 1 | 526 static sites | burnoutparadise, codbo, crackdown, farcry3, forza2, mirrorsedge, nfsmw, simpsons, sonic06, svr2009, tdu |
| 38 | Havok | havok:e1fa890351639790 | 0x82D512F8 | 38 | 458 static sites | - |
| 39 | Havok | havok:879b5af66a9d71aa | 0x82D4EC28 | 32 | 437 static sites | - |
| 40 | Havok | havok:3b76537a52275537 | 0x82D51270 | 34 | 430 static sites | - |
| 41 | D3DX / XGraphics | d3dx:10dec3cb5b80a39c | 0x8302D930 | 746 | 395 static sites | mirrorsedge |
| 42 | D3DX / XGraphics | d3dx:40f2fde8f2889649 | 0x83046708 | 15 | 341 static sites | mirrorsedge, simpsons, splitsecond |
| 43 | Havok | havok:28b0c3d764a15a39 | 0x82D4F620 | 19 | 323 static sites | - |
| 44 | D3DX / XGraphics | d3dx:48c4b05c196ac10e | 0x830572E8 | 52 | 320 static sites | mirrorsedge, splitsecond |
| 45 | Lua | lua:3c7f92b517897a34 (matched outside ranges) | 0x82179350, 0x8227B8B8 | 52 | 311 static sites | svr2009 |
| 46 | CRT | _errno | 0x82CAB770 | 14 | 309 static sites | burnoutparadise, codbo, crackdown, farcry3, forza2, gta4, mirrorsedge, nfsmw, simpsons, sonic06, splitsecond, svr2009, tdu |
| 47 | CRT | crt:d2e38cc027bc8802 | 0x82CA3808 | 47 | 296 static sites | splitsecond |
| 48 | D3DX / XGraphics | d3dx:b10d9bd7ef2a1185 | 0x831CDCF8 | 42 | 296 static sites | mirrorsedge |
| 49 | D3DX / XGraphics | d3dx:6736fff9673aa36f | 0x8311C590 | 31 | 289 static sites | mirrorsedge |
| 50 | D3DX / XGraphics | d3dx:2e7b33b76ff26a59 | 0x831FC9D0 | 33 | 266 static sites | mirrorsedge |

## Caveats (state at wind-down)

- Identity validated against db/xdk_seed.json, seed functions named in two titles or more: before the name merge,
  107 have the same body in every title and 106 differ between titles. Most of the 106 are D3D functions whose struct
  layouts differ between SDKs. One false merge: `_atoi64` / `atoi` (atoi is a jump into _atoi64). Named entries of a
  library are merged by name.
- "matched outside ranges": a function with the same code as a function in one library's range in other titles,
  14 instructions or more (6 or more when 3 titles range it). The GameSpy SDK (164 functions, 4 entries) and part of
  Kynapse (442 functions) come from generic code identical to svr2009's and crackdown's ranges. They look like false
  positives and need a filter, for example: occurs at most 3 times in the title.
- Static sites count direct calls only, so Havok virtual calls and Lua C functions have none. The measured rows come
  from the 66 lines of profiles-recovered.txt (own ms / 90 s), written to titles/fable2/hot_functions.csv.
- Hot functions outside every library: the lhaudio mixer at 82C40000-82C70000 (1,170 functions, 908 of them 14
  instructions or more) shares only 36 to 54 generic helpers with each of the other 13 titles (2 with Forza 2). That
  is not a shared middleware in this title set. Bitstream decoder 82B8D010 (976 instructions): no match in any title,
  so it is Fable II's own code. 82CF6E00-82CF8E70, inside the Xbox Live range: unmatched except 82CF6F28 (Mirror's
  Edge, outside its ranges). It is likely not Xbox Live, so ranks 6, 7, 15, 18, 19 and 26 need a check.
