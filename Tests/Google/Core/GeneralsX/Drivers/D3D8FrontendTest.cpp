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

#include <gtest/gtest.h>

#include "GraphicsDriver/Common/D3D8Frontend.h"
#include "GraphicsDriver/GraphicsDriver.h"
#include "GraphicsDriver/IGfxBackend.h"
#include "GeneralsX/Diagnostics/PerfStats.h"

#include <d3d8.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{

using namespace GeneralsX::Graphics::RHI;
using GeneralsX::Graphics::Common::createD3D8Frontend;

struct MockTextureRecord
{
	GfxTextureDesc desc;
	std::vector<std::vector<uint8_t>> mips;
};

struct MockDrawCall
{
	GfxPipelineState pipeline;
	GfxDrawBindings bindings;
	std::vector<GfxCanonicalVertex> vertices;
	std::vector<uint32_t> indices;
};

struct MockGpuDrawCall
{
	GfxGpuDrawDesc desc;
	GfxVertexUniforms vertexUniformsSnapshot = {};
	std::vector<GfxRigidInstanceData> instanceDataSnapshot;
};

struct MockBufferRecord
{
	GfxBufferDesc desc;
	std::vector<uint8_t> data;
	GfxBufferUpdateMode lastUpdateMode = GfxBufferUpdateMode::Default;
	uint32_t lastUpdateOffset = 0;
	uint32_t updateCount = 0;
	uint32_t mapCount = 0;
	uint32_t unmapCount = 0;
	bool mapped = false;
};

struct MockState
{
	bool initSuccess = true;
	bool supportsBCCompression = false;
	bool enableBCInCreateDevice = false;
	bool supportsGpuFixedFunction = false;
	bool supportsGpuInstancing = false;
	bool supportsGpuBillboardInstancing = false;
	bool supportsDirectMap = false;
	bool adapterInitialized = false;
	bool deviceCreated = false;
	bool deviceDestroyed = false;
	uint32_t resetCount = 0;
	uint32_t presentCount = 0;
	uint32_t beginPassCount = 0;
	uint32_t endPassCount = 0;
	bool inPass = false;
	uint32_t textureUploadCount = 0;
	uint32_t textureUploadsDuringPass = 0;
	TextureHandle nextTexture = 1;
	BufferHandle nextBuffer = 1;
	std::unordered_map<TextureHandle, MockTextureRecord> liveTextures;
	std::unordered_map<BufferHandle, MockBufferRecord> liveBuffers;
	std::vector<MockDrawCall> drawCalls;
	std::vector<MockGpuDrawCall> gpuDrawCalls;
	std::vector<GfxBillboardDrawDesc> billboardDrawCalls;
	GfxClearParams lastClear;
	GfxViewport lastViewport;
	GfxRenderTargetBinding lastTarget;
};

class MockGfxBackend final : public IGfxBackend
{
public:
	explicit MockGfxBackend(std::shared_ptr<MockState> state) :
		m_state(std::move(state))
	{
	}

	bool initializeAdapter() override
	{
		m_state->adapterInitialized = m_state->initSuccess;
		return m_state->initSuccess;
	}

	GfxAdapterInfo queryAdapterInfo() const override
	{
		GfxAdapterInfo info;
		info.driverName = "MockDriver";
		info.description = "Mock GPU Adapter";
		info.vendorId = 0x1234U;
		info.deviceId = 0x5678U;
		info.supportsBCCompression = m_state->supportsBCCompression;
		info.supportsMSAA4x = true;
		info.supportsGpuFixedFunction = m_state->supportsGpuFixedFunction;
		info.supportsGpuInstancing = m_state->supportsGpuInstancing;
		info.supportsGpuBillboardInstancing = m_state->supportsGpuBillboardInstancing;
		info.defaultDisplayMode = { 800U, 600U, 60U };
		info.displayModes = { { 800U, 600U, 60U }, { 1280U, 720U, 60U } };
		return info;
	}

	bool createDevice(const GfxSwapchainDesc &) override
	{
		if (m_state->enableBCInCreateDevice)
		{
			m_state->supportsBCCompression = true;
		}
		m_state->deviceCreated = true;
		return true;
	}

	void destroyDevice() override
	{
		// Assert all backend textures and buffers owned by D3D8 resources were already freed before device teardown.
		EXPECT_TRUE(m_state->liveTextures.empty());
		EXPECT_TRUE(m_state->liveBuffers.empty());
		m_state->deviceDestroyed = true;
	}

	bool resetDevice(const GfxSwapchainDesc &) override
	{
		++m_state->resetCount;
		return true;
	}

	TextureHandle createTexture(const GfxTextureDesc &desc) override
	{
		const TextureHandle handle = m_state->nextTexture++;
		MockTextureRecord record;
		record.desc = desc;
		record.mips.resize(desc.mipLevels);
		m_state->liveTextures.emplace(handle, std::move(record));
		return handle;
	}

	void destroyTexture(TextureHandle handle) override
	{
		m_state->liveTextures.erase(handle);
	}

	bool uploadTextureMip(
		TextureHandle handle,
		uint32_t mipLevel,
		uint32_t,
		uint32_t,
		const uint8_t *data,
		uint32_t rowPitch,
		uint32_t rowCount) override
	{
		auto it = m_state->liveTextures.find(handle);
		if (it == m_state->liveTextures.end() || mipLevel >= it->second.mips.size())
		{
			return false;
		}
		const size_t bytes = static_cast<size_t>(rowPitch) * rowCount;
		it->second.mips[mipLevel].assign(data, data + bytes);
		++m_state->textureUploadCount;
		if (m_state->inPass)
		{
			++m_state->textureUploadsDuringPass;
		}
		return true;
	}

	bool beginPass(const GfxRenderTargetBinding &target, const GfxViewport &viewport, const GfxClearParams &clear) override
	{
		++m_state->beginPassCount;
		m_state->inPass = true;
		m_state->lastTarget = target;
		m_state->lastViewport = viewport;
		m_state->lastClear = clear;
		return true;
	}

	void endPass() override
	{
		++m_state->endPassCount;
		m_state->inPass = false;
	}

	void setViewport(const GfxViewport &viewport) override
	{
		m_state->lastViewport = viewport;
	}

	bool drawVertices(
		const GfxPipelineState &pipeline,
		const GfxDrawBindings &bindings,
		const GfxCanonicalVertex *vertices,
		uint32_t vertexCount,
		const uint32_t *indices,
		uint32_t indexCount) override
	{
		MockDrawCall call;
		call.pipeline = pipeline;
		call.bindings = bindings;
		call.vertices.assign(vertices, vertices + vertexCount);
		if (indices && indexCount)
		{
			call.indices.assign(indices, indices + indexCount);
		}
		m_state->drawCalls.push_back(std::move(call));
		return true;
	}

	BufferHandle createBuffer(const GfxBufferDesc &desc) override
	{
		const BufferHandle handle = m_state->nextBuffer++;
		MockBufferRecord record;
		record.desc = desc;
		record.data.resize(desc.sizeBytes);
		m_state->liveBuffers.emplace(handle, std::move(record));
		return handle;
	}

	void destroyBuffer(BufferHandle handle) override
	{
		m_state->liveBuffers.erase(handle);
	}

	bool updateBuffer(BufferHandle handle, uint32_t offsetBytes, const void *data, uint32_t sizeBytes, GfxBufferUpdateMode mode) override
	{
		auto it = m_state->liveBuffers.find(handle);
		if (it == m_state->liveBuffers.end() || !data || static_cast<size_t>(offsetBytes) + sizeBytes > it->second.data.size())
		{
			return false;
		}
		std::memcpy(it->second.data.data() + offsetBytes, data, sizeBytes);
		it->second.lastUpdateMode = mode;
		it->second.lastUpdateOffset = offsetBytes;
		++it->second.updateCount;
		return true;
	}

	void *mapBuffer(BufferHandle handle, uint32_t offsetBytes, uint32_t sizeBytes, GfxBufferUpdateMode mode) override
	{
		if (!m_state->supportsDirectMap)
		{
			return nullptr;
		}
		auto it = m_state->liveBuffers.find(handle);
		if (it == m_state->liveBuffers.end() || it->second.desc.usage != GfxBufferUsage::Dynamic ||
			it->second.mapped || static_cast<size_t>(offsetBytes) + sizeBytes > it->second.data.size())
		{
			return nullptr;
		}
		it->second.mapped = true;
		it->second.lastUpdateMode = mode;
		++it->second.mapCount;
		return it->second.data.data() + offsetBytes;
	}

	void unmapBuffer(BufferHandle handle) override
	{
		auto it = m_state->liveBuffers.find(handle);
		if (it == m_state->liveBuffers.end() || !it->second.mapped)
		{
			return;
		}
		it->second.mapped = false;
		++it->second.unmapCount;
	}

	bool drawGpuBuffers(const GfxGpuDrawDesc &drawDesc) override
	{
		MockGpuDrawCall recorded;
		recorded.desc = drawDesc;
		if (drawDesc.vertexUniforms)
		{
			recorded.vertexUniformsSnapshot = *drawDesc.vertexUniforms;
			recorded.desc.vertexUniforms = &recorded.vertexUniformsSnapshot;
		}
		if (drawDesc.instanceData && drawDesc.instanceCount > 0U)
		{
			recorded.instanceDataSnapshot.assign(drawDesc.instanceData, drawDesc.instanceData + drawDesc.instanceCount);
		}
		m_state->gpuDrawCalls.push_back(std::move(recorded));
		return true;
	}

	bool drawGpuBillboards(const GfxBillboardDrawDesc &drawDesc) override
	{
		m_state->billboardDrawCalls.push_back(drawDesc);
		return true;
	}

	bool present() override
	{
		++m_state->presentCount;
		m_state->inPass = false;
		return true;
	}

private:
	std::shared_ptr<MockState> m_state;
};

