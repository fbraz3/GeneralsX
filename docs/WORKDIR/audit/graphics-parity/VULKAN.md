# Native Vulkan 1.1+ Backend Parity Audit (`Core/Drivers/Graphics/Vulkan/`)

> [!NOTE]
> **Target Platform & Priority**: Linux primary native backend (`id = "vulkan"`, `alias = "vk"`, `defaultPriority = 100`, `VulkanGraphicsDriver.cpp:101-112`), outranking `DXVK` (`80`) and `OpenGL` (`40`); opt-in on Windows and macOS (via MoltenVK). Uses dynamic `VK_NO_PROTOTYPES` loading via `SDL_Vulkan_LoadLibrary` + `SDL_Vulkan_GetVkGetInstanceProcAddr` and precompiled GLSL 450 -> SPIR-V 1.1 shaders.

---

## 1. Executive Summary — P0 Safety Bugs & Highest-Impact Parity Gaps

| Severity | Finding | Exact Citation |
|---|---|---|
| **P0 — CPU Use-After-Free** | `createDirect3D8Impl()` dereferences `rawBackend->lastError()` **after** `createD3D8Frontend()` deletes `backend` on init failure. | `VulkanGraphicsDriver.cpp:73-81`, `D3D8Frontend.cpp:3284-3288` |
| **P0 — GPU Buffer UAF** | `destroyBuffer()` pushes buffers to `frames[frameIndex].retiredBuffers`; when called between `present()` and next `beginPass()`, buffers free after waiting on frame `N-2` while `N-1` is still in flight. `updateBuffer(Default)` overwrites in-flight mapped memory. | `VulkanBackend.cpp:2752-2766, 2824-2825, 2864-2871, 3280` |
| **P0 — Mid-Frame Offscreen Depth UAF** | `offscreenDepthImage/View/Memory` + framebuffers are destroyed immediately mid-frame with zero sync when two offscreen RTs of different sizes render in one frame. | `VulkanBackend.cpp:861-890, 2982-2992` |
| **P0 — Texture UAF & Dangling Descriptors** | `destroyTexture()` calls `vkDeviceWaitIdle()` (does not flush recording `slot.cmdBuffer`) and never purges `slot.descriptorCache`. | `VulkanBackend.cpp:2577-2625` |
| **P0 — Permanent Fence Deadlocks** | `resetDevice()` resets `frameStarted` without restoring `slot.inFlightFence`; failures after `vkResetFences` (`vkBeginCommandBuffer`/`vkQueueSubmit`) leave fences unsignaled -> infinite `vkWaitForFences`. | `VulkanBackend.cpp:2429-2451, 2865, 2904-2918, 3257-3261` |
| **P0 — Minimized `0x0` Swapchain Crash** | Clamping minimized `{0, 0}` extent to `{1, 1}` violates `VUID-VkSwapchainCreateInfoKHR-imageExtent-01274` when `maxImageExtent == {0, 0}`. | `VulkanBackend.cpp:948-971, 1006, 2859-2902` |
| **P0 — 4096 Allocation Cap & Ring Drops** | One `vkAllocateMemory` per resource + unbounded `Discard` cloning hits 4096 `maxMemoryAllocationCount`; fixed 6 MiB `uniformRing` exhausts at ~2,730 FFP draws/frame and silently drops draws. | `VulkanBackend.cpp:57, 635, 1488-1500, 2512, 2654, 2786-2822` |
| **P0 — Depth Write Corruption** | `ds.depthTestEnable` is hardcoded to `VK_TRUE` even when `D3DRS_ZENABLE == FALSE`, corrupting depth on UI/HUD/skybox draws. | `VulkanBackend.cpp:1370-1374` |
| **P1 — Frozen 2D UV Animations** | `ffp.vert` sets `coords.zw = vec2(0.0, 1.0)` instead of D3D8's `(u, v, 1.0, 0.0)`, zeroing out row-2 (`_31/_32`) translations. | `Shaders/ffp.vert:91-97`, `mapper.cpp:179-184, 259-262` |
| **P1 — Feature & WSI Parity** | Missing `W3DPostProcess`, screenshots/smudges, MSAA 4x, VSync (`IMMEDIATE` forced), Linux software-ICD filter, macOS `SDL_WINDOW_HIGH_PIXEL_DENSITY`, specular, TexGen, projected UVs, `ZBIAS`, wireframe, border, gamma. | Detailed below |

