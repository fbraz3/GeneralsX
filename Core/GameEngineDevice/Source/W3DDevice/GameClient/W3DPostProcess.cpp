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

// FILE: W3DPostProcess.cpp ///////////////////////////////////////////////////
// GeneralsX @feature fbraz3 08/10/2026 Post-processing pipeline implementation for GeneralsX.
///////////////////////////////////////////////////////////////////////////////

#include "W3DDevice/GameClient/W3DPostProcess.h"
#include "GraphicsDriver/DynamicResolutionController.h"
#include "Lib/Profile.h"
#include "W3DDevice/GameClient/W3DPostProcessShaders.h"
#include "Common/GlobalData.h"
#include "GameClient/Display.h"
#include "GameClient/Water.h"
#include "WW3D2/dx8wrapper.h"
#include "WW3D2/ww3d.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdio.h>

W3DPostProcess *TheW3DPostProcess = nullptr;

struct PostQuadVertex1 {
	float x, y, z, rhw;
	float u0, v0;
};

struct PostQuadVertex2 {
	float x, y, z, rhw;
	float u0, v0;
	float u1, v1;
};

struct PostQuadVertex4 {
	float x, y, z, rhw;
	float u0, v0;
	float u1, v1;
	float u2, v2;
	float u3, v3;
};

W3DPostProcess::W3DPostProcess()
	: m_initialized(false)
	, m_isSceneActive(false)
	, m_drsActiveThisScene(false)
	, m_sceneWidth(0)
	, m_sceneHeight(0)
	, m_activeWidth(0)
	, m_activeHeight(0)
	, m_bloomWidth(0)
	, m_bloomHeight(0)
	, m_bloomActiveWidth(0)
	, m_bloomActiveHeight(0)
	, m_sceneTexture(nullptr)
	, m_sceneSurface(nullptr)
	, m_sceneDepthSurface(nullptr)
	, m_compositeTexture(nullptr)
	, m_compositeSurface(nullptr)
	, m_savedRenderTarget(nullptr)
	, m_savedDepthBuffer(nullptr)
	, m_psCopy(0)
	, m_psBloomExtract(0)
	, m_psBloomBlur4Tap(0)
	, m_psBloomComposite(0)
	, m_psBloomCompositeHDR(0)
	, m_psToneMapOnly(0)
	, m_psFXAA(0)
	, m_quadVB1(nullptr)
	, m_quadVB2(nullptr)
	, m_quadVB4(nullptr)
{
	m_bloomTexture[0] = nullptr;
	m_bloomTexture[1] = nullptr;
	m_bloomSurface[0] = nullptr;
	m_bloomSurface[1] = nullptr;
}

W3DPostProcess::~W3DPostProcess()
{
	DX8Wrapper::RemoveCleanupHook(this);
	releaseResources();
	releaseShaders();
}

void W3DPostProcess::releaseShaders()
{
	LPDIRECT3DDEVICE8 pDev = DX8Wrapper::_Get_D3D_Device8();
	if (pDev)
	{
		if (m_psCopy) pDev->DeletePixelShader(m_psCopy);
		if (m_psBloomExtract) pDev->DeletePixelShader(m_psBloomExtract);
		if (m_psBloomBlur4Tap) pDev->DeletePixelShader(m_psBloomBlur4Tap);
		if (m_psBloomComposite) pDev->DeletePixelShader(m_psBloomComposite);
		if (m_psBloomCompositeHDR) pDev->DeletePixelShader(m_psBloomCompositeHDR);
		if (m_psToneMapOnly) pDev->DeletePixelShader(m_psToneMapOnly);
		if (m_psFXAA) pDev->DeletePixelShader(m_psFXAA);
	}

	m_psCopy = 0;
	m_psBloomExtract = 0;
	m_psBloomBlur4Tap = 0;
	m_psBloomComposite = 0;
	m_psBloomCompositeHDR = 0;
	m_psToneMapOnly = 0;
	m_psFXAA = 0;
}

void W3DPostProcess::init()
{
	if (m_initialized)
		return;

	if (TheGlobalData && TheGlobalData->m_headless)
		return;

	DX8Wrapper::AddCleanupHook(this);
	initShaders();
	m_initialized = true;
	fprintf(stderr, "[POST_PROCESS] Initialized post-processing pipeline shaders and cleanup hook\n");
}

void W3DPostProcess::reset()
{
	releaseResources();
}

void W3DPostProcess::update()
{
	// No per-frame logic required outside draw
}

bool W3DPostProcess::initShaders()
{
	LPDIRECT3DDEVICE8 pDev = DX8Wrapper::_Get_D3D_Device8();
	if (!pDev)
		return false;

	HRESULT hr;
	hr = pDev->CreatePixelShader(W3DPostProcessShaders::Copy, &m_psCopy);
	if (FAILED(hr)) fprintf(stderr, "[POST_PROCESS] Warning: Failed to create copy shader (hr=0x%08x)\n", hr);

	hr = pDev->CreatePixelShader(W3DPostProcessShaders::BloomExtract, &m_psBloomExtract);
	if (FAILED(hr)) fprintf(stderr, "[POST_PROCESS] Warning: Failed to create bloom extract shader (hr=0x%08x)\n", hr);

	hr = pDev->CreatePixelShader(W3DPostProcessShaders::BloomBlur4Tap, &m_psBloomBlur4Tap);
	if (FAILED(hr)) fprintf(stderr, "[POST_PROCESS] Warning: Failed to create bloom blur shader (hr=0x%08x)\n", hr);

	hr = pDev->CreatePixelShader(W3DPostProcessShaders::BloomComposite, &m_psBloomComposite);
	if (FAILED(hr)) fprintf(stderr, "[POST_PROCESS] Warning: Failed to create bloom composite shader (hr=0x%08x)\n", hr);

	hr = pDev->CreatePixelShader(W3DPostProcessShaders::BloomCompositeHDR, &m_psBloomCompositeHDR);
	if (FAILED(hr)) fprintf(stderr, "[POST_PROCESS] Warning: Failed to create bloom composite HDR shader (hr=0x%08x)\n", hr);

	hr = pDev->CreatePixelShader(W3DPostProcessShaders::ToneMapOnly, &m_psToneMapOnly);
	if (FAILED(hr)) fprintf(stderr, "[POST_PROCESS] Warning: Failed to create tone map shader (hr=0x%08x)\n", hr);

	hr = pDev->CreatePixelShader(W3DPostProcessShaders::FXAA, &m_psFXAA);
	if (FAILED(hr)) fprintf(stderr, "[POST_PROCESS] Warning: Failed to create FXAA shader (hr=0x%08x)\n", hr);

	return true;
}