TEST(D3D8FrontendTest, FailedAdapterInitReturnsNull)
{
	auto state = std::make_shared<MockState>();
	state->initSuccess = false;
	EXPECT_EQ(createD3D8Frontend(std::make_unique<MockGfxBackend>(state)), nullptr);
}

TEST(D3D8FrontendTest, FullLifecycleTexturesDrawsAndCleanup)
{
	auto state = std::make_shared<MockState>();
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);
	EXPECT_TRUE(state->adapterInitialized);

	D3DADAPTER_IDENTIFIER8 ident = {};
	ASSERT_EQ(d3d8->GetAdapterIdentifier(0, 0, &ident), D3D_OK);
	EXPECT_STREQ(ident.Driver, "MockDriver");
	EXPECT_EQ(ident.VendorId, 0x1234U);
	EXPECT_EQ(d3d8->GetAdapterModeCount(0), 2U);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 800;
	pp.BackBufferHeight = 600;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.MultiSampleType = D3DMULTISAMPLE_NONE;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);
	ASSERT_NE(device, nullptr);
	EXPECT_TRUE(state->deviceCreated);

	// 1) Texture creation + BGRA->RGBA upload
	IDirect3DTexture8 *tex = nullptr;
	ASSERT_EQ(device->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex), D3D_OK);
	ASSERT_NE(tex, nullptr);
	D3DLOCKED_RECT locked = {};
	ASSERT_EQ(tex->LockRect(0, &locked, nullptr, 0), D3D_OK);
	auto *pixels = static_cast<uint8_t *>(locked.pBits);
	// Pixel (0,0) BGRA = (10, 20, 30, 255) -> RGBA = (30, 20, 10, 255)
	pixels[0] = 10; pixels[1] = 20; pixels[2] = 30; pixels[3] = 255;
	ASSERT_EQ(tex->UnlockRect(0), D3D_OK);
	ASSERT_EQ(device->SetTexture(0, tex), D3D_OK);
	ASSERT_EQ(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE), D3D_OK);

	// 2) Vertex + index buffer triangle strip draw
	struct RHWVertex { float x, y, z, rhw; DWORD color; float u, v; };
	IDirect3DVertexBuffer8 *vb = nullptr;
	ASSERT_EQ(device->CreateVertexBuffer(sizeof(RHWVertex) * 4, 0, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, D3DPOOL_MANAGED, &vb), D3D_OK);
	BYTE *vbBytes = nullptr;
	ASSERT_EQ(vb->Lock(0, 0, &vbBytes, 0), D3D_OK);
	const std::array<RHWVertex, 4> quad = {{
		{ 0.0f,   0.0f,   0.5f, 1.0f, 0xFFFF0000U, 0.0f, 0.0f },
		{ 800.0f, 0.0f,   0.5f, 1.0f, 0xFF00FF00U, 1.0f, 0.0f },
		{ 0.0f,   600.0f, 0.5f, 1.0f, 0xFF0000FFU, 0.0f, 1.0f },
		{ 800.0f, 600.0f, 0.5f, 1.0f, 0xFFFFFFFFU, 1.0f, 1.0f },
	}};
	std::memcpy(vbBytes, quad.data(), sizeof(quad));
	ASSERT_EQ(vb->Unlock(), D3D_OK);

	IDirect3DIndexBuffer8 *ib = nullptr;
	ASSERT_EQ(device->CreateIndexBuffer(sizeof(uint16_t) * 4, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib), D3D_OK);
	BYTE *ibBytes = nullptr;
	ASSERT_EQ(ib->Lock(0, 0, &ibBytes, 0), D3D_OK);
	const std::array<uint16_t, 4> stripIndices = { 0, 1, 2, 3 };
	std::memcpy(ibBytes, stripIndices.data(), sizeof(stripIndices));
	ASSERT_EQ(ib->Unlock(), D3D_OK);

	ASSERT_EQ(device->SetStreamSource(0, vb, sizeof(RHWVertex)), D3D_OK);
	ASSERT_EQ(device->SetIndices(ib, 0), D3D_OK);
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA), D3D_OK);

	ASSERT_EQ(device->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x80102030U, 1.0f, 0), D3D_OK);
	EXPECT_EQ(state->lastClear.flags, GfxClear_Color | GfxClear_Depth);
	EXPECT_NEAR(state->lastClear.color[0], 0x10 / 255.0f, 1e-4f);

	ASSERT_EQ(device->DrawIndexedPrimitive(D3DPT_TRIANGLESTRIP, 0, 4, 0, 2), D3D_OK);
	ASSERT_EQ(state->drawCalls.size(), 1U);
	const MockDrawCall &call = state->drawCalls[0];
	EXPECT_EQ(call.pipeline.topology, GfxPrimitiveTopology::TriangleList);
	EXPECT_TRUE(call.pipeline.alphaBlendEnable);
	EXPECT_EQ(call.pipeline.srcBlend, GfxBlendFactor::SrcAlpha);
	EXPECT_EQ(call.pipeline.dstBlend, GfxBlendFactor::InvSrcAlpha);
	EXPECT_NE(call.bindings.textures[0], kInvalidTexture);
	// 2 triangles = 6 expanded indices (indexed path chosen when 4*68 + 6*4 < 6*68)
	EXPECT_EQ(call.vertices.size(), 4U);
	EXPECT_EQ(call.indices.size(), 6U);

	// Verify converted pixel upload in MockState
	const auto texIt = state->liveTextures.find(call.bindings.textures[0]);
	ASSERT_NE(texIt, state->liveTextures.end());
	EXPECT_EQ(texIt->second.desc.format, GfxPixelFormat::RGBA8Unorm);
	EXPECT_EQ(texIt->second.mips[0][0], 30);
	EXPECT_EQ(texIt->second.mips[0][1], 20);
	EXPECT_EQ(texIt->second.mips[0][2], 10);
	EXPECT_EQ(texIt->second.mips[0][3], 255);

	// 3) RenderTarget + Present + Reset
	IDirect3DSurface8 *rt = nullptr;
	ASSERT_EQ(device->CreateRenderTarget(256, 256, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, TRUE, &rt), D3D_OK);
	ASSERT_EQ(device->SetRenderTarget(rt, nullptr), D3D_OK);
	ASSERT_EQ(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000U, 1.0f, 0), D3D_OK);
	EXPECT_NE(state->lastTarget.colorTexture, kInvalidTexture);

	ASSERT_EQ(device->Present(nullptr, nullptr, nullptr, nullptr), D3D_OK);
	EXPECT_EQ(state->presentCount, 1U);

	pp.BackBufferWidth = 1280;
	pp.BackBufferHeight = 720;
	ASSERT_EQ(device->Reset(&pp), D3D_OK);
	EXPECT_EQ(state->resetCount, 1U);

	// Unbind device-held resources first (as D3D8 applications do) to break device<->resource cycles.
	ASSERT_EQ(device->SetTexture(0, nullptr), D3D_OK);
	ASSERT_EQ(device->SetStreamSource(0, nullptr, 0), D3D_OK);
	ASSERT_EQ(device->SetIndices(nullptr, 0), D3D_OK);
	ASSERT_EQ(device->SetRenderTarget(nullptr, nullptr), D3D_OK);

	// Release everything cleanly
	rt->Release();
	ib->Release();
	vb->Release();
	tex->Release();
	device->Release();
	EXPECT_TRUE(state->deviceDestroyed);
	EXPECT_TRUE(state->liveTextures.empty());
	d3d8->Release();
}