---

## 2. Capabilities, Probe, GPU Selection & Portability (`VulkanBackend.cpp`, `VulkanFunctions.cpp`)

1. **CPU Use-After-Free on Failure (`VulkanGraphicsDriver.cpp:73-81`)**:
   - `VulkanBackend *rawBackend = backend.get();` is read at lines `:78-79` after `Common::createD3D8Frontend(std::move(backend))` fails. On failure, `D3D8Frontend.cpp:3284-3288` releases `D3D8Direct3D` and destroys the `std::unique_ptr<IGfxBackend>`, making `rawBackend->lastError()` an immediate heap UAF.
2. **Double `VkInstance` Creation on Startup (`VulkanBackend.cpp:1949, 1955, 2412-2416`)**:
   - `D3D8Direct3D::initialize()` creates an instance via `initializeAdapter()`. `createDevice()` immediately calls `destroyDevice()` (`:1949`), destroying `m_impl->instance` (`:2412-2416`), then runs `initializeAdapter()` a second time (`:1955`).
3. **Incomplete `probeVulkanSupport()` & Unchecked Vulkan 1.1 (`VulkanFunctions.cpp:90-91, 230-247`)**:
   - `vkEnumerateInstanceVersion` is loaded (`:90-91`) but **never called** in `probeVulkanSupport()` or `initializeAdapter()`.
   - `probeVulkanSupport()` only checks `SDL_Vulkan_LoadLibrary` + `vkCreateInstance` symbol availability; it never verifies API version `>= 1.1`, ICD presence, or physical devices. No `shutdown` hook balances `SDL_Vulkan_LoadLibrary`'s refcount.
4. **Missing Linux Software-ICD Filter (`VulkanGraphicsDriver.cpp:118`)**:
   - `preInit = nullptr`. Unlike `DXVKGraphicsDriver.cpp:64-121, 145` (`filterSoftwareVulkanICDs()`), native Vulkan does not exclude `lavapipe`/`llvmpipe` ICDs on Linux, exposing startup to the documented LLVM 20.x static-init crash in `vkEnumerateInstanceExtensionProperties()`.
5. **Physical Device Selection Ignores Capabilities (`VulkanBackend.cpp:1815-1845, 2008-2032`)**:
   - Picks `physicalDevice` via `chooseBestGpu()` before verifying `props.apiVersion >= VK_API_VERSION_1_1`, `VK_KHR_swapchain` extension presence (pushed unconditionally at `:2024`), or graphics+present queue support (checked only later in `createDevice()`, with no fallback to secondary GPUs on hybrid laptops).
6. **Disabled / Unqueried Vulkan Device Features (`VulkanBackend.cpp:1844, 1871-1872, 2051-2054`)**:
   - Only `textureCompressionBC` and `samplerAnisotropy` are enabled (`:2052-2053`).
   - `supportsMSAA4x` is hardcoded `false` (`:1872`, `VulkanGraphicsDriver.cpp:108`), never querying `framebufferColorSampleCounts & framebufferDepthSampleCounts & VK_SAMPLE_COUNT_4_BIT`.
   - `samplerAnisotropy` is **dead at runtime**: enabled at `:2053`, yet `D3D8Frontend.cpp:3224` omits `D3DPTFILTERCAPS_MINFANISOTROPIC | MAGFANISOTROPIC`, so `dx8caps.cpp:651-653` disables AF.
   - `textureCompressionBC` (`:1871`) never checks `vkGetPhysicalDeviceFormatProperties` linear-filtering bits; `fillModeNonSolid`, `depthBiasClamp`, and `shaderClipDistance` are never queried/enabled.
   - Depth format selection (`:1847-1856`) tests `D32_SFLOAT_S8_UINT` and blindly falls back to `D24_UNORM_S8_UINT` without querying format support.
