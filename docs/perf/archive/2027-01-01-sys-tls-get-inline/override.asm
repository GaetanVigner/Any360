0000000000003580 <__imp__KeTlsGetValue>:
    3580:      	pushq	%rbp
    3581:      	pushq	%rsi
    3582:      	pushq	%rdi
    3583:      	subq	$0x40, %rsp
    3587:      	leaq	0x40(%rsp), %rbp
    358c:      	movq	$-0x2, -0x8(%rbp)
    3594:      	movq	%rdx, %rdi
    3597:      	movq	%rcx, %rsi
    359a:      	movl	(%rip), %eax            # 0x35a0 <__imp__KeTlsGetValue+0x20>
		000000000000359c:  IMAGE_REL_AMD64_REL32	?direct_calls@rexglue@host@any360@@3U?$atomic@I@std@@A
    35a0:      	testb	$0x8, %al
    35a2:      	je	0x3628 <__imp__KeTlsGetValue+0xa8>
    35a8:      	movl	(%rip), %edx            # 0x35ae <__imp__KeTlsGetValue+0x2e>
		00000000000035aa:  IMAGE_REL_AMD64_REL32	?published_tls_bytes@sys@any360@@3U?$atomic@I@std@@A
    35ae:      	cmpl	$-0x1, %edx
    35b1:      	je	0x3628 <__imp__KeTlsGetValue+0xa8>
    35b3:      	movl	(%rsi), %ecx
    35b5:      	shll	$0x2, %ecx
    35b8:      	xorl	%eax, %eax
    35ba:      	cmpl	%edx, %ecx
    35bc:      	ja	0x361d <__imp__KeTlsGetValue+0x9d>
    35be:      	movl	$0x100, %edx            # imm = 0x100
    35c3:      	addl	0x68(%rsi), %edx
    35c6:      	leaq	(%rdi,%rdx), %r8
    35ca:      	cmpl	$0xe0000000, %edx       # imm = 0xE0000000
    35d0:      	movl	(%rip), %edx            # 0x35d6 <__imp__KeTlsGetValue+0x56>
		00000000000035d2:  IMAGE_REL_AMD64_REL32	?g_physical_host_offset@sys@any360@@3IA
    35d6:      	movl	$0x0, %r9d
    35dc:      	cmovael	%edx, %r9d
    35e0:      	movl	(%r9,%r8), %r8d
    35e4:      	bswapl	%r8d
    35e7:      	addl	$0x68, %r8d
    35eb:      	leaq	(%r8,%rdi), %r9
    35ef:      	cmpl	$0xe0000000, %r8d       # imm = 0xE0000000
    35f6:      	movl	$0x0, %r8d
    35fc:      	cmovael	%edx, %r8d
    3600:      	movl	(%r8,%r9), %r8d
    3604:      	bswapl	%r8d
    3607:      	addl	%ecx, %r8d
    360a:      	leaq	(%r8,%rdi), %rcx
    360e:      	cmpl	$0xe0000000, %r8d       # imm = 0xE0000000
    3615:      	cmovael	%edx, %eax
    3618:      	movl	(%rax,%rcx), %eax
    361b:      	bswapl	%eax
    361d:      	movq	%rax, (%rsi)
    3620:      	addq	$0x40, %rsp
    3624:      	popq	%rdi
    3625:      	popq	%rsi
    3626:      	popq	%rbp
    3627:      	retq
