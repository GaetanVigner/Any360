# Three messages whose answer title code showed to be wrong

Static reading of the titles' recompiled code; no title was run. A couple of titles a message.

| Message | What the code does | Answer now |
|---|---|---|
| 0x5800E (user, XUID, BOOL*) | Crackdown `sub_823C5DF0`, Black Ops `sub_823C66F8`, Simpsons `sub_82426E38` read the BOOL without initialising it, the wrapper ignoring the HRESULT | S_OK, FALSE |
| XSessionArbitrationRegister | Need for Speed `sub_82826EC8` reads the registrant count of the results | count and pointer 0 |
| XUserReadStats | Crackdown `sub_8242A910` follows the results' views pointer without checking their number | one view a spec, no rows |

Read again in the generated code:

- `sub_823C5DF0` (Crackdown): `823C5EAC addi r5,r1,80`, the call of the wrapper `sub_829297D0` at `823C5EB8`, then
  `823C5EBC lwz r11,80(r1)` and a branch on it; nothing stores 80(r1) before. The wrapper sends 0x5800E.
- `sub_82826EC8` (Need for Speed): `82827034 lwz r10,196(r31)` (the results), `8282703C lwz r8,0(r10)`, compared with
  `184(r31)` at `82827040`. Its allocator `sub_82539690` is not shown to clear the block.
- `sub_8242A910` (Crackdown): `8242A924 lwz r11,64(r21)` (the results), `8242A928 lwz r11,4(r11)` (views),
  `8242A92C lwz r11,4(r11)` and later `8242A950 lwz r11,8(r11)`, the view count never read. The XDK wrapper
  `sub_827447F0` answers 122 itself when the results are too small (`82744854` to `82744864`), so the message only sees a
  large enough buffer from it.

All three stay stubs: there is no stats store and no other console. That 0x5800E is `XUserMuteListQuery` comes from its
shape.

## Read, not changed

- Consistent with what the code needs: 0x58004, 0x58006, 0x58007, 0x58017 to 0x58044, the friends enumerator, the
  accepted invite, the other session and stats messages that were sent.
- XSessionGetDetails, MigrateHost and ModifySkill are not sent: the XDK wrappers need a system version of 0x200CE900
  (0x200ED800 for ModifySkill) and `XamGetSystemVersion` answers 0. GTA IV (`sub_82985758`) reads the details' buffer
  without checking that return.
- MigrateHost writes no new session info: wrong once it is sent.
- 0x58009 is not sent: its wrappers need a user signed in to Live.

`NetDll_XnpLogonGetStatus` (called, already native): Need for Speed `sub_828101E8` ignores the return and byte-swaps
the words at +4 and +8 of the buffer, which the call zeroes.

## Imports no title calls

The 24 `NetDll_Xnp*` of Need for Speed and Test Drive Unlimited (the only titles importing them): each has one wrapper that nothing calls, branches to
or takes the address of (both titles).
