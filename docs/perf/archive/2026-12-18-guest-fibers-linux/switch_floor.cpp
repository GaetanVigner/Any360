#include <ucontext.h>
#include <chrono>
#include <cstdio>
#include <cstdint>
static ucontext_t a, b;
static long n = 0;
static void Other() { for (;;) { swapcontext(&b, &a); } }
extern "C" void raw_switch(void** from, void* to);
asm(R"(
.text
.globl raw_switch
raw_switch:
  pushq %rbp
  pushq %rbx
  pushq %r12
  pushq %r13
  pushq %r14
  pushq %r15
  subq $8, %rsp
  stmxcsr (%rsp)
  fnstcw 4(%rsp)
  movq %rsp, (%rdi)
  movq %rsi, %rsp
  ldmxcsr (%rsp)
  fldcw 4(%rsp)
  addq $8, %rsp
  popq %r15
  popq %r14
  popq %r13
  popq %r12
  popq %rbx
  popq %rbp
  ret
)");
static void* sp_main; static void* sp_other;
static void OtherRaw() { for (;;) raw_switch(&sp_other, sp_main); }
alignas(16) static char stack1[65536], stack2[65536];
int main() {
  getcontext(&b); b.uc_stack.ss_sp = stack1; b.uc_stack.ss_size = sizeof stack1; b.uc_link = nullptr;
  makecontext(&b, Other, 0);
  const int N = 400000;
  double best = 1e9;
  for (int r = 0; r < 5; ++r) {
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) swapcontext(&a, &b);
    double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / (2.0 * N);
    if (ns < best) best = ns;
  }
  std::printf("glibc swapcontext: %.1f ns a switch (best of 5, %d round trips)\n", best, N);
  // raw: build the other stack's initial frame: 6 saved regs + csr word + return address
  uint64_t* s = (uint64_t*)(stack2 + sizeof stack2);
  *--s = 0;                       // alignment
  *--s = (uint64_t)&OtherRaw;     // ret
  for (int i = 0; i < 6; ++i) *--s = 0;
  --s; unsigned csr; __asm__("stmxcsr %0" : "=m"(csr)); unsigned short cw; __asm__("fnstcw %0" : "=m"(cw));
  ((uint32_t*)s)[0] = csr; ((uint16_t*)s)[2] = cw;
  sp_other = s;
  best = 1e9;
  for (int r = 0; r < 5; ++r) {
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) raw_switch(&sp_main, sp_other);
    double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / (2.0 * N);
    if (ns < best) best = ns;
  }
  std::printf("register-only switch (callee-saved + mxcsr/x87 cw): %.1f ns a switch (best of 5)\n", best);
}