TEST(D3D8FrontendTest, GpuFixedFunctionFastPathBuffersAndUniforms)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 800;
	pp.BackBufferHeight = 600;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	struct LitVertex { float x, y, z, nx, ny, nz; DWORD color; float u, v; };
	const DWORD fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1;

	IDirect3DVertexBuffer8 *vb = nullptr;
	ASSERT_EQ(device->CreateVertexBuffer(sizeof(LitVertex) * 14, D3DUSAGE_DYNAMIC, fvf, D3DPOOL_DEFAULT, &vb), D3D_OK);
	BYTE *vbPtr = nullptr;
	ASSERT_EQ(vb->Lock(0, 0, &vbPtr, D3DLOCK_DISCARD), D3D_OK);
	std::memset(vbPtr, 0, sizeof(LitVertex) * 14);
	ASSERT_EQ(vb->Unlock(), D3D_OK);
	ASSERT_EQ(state->liveBuffers.size(), 1U);
	const BufferHandle vbHandle = state->liveBuffers.begin()->first;
	EXPECT_EQ(state->liveBuffers[vbHandle].desc.usage, GfxBufferUsage::Dynamic);
	EXPECT_EQ(state->liveBuffers[vbHandle].lastUpdateMode, GfxBufferUpdateMode::Discard);
	EXPECT_EQ(state->liveBuffers[vbHandle].updateCount, 1U);

	// Subsequent NOOVERWRITE partial lock uses NoOverwrite update mode
	ASSERT_EQ(vb->Lock(sizeof(LitVertex), sizeof(LitVertex), &vbPtr, D3DLOCK_NOOVERWRITE), D3D_OK);
	ASSERT_EQ(vb->Unlock(), D3D_OK);
	EXPECT_EQ(state->liveBuffers[vbHandle].lastUpdateMode, GfxBufferUpdateMode::NoOverwrite);
	EXPECT_EQ(state->liveBuffers[vbHandle].updateCount, 2U);

	// READONLY lock must not trigger GPU upload
	ASSERT_EQ(vb->Lock(0, 0, &vbPtr, D3DLOCK_READONLY), D3D_OK);
	ASSERT_EQ(vb->Unlock(), D3D_OK);
	EXPECT_EQ(state->liveBuffers[vbHandle].updateCount, 2U);

	IDirect3DIndexBuffer8 *ib = nullptr;
	ASSERT_EQ(device->CreateIndexBuffer(sizeof(uint16_t) * 4, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib), D3D_OK);
	BYTE *ibPtr = nullptr;
	ASSERT_EQ(ib->Lock(0, 0, &ibPtr, 0), D3D_OK);
	const std::array<uint16_t, 4> indices = { 0, 1, 2, 3 };
	std::memcpy(ibPtr, indices.data(), sizeof(indices));
	ASSERT_EQ(ib->Unlock(), D3D_OK);

	D3DMATRIX world = {};
	world.m[0][0] = 2.0f; world.m[1][1] = 2.0f; world.m[2][2] = 2.0f; world.m[3][3] = 1.0f;
	world.m[3][0] = 5.0f;
	ASSERT_EQ(device->SetTransform(D3DTS_WORLD, &world), D3D_OK);

	D3DLIGHT8 dirLight = {};
	dirLight.Type = D3DLIGHT_DIRECTIONAL;
	dirLight.Direction = { 0.0f, -1.0f, 0.0f };
	dirLight.Diffuse = { 0.8f, 0.7f, 0.6f, 1.0f };
	ASSERT_EQ(device->SetLight(0, &dirLight), D3D_OK);
	ASSERT_EQ(device->LightEnable(0, TRUE), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_SPECULARENABLE, TRUE), D3D_OK);

	ASSERT_EQ(device->SetStreamSource(0, vb, sizeof(LitVertex)), D3D_OK);
	ASSERT_EQ(device->SetIndices(ib, 10), D3D_OK);
	ASSERT_EQ(device->SetVertexShader(fvf), D3D_OK);

	// Indexed TriangleStrip goes through drawGpuBuffers with preserved strip topology & baseVertex
	ASSERT_EQ(device->DrawIndexedPrimitive(D3DPT_TRIANGLESTRIP, 0, 4, 0, 2), D3D_OK);
	EXPECT_TRUE(state->drawCalls.empty());
	ASSERT_EQ(state->gpuDrawCalls.size(), 1U);
	const GfxGpuDrawDesc &gpuDraw = state->gpuDrawCalls[0].desc;
	const GfxVertexUniforms &vu = state->gpuDrawCalls[0].vertexUniformsSnapshot;
	EXPECT_EQ(gpuDraw.pipeline.topology, GfxPrimitiveTopology::TriangleStrip);
	EXPECT_EQ(gpuDraw.vertexLayout.fvfKey, fvf);
	EXPECT_EQ(gpuDraw.vertexLayout.stride, sizeof(LitVertex));
	EXPECT_EQ(gpuDraw.baseVertex, 10);
	EXPECT_EQ(gpuDraw.indexCount, 4U);
	EXPECT_FLOAT_EQ(vu.worldViewProj[0], 2.0f);
	EXPECT_FLOAT_EQ(vu.worldViewProj[12], 5.0f);
	EXPECT_EQ(vu.specularEnable, 1U);
	EXPECT_EQ(gpuDraw.bindings.uniforms.specularEnable, 1U);
	EXPECT_EQ(vu.lights[0].enabled, 1U);
	EXPECT_FLOAT_EQ(vu.lights[0].diffuse[0], 0.8f);

	// DrawPrimitiveUP now also uses the GPU fixed-function scratch ring seamlessly
	const LitVertex upVert = { 1.0f, 2.0f, 3.0f, 0.0f, 1.0f, 0.0f, 0xFFFFFFFFU, 0.5f, 0.5f };
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_POINTLIST, 1, &upVert, sizeof(LitVertex)), D3D_OK);
	EXPECT_TRUE(state->drawCalls.empty());
	ASSERT_EQ(state->gpuDrawCalls.size(), 2U);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.pipeline.topology, GfxPrimitiveTopology::PointList);

	ASSERT_EQ(device->SetStreamSource(0, nullptr, 0), D3D_OK);
	ASSERT_EQ(device->SetIndices(nullptr, 0), D3D_OK);
	ib->Release();
	vb->Release();
	device->Release();
	EXPECT_TRUE(state->deviceDestroyed);
	EXPECT_TRUE(state->liveBuffers.empty());
	d3d8->Release();
}