7. **MoltenVK / Portability Subset (`VulkanBackend.cpp:61-69, 1761-1786, 2025-2032`)**:
   - Properly enables `VK_KHR_portability_enumeration` / `VK_KHR_portability_subset` and binds samplers at separate bindings `2..5` (`:2127-2130`), but never queries `VkPhysicalDevicePortabilitySubsetPropertiesKHR::minVertexInputBindingStrideAlignment` despite accepting arbitrary FVF strides.
8. **Display Modes (`VulkanBackend.cpp:1874-1933`)**:
   - Uses `SDL_GetPrimaryDisplay()` raw `mode->w`/`mode->h` (logical points on macOS Retina/Wayland rather than `mode * pixel_density`) and deduplicates by `(w, h)`, dropping alternate refresh rates (`:1904-1917`).

---

## 3. Swapchain & WSI (`VulkanBackend.cpp`, `VulkanGraphicsDriver.cpp`)

1. **VSync Contradiction (`VulkanBackend.cpp:930-942`, `VulkanGraphicsDriver.cpp:109`)**:
   - `VulkanGraphicsDriver.cpp:109` declares `preferImmediatePresent = false`, yet `VulkanBackend` forces **`IMMEDIATE` > `MAILBOX` > `FIFO`**, causing tearing, uncapped menu FPS, and breaking `DX8Wrapper::Set_Swap_Interval()`.
2. **Minimized `0x0` Spec Violation (`VulkanBackend.cpp:948-971, 1006, 2859-2902`)**:
   - Clamping `{0, 0}` to `{1, 1}` (`:970-971`) violates `VUID-VkSwapchainCreateInfoKHR-imageExtent-01274` when `maxImageExtent == {0, 0}`. `canSubmitFrame` is `nullptr` (`VulkanGraphicsDriver.cpp:121`), so minimized frames keep failing `vkCreateSwapchainKHR`.
3. **Swapchain Recreation & Semaphore/Fence Hazards**:
   - Destroys the old swapchain before creating the new one (`oldSwapchain = VK_NULL_HANDLE`, `:979-1010, 1106-1111`).
   - Only retries `vkAcquireNextImageKHR` once on `OUT_OF_DATE` (`:2880-2893`), and if `vkBeginCommandBuffer` (`:2914`) or `vkQueueSubmit` (`:3257`) fails after `vkResetFences` (`:2904`), or if `resetDevice()` runs mid-frame (`:2429-2451`), `slot.inFlightFence` stays permanently unsignaled — causing an infinite `vkWaitForFences(..., UINT64_MAX)` hang.
   - Never polls `SDL_GetWindowSizeInPixels()` for Wayland resizes that omit `OUT_OF_DATE`.
   - First-use swapchain image barrier (`UNDEFINED -> COLOR_ATTACHMENT_OPTIMAL`, `:702, 3025, 3245`) uses `srcStage = TOP_OF_PIPE_BIT`, which does not chain with `imageAvailableSem` waiting at `COLOR_ATTACHMENT_OUTPUT_BIT`.
   - Unrendered onscreen frames (offscreen-only) transition an `UNDEFINED` swapchain image straight to `PRESENT_SRC_KHR` (`:3225-3241`), presenting garbage.
   - `compositeAlpha` (`:1000-1002`) falls back to `INHERIT_BIT_KHR` without checking `caps.supportedCompositeAlpha`.
4. **HiDPI Flag & Scissor Clamp**:
   - `VulkanGraphicsDriver.cpp:59, 93-110` sets `needsHighPixelDensity = true` on macOS **but omits `SDL_WINDOW_HIGH_PIXEL_DENSITY` from `getWindowFlags()`** (unlike `DXVKGraphicsDriver.cpp:128`).
   - `applyViewportScaled()` (`:1466-1469`) clamps width `max(1.0, 0.0) = 1.0` when `vx == pixW`, putting `offset + extent > pixW`.
   - `ffp.vert:126-130` computes half-pixel offset using logical `u_vs.viewport.zw` instead of physical `swapchainExtent`.

---

## 4. Memory Management, Synchronization & Performance (`VulkanBackend.cpp`)

