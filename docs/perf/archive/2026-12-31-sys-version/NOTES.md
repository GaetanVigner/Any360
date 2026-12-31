# System version lot

Static reading of the titles' recompiled code; no title was run.

## XMsg 0x7001B (XMPGetPlaybackController)

Sent in process by an XDK wrapper (Crackdown `sub_82A6E9E0`), the buffer {2, controller out, locked out}. It was accepted
without writing: its readers took unwritten stack words. The wrapper is in the 14 titles (Split/Second's in
SPLITSECOND1, Burnout Paradise's in both modules), each with the override reader; all but Forza 2, Mirror's Edge and Sonic
also have XMPTitleHasPlaybackControl:

- XMPTitleHasPlaybackControl (Crackdown `sub_82A6EA58`): TRUE when both words are 0.
- XMPOverrideBackgroundMusic below build 2209 (Crackdown `sub_82A6EAC0`): keeps "controller is 0", the restore
  (`sub_82A6EB98`) then sends 0, else 4.

Both words are answered 0: the title has control. Not mirrored from 0x7001A: no code shows what 4 reads back as, and the
override's (0, locked 1) read back would make the first reader FALSE.

## XexGetProcedureAddress on xam.xex and xboxkrnl.exe

It answered "not found" for every ordinal once bound: no host resolved them. An ordinal now gives a thunk to the same
function the title's import table calls (`ANY360_REXGLUE_BIND_*`), so the group switches apply; an export Any360 does not
bind stays not found, with one log line, and the title takes its fallback (XamReadTileToTextureEx, xam 765). The two
modules now have their own handles; an argument above 16 bits (a name) is not found. Lookups outside any version check
change too, with the option off: the XDK helpers reach xam.xex ordinals Any360 binds (520, 624, 625, 633, 792), found
now as the reference found them. xboxkrnl 642-649 (XInputdFF, Burnout Paradise and Forza 2) stay not found, and xbdm is
no module of Any360's. Thunks for a caller in a second module are not tested. `host_system_tests` looks up ordinals 80 and 36 and calls through them.

NetDll_XNetStartupEx and NetDll_WSAStartupEx take the title's XDK version as a last argument (Crackdown `sub_829292F8`,
`sub_82929528`) and do what the plain calls do; what the console does with the version is not known.

## Session calls above 0x200CE900

- XSessionMigrateHost: 24 bytes {session object, XSESSION_INFO*, user index} (GTA IV `sub_829C61B8`). A local user's info
  is written (it was left as it was); with XUSER_INDEX_NONE (254, Black Ops and Far Cry 3 call sites) the info is the
  title's own, taken into the table. No peer is told and no new session id is made: stays a stub.
- XSessionGetDetails already wrote its details from the local table (lot before this one).
- XSessionGetDetails' wrapper (GTA IV `sub_829C6088`) refuses a size under 128 itself and sends {object, size pointer,
  buffer}, 24 bytes, which is what is read.
- XSessionModifySkill (Black Ops `sub_82541738`): {object, two arguments of the title's}, no result: accepted.

## The announced version (any360_sys_title_version, off by default)

The minimum version the title asks of xam.xex, read from its XEX header (import libraries, key 0x000103FF): the minimum
the title requires in its header; that the console enforces it is deduced, not verified. Off (0) until each title is
tried in game. XboxKrnlVersion, unchanged, says 2.0.65535: newer than what this call would announce.

A privilege check (2.0.2411), B XNet and WSA startup (2.0.2610), C gamer tile (2.0.2623, stays on the old path:
XamReadTileToTextureEx is absent), D session details and migration (2.0.3305), 3 skill (2.0.3800), E music override
(build 2209).

| Title | Minimum | Compares | Takes the newer side |
|---|---|---|---|
| burnoutparadise | 201A3D00 | A B C D E | A B C D E |
| codbo | 2022FB00 | A B D 3 E | A B D 3 E |
| crackdown | 2011C800 | A B C E | A B C E |
| fable2 | 201CCB00 | A B C E | A B C E |
| farcry3 | 203CD600 | A B C D E | A B C D E |
| forza2 | 2011C800 | A B E | A B E |
| gta4 | 201A1B00 | A B D E | A B D E |
| mirrorsedge | 201A3D00 | A B 3 E | A B 3 E |
| nfsmw | 20074500 | E | none |
| simpsons | 20168600 | A B C E | A B C E |
| sonic06 | 200B2A00 | B E | B E |
| splitsecond | 2022FB00 | A B D E | A B D E |
| svr2009 | 201A3D00 | A B D E | A B D E |
| tdu | 200B2A00 | A B C E | A B C E |

The comparisons are in SURVEY.md. Three were read again (Burnout Paradise 886A21BC, Black Ops 82540E18, Mirror's Edge
82B58B14) and the headers of Crackdown, GTA IV and Need for Speed.

host_system_tests runs StartSystem with a test XEX header and the option on: the line "system version announced", then
XamGetSystemVersion. No title is loaded there: in game, that line is checked against the table first. No bench: XamGetSystemVersion now reads a field instead of returning a constant.

## Who reads XboxKrnlVersion (static, entry modules and Split/Second's DLLs)

Imported by Crackdown, Fable II, Forza 2, The Simpsons, Split/Second's two DLLs and SvR 2009; the other titles do not import it. Two uses:

- its build word printed into a text (Crackdown `sub_826C8BD8`, Simpsons `sub_82466108`, and their like);
- a path for old kernels, taken when the version is 2.0 and the build under 5611 (Fable II `sub_82179FB8`, Forza 2
  `sub_8240D850` and `sub_82453660`, Simpsons `sub_82B766B8`, Split/Second, SvR 2009 `sub_82593568`). Any360's build
  0xFFFF skips it.

None compares it with XamGetSystemVersion's answer: the two disagreeing has no seen effect.