void W3DPostProcess::releaseResources()
{
	if (m_sceneDepthSurface) { m_sceneDepthSurface->Release(); m_sceneDepthSurface = nullptr; }
	if (m_sceneSurface) { m_sceneSurface->Release(); m_sceneSurface = nullptr; }
	if (m_sceneTexture) { m_sceneTexture->Release(); m_sceneTexture = nullptr; }

	for (int i = 0; i < 2; ++i)
	{
		if (m_bloomSurface[i]) { m_bloomSurface[i]->Release(); m_bloomSurface[i] = nullptr; }
		if (m_bloomTexture[i]) { m_bloomTexture[i]->Release(); m_bloomTexture[i] = nullptr; }
	}

	if (m_compositeSurface) { m_compositeSurface->Release(); m_compositeSurface = nullptr; }
	if (m_compositeTexture) { m_compositeTexture->Release(); m_compositeTexture = nullptr; }

	if (m_savedRenderTarget) { m_savedRenderTarget->Release(); m_savedRenderTarget = nullptr; }
	if (m_savedDepthBuffer) { m_savedDepthBuffer->Release(); m_savedDepthBuffer = nullptr; }

	if (m_quadVB1) { m_quadVB1->Release(); m_quadVB1 = nullptr; }
	if (m_quadVB2) { m_quadVB2->Release(); m_quadVB2 = nullptr; }
	if (m_quadVB4) { m_quadVB4->Release(); m_quadVB4 = nullptr; }

	m_isSceneActive = false;
	m_drsActiveThisScene = false;
	m_activeWidth = 0;
	m_activeHeight = 0;
	m_bloomActiveWidth = 0;
	m_bloomActiveHeight = 0;
	DX8Wrapper::Set_Dynamic_Resolution_Viewport(false, 0, 0, 0, 0);
}

