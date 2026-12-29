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
//  VulkanFunctions.cpp
//  Dynamic Vulkan 1.1+ loader via SDL_Vulkan_GetVkGetInstanceProcAddr
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3C Vulkan backend
//
////////////////////////////////////////////////////////////////////////////////

#include "VulkanFunctions.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#endif

#include <cstdio>
#include <cstring>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace Vulkan
{
namespace
{

template<typename Fn>
bool loadInstanceProc(const VulkanFunctions &vk, VkInstance instance, const char *name, Fn &outFn, std::string &outError)
{
	PFN_vkVoidFunction fn = vk.vkGetInstanceProcAddr(instance, name);
	if (!fn)
	{
		outError = std::string("Missing Vulkan instance procedure: ") + name;
		return false;
	}
	outFn = reinterpret_cast<Fn>(fn);
	return true;
}

template<typename Fn>
bool loadDeviceProc(const VulkanFunctions &vk, VkDevice device, const char *name, Fn &outFn, std::string &outError)
{
	PFN_vkVoidFunction fn = vk.vkGetDeviceProcAddr(device, name);
	if (!fn)
	{
		outError = std::string("Missing Vulkan device procedure: ") + name;
		return false;
	}
	outFn = reinterpret_cast<Fn>(fn);
	return true;
}

} // namespace

bool loadVulkanGlobal(VulkanFunctions &vk, std::string &outError)
{
	vk = {};
#ifdef SAGE_USE_SDL3
	if (!SDL_Vulkan_LoadLibrary(nullptr))
	{
		outError = std::string("SDL_Vulkan_LoadLibrary failed: ") + SDL_GetError();
		return false;
	}
	SDL_FunctionPointer procAddr = SDL_Vulkan_GetVkGetInstanceProcAddr();
	if (!procAddr)
	{
		outError = std::string("SDL_Vulkan_GetVkGetInstanceProcAddr failed: ") + SDL_GetError();
		return false;
	}
	vk.vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(procAddr);

	vk.vkEnumerateInstanceVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
		vk.vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));

	if (!loadInstanceProc(vk, nullptr, "vkEnumerateInstanceExtensionProperties", vk.vkEnumerateInstanceExtensionProperties, outError) ||
		!loadInstanceProc(vk, nullptr, "vkCreateInstance", vk.vkCreateInstance, outError))
	{
		return false;
	}
	return true;
#else
	outError = "Vulkan loader requires SAGE_USE_SDL3=ON";
	return false;
#endif
}

bool loadVulkanInstance(VulkanFunctions &vk, VkInstance instance, std::string &outError)
{
	if (!vk.vkGetInstanceProcAddr || !instance)
	{
		outError = "Invalid VkInstance or vkGetInstanceProcAddr";
		return false;
	}

#define GX_LOAD_VK_INST(name) \
	do { \
		if (!loadInstanceProc(vk, instance, #name, vk.name, outError)) { \
			return false; \
		} \
	} while (false)

	GX_LOAD_VK_INST(vkDestroyInstance);
	GX_LOAD_VK_INST(vkEnumeratePhysicalDevices);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceProperties);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceFeatures);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceMemoryProperties);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceQueueFamilyProperties);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceFormatProperties);
	GX_LOAD_VK_INST(vkEnumerateDeviceExtensionProperties);
	GX_LOAD_VK_INST(vkCreateDevice);
	GX_LOAD_VK_INST(vkGetDeviceProcAddr);
	GX_LOAD_VK_INST(vkDestroySurfaceKHR);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceSurfaceSupportKHR);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceSurfaceFormatsKHR);
	GX_LOAD_VK_INST(vkGetPhysicalDeviceSurfacePresentModesKHR);

#undef GX_LOAD_VK_INST
	return true;
}

