// The D3D runtime's functions host_d3d_limit_bench checks with the functions they call stood in for, one a line:
// CALL_ROW(<name>, <Crackdown address>, (<the case, d3d_call_cases.inc>), <WHOLE or STOPS>). STOPS: a function the title's
// code calls that itself calls others (the destroy, the kick, the release list's next block, BeginVertices) is a
// stand-in that notes its registers, and the native must make the same calls; one that calls nothing (memcpy) is the
// title's. WHOLE: everything the function calls is the title's. Another title runs the rows d3d_title_rows.json's
// "calls" gives it.
CALL_ROW("D3DResource AddRef", 826ACC90, (RefCounts<false>), WHOLE)
CALL_ROW("D3DResource Release", 826ACD08, (RefCounts<true>), STOPS)
CALL_ROW("D3DVertexBuffer Unlock", 826ACE90, (Unlock), WHOLE)
CALL_ROW("FlushCpuCacheRange", 826C4C70, (FlushRange), WHOLE)
CALL_ROW("SetPixelShader", 826B3458, (SetShader<false>), STOPS)
CALL_ROW("SetVertexShader", 826B3848, (SetShader<true>), STOPS)
CALL_ROW("FlushFetchConstants (PM4)", 826C5D40, (Group<false>), STOPS)
CALL_ROW("FlushFetchConstants (records)", 826C5D40, (GroupRecords<false>), STOPS)
CALL_ROW("FlushWaitGroup (PM4)", 826C5BC0, (Group<true>), STOPS)
CALL_ROW("FlushWaitGroup (records)", 826C5BC0, (GroupRecords<true>), STOPS)
CALL_ROW("DrawVerticesUP", 826B9688, (DrawUp), STOPS)