bool W3DPostProcess::reacquireResources()
{
	LPDIRECT3DDEVICE8 pDev = DX8Wrapper::_Get_D3D_Device8();
	if (!pDev)
		return false;

	releaseResources();

	int width = TheDisplay ? TheDisplay->getWidth() : 0;
	int height = TheDisplay ? TheDisplay->getHeight() : 0;
	if (width <= 0 || height <= 0)
	{
		int bits = 32;
		bool windowed = true;
		WW3D::Get_Render_Target_Resolution(width, height, bits, windowed);
	}
	if (width <= 0 || height <= 0)
	{
		width = 800;
		height = 600;
	}

	m_sceneWidth = width;
	m_sceneHeight = height;
	m_bloomWidth = std::max(1, width / 4);
	m_bloomHeight = std::max(1, height / 4);

	HRESULT hr;

	// 1. Scene color render target
	hr = pDev->CreateTexture(m_sceneWidth, m_sceneHeight, 1, D3DUSAGE_RENDERTARGET,
		D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &m_sceneTexture);
	if (FAILED(hr))
	{
		fprintf(stderr, "[POST_PROCESS] Failed to create scene render target texture (%dx%d, hr=0x%08x)\n",
			m_sceneWidth, m_sceneHeight, hr);
		return false;
	}
	m_sceneTexture->GetSurfaceLevel(0, &m_sceneSurface);

	// 2. Dedicated non-MSAA depth-stencil buffer matching scene resolution
	D3DFORMAT depthFormat = D3DFMT_D24S8;
	IDirect3DSurface8 *devDepth = nullptr;
	if (SUCCEEDED(pDev->GetDepthStencilSurface(&devDepth)) && devDepth)
	{
		D3DSURFACE_DESC devDepthDesc;
		devDepth->GetDesc(&devDepthDesc);
		depthFormat = devDepthDesc.Format;
		devDepth->Release();
	}

	hr = pDev->CreateDepthStencilSurface(m_sceneWidth, m_sceneHeight, depthFormat, D3DMULTISAMPLE_NONE, &m_sceneDepthSurface);
	if (FAILED(hr))
	{
		hr = pDev->CreateDepthStencilSurface(m_sceneWidth, m_sceneHeight, D3DFMT_D16, D3DMULTISAMPLE_NONE, &m_sceneDepthSurface);
		if (FAILED(hr))
		{
			fprintf(stderr, "[POST_PROCESS] Warning: Failed to create non-MSAA depth stencil surface (%dx%d, hr=0x%08x)\n",
				m_sceneWidth, m_sceneHeight, hr);
			m_sceneDepthSurface = nullptr;
		}
	}

	// 3. Quarter-size Bloom ping-pong textures
	for (int i = 0; i < 2; ++i)
	{
		hr = pDev->CreateTexture(m_bloomWidth, m_bloomHeight, 1, D3DUSAGE_RENDERTARGET,
			D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &m_bloomTexture[i]);
		if (FAILED(hr))
		{
			fprintf(stderr, "[POST_PROCESS] Failed to create bloom target texture %d (%dx%d, hr=0x%08x)\n",
				i, m_bloomWidth, m_bloomHeight, hr);
			releaseResources();
			return false;
		}
		m_bloomTexture[i]->GetSurfaceLevel(0, &m_bloomSurface[i]);
	}

	// 4. Composite full-screen texture for chaining
	hr = pDev->CreateTexture(m_sceneWidth, m_sceneHeight, 1, D3DUSAGE_RENDERTARGET,
		D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &m_compositeTexture);
	if (FAILED(hr))
	{
		fprintf(stderr, "[POST_PROCESS] Failed to create composite target texture (%dx%d, hr=0x%08x)\n",
			m_sceneWidth, m_sceneHeight, hr);
		releaseResources();
		return false;
	}
	m_compositeTexture->GetSurfaceLevel(0, &m_compositeSurface);

	// 5. Static fullscreen quad vertex buffers (GeneralsX @performance Mr. Meeseeks 24/12/2026)
	auto fillQuad1 = [](PostQuadVertex1 *dst, int w, int h) {
		const float x0 = -0.5f;
		const float y0 = -0.5f;
		const float x1 = static_cast<float>(w) - 0.5f;
		const float y1 = static_cast<float>(h) - 0.5f;
		dst[0] = { x0, y0, 0.0f, 1.0f, 0.0f, 0.0f };
		dst[1] = { x1, y0, 0.0f, 1.0f, 1.0f, 0.0f };
		dst[2] = { x0, y1, 0.0f, 1.0f, 0.0f, 1.0f };
		dst[3] = { x1, y1, 0.0f, 1.0f, 1.0f, 1.0f };
	};
	auto fillQuad4 = [](PostQuadVertex4 *dst, int w, int h, float offU, float offV) {
		const float x0 = -0.5f;
		const float y0 = -0.5f;
		const float x1 = static_cast<float>(w) - 0.5f;
		const float y1 = static_cast<float>(h) - 0.5f;
		dst[0] = { x0, y0, 0.0f, 1.0f, 0.0f - 1.5f * offU, 0.0f - 1.5f * offV, 0.0f - 0.5f * offU, 0.0f - 0.5f * offV, 0.0f + 0.5f * offU, 0.0f + 0.5f * offV, 0.0f + 1.5f * offU, 0.0f + 1.5f * offV };
		dst[1] = { x1, y0, 0.0f, 1.0f, 1.0f - 1.5f * offU, 0.0f - 1.5f * offV, 1.0f - 0.5f * offU, 0.0f - 0.5f * offV, 1.0f + 0.5f * offU, 0.0f + 0.5f * offV, 1.0f + 1.5f * offU, 0.0f + 1.5f * offV };
		dst[2] = { x0, y1, 0.0f, 1.0f, 0.0f - 1.5f * offU, 1.0f - 1.5f * offV, 0.0f - 0.5f * offU, 1.0f - 0.5f * offV, 0.0f + 0.5f * offU, 1.0f + 0.5f * offV, 0.0f + 1.5f * offU, 1.0f + 1.5f * offV };
		dst[3] = { x1, y1, 0.0f, 1.0f, 1.0f - 1.5f * offU, 1.0f - 1.5f * offV, 1.0f - 0.5f * offU, 1.0f - 0.5f * offV, 1.0f + 0.5f * offU, 1.0f + 0.5f * offV, 1.0f + 1.5f * offU, 1.0f + 1.5f * offV };
	};

	if (SUCCEEDED(pDev->CreateVertexBuffer(sizeof(PostQuadVertex1) * 8, D3DUSAGE_WRITEONLY, D3DFVF_XYZRHW | D3DFVF_TEX1, D3DPOOL_MANAGED, &m_quadVB1)) && m_quadVB1)
	{
		BYTE *ptr = nullptr;
		if (SUCCEEDED(m_quadVB1->Lock(0, sizeof(PostQuadVertex1) * 8, &ptr, 0)) && ptr)
		{
			auto *verts = reinterpret_cast<PostQuadVertex1 *>(ptr);
			fillQuad1(verts, m_bloomWidth, m_bloomHeight);
			fillQuad1(verts + 4, m_sceneWidth, m_sceneHeight);
			m_quadVB1->Unlock();
		}
	}
	if (SUCCEEDED(pDev->CreateVertexBuffer(sizeof(PostQuadVertex2) * 4, D3DUSAGE_WRITEONLY, D3DFVF_XYZRHW | D3DFVF_TEX2, D3DPOOL_MANAGED, &m_quadVB2)) && m_quadVB2)
	{
		BYTE *ptr = nullptr;
		if (SUCCEEDED(m_quadVB2->Lock(0, sizeof(PostQuadVertex2) * 4, &ptr, 0)) && ptr)
		{
			const float x0 = -0.5f;
			const float y0 = -0.5f;
			const float x1 = static_cast<float>(m_sceneWidth) - 0.5f;
			const float y1 = static_cast<float>(m_sceneHeight) - 0.5f;
			const PostQuadVertex2 quad[4] = {
				{ x0, y0, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f },
				{ x1, y0, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f },
				{ x0, y1, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f },
				{ x1, y1, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f }
			};
			std::memcpy(ptr, quad, sizeof(quad));
			m_quadVB2->Unlock();
		}
	}
	if (SUCCEEDED(pDev->CreateVertexBuffer(sizeof(PostQuadVertex4) * 12, D3DUSAGE_WRITEONLY, D3DFVF_XYZRHW | D3DFVF_TEX4, D3DPOOL_MANAGED, &m_quadVB4)) && m_quadVB4)
	{
		BYTE *ptr = nullptr;
		if (SUCCEEDED(m_quadVB4->Lock(0, sizeof(PostQuadVertex4) * 12, &ptr, 0)) && ptr)
		{
			auto *verts = reinterpret_cast<PostQuadVertex4 *>(ptr);
			fillQuad4(verts, m_bloomWidth, m_bloomHeight, 1.5f / static_cast<float>(m_bloomWidth), 0.0f);
			fillQuad4(verts + 4, m_bloomWidth, m_bloomHeight, 0.0f, 1.5f / static_cast<float>(m_bloomHeight));
			fillQuad4(verts + 8, m_sceneWidth, m_sceneHeight, 1.0f / static_cast<float>(m_sceneWidth), 1.0f / static_cast<float>(m_sceneHeight));
			m_quadVB4->Unlock();
		}
	}

	return true;
}

