// The D3D runtime's functions host_d3d_limit_bench checks with the functions they call stood in for, one a line:
// CALL_ROW(<name>, <Crackdown address>, (<the case, d3d_call_cases.inc>), <WHOLE or STOPS>). STOPS: a function the title's
// code calls that itself calls others (the destroy, the kick, the release list's next block, BeginVertices) is a
// stand-in that notes its registers, and the native must make the same calls; one that calls nothing (memcpy) is the
// title's. WHOLE: everything the function calls is the title's. Another title runs the rows d3d_title_rows.json's
// "calls" gives it. An address of 0000000<n> stands for a function Crackdown's runtime has no known copy of: a row for the
// other titles only.
// ROLE_ROW(<name>, <Crackdown address>, (<the case, d3d_role_cases.inc>)): every function the title's code calls is a
// stand-in known by its part (tools/d3d_reference_models.py ROLES), which answers what the call's inputs planned.
CALL_ROW("D3DResource AddRef", 826ACC90, (RefCounts<false>), WHOLE)
CALL_ROW("D3DResource Release", 826ACD08, (RefCounts<true>), STOPS)
CALL_ROW("D3DVertexBuffer Unlock", 826ACE90, (Unlock), WHOLE)
CALL_ROW("D3DResource Unlock", 826ACB80, (ResourceUnlock), WHOLE)
CALL_ROW("FlushCpuCacheRange", 826C4C70, (FlushRange), WHOLE)
CALL_ROW("SetPixelShader", 826B3458, (SetShader<false>), STOPS)
CALL_ROW("SetVertexShader", 826B3848, (SetShader<true>), STOPS)
CALL_ROW("FlushFetchConstants (PM4)", 826C5D40, (Group<false>), STOPS)
CALL_ROW("FlushFetchConstants (records)", 826C5D40, (GroupRecords<false>), STOPS)
CALL_ROW("FlushWaitGroup (PM4)", 826C5BC0, (Group<true>), STOPS)
CALL_ROW("FlushWaitGroup (records)", 826C5BC0, (GroupRecords<true>), STOPS)
CALL_ROW("DrawVerticesUP", 826B9688, (DrawUp), STOPS)
CALL_ROW("RingAlloc", 00000001, (RingAlloc), STOPS)
CALL_ROW("GpuBeginShaderConstantF4", 00000002, (ShaderConstantF4), STOPS)
ROLE_ROW("WindowScissorPackets", 826AF370, (ScissorPackets))
ROLE_ROW("D3DResource LockCpu", 826AC8F0, (LockCpu))
ROLE_ROW("D3DVertexBuffer Lock", 826ACE40, (VertexLock))
ROLE_ROW("RingMakeSpace", 826BB408, (Kick))
ROLE_ROW("BlockUntilIdle", 00000003, (UntilIdle))
ROLE_ROW("AddCallsToPrimaryBuffer", 826BAD58, (RingSubmit))
