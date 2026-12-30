# Limits: the draws and SetPredication

`host_d3d_own_draw_tests --bench`, two rounds ([times/draws-1.txt](times/draws-1.txt), [times/draws-2.txt](times/draws-2.txt)).
The bound is the words a call must read and store, found with the title's own code and timed as machine code; each row
is the round that leaves the most. FlushShaders has no row: its bound leaves more than 100x (NOTES.md).

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| D3DDevice_DrawIndexedVertices (burnoutparadise 825BC040) | clean | 42.2 | 2.20 | the words it must read and store; the title is 32.0x that |
| D3DDevice_DrawIndexedVertices (burnoutparadise 825BC040) | dirty | 68.8 | 4.35 | the words it must read and store; the title is 32.0x that |
| D3DDevice_DrawIndexedVertices (burnoutparadise 8868C490) | clean | 20.3 | 1.86 | the words it must read and store; the title is 37.9x that |
| D3DDevice_DrawIndexedVertices (burnoutparadise 8868C490) | dirty | 73.4 | 4.44 | the words it must read and store; the title is 29.5x that |
| D3DDevice_DrawIndexedVertices (codbo 824A40C8) | clean | 37.5 | 2.25 | the words it must read and store; the title is 27.1x that |
| D3DDevice_DrawIndexedVertices (codbo 824A40C8) | dirty | 85.9 | 4.64 | the words it must read and store; the title is 28.6x that |
| D3DDevice_DrawIndexedVertices (crackdown 826B9FF8) | clean | 37.5 | 2.10 | the words it must read and store; the title is 35.0x that |
| D3DDevice_DrawIndexedVertices (crackdown 826B9FF8) | dirty | 45.3 | 4.39 | the words it must read and store; the title is 19.2x that |
| D3DDevice_DrawIndexedVertices (fable2 8221E0F0) | clean | 20.3 | 1.81 | the words it must read and store; the title is 24.2x that |
| D3DDevice_DrawIndexedVertices (fable2 8221E0F0) | dirty | 84.4 | 4.69 | the words it must read and store; the title is 28.0x that |
| D3DDevice_DrawIndexedVertices (farcry3 8366AC90) | clean | 20.3 | 2.20 | the words it must read and store; the title is 29.2x that |
| D3DDevice_DrawIndexedVertices (farcry3 8366AC90) | dirty | 48.4 | 4.30 | the words it must read and store; the title is 20.0x that |
| D3DDevice_DrawIndexedVertices (forza2 827317A0) | clean | 42.2 | 2.20 | the words it must read and store; the title is 32.0x that |
| D3DDevice_DrawIndexedVertices (forza2 827317A0) | dirty | 82.8 | 4.54 | the words it must read and store; the title is 29.2x that |
| D3DDevice_DrawIndexedVertices (gta4 829CCEF8) | clean | 20.3 | 1.81 | the words it must read and store; the title is 40.6x that |
| D3DDevice_DrawIndexedVertices (gta4 829CCEF8) | dirty | 48.4 | 4.54 | the words it must read and store; the title is 28.9x that |
| D3DDevice_DrawIndexedVertices (simpsons 8244D360) | clean | 40.6 | 2.15 | the words it must read and store; the title is 33.5x that |
| D3DDevice_DrawIndexedVertices (simpsons 8244D360) | dirty | 81.2 | 4.39 | the words it must read and store; the title is 30.6x that |
| D3DDevice_DrawIndexedVertices (splitsecond 888E4E08) | clean | 43.8 | 1.81 | the words it must read and store; the title is 40.6x that |
| D3DDevice_DrawIndexedVertices (splitsecond 888E4E08) | dirty | 85.9 | 4.64 | the words it must read and store; the title is 28.6x that |
| D3DDevice_DrawIndexedVertices (svr2009 825A4340) | clean | 42.2 | 2.29 | the words it must read and store; the title is 30.0x that |
| D3DDevice_DrawIndexedVertices (svr2009 825A4340) | dirty | 87.5 | 4.54 | the words it must read and store; the title is 29.6x that |
| D3DDevice_DrawVertices (burnoutparadise 825BBC58) | clean | 37.5 | 2.00 | the words it must read and store; the title is 30.4x that |
| D3DDevice_DrawVertices (burnoutparadise 825BBC58) | dirty | 78.1 | 4.69 | the words it must read and store; the title is 25.7x that |
| D3DDevice_DrawVertices (burnoutparadise 8868C0A8) | clean | 37.5 | 1.95 | the words it must read and store; the title is 32.0x that |
| D3DDevice_DrawVertices (burnoutparadise 8868C0A8) | dirty | 42.2 | 4.30 | the words it must read and store; the title is 17.8x that |
| D3DDevice_DrawVertices (codbo 824A3CD8) | clean | 34.4 | 2.10 | the words it must read and store; the title is 26.0x that |
| D3DDevice_DrawVertices (codbo 824A3CD8) | dirty | 45.3 | 4.30 | the words it must read and store; the title is 19.3x that |
| D3DDevice_DrawVertices (crackdown 826B9C08) | clean | 15.6 | 1.61 | the words it must read and store; the title is 24.2x that |
| D3DDevice_DrawVertices (crackdown 826B9C08) | dirty | 65.6 | 4.44 | the words it must read and store; the title is 17.6x that |
| D3DDevice_DrawVertices (fable2 8221C518) | clean | 18.8 | 1.61 | the words it must read and store; the title is 33.9x that |
| D3DDevice_DrawVertices (fable2 8221C518) | dirty | 73.4 | 4.30 | the words it must read and store; the title is 27.6x that |
| D3DDevice_DrawVertices (farcry3 8366A878) | clean | 18.8 | 1.61 | the words it must read and store; the title is 28.1x that |
| D3DDevice_DrawVertices (farcry3 8366A878) | dirty | 45.3 | 4.30 | the words it must read and store; the title is 20.0x that |
| D3DDevice_DrawVertices (forza2 827313B0) | clean | 34.4 | 1.61 | the words it must read and store; the title is 25.2x that |
| D3DDevice_DrawVertices (forza2 827313B0) | dirty | 73.4 | 4.59 | the words it must read and store; the title is 26.9x that |
| D3DDevice_DrawVertices (gta4 829CCB10) | clean | 18.8 | 1.61 | the words it must read and store; the title is 24.2x that |
| D3DDevice_DrawVertices (gta4 829CCB10) | dirty | 81.2 | 4.25 | the words it must read and store; the title is 29.4x that |
| D3DDevice_DrawVertices (mirrorsedge 82805338) | clean | 35.9 | 2.00 | the words it must read and store; the title is 28.1x that |
| D3DDevice_DrawVertices (mirrorsedge 82805338) | dirty | 42.2 | 4.30 | the words it must read and store; the title is 18.2x that |
| D3DDevice_DrawVertices (simpsons 8244CF78) | clean | 35.9 | 1.61 | the words it must read and store; the title is 37.8x that |
| D3DDevice_DrawVertices (simpsons 8244CF78) | dirty | 79.7 | 4.64 | the words it must read and store; the title is 26.6x that |
| D3DDevice_DrawVertices (splitsecond 888E4A18) | clean | 18.8 | 1.61 | the words it must read and store; the title is 27.2x that |
| D3DDevice_DrawVertices (splitsecond 888E4A18) | dirty | 81.2 | 4.59 | the words it must read and store; the title is 26.2x that |
| D3DDevice_SetPredication (burnoutparadise 825C3860) | clean | 18.8 | 3.76 | the words it must read and store; the title is 6.2x that |
| D3DDevice_SetPredication (burnoutparadise 88691BD0) | clean | 9.4 | 2.25 | the words it must read and store; the title is 5.6x that |
| D3DDevice_SetPredication (codbo 824BDB70) | clean | 9.4 | 2.29 | the words it must read and store; the title is 10.2x that |
| D3DDevice_SetPredication (crackdown 826BD300) | clean | 17.2 | 2.25 | the words it must read and store; the title is 11.1x that |
| D3DDevice_SetPredication (fable2 822655B0) | clean | 21.9 | 2.69 | the words it must read and store; the title is 9.3x that |
| D3DDevice_SetPredication (farcry3 836697E0) | clean | 18.8 | 2.64 | the words it must read and store; the title is 8.9x that |
| D3DDevice_SetPredication (forza2 827321E0) | clean | 9.4 | 2.25 | the words it must read and store; the title is 6.3x that |
| D3DDevice_SetPredication (gta4 829CD350) | clean | 9.4 | 2.25 | the words it must read and store; the title is 5.6x that |
| D3DDevice_SetPredication (mirrorsedge 8280C280) | clean | 9.4 | 2.25 | the words it must read and store; the title is 5.6x that |
| D3DDevice_SetPredication (simpsons 82467450) | clean | 18.8 | 2.29 | the words it must read and store; the title is 10.2x that |
| D3DDevice_SetPredication (sonic06 82558E00) | clean | 20.3 | 2.54 | the words it must read and store; the title is 9.8x that |
| D3DDevice_SetPredication (splitsecond 888D7510) | clean | 18.8 | 2.59 | the words it must read and store; the title is 9.1x that |
| D3DDevice_SetPredication (splitsecond 980591F8) | clean | 18.8 | 2.59 | the words it must read and store; the title is 9.1x that |
| D3DDevice_SetPredication (svr2009 8225E518) | clean | 21.9 | 1.86 | the words it must read and store; the title is 15.2x that |