bool W3DPostProcess::willActivate(bool forceNativeScale) const
{
	if (!TheGlobalData)
		return false;

	const bool drsEnabled = !forceNativeScale && GeneralsX::Graphics::getDynamicResolutionController().isEnabled();
	const bool drsNeedsRedirect = drsEnabled &&
		(GeneralsX::Graphics::getDynamicResolutionController().getCurrentScale() < 0.9999f);

	// GeneralsX @bugfix Mr. Meeseeks 10/12/2026 Skip offscreen post-processing pass when no enabled effect shader is available
	// (unless Dynamic Resolution Scaling needs the offscreen scene render target).
	const bool canBloom = TheGlobalData->isPostProcessBloom() && m_psBloomExtract != 0 && m_psBloomBlur4Tap != 0 &&
		(m_psBloomComposite != 0 || m_psBloomCompositeHDR != 0);
	const bool canHDR = TheGlobalData->isPostProcessHDR() && (m_psToneMapOnly != 0 || m_psBloomCompositeHDR != 0);
	const bool canFXAA = TheGlobalData->isPostProcessFXAA() && m_psFXAA != 0;
	const bool ppActive = TheGlobalData->isEnablePostProcessing() && (canBloom || canHDR || canFXAA);

	if (!ppActive && !drsNeedsRedirect)
		return false;

	return TheDisplay && TheDisplay->getFirstView();
}

bool W3DPostProcess::beginScene(bool forceNativeScale)
{
	PROFILER_SECTION_NAME("W3DPostProcess::beginScene");
	if (!willActivate(forceNativeScale))
		return false;

	LPDIRECT3DDEVICE8 pDev = DX8Wrapper::_Get_D3D_Device8();
	if (!pDev)
		return false;

	int curWidth = TheDisplay ? TheDisplay->getWidth() : 0;
	int curHeight = TheDisplay ? TheDisplay->getHeight() : 0;
	if (curWidth <= 0 || curHeight <= 0)
	{
		int bits = 32;
		bool windowed = true;
		WW3D::Get_Render_Target_Resolution(curWidth, curHeight, bits, windowed);
	}
	if (curWidth <= 0 || curHeight <= 0)
	{
		curWidth = m_sceneWidth > 0 ? m_sceneWidth : 800;
		curHeight = m_sceneHeight > 0 ? m_sceneHeight : 600;
	}

	if (!m_sceneSurface || m_sceneWidth != curWidth || m_sceneHeight != curHeight)
	{
		if (!reacquireResources())
			return false;
	}

	// Save active render target, depth stencil, and viewport
	if (m_savedRenderTarget) { m_savedRenderTarget->Release(); m_savedRenderTarget = nullptr; }
	if (m_savedDepthBuffer) { m_savedDepthBuffer->Release(); m_savedDepthBuffer = nullptr; }

	pDev->GetRenderTarget(&m_savedRenderTarget);
	pDev->GetDepthStencilSurface(&m_savedDepthBuffer);
	pDev->GetViewport(&m_savedViewport);

	if (!m_savedRenderTarget || !m_savedDepthBuffer)
	{
		if (m_savedRenderTarget) { m_savedRenderTarget->Release(); m_savedRenderTarget = nullptr; }
		if (m_savedDepthBuffer) { m_savedDepthBuffer->Release(); m_savedDepthBuffer = nullptr; }
		return false;
	}

	// Select depth surface: prefer saved device depth buffer if non-multisampled and matching dimensions,
	// otherwise fall back to dedicated non-MSAA scene depth surface
	D3DSURFACE_DESC savedDepthDesc;
	bool canUseSavedDepth = false;
	if (m_savedDepthBuffer && SUCCEEDED(m_savedDepthBuffer->GetDesc(&savedDepthDesc)))
	{
		if (savedDepthDesc.MultiSampleType == D3DMULTISAMPLE_NONE &&
		    (int)savedDepthDesc.Width >= m_sceneWidth &&
		    (int)savedDepthDesc.Height >= m_sceneHeight)
		{
			canUseSavedDepth = true;
		}
	}

	IDirect3DSurface8 *depthToUse = canUseSavedDepth ? m_savedDepthBuffer : m_sceneDepthSurface;
	if (!depthToUse)
	{
		depthToUse = m_savedDepthBuffer;
	}

	D3DSURFACE_DESC depthDesc;
	depthToUse->GetDesc(&depthDesc);
	if (depthDesc.MultiSampleType != D3DMULTISAMPLE_NONE)
	{
		// Cannot pair multisampled depth buffer with non-multisampled scene target in D3D8
		fprintf(stderr, "[POST_PROCESS] Multisampled depth buffer cannot be paired with non-MSAA render target, skipping post-processing\n");
		if (m_savedRenderTarget) { m_savedRenderTarget->Release(); m_savedRenderTarget = nullptr; }
		if (m_savedDepthBuffer) { m_savedDepthBuffer->Release(); m_savedDepthBuffer = nullptr; }
		return false;
	}

	// Redirect rendering of the 3D world to our offscreen scene target
	HRESULT hr = pDev->SetRenderTarget(m_sceneSurface, depthToUse);
	if (FAILED(hr))
	{
		fprintf(stderr, "[POST_PROCESS] SetRenderTarget to sceneSurface failed (hr=0x%08x)\n", hr);
		if (m_savedRenderTarget) { m_savedRenderTarget->Release(); m_savedRenderTarget = nullptr; }
		if (m_savedDepthBuffer) { m_savedDepthBuffer->Release(); m_savedDepthBuffer = nullptr; }
		return false;
	}

	// Compute active DRS sub-viewport within the pre-allocated native-size render target (zero swapchain/RT recreation)
	uint32_t scaledW = static_cast<uint32_t>(m_sceneWidth);
	uint32_t scaledH = static_cast<uint32_t>(m_sceneHeight);
	if (!forceNativeScale && GeneralsX::Graphics::getDynamicResolutionController().isEnabled())
	{
		GeneralsX::Graphics::getDynamicResolutionController().computeScaledExtent(
			static_cast<uint32_t>(m_sceneWidth),
			static_cast<uint32_t>(m_sceneHeight),
			scaledW,
			scaledH);
	}
	m_activeWidth = static_cast<int>(scaledW > 0u ? scaledW : static_cast<uint32_t>(m_sceneWidth));
	m_activeHeight = static_cast<int>(scaledH > 0u ? scaledH : static_cast<uint32_t>(m_sceneHeight));
	m_drsActiveThisScene = (m_activeWidth < m_sceneWidth || m_activeHeight < m_sceneHeight);
	m_bloomActiveWidth = m_sceneWidth > 0
		? std::clamp((m_activeWidth * m_bloomWidth) / m_sceneWidth, 1, (std::max)(1, m_bloomWidth))
		: m_bloomWidth;
	m_bloomActiveHeight = m_sceneHeight > 0
		? std::clamp((m_activeHeight * m_bloomHeight) / m_sceneHeight, 1, (std::max)(1, m_bloomHeight))
		: m_bloomHeight;

	D3DVIEWPORT8 vpScene = {0, 0, (DWORD)m_activeWidth, (DWORD)m_activeHeight, 0.0f, 1.0f};
	pDev->SetViewport(&vpScene);
	DX8Wrapper::Set_Dynamic_Resolution_Viewport(
		m_drsActiveThisScene,
		m_sceneWidth,
		m_sceneHeight,
		m_activeWidth,
		m_activeHeight);

	// Clear scene surface to opaque black with alpha matching engine water transparency,
	// and clear depth/stencil buffer so 3D geometry passes depth testing.
	// GeneralsX @bugfix fbraz3 09/10/2026 Water blending uses D3DBLEND_DESTALPHA; alpha must be cleared to minWaterOpacity (0xFF)
	// GeneralsX @bugfix fbraz3 09/10/2026 Clear Z-buffer and stencil to prevent 3D geometry from failing depth test
	float destAlpha = (TheWaterTransparency != nullptr) ? TheWaterTransparency->m_minWaterOpacity : 1.0f;
	if (destAlpha < 0.0f) destAlpha = 0.0f;
	if (destAlpha > 1.0f) destAlpha = 1.0f;
	DWORD alphaVal = (DWORD)(destAlpha * 255.0f);
	D3DCOLOR clearColor = (alphaVal << 24);

	DWORD clearFlags = D3DCLEAR_TARGET;
	if (depthToUse)
	{
		clearFlags |= D3DCLEAR_ZBUFFER;
		if (depthDesc.Format == D3DFMT_D24S8 || depthDesc.Format == D3DFMT_D24X4S4 || depthDesc.Format == D3DFMT_D15S1)
		{
			clearFlags |= D3DCLEAR_STENCIL;
		}
	}
	pDev->Clear(0, nullptr, clearFlags, clearColor, 1.0f, 0);

	// GeneralsX @bugfix Mr. Meeseeks 13/10/2026 Restore depth test and write states for the 3D scene pass
	pDev->SetRenderState(D3DRS_ZENABLE, TRUE);
	pDev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
	pDev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, TRUE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZWRITEENABLE, TRUE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);

	m_isSceneActive = true;
	return true;
}