TEST(D3D8FrontendTest, RefreshesAdapterCapabilitiesAfterCreateDeviceForS3TC)
{
	auto state = std::make_shared<MockState>();
	state->supportsBCCompression = false;
	state->enableBCInCreateDevice = true;

	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 800;
	pp.BackBufferHeight = 600;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	IDirect3DTexture8 *tex = nullptr;
	ASSERT_EQ(device->CreateTexture(4, 4, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &tex), D3D_OK);
	D3DLOCKED_RECT locked = {};
	ASSERT_EQ(tex->LockRect(0, &locked, nullptr, 0), D3D_OK);
	std::memset(locked.pBits, 0xAB, 8);
	ASSERT_EQ(tex->UnlockRect(0), D3D_OK);
	tex->PreLoad();

	ASSERT_EQ(state->liveTextures.size(), 1U);
	const MockTextureRecord &record = state->liveTextures.begin()->second;
	EXPECT_EQ(record.desc.format, GfxPixelFormat::BC1RGBAUnorm);

	tex->Release();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, StateBlockRecordApplyCaptureAndDelete)
{
	auto state = std::make_shared<MockState>();
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	ASSERT_EQ(device->SetRenderState(D3DRS_ZBIAS, 2), D3D_OK);
	ASSERT_EQ(device->BeginStateBlock(), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_ZBIAS, 9), D3D_OK);
	DWORD liveZBias = 0;
	ASSERT_EQ(device->GetRenderState(D3DRS_ZBIAS, &liveZBias), D3D_OK);
	EXPECT_EQ(liveZBias, 2u); // Recording must not mutate live state

	DWORD token = 0;
	ASSERT_EQ(device->EndStateBlock(&token), D3D_OK);
	ASSERT_NE(token, 0u);

	ASSERT_EQ(device->ApplyStateBlock(token), D3D_OK);
	ASSERT_EQ(device->GetRenderState(D3DRS_ZBIAS, &liveZBias), D3D_OK);
	EXPECT_EQ(liveZBias, 9u);

	ASSERT_EQ(device->SetRenderState(D3DRS_ZBIAS, 4), D3D_OK);
	ASSERT_EQ(device->CaptureStateBlock(token), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_ZBIAS, 1), D3D_OK);
	ASSERT_EQ(device->ApplyStateBlock(token), D3D_OK);
	ASSERT_EQ(device->GetRenderState(D3DRS_ZBIAS, &liveZBias), D3D_OK);
	EXPECT_EQ(liveZBias, 4u);

	ASSERT_EQ(device->DeleteStateBlock(token), D3D_OK);
	EXPECT_EQ(device->ApplyStateBlock(token), D3DERR_INVALIDCALL);

	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, DynamicBuffersUseZeroCopyDirectMap)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	state->supportsDirectMap = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	IDirect3DVertexBuffer8 *vb = nullptr;
	ASSERT_EQ(device->CreateVertexBuffer(64, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFVF_XYZ, D3DPOOL_DEFAULT, &vb), D3D_OK);
	BYTE *vbPtr = nullptr;
	ASSERT_EQ(vb->Lock(0, 64, &vbPtr, D3DLOCK_DISCARD), D3D_OK);
	ASSERT_NE(vbPtr, nullptr);
	vbPtr[0] = 0x5Au;
	ASSERT_EQ(vb->Unlock(), D3D_OK);

	IDirect3DIndexBuffer8 *ib = nullptr;
	ASSERT_EQ(device->CreateIndexBuffer(12, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib), D3D_OK);
	BYTE *ibPtr = nullptr;
	ASSERT_EQ(ib->Lock(0, 12, &ibPtr, D3DLOCK_NOOVERWRITE), D3D_OK);
	ASSERT_NE(ibPtr, nullptr);
	ibPtr[2] = 0xA5u;
	ASSERT_EQ(ib->Unlock(), D3D_OK);

	ASSERT_EQ(state->liveBuffers.size(), 2U);
	for (const auto &kv : state->liveBuffers)
	{
		EXPECT_EQ(kv.second.updateCount, 0U);
		EXPECT_EQ(kv.second.mapCount, 1U);
		EXPECT_EQ(kv.second.unmapCount, 1U);
		EXPECT_FALSE(kv.second.mapped);
	}
	EXPECT_EQ(state->liveBuffers.at(1).data[0], 0x5Au);
	EXPECT_EQ(state->liveBuffers.at(2).data[2], 0xA5u);

	ib->Release();
	vb->Release();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, UserPointerDrawsUseGpuPathWhenSupported)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	struct PosVertex { float x, y, z; };
	const std::array<PosVertex, 4> verts = {{
		{ 0.0f, 0.0f, 0.0f },
		{ 1.0f, 0.0f, 0.0f },
		{ 1.0f, 1.0f, 0.0f },
		{ 0.0f, 1.0f, 0.0f },
	}};
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZ), D3D_OK);

	// 1) DrawPrimitiveUP TriangleStrip
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts.data(), sizeof(PosVertex)), D3D_OK);
	// 2) DrawPrimitiveUP TriangleFan -> TriangleList with 6 generated indices
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, verts.data(), sizeof(PosVertex)), D3D_OK);
	// 3) DrawIndexedPrimitiveUP with minVertexIndex > 0 and TriangleFan
	const std::array<uint16_t, 4> fanIndices = { 10, 11, 12, 13 };
	ASSERT_EQ(device->DrawIndexedPrimitiveUP(
		D3DPT_TRIANGLEFAN, 10, 4, 2, fanIndices.data(), D3DFMT_INDEX16, verts.data(), sizeof(PosVertex)), D3D_OK);

	EXPECT_TRUE(state->drawCalls.empty());
	ASSERT_EQ(state->gpuDrawCalls.size(), 3U);
	EXPECT_EQ(state->gpuDrawCalls[0].desc.pipeline.topology, GfxPrimitiveTopology::TriangleStrip);
	EXPECT_EQ(state->gpuDrawCalls[0].desc.vertexCount, 4U);
	EXPECT_EQ(state->gpuDrawCalls[0].desc.indexBuffer, kInvalidBuffer);

	EXPECT_EQ(state->gpuDrawCalls[1].desc.pipeline.topology, GfxPrimitiveTopology::TriangleList);
	EXPECT_NE(state->gpuDrawCalls[1].desc.indexBuffer, kInvalidBuffer);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.indexFormat, GfxIndexFormat::UInt32);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.indexCount, 6U);

	EXPECT_EQ(state->gpuDrawCalls[2].desc.pipeline.topology, GfxPrimitiveTopology::TriangleList);
	EXPECT_NE(state->gpuDrawCalls[2].desc.indexBuffer, kInvalidBuffer);
	EXPECT_EQ(state->gpuDrawCalls[2].desc.indexFormat, GfxIndexFormat::UInt32);
	EXPECT_EQ(state->gpuDrawCalls[2].desc.indexCount, 6U);
	// Normalized indices from {10,11,12,13} with minVertexIndex=10 must be {0,1,2, 0,2,3}
	const auto &ibData = state->liveBuffers.at(state->gpuDrawCalls[2].desc.indexBuffer).data;
	std::array<uint32_t, 6> unpacked = {};
	std::memcpy(unpacked.data(), ibData.data(), sizeof(unpacked));
	EXPECT_EQ(unpacked, (std::array<uint32_t, 6>{ 0u, 1u, 2u, 0u, 2u, 3u }));

	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, TriangleFanBufferDrawsUseGpuPath)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	struct PosVertex { float x, y, z; };
	IDirect3DVertexBuffer8 *vb = nullptr;
	ASSERT_EQ(device->CreateVertexBuffer(sizeof(PosVertex) * 4, 0, D3DFVF_XYZ, D3DPOOL_MANAGED, &vb), D3D_OK);
	BYTE *vbPtr = nullptr;
	ASSERT_EQ(vb->Lock(0, 0, &vbPtr, 0), D3D_OK);
	std::memset(vbPtr, 0, sizeof(PosVertex) * 4);
	ASSERT_EQ(vb->Unlock(), D3D_OK);

	IDirect3DIndexBuffer8 *ib = nullptr;
	ASSERT_EQ(device->CreateIndexBuffer(sizeof(uint16_t) * 4, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib), D3D_OK);
	BYTE *ibPtr = nullptr;
	ASSERT_EQ(ib->Lock(0, 0, &ibPtr, 0), D3D_OK);
	const std::array<uint16_t, 4> fanIdx = { 0, 1, 2, 3 };
	std::memcpy(ibPtr, fanIdx.data(), sizeof(fanIdx));
	ASSERT_EQ(ib->Unlock(), D3D_OK);

	ASSERT_EQ(device->SetStreamSource(0, vb, sizeof(PosVertex)), D3D_OK);
	ASSERT_EQ(device->SetIndices(ib, 0), D3D_OK);
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZ), D3D_OK);

	ASSERT_EQ(device->DrawPrimitive(D3DPT_TRIANGLEFAN, 0, 2), D3D_OK);
	ASSERT_EQ(device->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN, 0, 4, 0, 2), D3D_OK);

	EXPECT_TRUE(state->drawCalls.empty());
	ASSERT_EQ(state->gpuDrawCalls.size(), 2U);
	EXPECT_EQ(state->gpuDrawCalls[0].desc.pipeline.topology, GfxPrimitiveTopology::TriangleList);
	EXPECT_EQ(state->gpuDrawCalls[0].desc.indexCount, 6U);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.pipeline.topology, GfxPrimitiveTopology::TriangleList);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.indexCount, 6U);

	ib->Release();
	vb->Release();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, RenderStateFilteringAndGranularVertexUniformDirty)
{
	namespace PerfStats = GeneralsX::Diagnostics::PerfStats;
	PerfStats::resetForTesting();
	PerfStats::enable();

	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	struct PosVertex { float x, y, z; };
	const PosVertex v = { 0.0f, 0.0f, 0.0f };
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZ), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_POINTLIST, 1, &v, sizeof(PosVertex)), D3D_OK);
	ASSERT_EQ(state->gpuDrawCalls.size(), 1U);
	const uint32_t v0 = state->gpuDrawCalls[0].vertexUniformsSnapshot.version;

	// Pixel-only render states must NOT bump vertex uniform version.
	ASSERT_EQ(device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE), D3D_OK);
	// Redundant writes must be skipped.
	ASSERT_EQ(device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE), D3D_OK);

	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_POINTLIST, 1, &v, sizeof(PosVertex)), D3D_OK);
	ASSERT_EQ(state->gpuDrawCalls.size(), 2U);
	EXPECT_EQ(state->gpuDrawCalls[1].vertexUniformsSnapshot.version, v0);

	// Vertex-affecting render state MUST bump vertex uniform version.
	ASSERT_EQ(device->SetRenderState(D3DRS_FOGENABLE, TRUE), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_POINTLIST, 1, &v, sizeof(PosVertex)), D3D_OK);
	ASSERT_EQ(state->gpuDrawCalls.size(), 3U);
	EXPECT_GT(state->gpuDrawCalls[2].vertexUniformsSnapshot.version, v0);
	const uint32_t v1 = state->gpuDrawCalls[2].vertexUniformsSnapshot.version;

	// Transform change MUST bump vertex uniform version.
	D3DMATRIX mat = {};
	mat.m[0][0] = mat.m[1][1] = mat.m[2][2] = mat.m[3][3] = 1.0f;
	mat.m[3][0] = 3.0f;
	ASSERT_EQ(device->SetTransform(D3DTS_WORLD, &mat), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_POINTLIST, 1, &v, sizeof(PosVertex)), D3D_OK);
	EXPECT_GT(state->gpuDrawCalls[3].vertexUniformsSnapshot.version, v1);

	const uint32_t v2 = state->gpuDrawCalls[3].vertexUniformsSnapshot.version;
	// Redundant transform write must NOT bump version.
	ASSERT_EQ(device->SetTransform(D3DTS_WORLD, &mat), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_POINTLIST, 1, &v, sizeof(PosVertex)), D3D_OK);
	EXPECT_EQ(state->gpuDrawCalls[4].vertexUniformsSnapshot.version, v2);

	const PerfStats::Snapshot snap = PerfStats::getCurrentWindowSnapshot();
	EXPECT_EQ(snap.setRenderStateCalls, 6U);
	EXPECT_EQ(snap.setRenderStateSkipped, 2U);
	EXPECT_EQ(snap.vertexUniformRebuilds, 3U);
	EXPECT_EQ(snap.drawCalls, 5U);
	EXPECT_EQ(snap.upDrawCalls, 5U);

	PerfStats::disable();
	PerfStats::resetForTesting();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, UpDrawsSubAllocateRingAndResetOnPresent)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	struct PosVertex { float x, y, z; };
	const std::array<PosVertex, 3> tri = { { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } } };
	const std::array<uint16_t, 3> idx = { 0, 1, 2 };
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZ), D3D_OK);

	// First UP draw in frame uses Discard at offset 0.
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(PosVertex)), D3D_OK);
	ASSERT_EQ(state->gpuDrawCalls.size(), 1U);
	const BufferHandle upVb = state->gpuDrawCalls[0].desc.vertexBuffer;
	EXPECT_EQ(state->gpuDrawCalls[0].desc.vertexOffsetBytes, 0U);
	EXPECT_EQ(state->liveBuffers[upVb].lastUpdateMode, GfxBufferUpdateMode::Discard);

	// Second UP draw in same frame uses NoOverwrite at 16-byte aligned offset > 0.
	ASSERT_EQ(device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, 3, 1, idx.data(), D3DFMT_INDEX16, tri.data(), sizeof(PosVertex)), D3D_OK);
	ASSERT_EQ(state->gpuDrawCalls.size(), 2U);
	const BufferHandle upIb = state->gpuDrawCalls[1].desc.indexBuffer;
	EXPECT_EQ(state->gpuDrawCalls[1].desc.vertexBuffer, upVb);
	EXPECT_GT(state->gpuDrawCalls[1].desc.vertexOffsetBytes, 0U);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.vertexOffsetBytes % 16U, 0U);
	EXPECT_EQ(state->liveBuffers[upVb].lastUpdateMode, GfxBufferUpdateMode::NoOverwrite);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.indexStart, 0U);
	EXPECT_EQ(state->liveBuffers[upIb].lastUpdateMode, GfxBufferUpdateMode::Discard);

	// Third indexed UP draw advances indexStart with NoOverwrite.
	ASSERT_EQ(device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, 3, 1, idx.data(), D3DFMT_INDEX16, tri.data(), sizeof(PosVertex)), D3D_OK);
	ASSERT_EQ(state->gpuDrawCalls.size(), 3U);
	EXPECT_GT(state->gpuDrawCalls[2].desc.indexStart, 0U);
	EXPECT_EQ(state->liveBuffers[upIb].lastUpdateMode, GfxBufferUpdateMode::NoOverwrite);

	// Present resets the ring so next frame starts with Discard at offset 0.
	ASSERT_EQ(device->Present(nullptr, nullptr, nullptr, nullptr), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(PosVertex)), D3D_OK);
	ASSERT_EQ(state->gpuDrawCalls.size(), 4U);
	EXPECT_EQ(state->gpuDrawCalls[3].desc.vertexOffsetBytes, 0U);
	EXPECT_EQ(state->liveBuffers[upVb].lastUpdateMode, GfxBufferUpdateMode::Discard);

	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, PerfStatsDisabledNoOpAndCsvOutput)
{
	namespace PerfStats = GeneralsX::Diagnostics::PerfStats;
	PerfStats::resetForTesting();
	PerfStats::disable();

	PerfStats::incDrawCall();
	PerfStats::incUpDrawCall();
	PerfStats::addSkinRenderNs(12345U);
	PerfStats::addRigidRenderNs(23456U);
	PerfStats::addParticlesNs(34567U);
	PerfStats::addTreeShadowNs(45678U);
	PerfStats::addProjShadowNs(56789U);
	PerfStats::addSleepyUpdatesNs(11111U);
	PerfStats::addAiUpdateNs(22222U);
	PerfStats::addPartitionUpdateNs(33333U);
	PerfStats::addPathfindNs(44444U);
	PerfStats::incPathfindCall();
	PerfStats::addPartitionQueryNs(55555U);
	PerfStats::incPartitionQueryCall();
	PerfStats::addVolShadowNs(66666U);
	PerfStats::addTerrainNs(77777U);
	PerfStats::addWaterNs(88888U);
	PerfStats::addPostProcNs(99999U);
	PerfStats::addSortingNs(111111U);
	PerfStats::addUi2dNs(222222U);
	PerfStats::addInstancedDraw(5U);
	PerfStats::endFrame(16667U);
	PerfStats::Snapshot disabledSnap = PerfStats::getCurrentWindowSnapshot();
	EXPECT_EQ(disabledSnap.drawCalls, 0U);
	EXPECT_EQ(disabledSnap.upDrawCalls, 0U);
	EXPECT_EQ(disabledSnap.frames, 0U);
	EXPECT_EQ(disabledSnap.skinRenderNs, 0U);
	EXPECT_EQ(disabledSnap.rigidRenderNs, 0U);
	EXPECT_EQ(disabledSnap.particlesNs, 0U);
	EXPECT_EQ(disabledSnap.treeShadowNs, 0U);
	EXPECT_EQ(disabledSnap.projShadowNs, 0U);
	EXPECT_EQ(disabledSnap.sleepyUpdatesNs, 0U);
	EXPECT_EQ(disabledSnap.aiUpdateNs, 0U);
	EXPECT_EQ(disabledSnap.partitionUpdateNs, 0U);
	EXPECT_EQ(disabledSnap.pathfindNs, 0U);
	EXPECT_EQ(disabledSnap.pathfindCalls, 0U);
	EXPECT_EQ(disabledSnap.partitionQueryNs, 0U);
	EXPECT_EQ(disabledSnap.partitionQueryCalls, 0U);
	EXPECT_EQ(disabledSnap.volShadowNs, 0U);
	EXPECT_EQ(disabledSnap.terrainNs, 0U);
	EXPECT_EQ(disabledSnap.waterNs, 0U);
	EXPECT_EQ(disabledSnap.postProcNs, 0U);
	EXPECT_EQ(disabledSnap.sortingNs, 0U);
	EXPECT_EQ(disabledSnap.ui2dNs, 0U);
	EXPECT_EQ(disabledSnap.instancedDraws, 0U);
	EXPECT_EQ(disabledSnap.instancedInstances, 0U);

	const std::string csvPath =
		(std::filesystem::temp_directory_path() / "generalsx_perfstats_unit_test.csv").string();
	std::remove(csvPath.c_str());
	PerfStats::enable(csvPath.c_str());
	PerfStats::incDrawCall();
	PerfStats::incDrawCall();
	PerfStats::incAudioCacheHit();
	PerfStats::incAudioDecode();
	PerfStats::addSkinRenderNs(2000000U);
	PerfStats::addPathfindNs(4000000U);
	PerfStats::incPathfindCall();
	PerfStats::addPartitionQueryNs(1000000U);
	PerfStats::incPartitionQueryCall();
	PerfStats::incPartitionQueryCall();
	const PerfStats::Snapshot enabledSnap = PerfStats::getCurrentWindowSnapshot();
	EXPECT_EQ(enabledSnap.skinRenderNs, 2000000U);
	EXPECT_EQ(enabledSnap.pathfindNs, 4000000U);
	EXPECT_EQ(enabledSnap.pathfindCalls, 1U);
	EXPECT_EQ(enabledSnap.partitionQueryNs, 1000000U);
	EXPECT_EQ(enabledSnap.partitionQueryCalls, 2U);
	PerfStats::endFrame(10000U);
	PerfStats::endFrame(20000U);
	PerfStats::flushNow();
	PerfStats::disable();

	FILE *fp = std::fopen(csvPath.c_str(), "r");
	ASSERT_NE(fp, nullptr);
	char buf[2048] = {};
	const size_t n = std::fread(buf, 1, sizeof(buf) - 1, fp);
	std::fclose(fp);
	std::remove(csvPath.c_str());
	ASSERT_GT(n, 0U);
	const std::string content(buf, n);
	EXPECT_NE(content.find("draws_total"), std::string::npos);
	EXPECT_NE(content.find("skin_render_ms"), std::string::npos);
	EXPECT_NE(content.find("pathfind_ms"), std::string::npos);
	EXPECT_NE(content.find("pathfind_calls"), std::string::npos);
	EXPECT_NE(content.find("part_query_ms"), std::string::npos);
	EXPECT_NE(content.find("part_query_calls"), std::string::npos);
	EXPECT_NE(content.find("vol_shadow_ms"), std::string::npos);
	EXPECT_NE(content.find("terrain_ms"), std::string::npos);
	EXPECT_NE(content.find("water_ms"), std::string::npos);
	EXPECT_NE(content.find("postproc_ms"), std::string::npos);
	EXPECT_NE(content.find("sorting_ms"), std::string::npos);
	EXPECT_NE(content.find("ui_2d_ms"), std::string::npos);
	EXPECT_NE(content.find("instanced_draws"), std::string::npos);
	EXPECT_NE(content.find("instanced_instances"), std::string::npos);
	EXPECT_NE(content.find(",2,"), std::string::npos);

	PerfStats::resetForTesting();
}

