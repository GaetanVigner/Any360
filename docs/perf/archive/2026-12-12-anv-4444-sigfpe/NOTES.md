# 2026-12-12: gfx_render_tests SIGFPE on the N100 (Mesa ANV): k_4_4_4_4 textures in a format ANV lacks

`gfx_render_tests` built for Linux died with SIGFPE (exit 136) on the N100 (Intel ADL-N, Mesa 25.2.8 ANV) right
after the capture/replay check, at the first draws of the ALU / texture-format section. Present on main; the FSR
commit that first ran there only added FSR checks.

## Cause

Not an integer division in Any360. Under gdb in a throwaway container (`gdb-before.txt`), the signal is a `div` by 0
inside `libvulkan_intel.so`, called from `TextureCache::ViewMiss`:

    #0-#5 libvulkan_intel.so   (div %r15d, r15 = 0)
    #6 any360::gfx::vk::TextureCache::ViewMiss(...)
    #7 any360::gfx::vk::TextureCache::View(...)
    #8 any360::gfx::vk::VulkanRenderer::Draw(...)

`GuestTextureFormat` mapped Xenos k_4_4_4_4 to `VK_FORMAT_A4B4G4R4_UNORM_PACK16` (VK_EXT_4444_formats, optional in
Vulkan 1.3). ANV reports `formatA4B4G4R4 = false` and lists no features for it (`vulkaninfo --show-formats`, saved
as `vulkaninfo-n100-formats.txt`): it is the only host format of the texture table ANV lacks. The cache never asked;
ANV's view creation for a format it has no layout for divides by its zero block size. NVIDIA and Radeon support
A4B4G4R4, so the suite there (validation layer included: the format is core, only its support is optional) never saw
it.

## Fix

- k_4_4_4_4 is held as `VK_FORMAT_B4G4R4A4_UNORM_PACK16`, which every Vulkan device samples (mandatory format), read
  through the swizzle (alpha, red, green, blue): the same 16 bits, no conversion, one path for every device. The
  existing `texture formats:k_4_4_4_4` ALU checks (each component a different value) compare the result.
  Rejected: A4R4G4B4 (ANV has it, but it is as optional as A4B4G4R4); choosing per device (two paths to keep).
- `TextureCache::Sampleable`: before a texture's image is made, its host format (and its signed view format) must
  have SAMPLED_IMAGE and TRANSFER_DST in optimal tiling, asked once a format; otherwise the draw fails with
  "host format N not sampleable on this device" instead of the driver being handed a format it does not have.
- Test (`TestUnsampleableFormats`, gfx_render_tests): a device whose format query denies R8G8_UNORM and A4B4G4R4
  (the Vulkan function table hooked): a k_8_8 texture is refused with that error and no image in R8G8 is created; a
  k_4_4_4_4 texture is viewed with no image in A4B4G4R4. Before the fix the second half fails on every GPU.

## After, on the N100

`n100-after.txt` (build of this change, RelWithDebInfo, clang-20, throwaway container `any360-fpe-gdb`, no host
reboot): the plain run goes to its end, `0 failing checks`, exit 0 (221 draws, 17 uploads, 152 resolves, the ALU and
texture-format checks included). The run under gdb also goes to its end, but its stats differ by one draw and one
upload (220, 18) and the counter CHECK fails: the same CHECK failed under gdb before the fix (`gdb-before.txt`, first
line), so a timing-dependent count of that scenario under a debugger, not this change; left for a separate look.