bool W3DPostProcess::endSceneAndApply()
{
	PROFILER_SECTION_NAME("W3DPostProcess::endSceneAndApply");
	if (!m_isSceneActive)
		return false;

	m_isSceneActive = false;

	LPDIRECT3DDEVICE8 pDev = DX8Wrapper::_Get_D3D_Device8();
	if (!pDev || !m_savedRenderTarget)
		return false;

	// GeneralsX @bugfix Mr. Meeseeks 22/12/2026 Invalidate cached DX8 state before post-processing so bypassed device writes cannot hide stale texture transforms
	DX8Wrapper::Set_Dynamic_Resolution_Viewport(false, 0, 0, 0, 0);
	DX8Wrapper::Invalidate_Cached_Render_States();

	const bool ppMaster = TheGlobalData ? TheGlobalData->isEnablePostProcessing() : false;
	const bool doBloom = ppMaster && (TheGlobalData ? TheGlobalData->isPostProcessBloom() : false);
	const bool doHDR = ppMaster && (TheGlobalData ? TheGlobalData->isPostProcessHDR() : false);
	const bool doFXAA = ppMaster && (TheGlobalData ? TheGlobalData->isPostProcessFXAA() : false);

	// Half-texel inner UV clamp prevents bilinear bleed from unused pixels outside the active DRS sub-region.
	auto computeUvBounds = [](int activeW, int activeH, int rtW, int rtH, float &u0, float &v0, float &u1, float &v1) {
		if (rtW <= 0 || rtH <= 0 || (activeW >= rtW && activeH >= rtH))
		{
			u0 = 0.0f; v0 = 0.0f; u1 = 1.0f; v1 = 1.0f;
			return;
		}
		const float invW = 1.0f / static_cast<float>(rtW);
		const float invH = 1.0f / static_cast<float>(rtH);
		u0 = 0.5f * invW;
		v0 = 0.5f * invH;
		u1 = (static_cast<float>(activeW) - 0.5f) * invW;
		v1 = (static_cast<float>(activeH) - 0.5f) * invH;
		if (u1 < u0) u1 = u0;
		if (v1 < v0) v1 = v0;
	};

	float su0 = 0.0f, sv0 = 0.0f, su1 = 1.0f, sv1 = 1.0f;
	float bu0 = 0.0f, bv0 = 0.0f, bu1 = 1.0f, bv1 = 1.0f;
	computeUvBounds(m_activeWidth, m_activeHeight, m_sceneWidth, m_sceneHeight, su0, sv0, su1, sv1);
	computeUvBounds(m_bloomActiveWidth, m_bloomActiveHeight, m_bloomWidth, m_bloomHeight, bu0, bv0, bu1, bv1);

	const int bloomW = m_drsActiveThisScene ? m_bloomActiveWidth : m_bloomWidth;
	const int bloomH = m_drsActiveThisScene ? m_bloomActiveHeight : m_bloomHeight;

	// 1. Pass: Bloom Extraction & Blur
	if (doBloom && m_bloomSurface[0] && m_bloomSurface[1] && m_psBloomExtract && m_psBloomBlur4Tap)
	{
		if (m_drsActiveThisScene)
		{
			// Clear tiny 1/4-res bloom targets so 4-tap blur offsets near active edge never pull stale pixels.
			pDev->SetRenderTarget(m_bloomSurface[0], nullptr);
			pDev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.0f, 0);
			pDev->SetRenderTarget(m_bloomSurface[1], nullptr);
			pDev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.0f, 0);
		}
		// 1a. Extract bright pass to 1/4 size bloom target 0
		pDev->SetRenderTarget(m_bloomSurface[0], nullptr);
		D3DVIEWPORT8 vpBloom = {0, 0, (DWORD)bloomW, (DWORD)bloomH, 0.0f, 1.0f};
		pDev->SetViewport(&vpBloom);
		renderQuad(m_sceneTexture, m_psBloomExtract, bloomW, bloomH, nullptr, su0, sv0, su1, sv1);

		// 1b. Horizontal Gaussian blur: bloom 0 -> bloom 1
		pDev->SetRenderTarget(m_bloomSurface[1], nullptr);
		pDev->SetViewport(&vpBloom);
		renderQuad4Tap(m_bloomTexture[0], m_psBloomBlur4Tap, bloomW, bloomH,
			1.5f / (float)m_bloomWidth, 0.0f, bu0, bv0, bu1, bv1);

		// 1c. Vertical Gaussian blur: bloom 1 -> bloom 0
		pDev->SetRenderTarget(m_bloomSurface[0], nullptr);
		pDev->SetViewport(&vpBloom);
		renderQuad4Tap(m_bloomTexture[1], m_psBloomBlur4Tap, bloomW, bloomH,
			0.0f, 1.5f / (float)m_bloomHeight, bu0, bv0, bu1, bv1);
	}

	D3DVIEWPORT8 vpScene = {0, 0, (DWORD)m_sceneWidth, (DWORD)m_sceneHeight, 0.0f, 1.0f};
	D3DVIEWPORT8 vpActive = {0, 0, (DWORD)m_activeWidth, (DWORD)m_activeHeight, 0.0f, 1.0f};

	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Replicate active edge texels (+ corner) into a 2px border for un-clamped 4-tap FXAA without calling Clear(rects) (which wipes full targets on WebGPU).
	auto replicateDrsEdges = [&](IDirect3DTexture8 *srcTex, IDirect3DSurface8 *dstSurface, IDirect3DTexture8 *dstTex) -> IDirect3DTexture8 * {
		if (!m_drsActiveThisScene || !srcTex || !dstSurface || !dstTex ||
		    m_sceneWidth <= 0 || m_sceneHeight <= 0 || m_activeWidth <= 0 || m_activeHeight <= 0)
		{
			return srcTex;
		}
		if (m_activeWidth >= m_sceneWidth && m_activeHeight >= m_sceneHeight)
		{
			return srcTex;
		}

		const float invTexW = 1.0f / static_cast<float>(m_sceneWidth);
		const float invTexH = 1.0f / static_cast<float>(m_sceneHeight);
		const float aw = static_cast<float>(m_activeWidth);
		const float ah = static_cast<float>(m_activeHeight);
		const float bw = static_cast<float>((std::min)(m_sceneWidth, m_activeWidth + 2));
		const float bh = static_cast<float>((std::min)(m_sceneHeight, m_activeHeight + 2));
		const float uMax = aw * invTexW;
		const float vMax = ah * invTexH;
		const float uEdge = (aw - 0.5f) * invTexW;
		const float vEdge = (ah - 0.5f) * invTexH;

		PostQuadVertex1 verts[24];
		int vCount = 0;
		auto pushQuad = [&](float x0, float y0, float x1, float y1, float qu0, float qv0, float qu1, float qv1) {
			if (x1 <= x0 || y1 <= y0) return;
			const PostQuadVertex1 tl = { x0 - 0.5f, y0 - 0.5f, 0.0f, 1.0f, qu0, qv0 };
			const PostQuadVertex1 tr = { x1 - 0.5f, y0 - 0.5f, 0.0f, 1.0f, qu1, qv0 };
			const PostQuadVertex1 bl = { x0 - 0.5f, y1 - 0.5f, 0.0f, 1.0f, qu0, qv1 };
			const PostQuadVertex1 br = { x1 - 0.5f, y1 - 0.5f, 0.0f, 1.0f, qu1, qv1 };
			verts[vCount++] = tl;
			verts[vCount++] = tr;
			verts[vCount++] = bl;
			verts[vCount++] = tr;
			verts[vCount++] = br;
			verts[vCount++] = bl;
		};

		// Active interior (exact 1:1 texel-center copy under POINT filtering).
		pushQuad(0.0f, 0.0f, aw, ah, 0.0f, 0.0f, uMax, vMax);
		// Right 2px border replicating last active column.
		if (bw > aw)
		{
			pushQuad(aw, 0.0f, bw, ah, uEdge, 0.0f, uEdge, vMax);
		}
		// Bottom 2px border replicating last active row.
		if (bh > ah)
		{
			pushQuad(0.0f, ah, aw, bh, 0.0f, vEdge, uMax, vEdge);
		}
		// Bottom-right corner replicating last active texel.
		if (bw > aw && bh > ah)
		{
			pushQuad(aw, ah, bw, bh, uEdge, vEdge, uEdge, vEdge);
		}
		if (vCount <= 0)
		{
			return srcTex;
		}

		pDev->SetRenderTarget(dstSurface, nullptr);
		pDev->SetViewport(&vpScene);
		pDev->SetTexture(0, srcTex);
		pDev->SetTexture(1, nullptr);
		pDev->SetTexture(2, nullptr);
		pDev->SetTexture(3, nullptr);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | 0);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, FALSE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ZWRITEENABLE, FALSE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_LIGHTING, FALSE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ALPHABLENDENABLE, FALSE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ALPHATESTENABLE, FALSE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_CULLMODE, D3DCULL_NONE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_FOGENABLE, FALSE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILENABLE, FALSE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE, 0xF);
		pDev->SetPixelShader(0);
		pDev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
		pDev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, vCount / 3, verts, sizeof(PostQuadVertex1));
		pDev->SetTexture(0, nullptr);
		return dstTex;
	};

	// 2. Pass: Composite / Tone-Mapping / FXAA (+ final bilinear upscale onto native savedRenderTarget)
	const bool canRunFXAA = doFXAA && m_psFXAA != 0 && m_compositeSurface != nullptr && m_compositeTexture != nullptr;
	if (doBloom || doHDR)
	{
		const int compW = canRunFXAA ? m_activeWidth : m_sceneWidth;
		const int compH = canRunFXAA ? m_activeHeight : m_sceneHeight;
		IDirect3DSurface8 *destSurface = canRunFXAA ? m_compositeSurface : m_savedRenderTarget;
		pDev->SetRenderTarget(destSurface, nullptr);
		pDev->SetViewport(canRunFXAA ? &vpActive : &vpScene);

		if (doBloom && doHDR && m_psBloomCompositeHDR && m_bloomTexture[0])
		{
			renderQuad(m_sceneTexture, m_psBloomCompositeHDR, compW, compH, m_bloomTexture[0],
				su0, sv0, su1, sv1, bu0, bv0, bu1, bv1);
		}
		else if (doBloom && m_psBloomComposite && m_bloomTexture[0])
		{
			renderQuad(m_sceneTexture, m_psBloomComposite, compW, compH, m_bloomTexture[0],
				su0, sv0, su1, sv1, bu0, bv0, bu1, bv1);
		}
		else if (doHDR && m_psToneMapOnly)
		{
			renderQuad(m_sceneTexture, m_psToneMapOnly, compW, compH, nullptr, su0, sv0, su1, sv1);
		}
		else
		{
			renderQuad(m_sceneTexture, m_psCopy, compW, compH, nullptr, su0, sv0, su1, sv1);
		}

		// 3. Pass: FXAA Anti-Aliasing combined with upscale directly into native savedRenderTarget
		if (canRunFXAA)
		{
			IDirect3DTexture8 *fxaaSrc = m_drsActiveThisScene
				? replicateDrsEdges(m_compositeTexture, m_sceneSurface, m_sceneTexture)
				: m_compositeTexture;
			pDev->SetRenderTarget(m_savedRenderTarget, nullptr);
			pDev->SetViewport(&vpScene);
			renderQuad4Tap(fxaaSrc, m_psFXAA, m_sceneWidth, m_sceneHeight,
				1.0f / (float)m_sceneWidth, 1.0f / (float)m_sceneHeight, su0, sv0, su1, sv1);
		}
	}
	else if (doFXAA && m_psFXAA)
	{
		IDirect3DTexture8 *fxaaSrc = (m_drsActiveThisScene && m_compositeSurface && m_compositeTexture)
			? replicateDrsEdges(m_sceneTexture, m_compositeSurface, m_compositeTexture)
			: m_sceneTexture;
		// Only FXAA is enabled: run directly from padded edge-replicated texture to m_savedRenderTarget (upscaling if DRS active)
		pDev->SetRenderTarget(m_savedRenderTarget, nullptr);
		pDev->SetViewport(&vpScene);
		renderQuad4Tap(fxaaSrc, m_psFXAA, m_sceneWidth, m_sceneHeight,
			1.0f / (float)m_sceneWidth, 1.0f / (float)m_sceneHeight, su0, sv0, su1, sv1);
	}
	else
	{
		// Pure DRS upscale / fallback blit (works even without custom pixel shaders via fixed-function SELECTARG1)
		pDev->SetRenderTarget(m_savedRenderTarget, nullptr);
		pDev->SetViewport(&vpScene);
		renderQuad(m_sceneTexture, m_drsActiveThisScene ? 0 : m_psCopy, m_sceneWidth, m_sceneHeight, nullptr,
			su0, sv0, su1, sv1);
	}

	m_drsActiveThisScene = false;

	// 4. Restore original render target, depth buffer, and viewport for 2D UI rendering
	pDev->SetRenderTarget(m_savedRenderTarget, m_savedDepthBuffer);
	pDev->SetViewport(&m_savedViewport);

	if (m_savedRenderTarget) { m_savedRenderTarget->Release(); m_savedRenderTarget = nullptr; }
	if (m_savedDepthBuffer) { m_savedDepthBuffer->Release(); m_savedDepthBuffer = nullptr; }

	// Restore device state & unbind textures
	pDev->SetTexture(0, nullptr);
	pDev->SetTexture(1, nullptr);
	pDev->SetTexture(2, nullptr);
	pDev->SetTexture(3, nullptr);
	pDev->SetPixelShader(0);

	DX8Wrapper::Invalidate_Cached_Render_States();
	return true;
}

