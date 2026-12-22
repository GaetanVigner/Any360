# The native's add loop (MixRampLoopAvx2 as clang compiles it in xdk_xaudio_mix_bench.exe): one iteration, 16
# samples, 64 bytes of the source and of the destination read, 64 bytes of the destination written.
vmovdqu (%rcx,%rax), %ymm4
vmovdqu 0x20(%rcx,%rax), %ymm5
vpshufb %ymm3, %ymm4, %ymm4
vpshufb %ymm3, %ymm5, %ymm5
vmovdqu (%rdx,%rax), %ymm6
vmovdqu 0x20(%rdx,%rax), %ymm7
vpshufb %ymm3, %ymm6, %ymm6
vpshufb %ymm3, %ymm7, %ymm7
vfmadd213ps %ymm4, %ymm0, %ymm6
vfmadd213ps %ymm5, %ymm2, %ymm7
vaddps %ymm1, %ymm0, %ymm0
vaddps %ymm1, %ymm2, %ymm2
vpshufb %ymm3, %ymm6, %ymm4
vmovdqu %ymm4, (%rcx,%rax)
vpshufb %ymm3, %ymm7, %ymm4
vmovdqu %ymm4, 0x20(%rcx,%rax)
addq $0x40, %rax
cmpl $0x400, %eax
jne .-0x50
