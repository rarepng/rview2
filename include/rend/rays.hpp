#pragma once
#include <SDL3/SDL_log.h>
#include <core/rvk.hpp>
#include <cstdint>
#include <glm/glm.hpp>
#include <inplace_vector>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>

namespace rays {
	inline bool on = false;
	inline bool never = false;
	inline uint32_t salign = 0;
	inline std::inplace_vector<uint32_t, 3> fams;

	inline PFN_vkCreateAccelerationStructureKHR fcreate = nullptr;
	inline PFN_vkDestroyAccelerationStructureKHR fdestroy = nullptr;
	inline PFN_vkGetAccelerationStructureBuildSizesKHR fsizes = nullptr;
	inline PFN_vkGetAccelerationStructureDeviceAddressKHR faddr = nullptr;
	inline PFN_vkCmdBuildAccelerationStructuresKHR fbuild = nullptr;
	inline PFN_vkCmdWriteAccelerationStructuresPropertiesKHR fprops = nullptr;
	inline PFN_vkCmdCopyAccelerationStructureKHR fcopy = nullptr;

	inline glm::uvec2 lohi(VkDeviceAddress a) noexcept {
		return {static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32)};
	}

	inline void want(vkb::PhysicalDevice& gpu) noexcept {
		if (never)
			return;

		constexpr VkPhysicalDeviceFeatures feats{.shaderStorageImageExtendedFormats = VK_TRUE, .shaderInt64 = VK_TRUE};
		constexpr VkPhysicalDeviceAccelerationStructureFeaturesKHR sfeats{
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
			.accelerationStructure = VK_TRUE,
		};
		constexpr VkPhysicalDeviceRayQueryFeaturesKHR qfeats{
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
			.rayQuery = VK_TRUE,
		};
		const std::vector<const char*> exts{
			VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
			VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
			VK_KHR_RAY_QUERY_EXTENSION_NAME,
		};

		vkb::PhysicalDevice probe = gpu;
		on = probe.enable_extensions_if_present(exts) && probe.enable_features_if_present(feats) &&
			 probe.enable_extension_features_if_present(sfeats) && probe.enable_extension_features_if_present(qfeats);

		if (on)
			gpu = std::move(probe);
	}

	inline void load(rdev& objs) noexcept {
		const auto grab = [dev = objs.vkdevice.device]<typename F>(F& f, const char* name) {
			f = reinterpret_cast<F>(vkGetDeviceProcAddr(dev, name));
			return f != nullptr;
		};

		on = on && grab(fcreate, "vkCreateAccelerationStructureKHR") && grab(fdestroy, "vkDestroyAccelerationStructureKHR") &&
			 grab(fsizes, "vkGetAccelerationStructureBuildSizesKHR") && grab(faddr, "vkGetAccelerationStructureDeviceAddressKHR") &&
			 grab(fbuild, "vkCmdBuildAccelerationStructuresKHR") && grab(fprops, "vkCmdWriteAccelerationStructuresPropertiesKHR") &&
			 grab(fcopy, "vkCmdCopyAccelerationStructureKHR");

		if (!on) {
			SDL_Log(never ? "[rview2] rays: off, --norays" : "[rview2] rays: off, the card can't");
			return;
		}

		VkPhysicalDeviceAccelerationStructurePropertiesKHR sprops{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
		VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
		props.pNext = &sprops;
		vkGetPhysicalDeviceProperties2(objs.vkdevice.physical_device, &props);

		salign = sprops.minAccelerationStructureScratchOffsetAlignment;
		SDL_Log("[rview2] rays: on, scratch alignment %u", salign);
	}
}
