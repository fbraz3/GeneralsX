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
//  GraphicsDriverFactory.cpp
//  Descriptor-driven registry and lifecycle dispatch for modular graphics drivers
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Static GraphicsDriverDescriptor registry
//
////////////////////////////////////////////////////////////////////////////////

#include "GraphicsDriver/GraphicsDriver.h"
#include "NullGraphicsDriver.h"

#ifdef SAGE_GFX_DXVK
#include "DXVKGraphicsDriver.h"
#endif

#ifdef SAGE_GFX_D3D8TO9
#include "D3D8To9GraphicsDriver.h"
#endif

#ifdef SAGE_GFX_D3D11
#include "D3D11GraphicsDriver.h"
#endif

#ifdef SAGE_GFX_D3D8_NATIVE
#include "D3D8NativeGraphicsDriver.h"
#endif

#ifdef SAGE_GFX_OPENGL
#include "OpenGLGraphicsDriver.h"
#endif

#ifdef SAGE_GFX_METAL
#include "MetalGraphicsDriver.h"
#endif

#ifdef SAGE_GFX_VULKAN
#include "VulkanGraphicsDriver.h"
#endif

#ifdef SAGE_GFX_WEBGPU
#include "WebGPUGraphicsDriver.h"
#endif

#ifdef SAGE_GFX_WEBGL2
#include "WebGLGraphicsDriver.h"
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace
{

bool equalsIgnoreCase(const char *a, const char *b)
{
	if (!a || !b) {
		return false;
	}
	while (*a && *b) {
		if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b))) {
			return false;
		}
		++a;
		++b;
	}
	return *a == '\0' && *b == '\0';
}

bool isDescriptorUsable(const GraphicsDriverDescriptor *desc, bool checkRuntime, std::string *outReason = nullptr)
{
	if (!desc || !desc->createDirect3D8) {
		if (outReason) {
			*outReason = desc ? "Driver does not provide a CreateDirect3D8 entrypoint" : "Unknown graphics driver";
		}
		return false;
	}
	if (!hasGraphicsPlatform(desc->supportedPlatforms, getCurrentGraphicsPlatform())) {
		if (outReason) {
			*outReason = desc->requirement ? desc->requirement : "Unsupported operating system platform";
		}
		return false;
	}
	if (checkRuntime && desc->probe) {
		char reason[256] = "";
		if (!desc->probe(reason, sizeof(reason))) {
			if (outReason) {
				*outReason = reason[0] != '\0' ? reason : (desc->requirement ? desc->requirement : "Runtime requirements not met");
			}
			return false;
		}
	}
	return true;
}

const GraphicsDriverDescriptor *getDefaultDriver(bool checkRuntime)
{
	for (const GraphicsDriverDescriptor *desc : getRegisteredGraphicsDrivers()) {
		if (isDescriptorUsable(desc, checkRuntime)) {
			return desc;
		}
	}
	return &Null::getDriverDescriptor();
}

const GraphicsDriverDescriptor *findDescriptorById(const char *id)
{
	if (!id || id[0] == '\0') {
		return nullptr;
	}
	for (const GraphicsDriverDescriptor *desc : getRegisteredGraphicsDrivers()) {
		if (!desc) {
			continue;
		}
		if (equalsIgnoreCase(id, desc->id) || (desc->alias && equalsIgnoreCase(id, desc->alias))) {
			return desc;
		}
	}
	return nullptr;
}

std::string s_cliDriver;
std::string s_configuredDriver;
std::string s_lastError;
void *s_sdlWindow = nullptr;
const GraphicsDriverDescriptor *s_activeDriver = nullptr;
const GraphicsDriverDescriptor *s_preInitedDriver = nullptr;
InstancedDrawHook s_instancedHook = {};
GpuTimerHook s_gpuTimerHook = {};
bool s_instancingEnvChecked = false;
bool s_instancingDisabledByEnv = false;
bool s_gpuParticlesEnvChecked = false;
bool s_gpuParticlesDisabledByEnv = false;

