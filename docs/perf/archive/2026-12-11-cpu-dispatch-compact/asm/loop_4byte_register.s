.LBB_16:                              
	mov	eax, dword ptr [r13 + 4*rdi]
	lea	rcx, [rdi + rsi]
	mov	qword ptr [rsp + 72], rcx
	sub	eax, dword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+24]
	mov	ecx, dword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+40]
	add	ecx, dword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+32]
	cmp	eax, ecx
	jae	.LBB_18
	mov	rcx, qword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+8]
	add	rcx, r14
	add	rcx, qword ptr [rip + "?g_layout@?A0x448E7A96@@3ULayout@?A0x448E7A96@@A"+16]
	mov	eax, eax
	movsxd	rcx, dword ptr [rax + rcx]

	lea	rax, [rip + "?Anchor@?A0x448E7A96@@YAXAEAUCtx@?A0x448E7A96@@PEAE@Z"]

	test	rcx, rcx
	je	.LBB_18
	add	rax, rcx
	mov	rcx, r15
	mov	rdx, r14
	call	rax
	inc	rdi
	cmp	r12, rdi
	jne	.LBB_16
