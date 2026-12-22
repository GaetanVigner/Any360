| Function | Title (ns) | Any360 (ns) | Bound (ns) | Verdict | lot G title avg / median / low | lot G Any360 avg / median / low | lot R title / Any360 median | lot R Any360 avg / low | allocated a call |
|---|---:|---:|---:|---|---:|---:|---:|---:|---|
| blend color source | 8.90 | 4.16 | 1.85 | open | 9.02 / 9.01 / 9.14 | 4.19 / 4.17 / 4.26 | 8.95 / 4.23 | 4.41 / 5.09 | 0.00 B / 0.0000 |
| blend color operation | 3.18 | 3.32 | 1.88 | open (slower than the title) | 3.45 / 3.37 / 4.06 | 3.51 / 3.35 / 4.15 | 3.28 / 3.35 | 3.34 / 3.36 | 0.00 B / 0.0000 |
| blend color destination | 8.97 | 4.20 | 1.85 | open | 9.04 / 9.03 / 9.19 | 4.24 / 4.21 / 4.29 | 9.13 / 4.25 | 4.25 / 4.29 | 0.00 B / 0.0000 |
| blend alpha source | 3.17 | 2.81 | 1.86 | open | 3.59 / 3.17 / 5.14 | 3.22 / 2.85 / 4.78 | 3.17 / 2.85 | 2.85 / 2.89 | 0.00 B / 0.0000 |
| blend alpha operation | 3.52 | 2.81 | 1.86 | open | 3.57 / 3.55 / 3.69 | 2.93 / 2.83 / 3.36 | 3.55 / 2.82 | 2.83 / 2.86 | 0.00 B / 0.0000 |
| blend alpha destination | 3.04 | 2.70 | 2.05 | limit | 3.09 / 3.05 / 3.19 | 2.71 / 2.70 / 2.74 | 3.11 / 2.70 | 2.71 / 2.75 | 0.00 B / 0.0000 |
| blend enable | 9.25 | 4.18 | 1.86 | open | 9.28 / 9.25 / 9.67 | 4.26 / 4.22 / 4.47 | 9.08 / 4.15 | 4.17 / 4.24 | 0.00 B / 0.0000 |
| separate alpha blend | 8.27 | 3.95 | 1.75 | open | 8.48 / 8.27 / 9.15 | 4.07 / 3.96 / 4.32 | 8.26 / 3.93 | 3.93 / 3.99 | 0.00 B / 0.0000 |
| vertex bool constants | 167.66 | 48.15 | 1.84 | open | 162.93 / 162.93 / 167.66 | 48.91 / 48.94 / 49.68 | 159.06 / 48.44 | 48.72 / 50.26 | 0.00 B / 0.0000 |
| pixel bool constants | 169.04 | 47.03 | 1.85 | open | 158.11 / 155.26 / 169.04 | 48.06 / 47.38 / 50.28 | 152.72 / 47.00 | 47.19 / 47.97 | 0.00 B / 0.0000 |
| vertex int constants | 15.73 | 10.26 | 1.85 | open | 16.60 / 15.83 / 19.83 | 10.63 / 10.30 / 12.02 | 15.87 / 10.78 | 10.60 / 10.89 | 0.00 B / 0.0000 |
| pixel int constants | 17.62 | 9.85 | 1.86 | open | 17.85 / 17.62 / 18.88 | 9.90 / 9.88 / 10.03 | 18.02 / 10.32 | 10.38 / 11.40 | 0.00 B / 0.0000 |
| pixel float constants | 52.92 | 11.41 | 1.86 | open | 54.26 / 55.19 / 56.03 | 11.81 / 11.46 / 12.81 | 53.45 / 11.76 | 15.33 / 21.08 | 0.00 B / 0.0000 |
| SetTexture | - | - | - | open (not timed) | | | | | |
| ViewportEnable | 5.33 | 3.75 | 1.87 | open | 5.36 / 5.33 / 5.44 | 3.78 / 3.79 / 3.81 | 5.35 / 3.77 | 3.77 / 3.83 | 0.00 B / 0.0000 |
| DepthBias | 13.32 | 8.81 | 1.86 | open | 13.31 / 13.32 / 13.36 | 8.88 / 8.90 / 8.93 | 15.17 / 9.65 | 12.82 / 18.48 | 0.00 B / 0.0000 |
| SetRenderState_CullMode | 3.02 | 2.30 | 1.86 | limit | 2.93 / 2.92 / 3.02 | 2.43 / 2.51 / 2.52 | 2.97 / 2.31 | 2.44 / 2.95 | 0.00 B / 0.0000 |
| SetRenderState_AlphaTestEnable | 3.58 | 2.32 | 1.87 | limit | 3.61 / 3.58 / 3.69 | 2.35 / 2.33 / 2.41 | 3.60 / 2.33 | 2.74 / 4.40 | 0.00 B / 0.0000 |
| SetRenderState_AlphaFunc | 2.90 | 2.31 | 1.86 | limit | 2.97 / 2.94 / 3.08 | 2.36 / 2.34 / 2.47 | 2.98 / 2.33 | 2.73 / 4.25 | 0.00 B / 0.0000 |
| SetRenderState_BlendFactor | 9.97 | 5.17 | 1.86 | open | 9.87 / 9.83 / 10.29 | 5.20 / 5.20 / 5.24 | 9.61 / 5.17 | 5.23 / 5.37 | 0.00 B / 0.0000 |
| SetRenderState_ZEnable | 5.10 | 2.55 | 1.87 | limit | 5.10 / 5.10 / 5.12 | 2.57 / 2.56 / 2.61 | 5.08 / 2.58 | 2.76 / 3.52 | 0.00 B / 0.0000 |
| SetRenderState_ZWriteEnable | 3.03 | 2.31 | 1.86 | limit | 3.07 / 3.06 / 3.10 | 2.34 / 2.31 / 2.40 | 3.03 / 2.36 | 2.37 / 2.44 | 0.00 B / 0.0000 |
| SetRenderState_ClipPlaneEnable | 4.78 | 2.46 | 1.87 | limit | 4.80 / 4.80 / 4.83 | 2.49 / 2.49 / 2.55 | 4.77 / 2.50 | 3.05 / 4.25 | 0.00 B / 0.0000 |
| SetRenderState_SlopeScaleDepthBias | 14.30 | 10.15 | 1.85 | open | 14.42 / 14.40 / 14.52 | 10.34 / 10.31 / 10.49 | 14.92 / 11.45 | 13.59 / 18.04 | 0.00 B / 0.0000 |
| SetIndices | 2.57 | 2.25 | 1.87 | limit | 2.77 / 2.58 / 3.53 | 2.42 / 2.30 / 2.95 | 2.62 / 2.29 | 2.71 / 4.36 | 0.00 B / 0.0000 |
| SetClipPlane | 5.41 | 3.57 | 1.86 | open | 5.41 / 5.41 / 5.44 | 3.59 / 3.59 / 3.61 | 5.44 / 3.62 | 4.14 / 6.17 | 0.00 B / 0.0000 |
| GetRenderState_CullMode | 2.13 | 2.27 | 1.86 | not bound | 2.14 / 2.13 / 2.21 | 2.33 / 2.29 / 2.52 | 2.11 / 2.27 | 2.41 / 2.70 | 0.00 B / 0.0000 |
| GetRenderState_AlphaTestEnable | 2.11 | 2.27 | 1.86 | not bound | 2.09 / 2.09 / 2.11 | 2.28 / 2.27 / 2.29 | 2.08 / 2.29 | 2.39 / 2.67 | 0.00 B / 0.0000 |
| GetRenderState_BlendEnable | 2.09 | 2.27 | 1.87 | not bound | 2.10 / 2.09 / 2.16 | 2.28 / 2.28 / 2.30 | 2.10 / 2.27 | 2.51 / 3.45 | 0.00 B / 0.0000 |
| GetRenderState_SrcBlend | 2.17 | 2.27 | 1.86 | not bound | 2.14 / 2.13 / 2.18 | 2.28 / 2.28 / 2.29 | 2.14 / 2.26 | 2.29 / 2.36 | 0.00 B / 0.0000 |
| GetRenderState_DestBlend | 2.08 | 2.21 | 1.87 | not bound | 2.12 / 2.11 / 2.15 | 2.26 / 2.27 / 2.29 | 2.12 / 2.27 | 2.27 / 2.29 | 0.00 B / 0.0000 |
| GetRenderState_AlphaFunc | 2.17 | 2.27 | 1.86 | not bound | 2.13 / 2.14 / 2.17 | 2.28 / 2.27 / 2.29 | 2.13 / 2.28 | 2.35 / 2.65 | 0.00 B / 0.0000 |
| GetRenderState_ZWriteEnable | 2.08 | 2.27 | 1.85 | not bound | 2.13 / 2.14 / 2.15 | 2.27 / 2.27 / 2.28 | 2.15 / 2.27 | 2.27 / 2.29 | 0.00 B / 0.0000 |
| GetRenderState_BlendFactor | 14.04 | 11.28 | 1.85 | open | 14.21 / 14.11 / 14.79 | 11.46 / 11.40 / 11.79 | 14.15 / 11.83 | 12.31 / 15.44 | 0.00 B / 0.0000 |
| SetSamplerState anisotropy | 4.45 | 4.14 | 1.85 | open | 4.52 / 4.49 / 4.67 | 4.17 / 4.16 / 4.22 | 4.46 / 4.16 | 4.41 / 5.45 | 0.00 B / 0.0000 |
| SetSamplerState LOD flag 1 | 6.96 | 4.55 | 1.85 | open | 7.16 / 7.00 / 7.48 | 4.58 / 4.58 / 4.60 | 6.96 / 4.57 | 4.58 / 4.60 | 0.00 B / 0.0000 |
| SetSamplerState LOD flag 0 | 6.44 | 4.37 | 1.86 | open | 6.56 / 6.48 / 6.83 | 4.87 / 4.46 / 6.58 | 6.46 / 4.38 | 4.49 / 4.75 | 0.00 B / 0.0000 |
| ApplyScissor | - | - | - | open (not timed) | | | | | |
| SetViewport (floats) | - | - | - | open (not timed) | | | | | |
| SetViewport | - | - | - | open (not timed) | | | | | |
| Viewport of a surface | - | - | - | open (not timed) | | | | | |
| D3DResource GetType | 3.59 | 2.97 | 1.86 | open | 3.60 / 3.59 / 3.65 | 3.14 / 3.06 / 3.51 | 3.58 / 3.11 | 3.08 / 3.29 | 0.00 B / 0.0000 |
| Format block | 4.82 | 3.33 | 1.87 | open | 5.72 / 5.08 / 8.10 | 4.01 / 3.39 / 5.34 | 4.85 / 3.32 | 3.34 / 3.43 | 0.00 B / 0.0000 |
| Texture dimensions | 5.70 | 4.44 | 1.86 | open | 5.71 / 5.71 / 5.76 | 4.52 / 4.46 / 4.75 | 5.72 / 4.52 | 4.59 / 4.96 | 0.00 B / 0.0000 |
| Texture level bytes | 30.18 | 8.22 | 1.84 | open | 30.73 / 30.20 / 33.12 | 8.49 / 8.37 / 8.76 | 30.06 / 8.26 | 8.30 / 8.53 | 0.00 B / 0.0000 |
| Field_SetRenderState_PrimitiveResetEnable | 3.01 | 2.31 | 2.17 | limit | 3.25 / 3.08 / 4.01 | 2.38 / 2.37 / 2.48 | 3.02 / 2.31 | 2.34 / 2.39 | 0.00 B / 0.0000 |
| Field_SetRenderState_FillMode | 2.96 | 2.31 | 2.21 | limit | 3.49 / 2.96 / 5.74 | 2.76 / 2.35 / 4.38 | 2.90 / 2.31 | 2.33 / 2.39 | 0.00 B / 0.0000 |
| Field_SetRenderState_MultiSampleAntiAlias | 3.03 | 2.30 | 2.25 | limit | 3.27 / 3.06 / 4.14 | 2.39 / 2.33 / 2.63 | 3.06 / 2.39 | 2.41 / 2.51 | 0.00 B / 0.0000 |
| Field_GetRenderState_PrimitiveResetEnable | 2.14 | 2.20 | 1.86 | not bound | 2.40 / 2.14 / 3.49 | 2.51 / 2.27 / 3.55 | 2.09 / 2.27 | 2.27 / 2.27 | 0.00 B / 0.0000 |
| Field_GetRenderState_FillMode | 2.12 | 2.12 | 2.07 | not bound | 2.47 / 2.12 / 3.98 | 2.66 / 2.27 / 4.41 | 2.14 / 2.27 | 2.27 / 2.29 | 0.00 B / 0.0000 |
| Field_GetRenderState_MultiSampleAntiAlias | 2.10 | 2.25 | 2.17 | not bound | 2.27 / 2.11 / 2.94 | 2.42 / 2.27 / 3.07 | 2.11 / 2.27 | 2.25 / 2.28 | 0.00 B / 0.0000 |
| Field_SetRenderState_PrimitiveResetIndex | 2.88 | 2.27 | 2.16 | limit | 3.08 / 2.96 / 3.66 | 2.40 / 2.27 / 2.76 | 3.05 / 2.34 | 2.34 / 2.45 | 0.00 B / 0.0000 |
| Field_GetRenderState_PrimitiveResetIndex | 1.95 | 2.13 | 2.06 | not bound | 2.30 / 2.08 / 3.36 | 2.47 / 2.28 / 3.37 | 2.08 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_SetRenderState_ZFunc | 3.57 | 2.30 | 2.14 | limit | 4.05 / 3.66 / 5.64 | 2.61 / 2.40 / 3.54 | 3.57 / 2.33 | 2.34 / 2.40 | 0.00 B / 0.0000 |
| Field_SetRenderState_TwoSidedStencilMode | 3.75 | 2.38 | 2.27 | limit | 4.06 / 3.75 / 5.45 | 2.64 / 2.46 / 3.08 | 3.56 / 2.35 | 2.46 / 2.93 | 0.00 B / 0.0000 |
| Field_SetRenderState_StencilFunc | 3.05 | 2.31 | 2.27 | limit | 3.54 / 3.09 / 5.42 | 2.63 / 2.32 / 3.75 | 3.02 / 2.30 | 2.31 / 2.33 | 0.00 B / 0.0000 |
| Field_SetRenderState_StencilFail | 3.56 | 2.31 | 2.24 | limit | 3.95 / 3.58 / 5.36 | 2.51 / 2.33 / 3.24 | 3.59 / 2.35 | 2.35 / 2.41 | 0.00 B / 0.0000 |
| Field_SetRenderState_StencilPass | 3.04 | 2.29 | 2.26 | limit | 3.25 / 3.06 / 4.05 | 2.45 / 2.32 / 3.00 | 3.03 / 2.36 | 2.35 / 2.40 | 0.00 B / 0.0000 |
| Field_SetRenderState_StencilZFail | 3.56 | 2.32 | 2.28 | limit | 4.28 / 3.77 / 6.50 | 2.68 / 2.39 / 3.88 | 3.56 / 2.31 | 2.33 / 2.40 | 0.00 B / 0.0000 |
| Field_SetRenderState_CCW_StencilFunc | 3.03 | 2.30 | 2.15 | limit | 3.51 / 3.04 / 5.41 | 2.68 / 2.34 / 4.00 | 3.03 / 2.33 | 2.34 / 2.39 | 0.00 B / 0.0000 |
| Field_SetRenderState_CCW_StencilFail | 3.57 | 2.31 | 2.16 | limit | 4.10 / 3.65 / 6.06 | 2.57 / 2.40 / 3.39 | 3.57 / 2.31 | 2.40 / 2.76 | 0.00 B / 0.0000 |
| Field_SetRenderState_CCW_StencilPass | 2.88 | 2.31 | 2.27 | limit | 3.25 / 2.94 / 4.66 | 2.47 / 2.36 / 2.95 | 2.86 / 2.31 | 2.33 / 2.37 | 0.00 B / 0.0000 |
| Field_SetRenderState_CCW_StencilZFail | 3.61 | 2.31 | 2.27 | limit | 3.94 / 3.59 / 5.35 | 2.51 / 2.32 / 3.25 | 3.54 / 2.29 | 2.30 / 2.32 | 0.00 B / 0.0000 |
| Field_GetRenderState_ZFunc | 2.05 | 2.26 | 2.05 | not bound | 2.26 / 2.14 / 2.90 | 2.46 / 2.27 / 3.21 | 2.07 / 2.27 | 2.28 / 2.31 | 0.00 B / 0.0000 |
| Field_GetRenderState_TwoSidedStencilMode | 2.11 | 2.20 | 2.06 | not bound | 2.39 / 2.15 / 3.46 | 2.51 / 2.28 / 3.48 | 2.07 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_StencilFunc | 2.07 | 2.26 | 2.22 | not bound | 2.28 / 2.16 / 2.85 | 2.42 / 2.28 / 3.00 | 2.08 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_StencilFail | 2.02 | 2.15 | 2.07 | not bound | 2.30 / 2.08 / 3.21 | 2.44 / 2.27 / 3.22 | 2.10 / 2.27 | 2.27 / 2.29 | 0.00 B / 0.0000 |
| Field_GetRenderState_StencilPass | 2.10 | 2.19 | 2.05 | not bound | 2.34 / 2.13 / 3.31 | 2.42 / 2.26 / 3.10 | 2.10 / 2.27 | 2.29 / 2.36 | 0.00 B / 0.0000 |
| Field_GetRenderState_StencilZFail | 2.08 | 2.27 | 2.07 | not bound | 2.28 / 2.08 / 3.08 | 2.47 / 2.27 / 3.25 | 2.10 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_CCW_StencilFunc | 2.11 | 2.28 | 2.26 | not bound | 2.36 / 2.18 / 3.09 | 2.48 / 2.32 / 3.01 | 2.11 / 2.27 | 2.28 / 2.31 | 0.00 B / 0.0000 |
| Field_GetRenderState_CCW_StencilFail | 2.18 | 2.25 | 2.06 | not bound | 2.38 / 2.15 / 3.44 | 2.49 / 2.27 / 3.38 | 2.15 / 2.27 | 2.27 / 2.29 | 0.00 B / 0.0000 |
| Field_GetRenderState_CCW_StencilPass | 2.16 | 2.28 | 2.15 | not bound | 2.32 / 2.25 / 2.79 | 2.55 / 2.29 / 3.00 | 2.12 / 2.27 | 2.25 / 2.27 | 0.00 B / 0.0000 |
| Field_GetRenderState_CCW_StencilZFail | 2.08 | 2.27 | 2.15 | not bound | 2.25 / 2.13 / 2.77 | 2.41 / 2.28 / 2.93 | 2.13 / 2.27 | 2.28 / 2.29 | 0.00 B / 0.0000 |
| Field_SetRenderState_AlphaToMaskEnable | 3.03 | 2.36 | 2.19 | limit | 3.35 / 3.04 / 4.51 | 2.56 / 2.38 / 3.29 | 3.03 / 2.32 | 2.71 / 4.25 | 0.00 B / 0.0000 |
| Field_SetRenderState_AlphaToMaskOffsets | 2.99 | 2.27 | 2.26 | limit | 3.37 / 3.10 / 4.16 | 2.55 / 2.40 / 3.13 | 2.99 / 2.29 | 2.81 / 4.59 | 0.00 B / 0.0000 |
| Field_GetRenderState_AlphaToMaskEnable | 2.17 | 2.28 | 2.27 | not bound | 2.42 / 2.19 / 2.86 | 2.56 / 2.34 / 3.00 | 2.12 / 2.27 | 2.35 / 2.67 | 0.00 B / 0.0000 |
| Field_D3D_SetHiZControlBit3 | 3.02 | 2.31 | 2.28 | limit | 3.43 / 3.13 / 4.69 | 2.58 / 2.37 / 3.51 | 3.05 / 2.31 | 2.33 / 2.42 | 0.00 B / 0.0000 |
| Field_D3D_SetHiZControlBit2 | 3.04 | 2.33 | 2.23 | limit | 3.59 / 3.18 / 5.39 | 2.67 / 2.42 / 3.75 | 3.06 / 2.34 | 2.34 / 2.40 | 0.00 B / 0.0000 |
| Field_D3D_SetHiZControlBit5 | 3.01 | 2.38 | 2.27 | limit | 3.71 / 3.09 / 5.84 | 2.79 / 2.41 / 4.29 | 3.05 / 2.33 | 2.37 / 2.45 | 0.00 B / 0.0000 |
| Field_D3D_SetHiZControlByte1 | 2.67 | 2.29 | 2.15 | limit | 3.05 / 2.77 / 3.90 | 2.54 / 2.31 / 3.14 | 2.68 / 2.28 | 2.31 / 2.37 | 0.00 B / 0.0000 |
| Field_D3D_GetHiZControlBit3 | 2.14 | 2.27 | 2.06 | not bound | 2.33 / 2.14 / 3.08 | 2.41 / 2.27 / 2.97 | 2.14 / 2.27 | 2.26 / 2.28 | 0.00 B / 0.0000 |
| Field_D3D_GetHiZControlBit2 | 2.15 | 2.17 | 1.85 | not bound | 2.42 / 2.17 / 3.44 | 2.48 / 2.28 / 3.30 | 2.11 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_D3D_GetHiZControlBit5 | 2.10 | 2.19 | 1.83 | not bound | 2.29 / 2.10 / 3.01 | 2.39 / 2.28 / 2.90 | 2.12 / 2.27 | 2.28 / 2.28 | 0.00 B / 0.0000 |
| Field_SetRenderState_StencilRef | 2.66 | 2.27 | 2.14 | limit | 3.20 / 3.24 / 4.00 | 2.73 / 2.90 / 3.12 | 2.70 / 2.31 | 2.32 / 2.38 | 0.00 B / 0.0000 |
| Field_SetRenderState_StencilMask | 2.68 | 2.27 | 2.15 | limit | 3.07 / 2.69 / 4.06 | 2.56 / 2.28 / 3.32 | 2.67 / 2.28 | 2.29 / 2.31 | 0.00 B / 0.0000 |
| Field_SetRenderState_StencilWriteMask | 2.61 | 2.26 | 2.07 | limit | 2.83 / 2.67 / 3.59 | 2.47 / 2.28 / 3.21 | 2.63 / 2.28 | 2.28 / 2.29 | 0.00 B / 0.0000 |
| Field_SetRenderState_CCW_StencilRef | 2.68 | 2.26 | 2.25 | limit | 3.18 / 3.19 / 3.67 | 2.61 / 2.33 / 3.33 | 2.69 / 2.29 | 2.28 / 2.29 | 0.00 B / 0.0000 |
| Field_SetRenderState_CCW_StencilMask | 2.96 | 2.27 | 2.17 | limit | 2.97 / 2.71 / 3.89 | 2.49 / 2.29 / 3.29 | 2.69 / 2.29 | 2.29 / 2.32 | 0.00 B / 0.0000 |
| Field_SetRenderState_CCW_StencilWriteMask | 2.61 | 2.26 | 2.18 | limit | 2.78 / 2.65 / 3.23 | 2.49 / 2.28 / 3.32 | 2.69 / 2.29 | 2.34 / 2.54 | 0.00 B / 0.0000 |
| Field_GetRenderState_ZEnable | 1.93 | 2.21 | 2.07 | not bound | 2.20 / 2.09 / 2.87 | 2.46 / 2.27 / 3.23 | 2.08 / 2.29 | 2.38 / 2.78 | 0.00 B / 0.0000 |
| Field_GetRenderState_StencilEnable | 2.05 | 2.27 | 2.06 | not bound | 2.21 / 2.02 / 2.98 | 2.42 / 2.29 / 2.98 | 2.08 / 2.28 | 2.28 / 2.29 | 0.00 B / 0.0000 |
| Field_GetRenderState_ScissorTestEnable | 2.06 | 2.21 | 2.07 | not bound | 2.25 / 2.07 / 3.01 | 2.44 / 2.27 / 3.14 | 2.10 / 2.27 | 2.48 / 3.32 | 0.00 B / 0.0000 |
| Field_GetRenderState_ColorWriteEnable | 2.06 | 2.27 | 2.08 | not bound | 2.64 / 2.07 / 3.79 | 2.96 / 2.28 / 4.59 | 2.07 / 2.28 | 2.38 / 2.77 | 0.00 B / 0.0000 |
| Field_GetRenderState_ColorWriteEnable1 | 1.99 | 2.15 | 2.13 | not bound | 2.39 / 2.11 / 3.23 | 2.61 / 2.28 / 3.77 | 2.07 / 2.28 | 2.37 / 2.75 | 0.00 B / 0.0000 |
| Field_GetRenderState_ColorWriteEnable2 | 2.02 | 2.16 | 1.84 | not bound | 2.43 / 2.09 / 3.43 | 2.67 / 2.28 / 4.09 | 2.07 / 2.28 | 2.36 / 2.75 | 0.00 B / 0.0000 |
| Field_GetRenderState_ColorWriteEnable3 | 1.98 | 2.11 | 2.09 | not bound | 2.58 / 2.10 / 3.92 | 3.01 / 2.29 / 5.00 | 2.08 / 2.28 | 2.37 / 2.75 | 0.00 B / 0.0000 |
| Field_GetRenderState_HighPrecisionBlendEnable | 2.00 | 2.26 | 2.05 | not bound | 2.74 / 2.13 / 4.50 | 2.90 / 2.29 / 4.53 | 2.08 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_HighPrecisionBlendEnable1 | 2.02 | 2.24 | 2.06 | not bound | 2.38 / 2.02 / 3.27 | 2.61 / 2.27 / 3.32 | 2.08 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_HighPrecisionBlendEnable2 | 2.03 | 2.26 | 2.26 | not bound | 2.13 / 2.09 / 2.40 | 2.36 / 2.26 / 2.70 | 2.07 / 2.27 | 2.27 / 2.29 | 0.00 B / 0.0000 |
| Field_GetRenderState_HighPrecisionBlendEnable3 | 1.99 | 2.19 | 2.06 | not bound | 2.13 / 2.08 / 2.56 | 2.32 / 2.28 / 2.58 | 2.02 / 2.27 | 2.25 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_BlendOp | 2.14 | 2.18 | 1.87 | not bound | 2.20 / 2.14 / 2.53 | 2.27 / 2.28 / 2.31 | 2.10 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_BlendOpAlpha | 2.11 | 2.18 | 2.09 | not bound | 2.15 / 2.15 / 2.16 | 2.25 / 2.29 / 2.31 | 2.13 / 2.27 | 2.27 / 2.28 | 0.00 B / 0.0000 |
| Field_SetSamplerState_AddressU | 3.68 | 2.51 | 2.31 | limit | 3.80 / 3.79 / 4.04 | 2.55 / 2.54 / 2.59 | 3.63 / 2.50 | 2.51 / 2.55 | 0.00 B / 0.0000 |
| Field_SetSamplerState_AddressV | 3.64 | 2.50 | 2.27 | limit | 3.74 / 3.64 / 3.95 | 2.57 / 2.53 / 2.75 | 3.64 / 2.51 | 2.56 / 2.71 | 0.00 B / 0.0000 |
| Field_SetSamplerState_AddressW | 3.65 | 2.52 | 2.22 | limit | 3.80 / 3.83 / 4.00 | 2.60 / 2.54 / 2.77 | 3.65 / 2.51 | 2.54 / 2.67 | 0.00 B / 0.0000 |
| Field_SetSamplerState_MipFilter | 3.53 | 2.51 | 2.28 | limit | 3.69 / 3.57 / 4.10 | 2.60 / 2.54 / 2.86 | 3.52 / 2.51 | 2.51 / 2.52 | 0.00 B / 0.0000 |
| Field_SetSamplerState_HGradientExpAdjust | 3.53 | 2.49 | 2.33 | limit | 3.83 / 3.70 / 4.59 | 2.64 / 2.55 / 2.94 | 3.52 / 2.52 | 2.53 / 2.59 | 0.00 B / 0.0000 |
| Field_SetSamplerState_VGradientExpAdjust | 3.52 | 2.50 | 2.24 | limit | 3.97 / 3.61 / 5.15 | 2.59 / 2.53 / 2.85 | 3.53 / 2.52 | 2.55 / 2.68 | 0.00 B / 0.0000 |
| Field_D3D_SetSamplerForceBorderWToMax | 3.58 | 2.50 | 2.31 | limit | 3.82 / 3.64 / 4.48 | 2.72 / 2.63 / 3.23 | 3.56 / 2.50 | 2.50 / 2.50 | 0.00 B / 0.0000 |
| Field_SetSamplerState_TrilinearThreshold | 3.57 | 2.48 | 2.25 | limit | 3.60 / 3.60 / 3.63 | 2.54 / 2.51 / 2.62 | 3.56 / 2.50 | 2.50 / 2.50 | 0.00 B / 0.0000 |
| Field_SetSamplerState_BorderColor | 3.64 | 2.51 | 2.23 | limit | 4.11 / 3.64 / 5.70 | 2.81 / 2.56 / 3.79 | 3.62 / 2.50 | 2.50 / 2.51 | 0.00 B / 0.0000 |
| Field_GetSamplerState_AddressU | 2.19 | 2.26 | 2.12 | not bound | 2.18 / 2.17 / 2.25 | 2.29 / 2.28 / 2.33 | 2.11 / 2.28 | 2.28 / 2.29 | 0.00 B / 0.0000 |
| Field_GetSamplerState_AddressV | 2.24 | 2.26 | 2.25 | not bound | 2.17 / 2.14 / 2.24 | 2.27 / 2.27 / 2.30 | 2.11 / 2.28 | 2.29 / 2.30 | 0.00 B / 0.0000 |
| Field_GetSamplerState_AddressW | 2.22 | 2.28 | 2.27 | not bound | 2.27 / 2.22 / 2.38 | 2.33 / 2.29 / 2.46 | 2.28 / 2.28 | 2.28 / 2.29 | 0.00 B / 0.0000 |
| Field_GetSamplerState_MipFilter | 2.11 | 2.23 | 2.09 | not bound | 2.14 / 2.13 / 2.19 | 2.29 / 2.30 / 2.34 | 2.11 / 2.28 | 2.28 / 2.29 | 0.00 B / 0.0000 |
| Field_GetSamplerState_BorderColor | 2.31 | 2.21 | 2.09 | not bound | 2.37 / 2.32 / 2.56 | 2.27 / 2.28 / 2.32 | 2.25 / 2.29 | 2.33 / 2.49 | 0.00 B / 0.0000 |
| Field_GetSamplerState_MaxAnisotropy | 2.46 | 2.26 | 2.19 | not bound | 2.49 / 2.47 / 2.61 | 2.31 / 2.31 / 2.38 | 2.48 / 2.28 | 2.32 / 2.48 | 0.00 B / 0.0000 |
| Field_GetSamplerState_MaxMipLevel | 2.47 | 2.25 | 2.06 | not bound | 2.50 / 2.48 / 2.73 | 2.44 / 2.28 / 3.12 | 2.42 / 2.28 | 2.28 / 2.28 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap0 | 2.95 | 2.29 | 2.26 | limit | 3.08 / 2.95 / 3.31 | 2.51 / 2.37 / 2.78 | 2.88 / 2.33 | 2.34 / 2.40 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap1 | 3.04 | 2.34 | 2.19 | limit | 3.07 / 3.07 / 3.14 | 2.40 / 2.35 / 2.60 | 2.92 / 2.34 | 2.34 / 2.39 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap2 | 3.02 | 2.31 | 2.14 | limit | 3.05 / 3.03 / 3.15 | 2.34 / 2.33 / 2.42 | 2.92 / 2.37 | 2.35 / 2.39 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap3 | 2.95 | 2.29 | 2.25 | limit | 3.00 / 3.00 / 3.03 | 2.32 / 2.32 / 2.36 | 3.00 / 2.35 | 2.34 / 2.41 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap4 | 2.95 | 2.31 | 2.26 | limit | 3.12 / 3.06 / 3.52 | 2.44 / 2.38 / 2.72 | 2.94 / 2.35 | 2.36 / 2.43 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap5 | 2.93 | 2.29 | 2.25 | limit | 3.01 / 2.97 / 3.16 | 2.43 / 2.35 / 2.81 | 2.94 / 2.29 | 2.30 / 2.31 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap6 | 2.99 | 2.32 | 2.18 | limit | 3.28 / 3.03 / 4.25 | 2.46 / 2.34 / 2.74 | 2.95 / 2.30 | 2.32 / 2.36 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap7 | 2.98 | 2.31 | 2.18 | limit | 3.28 / 3.06 / 3.88 | 2.42 / 2.33 / 2.57 | 3.03 / 2.29 | 2.32 / 2.42 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap8 | 2.90 | 2.30 | 2.19 | limit | 2.95 / 2.92 / 3.02 | 2.38 / 2.34 / 2.53 | 2.92 / 2.39 | 2.39 / 2.44 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap9 | 3.00 | 2.30 | 2.26 | limit | 3.40 / 3.00 / 5.06 | 2.55 / 2.33 / 3.36 | 2.91 / 2.30 | 2.33 / 2.40 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap10 | 3.00 | 2.31 | 2.16 | limit | 3.36 / 2.98 / 4.90 | 2.51 / 2.39 / 3.10 | 2.92 / 2.31 | 2.32 / 2.36 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap11 | 3.05 | 2.33 | 2.23 | limit | 3.42 / 3.06 / 4.21 | 2.57 / 2.34 / 3.10 | 2.93 / 2.30 | 2.32 / 2.41 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap12 | 2.92 | 2.31 | 2.23 | limit | 3.53 / 3.03 / 5.60 | 2.73 / 2.49 / 3.92 | 3.00 / 2.34 | 2.36 / 2.48 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap13 | 2.94 | 2.29 | 2.27 | limit | 3.06 / 2.97 / 3.45 | 2.55 / 2.32 / 3.46 | 2.98 / 2.32 | 2.35 / 2.42 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap14 | 3.01 | 2.31 | 2.28 | limit | 3.58 / 3.01 / 4.66 | 2.55 / 2.34 / 2.97 | 2.96 / 2.31 | 2.34 / 2.49 | 0.00 B / 0.0000 |
| Field_SetRenderState_Wrap15 | 3.02 | 2.32 | 2.27 | limit | 3.40 / 3.04 / 4.10 | 2.78 / 2.38 / 3.74 | 3.02 / 2.33 | 2.33 / 2.40 | 0.00 B / 0.0000 |
| Field_GetRenderState_Wrap1 | 2.14 | 2.18 | 1.86 | not bound | 2.14 / 2.14 / 2.15 | 2.27 / 2.28 / 2.32 | 2.09 / 2.27 | 2.28 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_Wrap2 | 2.12 | 2.13 | 2.09 | not bound | 2.12 / 2.12 / 2.21 | 2.31 / 2.27 / 2.60 | 2.14 / 2.27 | 2.27 / 2.29 | 0.00 B / 0.0000 |
| Field_GetRenderState_Wrap3 | 2.15 | 2.26 | 1.88 | not bound | 2.37 / 2.17 / 3.25 | 2.45 / 2.29 / 3.15 | 2.14 / 2.28 | 2.28 / 2.28 | 0.00 B / 0.0000 |
| Field_GetRenderState_Wrap5 | 2.15 | 2.17 | 1.75 | not bound | 2.36 / 2.15 / 3.21 | 2.44 / 2.27 / 3.25 | 2.15 / 2.27 | 2.28 / 2.30 | 0.00 B / 0.0000 |
| Field_GetRenderState_Wrap7 | 2.08 | 2.11 | 1.86 | not bound | 2.35 / 2.14 / 3.26 | 2.43 / 2.28 / 3.18 | 2.11 / 2.27 | 2.27 / 2.30 | 0.00 B / 0.0000 |
| SetStreamSource | - | - | - | open (not timed) | | | | | |
| sampler min filter | 9.04 | 7.99 | 1.86 | open | 10.51 / 10.25 / 13.19 | 8.93 / 8.09 / 11.30 | 8.95 / 8.01 | 8.02 / 8.14 | 0.00 B / 0.0000 |
| sampler mag filter | 9.38 | 8.02 | 1.86 | open | 10.69 / 9.39 / 15.30 | 9.67 / 8.26 / 14.80 | 9.21 / 8.01 | 8.03 / 8.18 | 0.00 B / 0.0000 |
| SetVertexDeclaration | - | - | - | open (not timed) | | | | | |
