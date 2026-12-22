# The native's overwrite loop (mode 2, XAudioMixBlock / XAudioMixBlockAvx2's 128-bit loop): one iteration, 4 samples.
vmovdqu 0x10(%rdx,%rax), %xmm3
vpshufb %xmm1, %xmm3, %xmm3
vmulps %xmm0, %xmm3, %xmm3
vpshufb %xmm1, %xmm3, %xmm3
vmovdqu %xmm3, 0x10(%rcx,%rax)
vaddps %xmm2, %xmm0, %xmm0
addq $0x10, %rax
cmpq $0x3f0, %rax
jb .-0x30