1. **No Sub-Allocation (4096 `maxMemoryAllocationCount` Limit)**:
   - Every texture, depth image, static VB/IB, dynamic VB/IB pool entry, ring, and staging buffer issues a dedicated `vkAllocateMemory` (`:635, 832, 2193, 2512, 2654, 2732, 2804`).
   - `updateBuffer(..., Discard)` (`:2786-2822`) appends a new `VkBuffer` + `VkDeviceMemory` on every same-frame discard and never trims `res.pool`. Static buffers use `HOST_VISIBLE | HOST_COHERENT` (`:2735`) instead of `DEVICE_LOCAL`.
2. **UAF & Stalls in `destroyTexture()`, `destroyBuffer()`, `uploadTextureMip()`, `beginPass()`**:
   - `destroyTexture()` (`:2577-2625`) calls `vkDeviceWaitIdle()`, which does not retire draws already recorded into `slot.cmdBuffer`, and never invalidates `slot.descriptorCache`.
   - `destroyBuffer()` (`:2752-2766`) pushes buffers into `frames[frameIndex].retiredBuffers`, which frees after frame `N-2`'s fence if called post-`present()` while frame `N-1` is still running.
   - `uploadTextureMip()` (`:2627-2719`) and RT `createTexture()` (`:2556-2570`) allocate per-mip staging buffers, submit `uploadCmdBuffer`, and synchronously wait on `uploadFence` (`:2714`), stalling loading and racing ahead of previously recorded `slot.cmdBuffer` draws on dynamic textures.
   - `beginPass()` (`:2982-2992`) destroys `offscreenDepthImage` + framebuffers mid-frame with no sync when RT sizes change within a frame.
3. **No `VkPipelineCache` & 8x PSO Multiplication (`:71-79, 104, 1436, 1617`)**:
   - Passes `VK_NULL_HANDLE` to `vkCreateGraphicsPipelines` (`:1436`) and does not load pipeline cache entry points.
   - `PipelineKey::renderPass` (`:104, 1617`) includes the exact `VkRenderPass` handle (varying by loadOps), creating up to 8 duplicate PSOs per state combination instead of keying on attachment format + sample count compatibility.
4. **Fixed 6 MiB Uniform Ring & 4096 Descriptor Pool Exhaustion**:
   - `kUniformRingBytes = 6 MiB` (`:57, 1488-1500`) handles ~2,730 FFP draws before silently dropping draws; `boundVsUboOffset`/`boundPsUboOffset` are not reset at frame start (`:2920-2925`).
   - Descriptor pool (`:1531-1606, 2906-2907`) has fixed `maxSets = 4096` with no overflow pools, silently drops draws at `:1565`, re-writes descriptors every frame, and re-binds sets unconditionally per draw (`:1708`).
   - Canonical ring growth (`:1519-1524`) unnecessarily `memcpy`s prior frame slice data (`oldBuffer` is already bound by prior draws). Unchecked allocation at `:2205-2208` can null-dereference.

---

## 5. Shaders, FFP, Render Passes, Readback & MSAA

### 5.1 Render Pass & Depth/Stencil Bugs
- **`ds.depthTestEnable = VK_TRUE` (`VulkanBackend.cpp:1370-1374`)**: Hardcoded `VK_TRUE` even when `D3DRS_ZENABLE == FALSE`, causing `D3DRS_ZWRITEENABLE == TRUE` draws (UI, HUD, skybox) to corrupt depth.
- **Multi-Mip RT `VkFramebuffer` Validation & Layout Desync (`VulkanBackend.cpp:787, 2525, 2545, 2949, 2958-2960`)**: `res.mipViews[0] = fullView` has `levelCount = mipLevels` (`VUID-VkFramebufferCreateInfo-pAttachments-00883` requires `levelCount == 1`), and mips `1..N-1` remain stuck in `COLOR_ATTACHMENT_OPTIMAL`.
- **Offscreen/Onscreen Depth Mismatch (`VulkanBackend.cpp:2963-3035`)**: Offscreen ignores `target.useDefaultDepth == true`; compares base width/height instead of mip-scaled dimensions when `depthMipLevel > 0`; onscreen ignores `target.depthTexture` / `useDefaultDepth == false`.
- **Forced Clear (`onscreenTouchedThisFrame`, `:3015-3021, 3052-3058`)**: Forces full black clear on the first onscreen `beginPass()`, wiping preserved data and adding an extra render pass before `Clear()`; `Clear()` ignores `D3DRECT`s.
- **Minor state-tracking bug (`:3135`)**: `drawVertices()` updates `boundIB` without updating `boundIndexType = VK_INDEX_TYPE_UINT32`.