TEST(D3D8FrontendTest, GpuInstancingHookRoutesAndFallsBackCleanly)
{
	namespace PerfStats = GeneralsX::Diagnostics::PerfStats;
	PerfStats::resetForTesting();
	PerfStats::enable(nullptr);

	// Disabled when backend does not advertise supportsGpuInstancing.
	{
		auto state = std::make_shared<MockState>();
		state->supportsGpuFixedFunction = true;
		state->supportsGpuInstancing = false;
		IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
		ASSERT_NE(d3d8, nullptr);
		D3DPRESENT_PARAMETERS pp = {};
		pp.BackBufferWidth = 640;
		pp.BackBufferHeight = 480;
		pp.BackBufferFormat = D3DFMT_X8R8G8B8;
		pp.AutoDepthStencilFormat = D3DFMT_D24S8;
		pp.Windowed = TRUE;
		IDirect3DDevice8 *device = nullptr;
		ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);
		EXPECT_FALSE(GeneralsX::Graphics::supportsGpuInstancing(device));
		EXPECT_FALSE(GeneralsX::Graphics::supportsGpuInstancing(reinterpret_cast<void *>(0x1234)));
		device->Release();
		d3d8->Release();
	}

	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	state->supportsGpuInstancing = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;
	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	EXPECT_TRUE(GeneralsX::Graphics::supportsGpuInstancing(device));
	EXPECT_FALSE(GeneralsX::Graphics::supportsGpuInstancing(reinterpret_cast<void *>(0x1234)));

	struct PosNormVertex { float x, y, z, nx, ny, nz; };
	IDirect3DVertexBuffer8 *vb = nullptr;
	ASSERT_EQ(device->CreateVertexBuffer(sizeof(PosNormVertex) * 4, D3DUSAGE_WRITEONLY, D3DFVF_XYZ | D3DFVF_NORMAL, D3DPOOL_MANAGED, &vb), D3D_OK);
	BYTE *vbPtr = nullptr;
	ASSERT_EQ(vb->Lock(0, 0, &vbPtr, 0), D3D_OK);
	std::memset(vbPtr, 0, sizeof(PosNormVertex) * 4);
	ASSERT_EQ(vb->Unlock(), D3D_OK);

	IDirect3DIndexBuffer8 *ib = nullptr;
	ASSERT_EQ(device->CreateIndexBuffer(sizeof(uint16_t) * 6, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib), D3D_OK);
	BYTE *ibPtr = nullptr;
	ASSERT_EQ(ib->Lock(0, 0, &ibPtr, 0), D3D_OK);
	const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
	std::memcpy(ibPtr, indices, sizeof(indices));
	ASSERT_EQ(ib->Unlock(), D3D_OK);

	ASSERT_EQ(device->SetStreamSource(0, vb, sizeof(PosNormVertex)), D3D_OK);
	ASSERT_EQ(device->SetIndices(ib, 0), D3D_OK);
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZ | D3DFVF_NORMAL), D3D_OK);

	std::array<GeneralsX::Graphics::RigidInstanceMatrix, 3> instances = { {
		{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } },
		{ { 1, 0, 0, 5 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } },
		{ { 1, 0, 0, 10 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } }
	} };

	EXPECT_TRUE(GeneralsX::Graphics::drawIndexedInstanced(
		device, D3DPT_TRIANGLELIST, 0, 4, 0, 2, instances.data(), static_cast<uint32_t>(instances.size())));
	ASSERT_EQ(state->gpuDrawCalls.size(), 1U);
	EXPECT_EQ(state->gpuDrawCalls[0].desc.instanceCount, 3U);
	EXPECT_NE(state->gpuDrawCalls[0].desc.instanceData, nullptr);
	EXPECT_EQ(state->gpuDrawCalls[0].desc.pipeline.topology, GfxPrimitiveTopology::TriangleList);

	EXPECT_TRUE(GeneralsX::Graphics::drawIndexedInstanced(
		device, D3DPT_TRIANGLESTRIP, 0, 4, 0, 2, instances.data(), 2U));
	ASSERT_EQ(state->gpuDrawCalls.size(), 2U);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.instanceCount, 2U);
	EXPECT_EQ(state->gpuDrawCalls[1].desc.pipeline.topology, GfxPrimitiveTopology::TriangleStrip);

	const PerfStats::Snapshot snap = PerfStats::getCurrentWindowSnapshot();
	EXPECT_EQ(snap.instancedDraws, 2U);
	EXPECT_EQ(snap.instancedInstances, 5U);

	// With a non-identity affine D3DTS_VIEW, drawIndexedInstanced must premultiply each instance world matrix
	// into worldView matching SetTransform(D3DTS_WORLD) + worldView uniform bit-for-bit.
	D3DMATRIX viewMat = {};
	viewMat._11 = 0.8f;  viewMat._12 = 0.6f;  viewMat._13 = 0.0f;  viewMat._14 = 0.0f;
	viewMat._21 = -0.6f; viewMat._22 = 0.8f;  viewMat._23 = 0.0f;  viewMat._24 = 0.0f;
	viewMat._31 = 0.0f;  viewMat._32 = 0.0f;  viewMat._33 = 1.0f;  viewMat._34 = 0.0f;
	viewMat._41 = 12.5f; viewMat._42 = -7.25f; viewMat._43 = 33.0f; viewMat._44 = 1.0f;
	ASSERT_EQ(device->SetTransform(D3DTS_VIEW, &viewMat), D3D_OK);

	const GeneralsX::Graphics::RigidInstanceMatrix rotInst = {
		{ 0.0f, -1.0f, 0.0f, 4.0f },
		{ 1.0f,  0.0f, 0.0f, -2.0f },
		{ 0.0f,  0.0f, 2.0f, 9.5f }
	};
	// Singleton instances must fall back cleanly instead of routing through the instanced path.
	EXPECT_FALSE(GeneralsX::Graphics::drawIndexedInstanced(
		device, D3DPT_TRIANGLELIST, 0, 4, 0, 2, &rotInst, 1U));
	ASSERT_EQ(state->gpuDrawCalls.size(), 2U);

	const std::array<GeneralsX::Graphics::RigidInstanceMatrix, 2> rotPair = { {
		rotInst,
		{ { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f, 2.0f }, { 0.0f, 0.0f, 1.0f, 3.0f } }
	} };
	ASSERT_TRUE(GeneralsX::Graphics::drawIndexedInstanced(
		device, D3DPT_TRIANGLELIST, 0, 4, 0, 2, rotPair.data(), static_cast<uint32_t>(rotPair.size())));
	ASSERT_EQ(state->gpuDrawCalls.size(), 3U);
	ASSERT_EQ(state->gpuDrawCalls[2].instanceDataSnapshot.size(), 2U);

	D3DMATRIX instWorld = {};
	instWorld._11 = rotInst.row0[0]; instWorld._12 = rotInst.row1[0]; instWorld._13 = rotInst.row2[0]; instWorld._14 = 0.0f;
	instWorld._21 = rotInst.row0[1]; instWorld._22 = rotInst.row1[1]; instWorld._23 = rotInst.row2[1]; instWorld._24 = 0.0f;
	instWorld._31 = rotInst.row0[2]; instWorld._32 = rotInst.row1[2]; instWorld._33 = rotInst.row2[2]; instWorld._34 = 0.0f;
	instWorld._41 = rotInst.row0[3]; instWorld._42 = rotInst.row1[3]; instWorld._43 = rotInst.row2[3]; instWorld._44 = 1.0f;
	ASSERT_EQ(device->SetTransform(D3DTS_WORLD, &instWorld), D3D_OK);
	ASSERT_EQ(device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 4, 0, 2), D3D_OK);
	ASSERT_EQ(state->gpuDrawCalls.size(), 4U);

	const float *wv = state->gpuDrawCalls[3].vertexUniformsSnapshot.worldView;
	const GfxRigidInstanceData &got = state->gpuDrawCalls[2].instanceDataSnapshot[0];
	EXPECT_EQ(got.row0[0], wv[0]);  EXPECT_EQ(got.row0[1], wv[4]);  EXPECT_EQ(got.row0[2], wv[8]);  EXPECT_EQ(got.row0[3], wv[12]);
	EXPECT_EQ(got.row1[0], wv[1]);  EXPECT_EQ(got.row1[1], wv[5]);  EXPECT_EQ(got.row1[2], wv[9]);  EXPECT_EQ(got.row1[3], wv[13]);
	EXPECT_EQ(got.row2[0], wv[2]);  EXPECT_EQ(got.row2[1], wv[6]);  EXPECT_EQ(got.row2[2], wv[10]); EXPECT_EQ(got.row2[3], wv[14]);

	// Enabled clip planes require world-space positions and must fall back cleanly.
	ASSERT_EQ(device->SetRenderState(D3DRS_CLIPPLANEENABLE, 1U), D3D_OK);
	EXPECT_FALSE(GeneralsX::Graphics::drawIndexedInstanced(
		device, D3DPT_TRIANGLELIST, 0, 4, 0, 2, instances.data(), 2U));
	ASSERT_EQ(device->SetRenderState(D3DRS_CLIPPLANEENABLE, 0U), D3D_OK);

	// Custom programmable vertex shader must cleanly fall back (return false).
	const DWORD decl[] = { D3DVSD_STREAM(0), D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3), D3DVSD_END() };
	const DWORD vsCode[] = { 0xFFFE0101U, 0x0000FFFFU };
	DWORD vsHandle = 0;
	if (SUCCEEDED(device->CreateVertexShader(decl, vsCode, &vsHandle, 0)))
	{
		ASSERT_EQ(device->SetVertexShader(vsHandle), D3D_OK);
		EXPECT_FALSE(GeneralsX::Graphics::drawIndexedInstanced(
			device, D3DPT_TRIANGLELIST, 0, 4, 0, 2, instances.data(), 2U));
		ASSERT_EQ(device->DeleteVertexShader(vsHandle), D3D_OK);
	}

	ASSERT_EQ(device->SetStreamSource(0, nullptr, 0), D3D_OK);
	ASSERT_EQ(device->SetIndices(nullptr, 0), D3D_OK);
	ib->Release();
	vb->Release();
	EXPECT_EQ(device->Release(), 0U);
	d3d8->Release();
	EXPECT_FALSE(GeneralsX::Graphics::supportsGpuInstancing(device));
	PerfStats::disable();
	PerfStats::resetForTesting();
}

