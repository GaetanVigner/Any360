.LBB_16:                              
	mov	eax, dword ptr [r12 + 4*rdi]
	add	eax, esi
	mov	eax, dword ptr [r13 + rax]
	bswap	eax
	add	eax, -1073741824
	mov	eax, dword ptr [r13 + rax]
	bswap	eax
	lea	rcx, [rdi + rbp]
	mov	qword ptr [rsp + 72], rcx
	mov	rcx, qword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+24]
	mov	edx, eax
	sub	edx, ecx
	mov	r8d, dword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+40]
	add	r8d, dword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+32]
	cmp	edx, r8d
	jae	.LBB_18
	mov	rdx, qword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+8]
	add	rdx, r14
	add	rdx, qword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+16]
	mov	r8d, eax
	sub	r8, rcx
	mov	r8, qword ptr [rdx + 2*r8]
	test	r8, r8
	je	.LBB_18
	mov	rcx, r15
	mov	rdx, r14
	call	r8
	inc	rdi
	cmp	rbx, rdi
	jne	.LBB_16
