# GPU interrupts on the processor the INTERRUPT packet names (2026-12-18)

## The bug

The command processor knew the processors an INTERRUPT packet names (`CommandProcessor::Interrupt(1, cpu)`), but
`GraphicsKernel::RaiseInterrupt` took only the source, and the host's interrupt thread ran every callback current on
processor 2. The XDK's D3D interrupt callback (Forza Motorsport 2's `sub_82371FD8`) acknowledges a command-processor
interrupt by clearing bit `1 << PCR.prcb.current_cpu` of a pending mask the GPU then waits on (WAIT_REG_MEM, equal to
0). A packet aimed at another processor left its bit set: the GPU waited for ever, D3D's wait for ring space spun on
the CPU, and the title stopped presenting (Forza Motorsport 2 at ~31 s, the legal screen).

## The fix

`RaiseInterrupt(g, source, cpu)`, as the reference's `DispatchInterruptCallback(source, cpu)`: the host dispatch gets
the processor and its interrupt thread is made current on it (`XThread::SetActiveCpu`); the layer's own context writes
it into its PCR (prcb current_cpu, +0x10C) and KTHREAD (+0xBF). Vertical blanks stay on processor 2; a processor past
5 falls back to 2.

## Test

`sys_object_tests` (GraphicsAudioTests, ctest-fix.txt): the callback reads processor 2 for a vertical blank and the
default, the packet's processor for each of 4, 0 and 5 on the layer's context, and the host dispatch receives it. With
the processor dropped (the old behaviour) 8 checks fail.

No benchmark: one more byte store per interrupt (a few per frame).