bool isGpuInstancingDisabledByEnv()
{
	if (!s_instancingEnvChecked)
	{
		s_instancingEnvChecked = true;
		const char *val = std::getenv("GENERALSX_DISABLE_INSTANCING");
		s_instancingDisabledByEnv = (val != nullptr && val[0] != '\0' &&
			!equalsIgnoreCase(val, "0") &&
			!equalsIgnoreCase(val, "false") &&
			!equalsIgnoreCase(val, "off"));
	}
	return s_instancingDisabledByEnv;
}

bool isGpuParticlesDisabledByEnv()
{
	if (!s_gpuParticlesEnvChecked)
	{
		s_gpuParticlesEnvChecked = true;
		const char *val = std::getenv("GENERALSX_DISABLE_GPU_PARTICLES");
		s_gpuParticlesDisabledByEnv = (val != nullptr && val[0] != '\0' &&
			!equalsIgnoreCase(val, "0") &&
			!equalsIgnoreCase(val, "false") &&
			!equalsIgnoreCase(val, "off"));
	}
	return s_gpuParticlesDisabledByEnv;
}

void captureDescriptorError(const GraphicsDriverDescriptor *desc, const char *fallbackMessage)
{
	if (desc && desc->getLastError) {
		const char *err = desc->getLastError();
		if (err && err[0] != '\0') {
			s_lastError = err;
			return;
		}
	}
	s_lastError = fallbackMessage ? fallbackMessage : "";
}

bool runPreInitOnce(const GraphicsDriverDescriptor *desc)
{
	if (!desc) {
		s_lastError = "No graphics driver descriptor";
		return false;
	}
	if (s_preInitedDriver == desc) {
		return true;
	}
	if (desc->preInit && !desc->preInit()) {
		captureDescriptorError(desc, "Driver pre-initialization failed");
		return false;
	}
	s_preInitedDriver = desc;
	return true;
}

const char *getEffectiveRequestedDriver(const char *preferredDriver)
{
	if (preferredDriver && preferredDriver[0] != '\0') {
		return preferredDriver;
	}
	if (!s_cliDriver.empty()) {
		return s_cliDriver.c_str();
	}
	const char *envDriver = std::getenv("GENERALSX_GRAPHICS_DRIVER");
	if (envDriver && envDriver[0] != '\0') {
		return envDriver;
	}
	if (!s_configuredDriver.empty()) {
		return s_configuredDriver.c_str();
	}
	return nullptr;
}

const GraphicsDriverDescriptor *resolveDriverInternal(const char *preferredDriver, bool checkRuntime, bool *outIsAutoMode)
{
	const char *requested = getEffectiveRequestedDriver(preferredDriver);
	const GraphicsDriverDescriptor *fallback = getDefaultDriver(checkRuntime);

	if (requested && requested[0] != '\0' && !equalsIgnoreCase(requested, "auto")) {
		const GraphicsDriverDescriptor *candidate = findDescriptorById(requested);
		std::string probeReason;
		if (isDescriptorUsable(candidate, checkRuntime, &probeReason)) {
			if (outIsAutoMode) {
				*outIsAutoMode = false;
			}
			return candidate;
		}

		if (!probeReason.empty()) {
			s_lastError = probeReason;
			fprintf(stderr, "WARNING: Requested graphics driver '%s' is not available (%s); using '%s'\n",
				requested, probeReason.c_str(), fallback->id);
		} else {
			fprintf(stderr, "WARNING: Requested graphics driver '%s' is not available in this build; using '%s'\n",
				requested, fallback->id);
		}
		if (outIsAutoMode) {
			*outIsAutoMode = true;
		}
		return fallback;
	}

	if (outIsAutoMode) {
		*outIsAutoMode = true;
	}
	return fallback;
}

const GraphicsDriverDescriptor *getCurrentOrResolvedDriver()
{
	if (s_activeDriver) {
		return s_activeDriver;
	}
	if (s_preInitedDriver) {
		return s_preInitedDriver;
	}
	return resolveDriverInternal(nullptr, true, nullptr);
}

} // namespace