TEST(D3D8FrontendTest, GpuBillboardHookRoutesAndRespectsEnvAndFallbacks)
{
	namespace PerfStats = GeneralsX::Diagnostics::PerfStats;
	PerfStats::resetForTesting();
	PerfStats::enable(nullptr);

	// Disabled when backend does not advertise supportsGpuBillboardInstancing.
	{
		auto state = std::make_shared<MockState>();
		state->supportsGpuFixedFunction = true;
		state->supportsGpuBillboardInstancing = false;
		IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
		ASSERT_NE(d3d8, nullptr);
		D3DPRESENT_PARAMETERS pp = {};
		pp.BackBufferWidth = 640;
		pp.BackBufferHeight = 480;
		pp.BackBufferFormat = D3DFMT_X8R8G8B8;
		pp.AutoDepthStencilFormat = D3DFMT_D24S8;
		pp.Windowed = TRUE;
		IDirect3DDevice8 *device = nullptr;
		ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);
		EXPECT_FALSE(GeneralsX::Graphics::supportsGpuBillboardInstancing(device));
		EXPECT_EQ(device->Release(), 0U);
		d3d8->Release();
	}

	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	state->supportsGpuBillboardInstancing = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);
	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;
	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	EXPECT_TRUE(GeneralsX::Graphics::supportsGpuBillboardInstancing(device));

	std::array<GeneralsX::Graphics::BillboardInstance, 2> billboards = { {
		{ { 0.0f, 1.0f, -10.0f }, 0xFFFFFFFFu, { 0.0f, 0.0f, 1.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } },
		{ { 2.0f, 3.0f, -12.0f }, 0x80FF8040u, { 0.0f, 0.0f, 0.5f, 0.5f }, { 0.5f, 0.5f, -0.5f, 0.5f } }
	} };

	EXPECT_TRUE(GeneralsX::Graphics::drawBillboardsInstanced(device, billboards.data(), 2u));
	ASSERT_EQ(state->billboardDrawCalls.size(), 1U);
	EXPECT_EQ(state->billboardDrawCalls[0].instanceCount, 2U);
	EXPECT_EQ(state->billboardDrawCalls[0].pipeline.topology, GfxPrimitiveTopology::TriangleList);

	const PerfStats::Snapshot snap = PerfStats::getCurrentWindowSnapshot();
	EXPECT_EQ(snap.billboardDraws, 1U);
	EXPECT_EQ(snap.billboardInstances, 2U);

	// Stage 0 texcoord generation / transform must cleanly fall back.
	ASSERT_EQ(device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 1U), D3D_OK);
	EXPECT_FALSE(GeneralsX::Graphics::drawBillboardsInstanced(device, billboards.data(), 2u));
	ASSERT_EQ(device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0U), D3D_OK);
	ASSERT_EQ(device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2), D3D_OK);
	EXPECT_FALSE(GeneralsX::Graphics::drawBillboardsInstanced(device, billboards.data(), 2u));
	ASSERT_EQ(device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE), D3D_OK);

	// Custom programmable VS must cleanly fall back.
	const DWORD decl[] = { D3DVSD_STREAM(0), D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3), D3DVSD_END() };
	const DWORD vsCode[] = { 0xFFFE0101U, 0x0000FFFFU };
	DWORD vsHandle = 0;
	if (SUCCEEDED(device->CreateVertexShader(decl, vsCode, &vsHandle, 0)))
	{
		ASSERT_EQ(device->SetVertexShader(vsHandle), D3D_OK);
		EXPECT_FALSE(GeneralsX::Graphics::drawBillboardsInstanced(device, billboards.data(), 2u));
		ASSERT_EQ(device->DeleteVertexShader(vsHandle), D3D_OK);
	}

	EXPECT_EQ(device->Release(), 0U);
	d3d8->Release();
	EXPECT_FALSE(GeneralsX::Graphics::supportsGpuBillboardInstancing(device));

	// Verify GENERALSX_DISABLE_GPU_PARTICLES=1 disables the capability hook.
