/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

////////////////////////////////////////////////////////////////////////////////
//
//  WebGPUBackend.h
//  IGfxBackend implementation backed by Chrome WebGPU (emdawnwebgpu)
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Separate WebGPU GPU execution from D3D8 COM frontend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"
#include "WebGPUDevice/WebGPUContext.h"

#include <array>
#include <atomic>
#include <mutex>
#include <cstdint>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace WebGPU
{

class WebGPUBackend final : public RHI::IGfxBackend
{
public:
	WebGPUBackend() = default;
	~WebGPUBackend() override;

	bool initializeAdapter() override;
	RHI::GfxAdapterInfo queryAdapterInfo() const override;

	bool createDevice(const RHI::GfxSwapchainDesc &desc) override;
	void destroyDevice() override;
	bool resetDevice(const RHI::GfxSwapchainDesc &desc) override;
	bool canSubmitFrame() const override;

	RHI::TextureHandle createTexture(const RHI::GfxTextureDesc &desc) override;
	void destroyTexture(RHI::TextureHandle handle) override;
	bool uploadTextureMip(
		RHI::TextureHandle handle,
		uint32_t mipLevel,
		uint32_t width,
		uint32_t height,
		const uint8_t *data,
		uint32_t rowPitch,
		uint32_t rowCount) override;

	bool beginPass(
		const RHI::GfxRenderTargetBinding &target,
		const RHI::GfxViewport &viewport,
		const RHI::GfxClearParams &clear) override;
	void endPass() override;
	void setViewport(const RHI::GfxViewport &viewport) override;

	bool drawVertices(
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxDrawBindings &bindings,
		const RHI::GfxCanonicalVertex *vertices,
		uint32_t vertexCount,
		const uint32_t *indices,
		uint32_t indexCount) override;

	RHI::BufferHandle createBuffer(const RHI::GfxBufferDesc &desc) override;
	void destroyBuffer(RHI::BufferHandle handle) override;
	bool updateBuffer(
		RHI::BufferHandle handle,
		uint32_t offsetBytes,
		const void *data,
		uint32_t sizeBytes,
		RHI::GfxBufferUpdateMode mode) override;
	bool drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw) override;
	bool drawGpuBillboards(const RHI::GfxBillboardDrawDesc &draw) override;

	bool present() override;
	uint64_t queryLastGpuFrameTimeNs() const override;
	uint64_t queryLastGpuFrameSample(uint64_t *outSeq) const override;

	static bool canActiveDeviceSubmitFrame();

private:
	static constexpr size_t kUploadFrameCount = 3;

	struct RetiredBuffer
	{
		WGPUBuffer buffer = nullptr;
		size_t sizeBytes = 0u;
		bool isIndex = false;
	};

	struct UploadFrame
	{
		WGPUBuffer vertexBuffer = nullptr;
		WGPUBuffer indexBuffer = nullptr;
		WGPUBuffer uniformBuffer = nullptr;
		WGPUBuffer vertexUniformBuffer = nullptr;
		WGPUBindGroup vertexUniformBindGroup = nullptr;
		WGPUBuffer instanceBuffer = nullptr;
		uint32_t instanceCapacity = 0u;
		uint32_t instanceOffset = 0u;
		std::vector<RHI::GfxCanonicalVertex> vertices;
		std::vector<uint32_t> indices;
		std::vector<uint8_t> uniforms;
		std::vector<uint8_t> vertexUniforms;
		std::map<std::array<uintptr_t, 8>, WGPUBindGroup> bindGroups;
		std::vector<RetiredBuffer> retiredBuffers;
		uint32_t lastVertexUniformVersion = 0u;
		uint32_t lastVertexFvfFlags = 0u;
		uint32_t lastVertexUniformOffset = 0u;
		bool hasLastVertexUniform = false;
		uint32_t lastCombinerVersion = 0u;
		uint32_t lastCombinerOffset = 0u;
		bool hasLastCombiner = false;
		std::array<uintptr_t, 8> lastBindingKey = {};
		WGPUBindGroup lastBindGroup = nullptr;
		std::shared_ptr<std::atomic<bool>> busy = std::make_shared<std::atomic<bool>>(false);
	};

	struct BufferResource
	{
		RHI::GfxBufferDesc desc;
		WGPUBuffer buffer = nullptr;
		size_t sizeBytes = 0u;
		std::vector<uint8_t> cpuShadow;
	};

	struct TextureResource
	{
		RHI::GfxTextureDesc desc;
		WGPUTexture texture = nullptr;
		WGPUTextureView sampledView = nullptr;
		std::unordered_map<uint32_t, WGPUTextureView> renderViews;
	};

	struct TextureSlot
	{
		bool alive = false;
		TextureResource resource;
	};

	struct BufferSlot
	{
		bool alive = false;
		BufferResource resource;
	};

	struct DrawBindingsResult
	{
		WGPUBindGroup group = nullptr;
		uint32_t uniformOffset = 0;
	};

	TextureResource *findTexture(RHI::TextureHandle handle);
	const TextureResource *findTexture(RHI::TextureHandle handle) const;
	BufferResource *findBuffer(RHI::BufferHandle handle);
	const BufferResource *findBuffer(RHI::BufferHandle handle) const;
	void resetPassStateCache();
	void createDepthAndMsaaBuffers();
	void releaseDepthAndMsaaBuffers();
	void releaseFrame();
	bool prepareUploadFrame();
	void releaseUploadFrame(UploadFrame &frame);
	WGPUTextureView getOrCreateRenderView(RHI::TextureHandle handle, uint32_t mipLevel);
	WGPURenderPipeline getOrCreatePipeline(const RHI::GfxPipelineState &state, uint8_t combinerVariant = 0u);
	WGPURenderPipeline getOrCreateFfpPipeline(const RHI::GfxPipelineState &state, const RHI::GfxVertexLayout &layout, uint8_t instancingMode = 0u, uint8_t combinerVariant = 0u);
	WGPUSampler getOrCreateSampler(const RHI::GfxSamplerState &state);
	DrawBindingsResult getOrCreateBindGroup(const RHI::GfxDrawBindings &bindings);
	uint32_t appendVertexUniforms(UploadFrame &frame, const RHI::GfxVertexUniforms &src, uint32_t fvfFlags);
	uint32_t appendInstanceBytes(UploadFrame &frame, const void *data, uint32_t bytes);

	static void onSubmittedWorkDone(WGPUQueueWorkDoneStatus status, WGPUStringView message, void *userdata1, void *userdata2);

	WebGPUContext m_context;
	RHI::GfxSwapchainDesc m_swapchain;
	bool m_deviceInitialized = false;

	WGPUShaderModule m_shader = nullptr;
	WGPUShaderModule m_ffpShader = nullptr;
	WGPUBindGroupLayout m_bindGroupLayout = nullptr;
	WGPUBindGroupLayout m_ffpVertexBindGroupLayout = nullptr;
	WGPUPipelineLayout m_pipelineLayout = nullptr;
	WGPUPipelineLayout m_ffpPipelineLayout = nullptr;
	WGPUBuffer m_dummyVertexBuffer = nullptr;

	WGPUTexture m_whiteTexture = nullptr;
	WGPUTextureView m_whiteView = nullptr;
	WGPUSampler m_defaultSampler = nullptr;
	WGPUTexture m_depthTexture = nullptr;
	WGPUTextureView m_depthView = nullptr;
	WGPUTexture m_multisampleTexture = nullptr;
	WGPUTextureView m_multisampleView = nullptr;

	std::unordered_map<uint64_t, WGPUSampler> m_samplers;
	std::unordered_map<uint64_t, WGPURenderPipeline> m_pipelines;
	std::unordered_map<uint64_t, WGPURenderPipeline> m_ffpPipelines;
	std::vector<TextureSlot> m_textureSlots;
	std::vector<uint32_t> m_freeTextureSlots;
	std::vector<BufferSlot> m_bufferSlots;
	std::vector<uint32_t> m_freeBufferSlots;
	std::vector<RetiredBuffer> m_freeVertexBuffers;
	std::vector<RetiredBuffer> m_freeIndexBuffers;

	WGPURenderPipeline m_boundPipeline = nullptr;
	uint32_t m_boundStencilRef = UINT32_MAX;
	WGPUBindGroup m_boundBindGroup0 = nullptr;
	uint32_t m_boundBindGroup0Offset = UINT32_MAX;
	WGPUBindGroup m_boundBindGroup1 = nullptr;
	uint32_t m_boundBindGroup1Offset = UINT32_MAX;
	WGPUBuffer m_boundVb0 = nullptr;
	uint64_t m_boundVb0Offset = UINT64_MAX;
	uint64_t m_boundVb0Size = UINT64_MAX;
	bool m_boundDummyVb1 = false;
	WGPUBuffer m_boundIb = nullptr;
	WGPUIndexFormat m_boundIbFormat = WGPUIndexFormat_Undefined;
	uint64_t m_boundIbOffset = UINT64_MAX;
	uint64_t m_boundIbSize = UINT64_MAX;

	WGPUSurfaceTexture m_surfaceTexture = WGPU_SURFACE_TEXTURE_INIT;
	WGPUTextureView m_surfaceView = nullptr;
	WGPUCommandEncoder m_encoder = nullptr;
	WGPURenderPassEncoder m_pass = nullptr;
	bool m_frameLoaded = false;
	WGPUTextureFormat m_activeColorFormat = WGPUTextureFormat_RGBA8Unorm;
	bool m_activeHasDepth = true;
	uint32_t m_activeSampleCount = 1;
	uint32_t m_activeTargetWidth = 0u;
	uint32_t m_activeTargetHeight = 0u;

	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Optional WebGPU timestamp-query state for Dynamic Resolution Scaling
	struct TimestampReadbackState
	{
		WGPUBuffer readbackBuffer = nullptr;
		std::atomic<bool> mappingInFlight{ false };
		std::atomic<bool> destroyed{ false };
		std::mutex sampleMutex;
		uint64_t lastGpuFrameTimeNs = 0u;
		uint64_t lastGpuFrameSeq = 0u;
	};
	bool m_timestampQueryEnabled = false;
	bool m_timestampBegunThisFrame = false;
	bool m_timestampCopyQueued = false;
	WGPUQuerySet m_timestampQuerySet = nullptr;
	WGPUBuffer m_timestampResolveBuffer = nullptr;
	std::shared_ptr<TimestampReadbackState> m_timestampState = std::make_shared<TimestampReadbackState>();

	void applyViewportAndScissor(const RHI::GfxViewport &viewport);
	void initTimestampQueries();
	void releaseTimestampQueries();

	std::array<UploadFrame, kUploadFrameCount> m_uploadFrames;
	size_t m_activeUploadFrame = 0;
	size_t m_nextUploadFrame = 0;
};

} // namespace WebGPU
} // namespace Graphics
} // namespace GeneralsX