bool loadVulkanDevice(VulkanFunctions &vk, VkDevice device, std::string &outError)
{
	if (!vk.vkGetDeviceProcAddr || !device)
	{
		outError = "Invalid VkDevice or vkGetDeviceProcAddr";
		return false;
	}

#define GX_LOAD_VK_DEV(name) \
	do { \
		if (!loadDeviceProc(vk, device, #name, vk.name, outError)) { \
			return false; \
		} \
	} while (false)

	GX_LOAD_VK_DEV(vkDestroyDevice);
	GX_LOAD_VK_DEV(vkGetDeviceQueue);
	GX_LOAD_VK_DEV(vkDeviceWaitIdle);
	GX_LOAD_VK_DEV(vkQueueSubmit);
	GX_LOAD_VK_DEV(vkQueueWaitIdle);
	GX_LOAD_VK_DEV(vkQueuePresentKHR);
	GX_LOAD_VK_DEV(vkCreateSwapchainKHR);
	GX_LOAD_VK_DEV(vkDestroySwapchainKHR);
	GX_LOAD_VK_DEV(vkGetSwapchainImagesKHR);
	GX_LOAD_VK_DEV(vkAcquireNextImageKHR);
	GX_LOAD_VK_DEV(vkCreateSemaphore);
	GX_LOAD_VK_DEV(vkDestroySemaphore);
	GX_LOAD_VK_DEV(vkCreateFence);
	GX_LOAD_VK_DEV(vkDestroyFence);
	GX_LOAD_VK_DEV(vkWaitForFences);
	GX_LOAD_VK_DEV(vkResetFences);
	GX_LOAD_VK_DEV(vkCreateCommandPool);
	GX_LOAD_VK_DEV(vkDestroyCommandPool);
	GX_LOAD_VK_DEV(vkResetCommandPool);
	GX_LOAD_VK_DEV(vkAllocateCommandBuffers);
	GX_LOAD_VK_DEV(vkFreeCommandBuffers);
	GX_LOAD_VK_DEV(vkBeginCommandBuffer);
	GX_LOAD_VK_DEV(vkEndCommandBuffer);
	GX_LOAD_VK_DEV(vkResetCommandBuffer);
	GX_LOAD_VK_DEV(vkAllocateMemory);
	GX_LOAD_VK_DEV(vkFreeMemory);
	GX_LOAD_VK_DEV(vkMapMemory);
	GX_LOAD_VK_DEV(vkUnmapMemory);
	GX_LOAD_VK_DEV(vkCreateBuffer);
	GX_LOAD_VK_DEV(vkDestroyBuffer);
	GX_LOAD_VK_DEV(vkGetBufferMemoryRequirements);
	GX_LOAD_VK_DEV(vkBindBufferMemory);
	GX_LOAD_VK_DEV(vkCreateImage);
	GX_LOAD_VK_DEV(vkDestroyImage);
	GX_LOAD_VK_DEV(vkGetImageMemoryRequirements);
	GX_LOAD_VK_DEV(vkBindImageMemory);
	GX_LOAD_VK_DEV(vkCreateImageView);
	GX_LOAD_VK_DEV(vkDestroyImageView);
	GX_LOAD_VK_DEV(vkCreateSampler);
	GX_LOAD_VK_DEV(vkDestroySampler);
	GX_LOAD_VK_DEV(vkCreateShaderModule);
	GX_LOAD_VK_DEV(vkDestroyShaderModule);
	GX_LOAD_VK_DEV(vkCreateDescriptorSetLayout);
	GX_LOAD_VK_DEV(vkDestroyDescriptorSetLayout);
	GX_LOAD_VK_DEV(vkCreateDescriptorPool);
	GX_LOAD_VK_DEV(vkDestroyDescriptorPool);
	GX_LOAD_VK_DEV(vkResetDescriptorPool);
	GX_LOAD_VK_DEV(vkAllocateDescriptorSets);
	GX_LOAD_VK_DEV(vkFreeDescriptorSets);
	GX_LOAD_VK_DEV(vkUpdateDescriptorSets);
	GX_LOAD_VK_DEV(vkCreatePipelineLayout);
	GX_LOAD_VK_DEV(vkDestroyPipelineLayout);
	GX_LOAD_VK_DEV(vkCreateRenderPass);
	GX_LOAD_VK_DEV(vkDestroyRenderPass);
	GX_LOAD_VK_DEV(vkCreateFramebuffer);
	GX_LOAD_VK_DEV(vkDestroyFramebuffer);
	GX_LOAD_VK_DEV(vkCreateGraphicsPipelines);
	GX_LOAD_VK_DEV(vkDestroyPipeline);
	GX_LOAD_VK_DEV(vkCreatePipelineCache);
	GX_LOAD_VK_DEV(vkDestroyPipelineCache);
	// Optional: pipeline cache persistence gracefully falls back if unavailable.
	vk.vkGetPipelineCacheData = reinterpret_cast<PFN_vkGetPipelineCacheData>(vk.vkGetDeviceProcAddr(device, "vkGetPipelineCacheData"));
	GX_LOAD_VK_DEV(vkCmdBeginRenderPass);
	GX_LOAD_VK_DEV(vkCmdEndRenderPass);
	GX_LOAD_VK_DEV(vkCmdClearAttachments);
	GX_LOAD_VK_DEV(vkCmdSetViewport);
	GX_LOAD_VK_DEV(vkCmdSetScissor);
	GX_LOAD_VK_DEV(vkCmdSetDepthBias);
	GX_LOAD_VK_DEV(vkCmdSetStencilReference);
	GX_LOAD_VK_DEV(vkCmdSetStencilCompareMask);
	GX_LOAD_VK_DEV(vkCmdSetStencilWriteMask);
	GX_LOAD_VK_DEV(vkCmdBindPipeline);
	GX_LOAD_VK_DEV(vkCmdBindDescriptorSets);
	GX_LOAD_VK_DEV(vkCmdBindVertexBuffers);
	GX_LOAD_VK_DEV(vkCmdBindIndexBuffer);
	GX_LOAD_VK_DEV(vkCmdDraw);
	GX_LOAD_VK_DEV(vkCmdDrawIndexed);
	GX_LOAD_VK_DEV(vkCmdPipelineBarrier);
	GX_LOAD_VK_DEV(vkCmdCopyBuffer);
	GX_LOAD_VK_DEV(vkCmdCopyBufferToImage);
	GX_LOAD_VK_DEV(vkCmdCopyImageToBuffer);
	GX_LOAD_VK_DEV(vkCmdCopyImage);
	GX_LOAD_VK_DEV(vkCmdBlitImage);

	// Optional: GPU timestamp queries for Dynamic Resolution Scaling (fall back cleanly when absent)
	vk.vkCreateQueryPool = reinterpret_cast<PFN_vkCreateQueryPool>(vk.vkGetDeviceProcAddr(device, "vkCreateQueryPool"));
	vk.vkDestroyQueryPool = reinterpret_cast<PFN_vkDestroyQueryPool>(vk.vkGetDeviceProcAddr(device, "vkDestroyQueryPool"));
	vk.vkCmdResetQueryPool = reinterpret_cast<PFN_vkCmdResetQueryPool>(vk.vkGetDeviceProcAddr(device, "vkCmdResetQueryPool"));
	vk.vkCmdWriteTimestamp = reinterpret_cast<PFN_vkCmdWriteTimestamp>(vk.vkGetDeviceProcAddr(device, "vkCmdWriteTimestamp"));
	vk.vkGetQueryPoolResults = reinterpret_cast<PFN_vkGetQueryPoolResults>(vk.vkGetDeviceProcAddr(device, "vkGetQueryPoolResults"));

#undef GX_LOAD_VK_DEV
	return true;
}

bool probeVulkanSupport(char *reasonBuffer, size_t reasonSize)
{
	auto setReason = [&](const char *msg) {
		if (reasonBuffer && reasonSize > 0u)
		{
			std::snprintf(reasonBuffer, reasonSize, "%s", msg ? msg : "unknown Vulkan error");
		}
	};

	VulkanFunctions vk;
	std::string err;
	if (!loadVulkanGlobal(vk, err))
	{
		setReason(err.c_str());
		return false;
	}

	uint32_t instanceApi = VK_API_VERSION_1_0;
	if (vk.vkEnumerateInstanceVersion && vk.vkEnumerateInstanceVersion(&instanceApi) == VK_SUCCESS)
	{
		if (instanceApi < VK_API_VERSION_1_1)
		{
			setReason("Vulkan 1.1+ runtime required");
			return false;
		}
	}
	else if (!vk.vkEnumerateInstanceVersion)
	{
		setReason("Vulkan 1.1+ runtime required (missing vkEnumerateInstanceVersion)");
		return false;
	}

#ifdef SAGE_USE_SDL3
	Uint32 sdlExtCount = 0u;
	const char *const *sdlExts = SDL_Vulkan_GetInstanceExtensions(&sdlExtCount);
	if (!sdlExts || sdlExtCount == 0u)
	{
		setReason(SDL_GetError());
		return false;
	}

	std::vector<const char *> enabledExts(sdlExts, sdlExts + sdlExtCount);
	uint32_t availExtCount = 0u;
	bool hasPortability = false;
	if (vk.vkEnumerateInstanceExtensionProperties(nullptr, &availExtCount, nullptr) == VK_SUCCESS && availExtCount > 0u)
	{
		std::vector<VkExtensionProperties> availExts(availExtCount);
		if (vk.vkEnumerateInstanceExtensionProperties(nullptr, &availExtCount, availExts.data()) == VK_SUCCESS)
		{
			for (const VkExtensionProperties &ext : availExts)
			{
				if (std::strcmp(ext.extensionName, "VK_KHR_portability_enumeration") == 0)
				{
					hasPortability = true;
					break;
				}
			}
		}
	}

	VkApplicationInfo appInfo = {};
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName = "GeneralsX";
	appInfo.apiVersion = VK_API_VERSION_1_1;

	VkInstanceCreateInfo ici = {};
	ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	ici.pApplicationInfo = &appInfo;
	if (hasPortability)
	{
		enabledExts.push_back("VK_KHR_portability_enumeration");
		ici.flags |= 0x00000001u; // VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
	}
	ici.enabledExtensionCount = static_cast<uint32_t>(enabledExts.size());
	ici.ppEnabledExtensionNames = enabledExts.data();

	VkInstance probeInst = VK_NULL_HANDLE;
	if (vk.vkCreateInstance(&ici, nullptr, &probeInst) != VK_SUCCESS || !probeInst)
	{
		setReason("Failed to create temporary Vulkan probe instance");
		return false;
	}

	bool hasDevice = false;
	if (loadVulkanInstance(vk, probeInst, err))
	{
		uint32_t devCount = 0u;
		if (vk.vkEnumeratePhysicalDevices(probeInst, &devCount, nullptr) == VK_SUCCESS && devCount > 0u)
		{
			hasDevice = true;
		}
		else
		{
			setReason("No Vulkan physical devices available");
		}
	}
	else
	{
		setReason(err.c_str());
	}

	PFN_vkDestroyInstance destroyInst = reinterpret_cast<PFN_vkDestroyInstance>(
		vk.vkGetInstanceProcAddr(probeInst, "vkDestroyInstance"));
	if (destroyInst)
	{
		destroyInst(probeInst, nullptr);
	}
	if (!hasDevice)
	{
		SDL_Vulkan_UnloadLibrary();
		return false;
	}
#endif

	if (reasonBuffer && reasonSize > 0u)
	{
		reasonBuffer[0] = '\0';
	}
	return true;
}

} // namespace Vulkan
} // namespace Graphics
} // namespace GeneralsX