### 5.2 Shaders, FFP, Combiner & Samplers (`Shaders/ffp.vert`, `Shaders/combiner.frag`, `VulkanShaders.*`)
- **2D UV Padding Bug (`ffp.vert:91-97`)**: Sets `coords.zw = vec2(0.0, 1.0)` instead of `(1.0, 0.0)`, freezing scrolling/grid textures and stripping 3D/4D UVs.
- **Specular Lighting Missing**: `materialPower` not packed in `VulkanVertexUniformBlock` (`VulkanShaders.h:61-83`, `VulkanShaders.cpp:1999-2060`); `materialSpecular`, `lightFlags.w`, `lights[i].specular`, `u_ps.shader_params.z` unused; no `v_specular` output.
- **Missing TexGen & Projected UVs (`ffp.vert:49-52, 80-99`, `combiner.frag:4-7, 116-119`)**: Missing `TCI_CAMERASPACENORMAL`, `TCI_CAMERASPACEREFLECTIONVECTOR` (`camNormal` only computed when lighting on), and `D3DTTFF_PROJECTED` (`vec3/vec4` varyings + `/ q`).
- **Missing Rasterizer / Lighting / Point Rules**: Missing `gl_PointSize` in `canonical.vert`/`ffp.vert` for `POINTLIST`; skips lighting when `!hasNormal`; unguarded spotlight `pow(0, 0)` (`ffp.vert:235`); missing `VK_DYNAMIC_STATE_DEPTH_BIAS` + `D3DRS_ZBIAS`, `VK_POLYGON_MODE_LINE` (`D3DRS_FILLMODE`), `gl_ClipDistance`, `D3DSHADE_FLAT`, pixel fog, `D3DRS_BLENDOP`, and `STENCIL_*_MASK` dynamic states (`:1410-1418`).
- **Combiner & Samplers (`combiner.frag`, `VulkanBackend.cpp:1217-1265`)**: Unconditional 4-texture fetch (`:116-119`); stage-0 disable leak (`:150-153`); missing `D3DTA_SPECULAR`/`TEMP`, `COLORARG0`/`ALPHAARG0`/`RESULTARG`, `BUMPENVMAP*`, `PREMODULATE`, `combine_alpha` ops `15, 18..21, 24..26`; missing `BORDER`/`BORDERCOLOR` and `MipLODBias`. (`maxMipLevel` works cleanly in `VulkanBackend`!)
- **SPIR-V Build & `W3DPostProcess`**: SPIR-V arrays in `VulkanShaders.cpp` are manually pasted with no CMake `glslc` check/step; all 7 `W3DPostProcess` shaders fail `D3D8ShaderIR`.
- **Readback, Gamma, MSAA**: No `VK_IMAGE_USAGE_TRANSFER_SRC_BIT` (`:987, 2488-2492`) or `vkCmdCopyImageToBuffer` (screenshots/smudges black); no `SetGammaRamp`; no MSAA 4x resolve attachments (`pResolveAttachments == nullptr`).

---

## 6. Shared Infrastructure Ready & Lessons Learned (from D3D11 1:1 Pass)

> [!NOTE]
> **Shared Layer Now Ready**: `IGfxBackend.h`, `D3D8Frontend.cpp`, `D3D8FormatUtils.{h,cpp}`, and `D3D8ShaderIR.cpp` already implement `PixelShaderHandle` / `createPixelShader()`, `VertexShaderHandle` / `createVertexShader()`, zero-copy dynamic `mapBuffer()`/`unmapBuffer()`, `supportsBgraTextures`, `supportsBumpEnvMap`, `GfxClearParams::rects`, `presentInterval`, `blendOp` / `fillMode` / `zBias` / `clipPlaneMask`, `mipLodBias` / `borderColor` / `GfxAddressMode::Border`, `localViewer` / `clipPlanes` / `version`, `colorArg0` / `alphaArg0` / `texTransformFlags` / `bumpEnvMat` / `bumpEnvLum`, `isDeviceLost()`, `copyTexture()`, `readbackTexture()`, `setGammaRamp()`, `D3DCAPS8` fixes, `CheckDeviceFormat`, `DXT2`/`DXT4` un-premultiply, `V8U8`, granular dirty mips, DXT block-aligned `LockRect`/`CopyRects`, and real `StateBlock`s. Only Vulkan backend wiring and SPIR-V shader updates remain.