const std::vector<const GraphicsDriverDescriptor *> &getRegisteredGraphicsDrivers()
{
	static const std::vector<const GraphicsDriverDescriptor *> s_drivers = []() {
		std::vector<const GraphicsDriverDescriptor *> list;
#ifdef SAGE_GFX_DXVK
		list.push_back(&DXVK::getDriverDescriptor());
#endif
#ifdef SAGE_GFX_D3D8TO9
		list.push_back(&D3D8To9::getDriverDescriptor());
#endif
#ifdef SAGE_GFX_D3D11
		list.push_back(&D3D11::getDriverDescriptor());
#endif
#ifdef SAGE_GFX_WEBGPU
		list.push_back(&WebGPU::getDriverDescriptor());
#endif
#ifdef SAGE_GFX_WEBGL2
		list.push_back(&WebGL::getDriverDescriptor());
#endif
#ifdef SAGE_GFX_D3D8_NATIVE
		list.push_back(&D3D8Native::getDriverDescriptor());
#endif
#ifdef SAGE_GFX_OPENGL
		list.push_back(&OpenGL::getDriverDescriptor());
#endif
#ifdef SAGE_GFX_METAL
		list.push_back(&Metal::getDriverDescriptor());
#endif
#ifdef SAGE_GFX_VULKAN
		list.push_back(&Vulkan::getDriverDescriptor());
#endif
		list.push_back(&Null::getDriverDescriptor());

		std::stable_sort(list.begin(), list.end(), [](const GraphicsDriverDescriptor *a, const GraphicsDriverDescriptor *b) {
			return a->defaultPriority > b->defaultPriority;
		});
		return list;
	}();
	return s_drivers;
}

void setCommandLineGraphicsDriver(const char *driverId)
{
	s_cliDriver = driverId ? driverId : "";
}

void setConfiguredGraphicsDriver(const char *driverId)
{
	s_configuredDriver = driverId ? driverId : "";
}

void setSDLWindow(void *sdlWindow)
{
	s_sdlWindow = sdlWindow;
}

void *getSDLWindow()
{
	return s_sdlWindow;
}

const GraphicsDriverDescriptor *resolveGraphicsDriver(const char *preferredDriver)
{
	return resolveDriverInternal(preferredDriver, true, nullptr);
}

bool preInitGraphicsDriver(const char *preferredDriver)
{
	bool isAutoMode = true;
	const GraphicsDriverDescriptor *selected = resolveDriverInternal(preferredDriver, true, &isAutoMode);
	if (runPreInitOnce(selected)) {
		return true;
	}

	if (!isAutoMode) {
		fprintf(stderr, "ERROR: Graphics driver '%s' failed pre-initialization\n", selected->id);
		return false;
	}

	for (const GraphicsDriverDescriptor *candidate : getRegisteredGraphicsDrivers()) {
		if (!candidate || candidate == selected || candidate == &Null::getDriverDescriptor()) {
			continue;
		}
		if (!isDescriptorUsable(candidate, true)) {
			continue;
		}
		if (runPreInitOnce(candidate)) {
			fprintf(stderr, "WARNING: Graphics driver '%s' pre-init failed; falling back to '%s'\n",
				selected->id, candidate->id);
			return true;
		}
	}

	return false;
}

uint32_t getActiveGraphicsWindowFlags()
{
	const GraphicsDriverDescriptor *driver = getCurrentOrResolvedDriver();
	return (driver && driver->getSDLWindowFlags) ? driver->getSDLWindowFlags() : 0u;
}

const GraphicsDriverCaps &getActiveGraphicsDriverCaps()
{
	const GraphicsDriverDescriptor *driver = getCurrentOrResolvedDriver();
	return driver ? driver->caps : Null::getDriverDescriptor().caps;
}

