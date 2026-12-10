# XDK natives at their limit: state fields, XAudio fill, rows under 100 call floors

Bench: `xdk_limit_bench` (layer/xdk/tests/xdk_limit_bench.cpp), output in xdk_limit_bench.txt; method in NOTES.md.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| Field_SetRenderState_PrimitiveResetEnable | D3D native against the title | 2.255 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_FillMode | D3D native against the title | 2.361 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_MultiSampleAntiAlias | D3D native against the title | 2.272 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_GetRenderState_PrimitiveResetEnable | D3D native against the title | 1.848 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_FillMode | D3D native against the title | 1.851 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_MultiSampleAntiAlias | D3D native against the title | 1.855 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetRenderState_PrimitiveResetIndex | D3D native against the title | 2.187 | 1.006 | store: call floor 1.006 ns measured; work 1 loads, 2 stores, 7 ops = 0.236 ns at 4.95 GHz |
| Field_GetRenderState_PrimitiveResetIndex | D3D native against the title | 1.849 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_SetRenderState_ZFunc | D3D native against the title | 2.376 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_TwoSidedStencilMode | D3D native against the title | 2.272 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_StencilFunc | D3D native against the title | 2.290 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_StencilFail | D3D native against the title | 2.395 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_StencilPass | D3D native against the title | 2.362 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_StencilZFail | D3D native against the title | 2.362 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_CCW_StencilFunc | D3D native against the title | 2.301 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_CCW_StencilFail | D3D native against the title | 2.476 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_CCW_StencilPass | D3D native against the title | 2.267 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_CCW_StencilZFail | D3D native against the title | 2.370 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_GetRenderState_ZFunc | D3D native against the title | 1.897 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_TwoSidedStencilMode | D3D native against the title | 2.050 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_StencilFunc | D3D native against the title | 2.043 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_StencilFail | D3D native against the title | 2.048 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_StencilPass | D3D native against the title | 1.773 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_StencilZFail | D3D native against the title | 1.915 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_CCW_StencilFunc | D3D native against the title | 2.048 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_CCW_StencilFail | D3D native against the title | 2.050 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_CCW_StencilPass | D3D native against the title | 2.044 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_CCW_StencilZFail | D3D native against the title | 2.045 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetRenderState_AlphaToMaskEnable | D3D native against the title | 2.307 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_AlphaToMaskOffsets | D3D native against the title | 2.082 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_GetRenderState_AlphaToMaskEnable | D3D native against the title | 1.855 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_D3D_SetHiZControlBit3 | D3D native against the title | 2.395 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_D3D_SetHiZControlBit2 | D3D native against the title | 2.327 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_D3D_SetHiZControlBit5 | D3D native against the title | 2.300 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_D3D_SetHiZControlByte1 | D3D native against the title | 2.268 | 1.006 | store byte: call floor 1.006 ns measured; work 1 loads, 2 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_D3D_GetHiZControlBit3 | D3D native against the title | 1.856 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_D3D_GetHiZControlBit2 | D3D native against the title | 2.042 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_D3D_GetHiZControlBit5 | D3D native against the title | 2.046 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetRenderState_StencilRef | D3D native against the title | 2.266 | 1.006 | store byte: call floor 1.006 ns measured; work 1 loads, 2 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetRenderState_StencilMask | D3D native against the title | 2.273 | 1.006 | store byte: call floor 1.006 ns measured; work 1 loads, 2 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetRenderState_StencilWriteMask | D3D native against the title | 2.264 | 1.006 | store byte: call floor 1.006 ns measured; work 1 loads, 2 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetRenderState_CCW_StencilRef | D3D native against the title | 2.290 | 1.006 | store byte: call floor 1.006 ns measured; work 1 loads, 2 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetRenderState_CCW_StencilMask | D3D native against the title | 2.269 | 1.006 | store byte: call floor 1.006 ns measured; work 1 loads, 2 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetRenderState_CCW_StencilWriteMask | D3D native against the title | 2.262 | 1.006 | store byte: call floor 1.006 ns measured; work 1 loads, 2 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_ZEnable | D3D native against the title | 2.047 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_StencilEnable | D3D native against the title | 2.043 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_ScissorTestEnable | D3D native against the title | 2.043 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_ColorWriteEnable | D3D native against the title | 1.832 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_ColorWriteEnable1 | D3D native against the title | 2.039 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_ColorWriteEnable2 | D3D native against the title | 2.044 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_ColorWriteEnable3 | D3D native against the title | 2.044 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_HighPrecisionBlendEnable | D3D native against the title | 2.049 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_HighPrecisionBlendEnable1 | D3D native against the title | 2.045 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_HighPrecisionBlendEnable2 | D3D native against the title | 2.049 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_HighPrecisionBlendEnable3 | D3D native against the title | 2.046 | 1.006 | get word: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetRenderState_BlendOp | D3D native against the title | 2.050 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_BlendOpAlpha | D3D native against the title | 2.053 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_SetSamplerState_AddressU | D3D native against the title | 2.846 | 1.006 | stage insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 16 ops = 0.539 ns at 4.95 GHz |
| Field_SetSamplerState_AddressV | D3D native against the title | 2.830 | 1.006 | stage insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 16 ops = 0.539 ns at 4.95 GHz |
| Field_SetSamplerState_AddressW | D3D native against the title | 2.835 | 1.006 | stage insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 16 ops = 0.539 ns at 4.95 GHz |
| Field_SetSamplerState_MipFilter | D3D native against the title | 2.838 | 1.006 | stage insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 16 ops = 0.539 ns at 4.95 GHz |
| Field_SetSamplerState_HGradientExpAdjust | D3D native against the title | 2.836 | 1.006 | stage insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 16 ops = 0.539 ns at 4.95 GHz |
| Field_SetSamplerState_VGradientExpAdjust | D3D native against the title | 2.684 | 1.006 | stage insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 16 ops = 0.539 ns at 4.95 GHz |
| Field_D3D_SetSamplerForceBorderWToMax | D3D native against the title | 2.831 | 1.006 | stage insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 16 ops = 0.539 ns at 4.95 GHz |
| Field_SetSamplerState_TrilinearThreshold | D3D native against the title | 2.831 | 1.006 | stage insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 16 ops = 0.539 ns at 4.95 GHz |
| Field_SetSamplerState_BorderColor | D3D native against the title | 2.838 | 1.006 | stage bool: call floor 1.006 ns measured; work 2 loads, 2 stores, 15 ops = 0.506 ns at 4.95 GHz |
| Field_GetSamplerState_AddressU | D3D native against the title | 2.076 | 1.006 | stage get: call floor 1.006 ns measured; work 1 loads, 0 stores, 7 ops = 0.236 ns at 4.95 GHz |
| Field_GetSamplerState_AddressV | D3D native against the title | 2.067 | 1.006 | stage get: call floor 1.006 ns measured; work 1 loads, 0 stores, 7 ops = 0.236 ns at 4.95 GHz |
| Field_GetSamplerState_AddressW | D3D native against the title | 2.068 | 1.006 | stage get half: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetSamplerState_MipFilter | D3D native against the title | 2.097 | 1.006 | stage get: call floor 1.006 ns measured; work 1 loads, 0 stores, 7 ops = 0.236 ns at 4.95 GHz |
| Field_GetSamplerState_BorderColor | D3D native against the title | 2.128 | 1.006 | stage get mask: call floor 1.006 ns measured; work 1 loads, 0 stores, 8 ops = 0.270 ns at 4.95 GHz |
| Field_GetSamplerState_MaxAnisotropy | D3D native against the title | 1.906 | 1.006 | stage byte: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_GetSamplerState_MaxMipLevel | D3D native against the title | 2.067 | 1.006 | stage byte: call floor 1.006 ns measured; work 1 loads, 0 stores, 4 ops = 0.135 ns at 4.95 GHz |
| Field_SetRenderState_Wrap0 | D3D native against the title | 2.354 | 1.006 | or all: call floor 1.006 ns measured; work 2 loads, 2 stores, 11 ops = 0.371 ns at 4.95 GHz |
| Field_SetRenderState_Wrap1 | D3D native against the title | 2.324 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap2 | D3D native against the title | 2.270 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap3 | D3D native against the title | 2.311 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap4 | D3D native against the title | 2.292 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap5 | D3D native against the title | 2.479 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap6 | D3D native against the title | 2.269 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap7 | D3D native against the title | 2.289 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap8 | D3D native against the title | 2.280 | 1.006 | or all: call floor 1.006 ns measured; work 2 loads, 2 stores, 11 ops = 0.371 ns at 4.95 GHz |
| Field_SetRenderState_Wrap9 | D3D native against the title | 2.289 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap10 | D3D native against the title | 2.271 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap11 | D3D native against the title | 2.287 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap12 | D3D native against the title | 2.311 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap13 | D3D native against the title | 2.294 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap14 | D3D native against the title | 2.265 | 1.006 | or rotated: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_SetRenderState_Wrap15 | D3D native against the title | 2.296 | 1.006 | insert: call floor 1.006 ns measured; work 2 loads, 2 stores, 13 ops = 0.438 ns at 4.95 GHz |
| Field_GetRenderState_Wrap1 | D3D native against the title | 2.055 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_Wrap2 | D3D native against the title | 2.053 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_Wrap3 | D3D native against the title | 2.054 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_Wrap5 | D3D native against the title | 2.053 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| Field_GetRenderState_Wrap7 | D3D native against the title | 2.055 | 1.006 | get: call floor 1.006 ns measured; work 1 loads, 0 stores, 6 ops = 0.202 ns at 4.95 GHz |
| XAudio fill 256 | D3D native against the title | 19.244 | 6.911 | 1032 bytes stored at the host's 149.3 B/ns (fastest of memset 9.25 ns, 16-byte stores 13.37 ns, 32-byte stores 6.91 ns, in the cache) |
| XAudio fill 512 | D3D native against the title | 17.767 | 13.542 | 2056 bytes stored at the host's 151.8 B/ns (fastest of memset 13.75 ns, 16-byte stores 26.85 ns, 32-byte stores 13.54 ns, in the cache) |
| XAudio fill 1024 | D3D native against the title | 35.213 | 26.737 | 4104 bytes stored at the host's 153.5 B/ns (fastest of memset 27.09 ns, 16-byte stores 53.06 ns, 32-byte stores 26.74 ns, in the cache) |
| XAudio fill 2048 | D3D native against the title | 62.671 | 52.725 | 8200 bytes stored at the host's 155.5 B/ns (fastest of memset 53.51 ns, 16-byte stores 105.57 ns, 32-byte stores 52.72 ns, in the cache) |
| XAudio fill 4096 | D3D native against the title | 116.390 | 107.645 | 16392 bytes stored at the host's 152.3 B/ns (fastest of memset 107.65 ns, 16-byte stores 213.83 ns, 32-byte stores 108.01 ns, in the cache) |
| ApplyScissor | D3D native against the title | 30.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 42.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| BeginVizQuery | D3D native against the title | 11.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 17.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-12-03-d3d7-simpsons-ring) |
| blend alpha destination | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 5.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| blend alpha operation | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 5.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| blend alpha source | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 5.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| blend color destination | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 7.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| blend color operation | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 7.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| blend color source | D3D native against the title | 5.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 7.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| blend enable | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 8.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Clear (PM4) | D3D native against the title | 13.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 42.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Clear (records) | D3D native against the title | 13.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 42.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Constant list (PM4) | D3D native against the title | 17.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 26.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Constant list (records) | D3D native against the title | 17.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 27.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| D3DResource GetType | D3D native against the title | 5.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 6.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| DepthBias | D3D native against the title | 11.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 20.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| DrawIndexedVertices (helpers) | D3D native against the title | 43.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 80.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| DrawIndexedVertices (PM4) | D3D native against the title | 40.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 76.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| DrawIndexedVertices (records) | D3D native against the title | 36.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 73.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| DrawVertices (PM4) | D3D native against the title | 45.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 68.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| DrawVertices (records) | D3D native against the title | 41.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 63.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| EndVertices | D3D native against the title | 7.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 6.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-12-03-d3d7-simpsons-ring) |
| EndVizQuery | D3D native against the title | 11.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 18.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-12-03-d3d7-simpsons-ring) |
| Format block | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 7.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GetRenderState_AlphaFunc | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 2.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GetRenderState_AlphaTestEnable | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 2.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GetRenderState_BlendEnable | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 2.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GetRenderState_BlendFactor | D3D native against the title | 12.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 17.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GetRenderState_CullMode | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 2.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GetRenderState_DestBlend | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 2.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GetRenderState_SrcBlend | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 2.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GetRenderState_ZWriteEnable | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 2.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| GpuBeginShaderConstantF4 | D3D native against the title | 15.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 23.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-12-03-d3d7-simpsons-ring) |
| Occlusion helper (PM4) | D3D native against the title | 32.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 48.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Occlusion helper (records) | D3D native against the title | 35.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 47.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| pixel float constants | D3D native against the title | 16.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 22.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| pixel int constants | D3D native against the title | 13.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 17.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Query GetData | D3D native against the title | 15.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 31.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Query Issue (PM4) | D3D native against the title | 12.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 17.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Query Issue (records) | D3D native against the title | 15.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 18.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Resource AddRef | D3D native against the title | 7.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 27.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Resource Release | D3D native against the title | 8.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 26.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| sampler mag filter | D3D native against the title | 10.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 11.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| sampler min filter | D3D native against the title | 8.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 11.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| separate alpha blend | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 8.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| set shader constants | D3D native against the title | 16.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 22.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetClipPlane | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 6.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetDepthStencilSurface | D3D native against the title | 16.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 28.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetIndices | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 2.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetPixelShader | D3D native against the title | 35.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 35.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetPredication (PM4) | D3D native against the title | 6.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 12.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetPredication (records) | D3D native against the title | 6.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 12.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderState_AlphaFunc | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 5.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderState_AlphaTestEnable | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 3.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderState_BlendFactor | D3D native against the title | 5.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 11.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderState_ClipPlaneEnable | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 3.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderState_CullMode | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 3.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderState_SlopeScaleDepthBias | D3D native against the title | 11.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 15.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderState_ZEnable | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 6.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderState_ZWriteEnable | D3D native against the title | 2.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 3.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetRenderTarget | D3D native against the title | 12.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 25.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetSamplerState anisotropy | D3D native against the title | 5.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 7.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetSamplerState LOD flag 0 | D3D native against the title | 5.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 8.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetSamplerState LOD flag 1 | D3D native against the title | 5.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 8.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetStreamSource | D3D native against the title | 16.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 23.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetTexture | D3D native against the title | 17.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 32.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetVertexDeclaration | D3D native against the title | 11.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 13.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetVertexShader | D3D native against the title | 35.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 38.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetViewport | D3D native against the title | 41.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 53.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| SetViewport (floats) | D3D native against the title | 43.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 70.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Shader helper (PM4) | D3D native against the title | 53.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 85.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Shader helper (records) | D3D native against the title | 53.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 82.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| State helper (PM4) | D3D native against the title | 21.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 41.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| State helper (records) | D3D native against the title | 25.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 40.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Texture dimensions | D3D native against the title | 7.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 7.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Texture level bytes | D3D native against the title | 12.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 40.0 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| vertex int constants | D3D native against the title | 13.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 17.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| Viewport of a surface | D3D native against the title | 46.300 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 48.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| ViewportEnable | D3D native against the title | 3.800 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 6.3 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| WindowScissorPackets (PM4) | D3D native against the title | 20.000 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 32.5 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
| WindowScissorPackets (records) | D3D native against the title | 17.500 | 1.006 | call floor 1.006 ns measured (xdk_limit_bench); the title's 28.8 ns is under 100 floors; Any360 ns from the in-game self-test (2026-11-19-d3d-texture-sizes) |
