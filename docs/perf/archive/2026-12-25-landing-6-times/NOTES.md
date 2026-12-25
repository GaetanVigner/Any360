# Landing 6: the resource lock, strlen, strcmp and LinkShaders, timed

Core i7-class host, both lanes held, every build paused, processors 8-11, programs of the build the full suite ran on
(af5e5c89 + 51e335dc). `load.txt`: no other process above 0.1 core, but the tools of the session (0.09). No allocation in
any case.

| Function | Title | Original (ns) | Any360 (ns) | Speed |
|---|---|---:|---:|---:|
| D3DResource_LockCpu, before the fix | Crackdown | 33.1, 30.3 | 20.3, 20.3 | 1.63x, 1.49x |
| D3DResource_LockCpu, after | Crackdown | 30.1, 30.3 | 20.0, 20.1 | 1.50x, 1.50x |
| D3DResource_LockCpu, before | Test Drive Unlimited | 35.7, 30.3 | 21.4, 21.2 | 1.67x, 1.43x |
| D3DResource_LockCpu, after | Test Drive Unlimited | 30.6, 30.6 | 21.6, 21.2 | 1.42x, 1.44x |
| D3DVertexBuffer_Lock, before | Crackdown | 33.1, 33.0 | 26.0, 25.6 | 1.27x, 1.29x |
| D3DVertexBuffer_Lock, after | Crackdown | 33.5, 33.7 | 27.4, 31.5 | 1.22x, 1.07x |
| strlen by bytes, 0 / 16 / 256 / 2048 bytes | Test Drive Unlimited | 2.6 / 15.6 / 215 / 1654 | 2.05 / 2.9 / 6.6 / 28.8 | 1.25x / 5.4x / 33x / 57x |
| strcmp by bytes, 0 / 16 / 256 / 2048 bytes | Test Drive Unlimited | 3.2 / 29.8 / 424 / 3321 | 3.1 / 3.3 / 14 / 74 | 1.02x / 9.0x / 30x / 45x |
| D3D_LinkShaders | 14 modules but NFS MW's | 304 to 446 | 113 to 114 | 2.7x to 3.9x |
| D3D_LinkShaders | Need for Speed: Most Wanted | 101, 105 | 114 | 0.89x, 0.92x |

- The programs "before" end with code 1: they hold the old lock, which differs from the titles' code (119 and 71 calls of
  256 in Crackdown, 99 in Test Drive Unlimited). After: 0 in each.
- The vertex buffer lock's fix costs 1.4 to 6 ns a call; it stays faster than the original.
- strcmp on an empty string is level with the original.
- **LinkShaders stays unbound in Need for Speed: Most Wanted**: its build does less work and is faster than the native.