void W3DPostProcess::renderQuad(IDirect3DTexture8 *tex0, DWORD pixelShader, int width, int height,
                               IDirect3DTexture8 *tex1,
                               float u0, float v0, float u1, float v1,
                               float u1_0, float v1_0, float u1_1, float v1_1)
{
	LPDIRECT3DDEVICE8 pDev = DX8Wrapper::_Get_D3D_Device8();
	if (!pDev || !tex0)
		return;

	// D3D8 half-pixel offset for exact texel-to-pixel mapping
	float x0 = -0.5f;
	float y0 = -0.5f;
	float x1 = (float)width - 0.5f;
	float y1 = (float)height - 0.5f;

	pDev->SetTexture(0, tex0);
	for (int stage = 0; stage < 4; ++stage)
	{
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | stage);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	}
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);

	if (tex1)
	{
		pDev->SetTexture(1, tex1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
	}
	else
	{
		pDev->SetTexture(1, nullptr);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	}
	pDev->SetTexture(2, nullptr);
	pDev->SetTexture(3, nullptr);
	DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_COLOROP, D3DTOP_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZWRITEENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_LIGHTING, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ALPHABLENDENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ALPHATESTENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_CULLMODE, D3DCULL_NONE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_FOGENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE, 0xF);

	if (pixelShader)
		pDev->SetPixelShader(pixelShader);
	else
		pDev->SetPixelShader(0);

	const bool fullUv0 = (u0 == 0.0f && v0 == 0.0f && u1 == 1.0f && v1 == 1.0f);
	const bool fullUv1 = (u1_0 == 0.0f && v1_0 == 0.0f && u1_1 == 1.0f && v1_1 == 1.0f);
	if (tex1)
	{
		pDev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX2);
		if (fullUv0 && fullUv1 && m_quadVB2 && width == m_sceneWidth && height == m_sceneHeight)
		{
			pDev->SetStreamSource(0, m_quadVB2, sizeof(PostQuadVertex2));
			pDev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
		}
		else
		{
			PostQuadVertex2 quad[4] = {
				{ x0, y0, 0.0f, 1.0f, u0, v0, u1_0, v1_0 },
				{ x1, y0, 0.0f, 1.0f, u1, v0, u1_1, v1_0 },
				{ x0, y1, 0.0f, 1.0f, u0, v1, u1_0, v1_1 },
				{ x1, y1, 0.0f, 1.0f, u1, v1, u1_1, v1_1 }
			};
			pDev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(PostQuadVertex2));
		}
	}
	else
	{
		pDev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
		if (fullUv0 && m_quadVB1 && width == m_bloomWidth && height == m_bloomHeight)
		{
			pDev->SetStreamSource(0, m_quadVB1, sizeof(PostQuadVertex1));
			pDev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
		}
		else if (fullUv0 && m_quadVB1 && width == m_sceneWidth && height == m_sceneHeight)
		{
			pDev->SetStreamSource(0, m_quadVB1, sizeof(PostQuadVertex1));
			pDev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 4, 2);
		}
		else
		{
			PostQuadVertex1 quad[4] = {
				{ x0, y0, 0.0f, 1.0f, u0, v0 },
				{ x1, y0, 0.0f, 1.0f, u1, v0 },
				{ x0, y1, 0.0f, 1.0f, u0, v1 },
				{ x1, y1, 0.0f, 1.0f, u1, v1 }
			};
			pDev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(PostQuadVertex1));
		}
	}

	pDev->SetPixelShader(0);
	pDev->SetTexture(0, nullptr);
	pDev->SetTexture(1, nullptr);
}