Apply these concrete lessons learned when upgrading `Core/Drivers/Graphics/Vulkan/`:
1. **FVF-driven 2D UV expansion (no value heuristic)**: Pass `Tex0Is2D`..`Tex3Is2D` bits from `GfxVertexLayout` into `ffp.vert` instead of checking `coords.z == 0 && coords.w == 1` (since dummy omitted UVs feed `(0,0,0,0)` and real 3D UVs may have `z == 0`).
2. **Gate custom `vs_1_x` `oFog` on `D3DRS_FOGENABLE`**: Pass `fogEnable` into translated `Trees.vso`/`wave.vso` SPIR-V shaders and emit `1.0` when `D3DRS_FOGENABLE == FALSE` so un-fogged wireframe/overlay passes stay un-tinted; keep `wroteFog` tracking in `oFog` outputs (`0.0f` is valid 100% fog).
3. **Multiplicative alpha blend mapping (Fog of War)**: Map `SrcColor`/`InvSrcColor`/`DstColor`/`InvDstColor` in `srcAlphaBlendFactor` / `dstAlphaBlendFactor` safely to `SRC_ALPHA` / `DST_ALPHA` variants (`ShroudTextureShader` uses `D3DBLEND_ZERO`, `D3DBLEND_SRCCOLOR`).
4. **Safe `BGRA8` zero-swizzle + `copyTexture` matching**: If enabling `supportsBgraTextures = true`, keep `D3DUSAGE_RENDERTARGET` and `D3DPOOL_DEFAULT` copy-target textures in the swapchain's native format (already handled in `D3D8Frontend::upload()`), validate matching `VkFormat` & `VkSampleCountFlagBits` in `copyTexture()`, and always target 1x swapchain images rather than MSAA render buffers when blitting from 1x textures.
5. **Partial `Clear(pRects)` & zero-length `normalize()` NaN guards**: When implementing scissor-clipped partial clear draws in Vulkan, iterate per rect cleanly (note Vulkan viewport 0 uses `pScissors[0]`), disable gamma LUT during clears so clear colors are not double-gammad, and guard all `normalize()` / `length()` divisions (`camNormal`, `lightDir`, `halfVec`, `eyeVec`) to prevent NaN propagation on zero vectors.
6. **Live SPIR-V compilation / validation test**: Add a `VulkanDriverTest` validating `glslc` / `vkCreateShaderModule` parity across `ffp.vert`, `combiner.frag`, translated `ps_1_4`, and `vs_1_1` variants.

---

## 7. Prioritized Remediation Checklist (`Vulkan`)

> [!NOTE]
> **Implementation Status (C++ Backend + GLSL 450 Translators Staged; Awaiting Linux Build, `glslc` Base SPIR-V Pass & Validation)**: All C++ backend P0/P1/P2 upgrades are staged in `Core/Drivers/Graphics/Vulkan/` (`f06606f84`), plus `VulkanShaders.{h,cpp}` MSVC-verified GLSL 450 `ps_1_0`–`ps_1_4` & `vs_1_0`–`vs_1_1` translators, `SAGE_VULKAN_HAS_SHADERC` CMake auto-detection, and `Shaders/compile_shaders.sh` (`vulkan_compile_shaders` target, `96e6723d1`). On Linux/macOS with `libshaderc-dev` / Vulkan SDK installed, custom `vs_1_x` (`Trees.vso`, `wave.vso`) and `ps_1_x` (`W3DPostProcess`, `monochrome.pso`, `W3DWater`) run directly on GPU; regenerating the embedded fixed-function SPIR-V arrays (`ffp.vert` + `combiner.frag` for 2D UV `(1,0)`, specular, `TCI_*`, clip planes, gamma LUT) awaits running `Shaders/compile_shaders.sh` with `glslc`.