::IDirect3D8 *createDirect3D8(uint32_t sdkVersion, const char *preferredDriver)
{
	s_lastError.clear();
	bool isAutoMode = true;
	const GraphicsDriverDescriptor *selected = resolveDriverInternal(preferredDriver, true, &isAutoMode);

	auto tryCreate = [sdkVersion](const GraphicsDriverDescriptor *driver) -> ::IDirect3D8 * {
		if (!driver || !driver->createDirect3D8) {
			return nullptr;
		}
		if (!runPreInitOnce(driver)) {
			return nullptr;
		}
		s_activeDriver = driver;
		fprintf(stderr, "INFO: Creating %s graphics backend\n", driver->displayName);
		::IDirect3D8 *iface = driver->createDirect3D8(sdkVersion);
		if (!iface) {
			captureDescriptorError(driver, "Failed to initialize Direct3D 8 interface");
			if (!s_lastError.empty()) {
				fprintf(stderr, "WARNING: Graphics driver '%s' creation failed: %s\n", driver->id, s_lastError.c_str());
			}
			if (driver->shutdown) {
				driver->shutdown();
			}
			s_activeDriver = nullptr;
			return nullptr;
		}
		s_lastError.clear();
		return iface;
	};

	if (::IDirect3D8 *iface = tryCreate(selected)) {
		return iface;
	}

	if (!isAutoMode) {
		return nullptr;
	}

	for (const GraphicsDriverDescriptor *candidate : getRegisteredGraphicsDrivers()) {
		if (!candidate || candidate == selected || candidate == &Null::getDriverDescriptor()) {
			continue;
		}
		if (!isDescriptorUsable(candidate, true)) {
			continue;
		}
		fprintf(stderr, "WARNING: Graphics driver '%s' failed initialization; trying fallback '%s'\n",
			selected->id, candidate->id);
		if (::IDirect3D8 *iface = tryCreate(candidate)) {
			return iface;
		}
	}

	return nullptr;
}

void shutdownActiveGraphicsDriver()
{
	if (s_activeDriver && s_activeDriver->shutdown) {
		s_activeDriver->shutdown();
	}
	s_activeDriver = nullptr;
}

bool canSubmitFrame()
{
	if (s_activeDriver && s_activeDriver->canSubmitFrame) {
		return s_activeDriver->canSubmitFrame();
	}
	return true;
}

const char *getActiveGraphicsDriverName()
{
	if (s_activeDriver) {
		return s_activeDriver->id;
	}
	if (s_preInitedDriver) {
		return s_preInitedDriver->id;
	}
	return resolveDriverInternal(nullptr, true, nullptr)->id;
}

std::vector<const char *> getAvailableGraphicsDrivers()
{
	std::vector<const char *> drivers;
	drivers.push_back("auto");
	for (const GraphicsDriverDescriptor *desc : getRegisteredGraphicsDrivers()) {
		if (desc && desc->selectableInUI && isDescriptorUsable(desc, true)) {
			drivers.push_back(desc->id);
		}
	}
	return drivers;
}

const char *getGraphicsDriverDisplayName(const char *driverId)
{
	if (!driverId || equalsIgnoreCase(driverId, "auto")) {
		return "Auto (Default)";
	}
	if (const GraphicsDriverDescriptor *desc = findDescriptorById(driverId)) {
		return desc->displayName;
	}
	return driverId;
}

bool probeGraphicsDriver(const char *driverId, char *reasonBuffer, size_t reasonBufferSize)
{
	const GraphicsDriverDescriptor *desc = findDescriptorById(driverId);
	std::string reason;
	const bool usable = isDescriptorUsable(desc, true, &reason);
	if (reasonBuffer && reasonBufferSize > 0) {
		std::snprintf(reasonBuffer, reasonBufferSize, "%s", usable ? "" : reason.c_str());
	}
	return usable;
}

const char *getLastGraphicsDriverError()
{
	return s_lastError.c_str();
}

void registerInstancedDrawHook(const InstancedDrawHook &hook)
{
	s_instancedHook = hook;
}

void unregisterInstancedDrawHook(void *deviceToken)
{
	if (s_instancedHook.deviceToken == deviceToken)
	{
		s_instancedHook = {};
	s_gpuTimerHook = {};
	}
}

