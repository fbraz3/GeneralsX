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

// FILE: W3DPostProcess.h /////////////////////////////////////////////////////
// GeneralsX @feature fbraz3 08/10/2026 Post-processing pipeline manager for GeneralsX:
//              Offscreen scene color target management, bloom bright-pass
//              extraction & separable Gaussian blur, HDR tone mapping, and
//              FXAA edge antialiasing before UI rendering.
///////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Common/SubsystemInterface.h"
#include "WW3D2/dx8wrapper.h"

class W3DPostProcess : public SubsystemInterface, public DX8_CleanupHook
{
public:
	W3DPostProcess();
	virtual ~W3DPostProcess();

	virtual void init() override;
	virtual void reset() override;
	virtual void update() override;

	// DX8_CleanupHook interface
	virtual void ReleaseResources() override { releaseResources(); releaseShaders(); }
	virtual void ReAcquireResources() override { initShaders(); }

	void releaseResources();
	void releaseShaders();
	bool reacquireResources();

	// Called in W3DDisplay::draw() right before 3D world rendering begins
	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Optional forceNativeScale locks DRS to 1.00 (e.g., singleplayer pause)
	bool beginScene(bool forceNativeScale = false);

	// Called in W3DDisplay::draw() right after drawViews(), before TheInGameUI->DRAW()
	bool endSceneAndApply();

	bool willActivate(bool forceNativeScale = false) const;
	bool isPostProcessActive() const { return m_isSceneActive; }

	// Active DRS sub-viewport & scale accessors for backbuffer-sampling effects (W3DSmudge, W3DShaderManager)
	bool isDynamicResolutionActive() const { return m_drsActiveThisScene; }
	int getSceneTextureWidth() const { return m_sceneWidth; }
	int getSceneTextureHeight() const { return m_sceneHeight; }
	int getActiveSceneWidth() const { return m_activeWidth > 0 ? m_activeWidth : m_sceneWidth; }
	int getActiveSceneHeight() const { return m_activeHeight > 0 ? m_activeHeight : m_sceneHeight; }
	float getActiveScaleX() const { return m_sceneWidth > 0 ? static_cast<float>(getActiveSceneWidth()) / static_cast<float>(m_sceneWidth) : 1.0f; }
	float getActiveScaleY() const { return m_sceneHeight > 0 ? static_cast<float>(getActiveSceneHeight()) / static_cast<float>(m_sceneHeight) : 1.0f; }

private:
	bool initShaders();
	void renderQuad(IDirect3DTexture8 *tex0, DWORD pixelShader, int width, int height,
	                IDirect3DTexture8 *tex1 = nullptr,
	                float u0 = 0.0f, float v0 = 0.0f, float u1 = 1.0f, float v1 = 1.0f,
	                float u1_0 = 0.0f, float v1_0 = 0.0f, float u1_1 = 1.0f, float v1_1 = 1.0f);
	void renderQuad4Tap(IDirect3DTexture8 *tex, DWORD pixelShader, int width, int height,
	                    float offsetU, float offsetV,
	                    float u0 = 0.0f, float v0 = 0.0f, float u1 = 1.0f, float v1 = 1.0f);

	bool m_initialized;
	bool m_isSceneActive;
	bool m_drsActiveThisScene;

	int m_sceneWidth;
	int m_sceneHeight;
	int m_activeWidth;
	int m_activeHeight;
	int m_bloomWidth;
	int m_bloomHeight;
	int m_bloomActiveWidth;
	int m_bloomActiveHeight;

	IDirect3DTexture8 *m_sceneTexture;
	IDirect3DSurface8 *m_sceneSurface;
	IDirect3DSurface8 *m_sceneDepthSurface;

	IDirect3DTexture8 *m_bloomTexture[2];
	IDirect3DSurface8 *m_bloomSurface[2];

	IDirect3DTexture8 *m_compositeTexture;
	IDirect3DSurface8 *m_compositeSurface;

	IDirect3DSurface8 *m_savedRenderTarget;
	IDirect3DSurface8 *m_savedDepthBuffer;
	D3DVIEWPORT8 m_savedViewport;

	DWORD m_psCopy;
	DWORD m_psBloomExtract;
	DWORD m_psBloomBlur4Tap;
	DWORD m_psBloomComposite;
	DWORD m_psBloomCompositeHDR;
	DWORD m_psToneMapOnly;
	DWORD m_psFXAA;

	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Static fullscreen quad vertex buffers to eliminate per-pass DrawPrimitiveUP.
	IDirect3DVertexBuffer8 *m_quadVB1; // 8 verts: [0..3]=bloom size, [4..7]=scene size
	IDirect3DVertexBuffer8 *m_quadVB2; // 4 verts: [0..3]=scene size
	IDirect3DVertexBuffer8 *m_quadVB4; // 12 verts: [0..3]=bloomH, [4..7]=bloomV, [8..11]=fxaa
};

extern W3DPostProcess *TheW3DPostProcess;