#if defined(_WIN32)
	_putenv_s("GENERALSX_DISABLE_GPU_PARTICLES", "1");
#else
	setenv("GENERALSX_DISABLE_GPU_PARTICLES", "1", 1);
#endif
	GeneralsX::Graphics::resetGraphicsDriverStateForTesting();
	auto state2 = std::make_shared<MockState>();
	state2->supportsGpuFixedFunction = true;
	state2->supportsGpuBillboardInstancing = true;
	IDirect3D8 *d3d8Env = createD3D8Frontend(std::make_unique<MockGfxBackend>(state2));
	ASSERT_NE(d3d8Env, nullptr);
	IDirect3DDevice8 *devEnv = nullptr;
	ASSERT_EQ(d3d8Env->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &devEnv), D3D_OK);
	EXPECT_FALSE(GeneralsX::Graphics::supportsGpuBillboardInstancing(devEnv));
	EXPECT_EQ(devEnv->Release(), 0U);
	d3d8Env->Release();
#if defined(_WIN32)
	_putenv_s("GENERALSX_DISABLE_GPU_PARTICLES", "");
#else
	unsetenv("GENERALSX_DISABLE_GPU_PARTICLES");
#endif
	GeneralsX::Graphics::resetGraphicsDriverStateForTesting();

	PerfStats::disable();
	PerfStats::resetForTesting();
}

TEST(D3D8FrontendTest, PreTransformedDrawsSkip3DVertexUniformRebuilds)
{
	namespace PerfStats = GeneralsX::Diagnostics::PerfStats;
	PerfStats::resetForTesting();
	PerfStats::enable(nullptr);

	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 800;
	pp.BackBufferHeight = 600;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	struct XyzRhwVertex { float x, y, z, rhw, u, v; };
	const std::array<XyzRhwVertex, 3> tri = { {
		{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f },
		{ 100.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f },
		{ 0.0f, 100.0f, 0.0f, 1.0f, 0.0f, 1.0f }
	} };

	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(XyzRhwVertex)), D3D_OK);
	EXPECT_EQ(PerfStats::getCurrentWindowSnapshot().vertexUniformRebuilds, 1U);
	EXPECT_FLOAT_EQ(state->gpuDrawCalls[0].vertexUniformsSnapshot.viewport[2], 800.0f);
	EXPECT_FLOAT_EQ(state->gpuDrawCalls[0].vertexUniformsSnapshot.viewport[3], 600.0f);

	// 3D world matrix and light changes must NOT trigger a rebuild for XYZRHW draws.
	D3DMATRIX world = {};
	world._11 = world._22 = world._33 = world._44 = 1.0f;
	world._41 = 42.0f;
	ASSERT_EQ(device->SetTransform(D3DTS_WORLD, &world), D3D_OK);
	D3DLIGHT8 light = {};
	light.Type = D3DLIGHT_DIRECTIONAL;
	light.Diffuse = { 1.0f, 0.5f, 0.25f, 1.0f };
	ASSERT_EQ(device->SetLight(0, &light), D3D_OK);
	ASSERT_EQ(device->LightEnable(0, TRUE), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(XyzRhwVertex)), D3D_OK);
	EXPECT_EQ(PerfStats::getCurrentWindowSnapshot().vertexUniformRebuilds, 1U);

	// Viewport and TEXCOORDINDEX changes DO update pre-transformed uniforms.
	D3DVIEWPORT8 vp = { 10, 20, 640, 480, 0.0f, 1.0f };
	ASSERT_EQ(device->SetViewport(&vp), D3D_OK);
	ASSERT_EQ(device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 2U), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(XyzRhwVertex)), D3D_OK);
	EXPECT_EQ(PerfStats::getCurrentWindowSnapshot().vertexUniformRebuilds, 2U);
	EXPECT_FLOAT_EQ(state->gpuDrawCalls[2].vertexUniformsSnapshot.viewport[0], 10.0f);
	EXPECT_FLOAT_EQ(state->gpuDrawCalls[2].vertexUniformsSnapshot.viewport[2], 640.0f);
	EXPECT_EQ(state->gpuDrawCalls[2].vertexUniformsSnapshot.texCoordIndex[0], 2U);

	PerfStats::disable();
	PerfStats::resetForTesting();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, IncrementalVertexUniformDirtyUpdatesPreserveOtherFields)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	struct PosVertex { float x, y, z; };
	const std::array<PosVertex, 3> tri = { { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } } };

	D3DMATERIAL8 mat = {};
	mat.Diffuse = { 0.2f, 0.4f, 0.6f, 1.0f };
	ASSERT_EQ(device->SetMaterial(&mat), D3D_OK);

	D3DLIGHT8 light = {};
	light.Type = D3DLIGHT_DIRECTIONAL;
	light.Diffuse = { 0.9f, 0.8f, 0.7f, 1.0f };
	light.Direction = { 0.0f, -1.0f, 0.0f };
	ASSERT_EQ(device->SetLight(0, &light), D3D_OK);
	ASSERT_EQ(device->LightEnable(0, TRUE), D3D_OK);

	const float plane[4] = { 0.0f, 1.0f, 0.0f, 5.0f };
	ASSERT_EQ(device->SetClipPlane(0, plane), D3D_OK);
	ASSERT_EQ(device->SetRenderState(D3DRS_CLIPPLANEENABLE, 1U), D3D_OK);

	D3DMATRIX texMat = {};
	texMat._11 = 2.0f;
	texMat._22 = 3.0f;
	texMat._33 = 1.0f;
	texMat._44 = 1.0f;
	ASSERT_EQ(device->SetTransform(D3DTS_TEXTURE0, &texMat), D3D_OK);

	// First draw with lighting OFF skips normalMatrix computation (remains zero-initialized).
	ASSERT_EQ(device->SetRenderState(D3DRS_LIGHTING, FALSE), D3D_OK);
	D3DMATRIX world1 = {};
	world1._11 = 2.0f;
	world1._22 = 2.0f;
	world1._33 = 2.0f;
	world1._44 = 1.0f;
	ASSERT_EQ(device->SetTransform(D3DTS_WORLD, &world1), D3D_OK);
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZ), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(PosVertex)), D3D_OK);
	const auto &u0 = state->gpuDrawCalls[0].vertexUniformsSnapshot;
	EXPECT_FLOAT_EQ(u0.world[0], 2.0f);
	EXPECT_FLOAT_EQ(u0.materialDiffuse[1], 0.4f);
	EXPECT_EQ(u0.lights[0].enabled, 1U);
	EXPECT_FLOAT_EQ(u0.lights[0].diffuse[0], 0.9f);
	EXPECT_FLOAT_EQ(u0.clipPlanes[0][3], 5.0f);
	EXPECT_FLOAT_EQ(u0.textureMatrices[0][0], 2.0f);
	EXPECT_FLOAT_EQ(u0.normalMatrix[0], 0.0f);

	// Updating only D3DTS_WORLD updates world/worldView/worldViewProj while preserving other fields.
	D3DMATRIX world2 = world1;
	world2._41 = 15.0f;
	ASSERT_EQ(device->SetTransform(D3DTS_WORLD, &world2), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(PosVertex)), D3D_OK);
	const auto &u1 = state->gpuDrawCalls[1].vertexUniformsSnapshot;
	EXPECT_FLOAT_EQ(u1.world[12], 15.0f);
	EXPECT_FLOAT_EQ(u1.worldViewProj[12], 15.0f);
	EXPECT_FLOAT_EQ(u1.materialDiffuse[1], 0.4f);
	EXPECT_EQ(u1.lights[0].enabled, 1U);
	EXPECT_FLOAT_EQ(u1.clipPlanes[0][3], 5.0f);
	EXPECT_FLOAT_EQ(u1.textureMatrices[0][5], 3.0f);

	// Enabling lighting lazily computes inverse-transpose normalMatrix (0.5 for 2x scale).
	ASSERT_EQ(device->SetRenderState(D3DRS_LIGHTING, TRUE), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(PosVertex)), D3D_OK);
	const auto &u2 = state->gpuDrawCalls[2].vertexUniformsSnapshot;
	EXPECT_FLOAT_EQ(u2.normalMatrix[0], 0.5f);
	EXPECT_FLOAT_EQ(u2.normalMatrix[5], 0.5f);
	EXPECT_FLOAT_EQ(u2.normalMatrix[10], 0.5f);

	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, DirtyTextureFlushesBeforeNextPass)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	IDirect3DTexture8 *tex = nullptr;
	ASSERT_EQ(device->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex), D3D_OK);
	D3DLOCKED_RECT locked = {};
	ASSERT_EQ(tex->LockRect(0, &locked, nullptr, 0), D3D_OK);
	std::memset(locked.pBits, 0x7f, static_cast<size_t>(locked.Pitch) * 4);
	ASSERT_EQ(tex->UnlockRect(0), D3D_OK);

	struct TexVertex { float x, y, z, rhw, u, v; };
	const std::array<TexVertex, 3> tri = { {
		{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f },
		{ 10.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f },
		{ 0.0f, 10.0f, 0.0f, 1.0f, 0.0f, 1.0f }
	} };

	ASSERT_EQ(device->SetTexture(0, tex), D3D_OK);
	ASSERT_EQ(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1), D3D_OK);
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(TexVertex)), D3D_OK);
	ASSERT_EQ(device->Present(nullptr, nullptr, nullptr, nullptr), D3D_OK);

	// Reset counters after initial creation upload; update texture before next pass begins.
	const uint32_t uploadsBefore = state->textureUploadCount;
	ASSERT_EQ(uploadsBefore, 1U);
	state->textureUploadsDuringPass = 0;

	ASSERT_EQ(tex->LockRect(0, &locked, nullptr, 0), D3D_OK);
	std::memset(locked.pBits, 0xff, static_cast<size_t>(locked.Pitch) * 4);
	ASSERT_EQ(tex->UnlockRect(0), D3D_OK);

	// Next frame draw opens pass AFTER flushing dirty texture queue.
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(TexVertex)), D3D_OK);
	EXPECT_EQ(state->textureUploadCount, uploadsBefore + 1U);
	EXPECT_EQ(state->textureUploadsDuringPass, 0U);

	tex->Release();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, FirstUseManagedTextureFlushesBeforePassAndSystemMemSkipped)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	IDirect3DTexture8 *managedTex = nullptr;
	ASSERT_EQ(device->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &managedTex), D3D_OK);
	D3DLOCKED_RECT locked = {};
	ASSERT_EQ(managedTex->LockRect(0, &locked, nullptr, 0), D3D_OK);
	std::memset(locked.pBits, 0xaa, static_cast<size_t>(locked.Pitch) * 4);
	ASSERT_EQ(managedTex->UnlockRect(0), D3D_OK);

	IDirect3DTexture8 *sysMemTex = nullptr;
	ASSERT_EQ(device->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sysMemTex), D3D_OK);
	ASSERT_EQ(sysMemTex->LockRect(0, &locked, nullptr, 0), D3D_OK);
	std::memset(locked.pBits, 0x55, static_cast<size_t>(locked.Pitch) * 4);
	ASSERT_EQ(sysMemTex->UnlockRect(0), D3D_OK);

	struct TexVertex { float x, y, z, rhw, u, v; };
	const std::array<TexVertex, 3> tri = { {
		{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f },
		{ 10.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f },
		{ 0.0f, 10.0f, 0.0f, 1.0f, 0.0f, 1.0f }
	} };

	// Before draw/pass begins, managed texture is queued but not yet uploaded during a pass.
	ASSERT_EQ(state->textureUploadCount, 0U);
	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1), D3D_OK);
	ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(TexVertex)), D3D_OK);
	// Only managedTex should have flushed, and it must have uploaded BEFORE beginPass().
	EXPECT_EQ(state->textureUploadCount, 1U);
	EXPECT_EQ(state->textureUploadsDuringPass, 0U);

	sysMemTex->Release();
	managedTex->Release();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, DynamicBuffersDeferCpuMirrorAndPreserveDescSize)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	IDirect3DVertexBuffer8 *vb = nullptr;
	ASSERT_EQ(device->CreateVertexBuffer(1024, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFVF_XYZ, D3DPOOL_DEFAULT, &vb), D3D_OK);
	D3DVERTEXBUFFER_DESC vbDesc = {};
	ASSERT_EQ(vb->GetDesc(&vbDesc), D3D_OK);
	EXPECT_EQ(vbDesc.Size, 1024U);

	BYTE *vbPtr = nullptr;
	ASSERT_EQ(vb->Lock(0, 128, &vbPtr, D3DLOCK_DISCARD), D3D_OK);
	ASSERT_NE(vbPtr, nullptr);
	std::memset(vbPtr, 0x11, 128);
	ASSERT_EQ(vb->Unlock(), D3D_OK);

	ASSERT_EQ(vb->Lock(128, 128, &vbPtr, D3DLOCK_NOOVERWRITE), D3D_OK);
	ASSERT_NE(vbPtr, nullptr);
	std::memset(vbPtr, 0x22, 128);
	ASSERT_EQ(vb->Unlock(), D3D_OK);

	IDirect3DIndexBuffer8 *ib = nullptr;
	ASSERT_EQ(device->CreateIndexBuffer(512, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib), D3D_OK);
	D3DINDEXBUFFER_DESC ibDesc = {};
	ASSERT_EQ(ib->GetDesc(&ibDesc), D3D_OK);
	EXPECT_EQ(ibDesc.Size, 512U);

	BYTE *ibPtr = nullptr;
	ASSERT_EQ(ib->Lock(0, 64, &ibPtr, D3DLOCK_DISCARD), D3D_OK);
	ASSERT_NE(ibPtr, nullptr);
	std::memset(ibPtr, 0x00, 64);
	ASSERT_EQ(ib->Unlock(), D3D_OK);

	ib->Release();
	vb->Release();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, RepeatedR5G6B5TextureUploadsReuseRgbaScratch)
{
	auto state = std::make_shared<MockState>();
	state->supportsGpuFixedFunction = true;
	IDirect3D8 *d3d8 = createD3D8Frontend(std::make_unique<MockGfxBackend>(state));
	ASSERT_NE(d3d8, nullptr);

	D3DPRESENT_PARAMETERS pp = {};
	pp.BackBufferWidth = 640;
	pp.BackBufferHeight = 480;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	pp.Windowed = TRUE;

	IDirect3DDevice8 *device = nullptr;
	ASSERT_EQ(d3d8->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, 0, &pp, &device), D3D_OK);

	IDirect3DTexture8 *tex = nullptr;
	ASSERT_EQ(device->CreateTexture(8, 8, 1, 0, D3DFMT_R5G6B5, D3DPOOL_MANAGED, &tex), D3D_OK);

	struct TexVertex { float x, y, z, rhw, u, v; };
	const std::array<TexVertex, 3> tri = { {
		{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f },
		{ 10.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f },
		{ 0.0f, 10.0f, 0.0f, 1.0f, 0.0f, 1.0f }
	} };

	ASSERT_EQ(device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1), D3D_OK);
	ASSERT_EQ(device->SetTexture(0, tex), D3D_OK);

	for (uint16_t fill : { uint16_t(0xf800), uint16_t(0x07e0), uint16_t(0x001f) })
	{
		D3DLOCKED_RECT locked = {};
		ASSERT_EQ(tex->LockRect(0, &locked, nullptr, 0), D3D_OK);
		for (int y = 0; y < 8; ++y)
		{
			auto *row = reinterpret_cast<uint16_t *>(static_cast<uint8_t *>(locked.pBits) + y * locked.Pitch);
			std::fill(row, row + 8, fill);
		}
		ASSERT_EQ(tex->UnlockRect(0), D3D_OK);
		ASSERT_EQ(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri.data(), sizeof(TexVertex)), D3D_OK);
	}
	EXPECT_EQ(state->textureUploadCount, 3U);

	tex->Release();
	device->Release();
	d3d8->Release();
}

