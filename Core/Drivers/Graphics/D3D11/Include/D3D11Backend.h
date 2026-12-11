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
//  D3D11Backend.h
//  IGfxBackend implementation backed by native Windows Direct3D 11 (PIMPL)
//  GeneralsX @feature Antigravity 10/12/2026 Phase 3D Direct3D 11 backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"

#include <cstddef>
#include <memory>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace D3D11
{

bool probeD3D11Support(char *reasonBuffer, size_t reasonSize);

class D3D11Backend final : public RHI::IGfxBackend
{
public:
	D3D11Backend();
	~D3D11Backend() override;

	bool initializeAdapter() override;
	RHI::GfxAdapterInfo queryAdapterInfo() const override;

	bool createDevice(const RHI::GfxSwapchainDesc &desc) override;
	void destroyDevice() override;
	bool resetDevice(const RHI::GfxSwapchainDesc &desc) override;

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

	bool present() override;

	const std::string &lastError() const;

	struct Impl;

private:
	std::unique_ptr<Impl> m_impl;
};

} // namespace D3D11
} // namespace Graphics
} // namespace GeneralsX