bool supportsGpuInstancing(void *d3d8Device)
{
	if (isGpuInstancingDisabledByEnv())
	{
		return false;
	}
	return d3d8Device != nullptr &&
		s_instancedHook.deviceToken == d3d8Device &&
		s_instancedHook.supportsGpuInstancing != nullptr &&
		s_instancedHook.supportsGpuInstancing(d3d8Device);
}

bool drawIndexedInstanced(
	void *d3d8Device,
	uint32_t primitiveType,
	uint32_t minVertexIndex,
	uint32_t numVertices,
	uint32_t startIndex,
	uint32_t primCount,
	const RigidInstanceMatrix *instances,
	uint32_t instanceCount)
{
	if (d3d8Device == nullptr ||
		s_instancedHook.deviceToken != d3d8Device ||
		s_instancedHook.drawIndexedInstanced == nullptr)
	{
		return false;
	}
	return s_instancedHook.drawIndexedInstanced(
		d3d8Device,
		primitiveType,
		minVertexIndex,
		numVertices,
		startIndex,
		primCount,
		instances,
		instanceCount);
}

bool supportsGpuBillboardInstancing(void *d3d8Device)
{
	if (isGpuParticlesDisabledByEnv())
	{
		return false;
	}
	return d3d8Device != nullptr &&
		s_instancedHook.deviceToken == d3d8Device &&
		s_instancedHook.supportsGpuBillboardInstancing != nullptr &&
		s_instancedHook.supportsGpuBillboardInstancing(d3d8Device);
}

bool drawBillboardsInstanced(
	void *d3d8Device,
	const BillboardInstance *instances,
	uint32_t instanceCount)
{
	if (d3d8Device == nullptr ||
		s_instancedHook.deviceToken != d3d8Device ||
		s_instancedHook.drawBillboardsInstanced == nullptr)
	{
		return false;
	}
	return s_instancedHook.drawBillboardsInstanced(
		d3d8Device,
		instances,
		instanceCount);
}

void registerGpuTimerHook(const GpuTimerHook &hook)
{
	s_gpuTimerHook = hook;
}

void unregisterGpuTimerHook(void *deviceToken)
{
	if (s_gpuTimerHook.deviceToken == deviceToken)
	{
		s_gpuTimerHook = {};
	}
}

uint64_t getLastGpuFrameTimeNs(void *d3d8Device)
{
	if (d3d8Device == nullptr ||
		s_gpuTimerHook.deviceToken != d3d8Device ||
		s_gpuTimerHook.queryLastGpuFrameTimeNs == nullptr)
	{
		return 0u;
	}
	return s_gpuTimerHook.queryLastGpuFrameTimeNs(d3d8Device);
}

uint64_t getLastGpuFrameSample(void *d3d8Device, uint64_t *outSeq)
{
	if (outSeq)
	{
		*outSeq = 0u;
	}
	if (d3d8Device == nullptr || s_gpuTimerHook.deviceToken != d3d8Device)
	{
		return 0u;
	}
	if (s_gpuTimerHook.queryLastGpuFrameSample != nullptr)
	{
		return s_gpuTimerHook.queryLastGpuFrameSample(d3d8Device, outSeq);
	}
	if (s_gpuTimerHook.queryLastGpuFrameTimeNs != nullptr)
	{
		return s_gpuTimerHook.queryLastGpuFrameTimeNs(d3d8Device);
	}
	return 0u;
}

void resetGraphicsDriverStateForTesting()
{
	s_cliDriver.clear();
	s_configuredDriver.clear();
	s_lastError.clear();
	s_sdlWindow = nullptr;
	s_activeDriver = nullptr;
	s_preInitedDriver = nullptr;
	s_instancedHook = {};
	s_gpuTimerHook = {};
	s_instancingEnvChecked = false;
	s_instancingDisabledByEnv = false;
	s_gpuParticlesEnvChecked = false;
	s_gpuParticlesDisabledByEnv = false;
}

} // namespace Graphics
} // namespace GeneralsX