TEST(D3D8FrontendTest, SelectCombinerVariantCoversAllPathsAndGuards)
{
	auto makeTexModDiffuse = []() {
		GfxDrawBindings b;
		b.uniforms.colorOp0 = 4u;    // D3DTOP_MODULATE
		b.uniforms.colorArg10 = 2u;  // D3DTA_TEXTURE
		b.uniforms.colorArg20 = 0u;  // D3DTA_DIFFUSE
		b.uniforms.alphaOp0 = 4u;
		b.uniforms.alphaArg10 = 2u;
		b.uniforms.alphaArg20 = 1u;  // D3DTA_CURRENT
		b.uniforms.colorOp1 = 1u;    // D3DTOP_DISABLE
		return b;
	};

	auto makeDiffuseOnly = []() {
		GfxDrawBindings b;
		b.uniforms.colorOp0 = 2u;    // D3DTOP_SELECTARG1
		b.uniforms.colorArg10 = 0u;  // D3DTA_DIFFUSE
		b.uniforms.alphaOp0 = 3u;    // D3DTOP_SELECTARG2
		b.uniforms.alphaArg20 = 1u;  // D3DTA_CURRENT
		b.uniforms.colorOp1 = 1u;    // D3DTOP_DISABLE
		return b;
	};

	// FastDiffuse and FastTex0Mod
	EXPECT_EQ(selectCombinerVariant(makeDiffuseOnly(), false, false), kGfxCombinerVariant_FastDiffuse);
	EXPECT_EQ(selectCombinerVariant(makeTexModDiffuse(), false, false), kGfxCombinerVariant_FastTex0Mod);

	// Custom pixel shader and alpha test force Full (0)
	{
		GfxDrawBindings b = makeTexModDiffuse();
		b.pixelShader = 1u;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_Full);
	}
	{
		GfxDrawBindings b = makeDiffuseOnly();
		b.uniforms.alphaTestEnable = 1u;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_Full);
	}

	// Gamma, pixelShaderMode, specularEnable, and multi-stage fall back to NoDiscard (1)
	EXPECT_EQ(selectCombinerVariant(makeTexModDiffuse(), true, false), kGfxCombinerVariant_NoDiscard);
	EXPECT_EQ(selectCombinerVariant(makeDiffuseOnly(), true, false), kGfxCombinerVariant_NoDiscard);
	{
		GfxDrawBindings b = makeTexModDiffuse();
		b.uniforms.pixelShaderMode = 1u;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_NoDiscard);
	}
	{
		GfxDrawBindings b = makeTexModDiffuse();
		b.uniforms.specularEnable = 1u;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_NoDiscard);
	}
	{
		GfxDrawBindings b = makeTexModDiffuse();
		b.uniforms.colorOp1 = 4u;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_NoDiscard);
	}

	// Projected UV flag (0x100u) disables FastTex0Mod
	{
		GfxDrawBindings b = makeTexModDiffuse();
		b.texTransformFlags[0] = 0x103u;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_NoDiscard);
	}

	// Border sampler only disables FastTex0Mod when checkBorderSampler is true
	{
		GfxDrawBindings b = makeTexModDiffuse();
		b.samplers[0].addressU = GfxAddressMode::Border;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_FastTex0Mod);
		EXPECT_EQ(selectCombinerVariant(b, false, true), kGfxCombinerVariant_NoDiscard);
	}

	// D3DTA_COMPLEMENT (0x10) and D3DTA_ALPHAREPLICATE (0x20) modifiers disable fast variants
	{
		GfxDrawBindings b = makeTexModDiffuse();
		b.uniforms.colorArg10 = 2u | 0x10u;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_NoDiscard);
	}
	{
		GfxDrawBindings b = makeDiffuseOnly();
		b.uniforms.colorArg10 = 0u | 0x20u;
		EXPECT_EQ(selectCombinerVariant(b, false, false), kGfxCombinerVariant_NoDiscard);
	}
}

} // namespace