void W3DPostProcess::renderQuad4Tap(IDirect3DTexture8 *tex, DWORD pixelShader, int width, int height,
                                    float offsetU, float offsetV,
                                    float u0, float v0, float u1, float v1)
{
	LPDIRECT3DDEVICE8 pDev = DX8Wrapper::_Get_D3D_Device8();
	if (!pDev || !tex)
		return;

	float x0 = -0.5f;
	float y0 = -0.5f;
	float x1 = (float)width - 0.5f;
	float y1 = (float)height - 0.5f;

	for (int stage = 0; stage < 4; ++stage)
	{
		pDev->SetTexture(stage, tex);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | stage);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
	}

	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZWRITEENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_LIGHTING, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ALPHABLENDENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ALPHATESTENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_CULLMODE, D3DCULL_NONE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_FOGENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILENABLE, FALSE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_COLORWRITEENABLE, 0xF);

	if (pixelShader)
		pDev->SetPixelShader(pixelShader);
	else
		pDev->SetPixelShader(0);

	pDev->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX4);
	const bool fullUv = (u0 == 0.0f && v0 == 0.0f && u1 == 1.0f && v1 == 1.0f);
	int staticStartVertex = -1;
	if (fullUv && m_quadVB4 && m_bloomWidth > 0 && m_bloomHeight > 0 && m_sceneWidth > 0 && m_sceneHeight > 0)
	{
		if (width == m_bloomWidth && height == m_bloomHeight &&
		    offsetV == 0.0f && std::fabs(offsetU - (1.5f / static_cast<float>(m_bloomWidth))) < 1e-6f)
		{
			staticStartVertex = 0;
		}
		else if (width == m_bloomWidth && height == m_bloomHeight &&
		         offsetU == 0.0f && std::fabs(offsetV - (1.5f / static_cast<float>(m_bloomHeight))) < 1e-6f)
		{
			staticStartVertex = 4;
		}
		else if (width == m_sceneWidth && height == m_sceneHeight &&
		         std::fabs(offsetU - (1.0f / static_cast<float>(m_sceneWidth))) < 1e-6f &&
		         std::fabs(offsetV - (1.0f / static_cast<float>(m_sceneHeight))) < 1e-6f)
		{
			staticStartVertex = 8;
		}
	}

	if (staticStartVertex >= 0)
	{
		pDev->SetStreamSource(0, m_quadVB4, sizeof(PostQuadVertex4));
		pDev->DrawPrimitive(D3DPT_TRIANGLESTRIP, staticStartVertex, 2);
	}
	else
	{
		// Preserve constant interior tap spacing (active edges are replicated into a 2px border before FXAA).
		PostQuadVertex4 quad[4] = {
			// Top-Left (u0, v0)
			{ x0, y0, 0.0f, 1.0f,
			  u0 - 1.5f * offsetU, v0 - 1.5f * offsetV,
			  u0 - 0.5f * offsetU, v0 - 0.5f * offsetV,
			  u0 + 0.5f * offsetU, v0 + 0.5f * offsetV,
			  u0 + 1.5f * offsetU, v0 + 1.5f * offsetV },

			// Top-Right (u1, v0)
			{ x1, y0, 0.0f, 1.0f,
			  u1 - 1.5f * offsetU, v0 - 1.5f * offsetV,
			  u1 - 0.5f * offsetU, v0 - 0.5f * offsetV,
			  u1 + 0.5f * offsetU, v0 + 0.5f * offsetV,
			  u1 + 1.5f * offsetU, v0 + 1.5f * offsetV },

			// Bottom-Left (u0, v1)
			{ x0, y1, 0.0f, 1.0f,
			  u0 - 1.5f * offsetU, v1 - 1.5f * offsetV,
			  u0 - 0.5f * offsetU, v1 - 0.5f * offsetV,
			  u0 + 0.5f * offsetU, v1 + 0.5f * offsetV,
			  u0 + 1.5f * offsetU, v1 + 1.5f * offsetV },

			// Bottom-Right (u1, v1)
			{ x1, y1, 0.0f, 1.0f,
			  u1 - 1.5f * offsetU, v1 - 1.5f * offsetV,
			  u1 - 0.5f * offsetU, v1 - 0.5f * offsetV,
			  u1 + 0.5f * offsetU, v1 + 0.5f * offsetV,
			  u1 + 1.5f * offsetU, v1 + 1.5f * offsetV }
		};
		pDev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(PostQuadVertex4));
	}

	pDev->SetPixelShader(0);
	for (int stage = 0; stage < 4; ++stage)
		pDev->SetTexture(stage, nullptr);
}
