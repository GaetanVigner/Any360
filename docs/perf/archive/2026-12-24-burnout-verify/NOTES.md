# Burnout Paradise: in-game verify and D3D self-test on Any360 0.1.1260

Port 19bae16's binds (code of c37a7f1), 2026-12-24, Radeon (Any360's Vulkan device "AMD Radeon(TM) Graphics"), minimized.

- `verify.txt`: the version line and the last count of the verify (`--any360_xdk_verify=true --any360_xdk_unchecked=true`,
  drive route): 151,000,000 calls, 0 different. The version counts by function, not by address: a count proves an address
  only where Burnout binds one address under it. Calls left to the title's code are counted apart from the compared ones.
- One address under its count: memmove 8885D4D0, strstr 8885D968, strncmp 8885D9F0, strncpy 8885CF38, strncat 8885DA80,
  toupper 8885F988, GetLastError 8867B3B0, SetLastError 8867B360, _get_exp 888679B8, _set_exp 88867990, pow 8885C4B8,
  floor 8885DA40, ceil 8885D380, D3D dirty words 88697540, D3D command buffer 8868FDE0, D3D resource type 8868DDB8,
  D3D format block 88689DD0, D3D texture size 88689D20, D3D vertex buffer unlock 8868E588.
- Several addresses under one count, so no proof: memcpy, forward copy, memset, _stricmp, unsigned 64-bit to double,
  memmove_s, character class, strtol (launcher and module), D3D blend, D3D render state, D3D viewport, D3D state field.
- `d3d_selftest.txt`: 16 cases of 3,000 calls, 0 declined, 0 different. CreateTexture's case is not a proof: the
  comparison ignores its allocations.
