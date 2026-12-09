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
#include "GraphicsDriver/IGfxBackend.h"

#include <d3d8.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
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

struct MockState
{
	bool initSuccess = true;
	bool supportsBCCompression = false;
	bool adapterInitialized = false;
	bool deviceCreated = false;
	bool deviceDestroyed = false;
	uint32_t resetCount = 0;
	uint32_t presentCount = 0;
	uint32_t beginPassCount = 0;
	uint32_t endPassCount = 0;
	TextureHandle nextTexture = 1;
	std::unordered_map<TextureHandle, MockTextureRecord> liveTextures;
	std::vector<MockDrawCall> drawCalls;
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
		info.defaultDisplayMode = { 800U, 600U, 60U };
		info.displayModes = { { 800U, 600U, 60U }, { 1280U, 720U, 60U } };
		return info;
	}

	bool createDevice(const GfxSwapchainDesc &) override
	{
		m_state->deviceCreated = true;
		return true;
	}

	void destroyDevice() override
	{
		// Assert all backend textures owned by D3D8 resources were already freed before device teardown.
		EXPECT_TRUE(m_state->liveTextures.empty());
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
		return true;
	}

	bool beginPass(const GfxRenderTargetBinding &target, const GfxViewport &viewport, const GfxClearParams &clear) override
	{
		++m_state->beginPassCount;
		m_state->lastTarget = target;
		m_state->lastViewport = viewport;
		m_state->lastClear = clear;
		return true;
	}

	void endPass() override
	{
		++m_state->endPassCount;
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

	bool present() override
	{
		++m_state->presentCount;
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

} // namespace