### P0 — Safety, Deadlocks & Stability
- [x] Fix CPU UAF in `VulkanGraphicsDriver.cpp` (`&s_lastError`).
- [x] Fix GPU resource UAF via deferred frame-serial retirement queues (`retiredBuffers` / `retiredImages` / `retiredFramebuffers`), ring-staged `updateBuffer(Default)`, keyed `offscreenDepthCache`, and descriptor cache invalidation on `destroyTexture()`.
- [x] Fix fence deadlocks on `resetDevice()`, mid-frame `readbackTexture()` flush (`imageAvailableConsumed`), and failed `vkBeginCommandBuffer`/`vkQueueSubmit`.
- [x] Handle minimized `0x0` extents via `canSubmitFrame()` + skip swapchain creation when extent is `0x0`; fix first-use swapchain barrier (`COLOR_ATTACHMENT_OUTPUT_BIT`) and unrendered onscreen frames.
- [x] Add `VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT` static buffers, dynamic buffer pool cap, growable overflow uniform rings, and overflow descriptor pools. (Full external VMA / slab sub-allocator remains optional for a later Linux perf pass if raw allocation counts trigger driver limits.)
- [x] Fix `ds.depthTestEnable` / depth write semantics (`key.depthTestEnable && key.depthWriteEnable`) and include `(vsBuffer, psBuffer)` in `DescriptorKey` so overflow uniform rings never bind stale offsets.

### P1 — Visual, Shader & WSI 1:1 Parity
- [x] Fix multi-mip `mipViews[0]` (`levelCount = 1`) + per-mip `mipLayouts`, offscreen `useDefaultDepth` / custom depth matching, and remove unsolicited `onscreenTouchedThisFrame` forced clear.
- [x] Add Linux `filterSoftwareVulkanICDs()`, real `probeVulkanSupport()` (`vkEnumerateInstanceVersion >= 1.1` + portability enum + temp `VkInstance` device check), single `VkInstance` lifecycle (`destroyLogicalDeviceOnly()`), `SDL_WINDOW_HIGH_PIXEL_DENSITY` on macOS, VSync `presentInterval` mapping, Wayland resize polling, and `oldSwapchain` chaining.
- [x] Add `VK_IMAGE_USAGE_TRANSFER_SRC_BIT` + `copyTexture()` + `readbackTexture()` for screenshots & smudges, `vkCmdClearAttachments` partial clear rects, and MSAA 4x + resolve attachments (`framebufferColorSampleCounts`).
- [x] Implement backend support for `ZBIAS` (`vkCmdSetDepthBias` + `depthBiasClamp`), `FILLMODE` (`fillModeNonSolid`), `BLENDOP` + multiplicative alpha factor mapping, `BORDER` address mode + border color, and `MipLODBias`.
- [x] Implement GLSL 450 `ps_1_0`–`ps_1_4` / `vs_1_0`–`vs_1_1` translators (`VulkanShaders.{h,cpp}` MSVC `/W3 /WX` verified), optional `SAGE_VULKAN_HAS_SHADERC` runtime SPIR-V compilation in `VulkanBackend`, and `Shaders/compile_shaders.sh` + `vulkan_compile_shaders` CMake helper target (`96e6723d1`).
- [ ] **Linux Base SPIR-V (`glslc`) Pass**: Update `ffp.vert` + `combiner.frag` and run `Shaders/compile_shaders.sh` on Linux to regenerate embedded `kCanonicalVertSpirv`/`kFfpVertSpirv`/`kCombinerFragSpirv` for FVF-driven 2D UV `(u, v, 1.0, 0.0)`, specular lighting, `TCI_CAMERASPACENORMAL`/`REFLECTIONVECTOR`, `D3DTTFF_PROJECTED`, `gl_PointSize`, 6 clip planes, and 256x1 gamma LUT.
- [ ] Add `VulkanDriverTest` live SPIR-V validation across `ffp.vert`, `combiner.frag`, `ps_1_4`, and `vs_1_1` on Linux, plus optional batched async texture staging uploads.
