#pragma once
#include <vulkan/vulkan.h>
#include <core/rvk.hpp>
#include <fastgltf/core.hpp>
#include <rend/rays.hpp>
#include <span>
namespace vkvbo {

	inline void baddr(VmaAllocator alloc, GpuBuffer& vbdata, VkBufferUsageFlags usage) {
		if (!(usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT))
			return;

		VmaAllocatorInfo vinfo{};
		vmaGetAllocatorInfo(alloc, &vinfo);

		VkBufferDeviceAddressInfo dinfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
		dinfo.buffer = vbdata.buffer;
		vbdata.address = vkGetBufferDeviceAddress(vinfo.device, &dinfo);
	}

	inline bool init(VmaAllocator alloc, GpuBuffer& vbdata, VkDeviceSize bsize, VkBufferUsageFlags usage, std::span<const uint32_t> fams = {}) {
		VkBufferCreateInfo binfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		binfo.size = bsize;
		binfo.usage = usage;
		binfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		if (fams.size() > 1) {
			binfo.sharingMode = VK_SHARING_MODE_CONCURRENT;
			binfo.queueFamilyIndexCount = static_cast<uint32_t>(fams.size());
			binfo.pQueueFamilyIndices = fams.data();
		}

		VmaAllocationCreateInfo bainfo{};
		bainfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		if (vmaCreateBuffer(alloc, &binfo, &bainfo, &vbdata.buffer, &vbdata.alloc, nullptr) != VK_SUCCESS) {
			std::cerr << "gpu out of memory probably, memory attempted to allocate: " << bsize << "\n";
			return false;
		}

		vbdata.size = bsize;
		baddr(alloc, vbdata, usage);

		return true;
	}

	inline bool minit(VmaAllocator alloc, GpuBuffer& vbdata, VkDeviceSize bsize, VkBufferUsageFlags usage) {
		VkBufferCreateInfo binfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		binfo.size = bsize;
		binfo.usage = usage;
		binfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo bainfo{};
		bainfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
		bainfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

		VmaAllocationInfo ainfo{};

		if (vmaCreateBuffer(alloc, &binfo, &bainfo, &vbdata.buffer, &vbdata.alloc, &ainfo) != VK_SUCCESS) {
			std::cerr << "gpu out of memory probably, memory attempted to allocate: " << bsize << "\n";
			return false;
		}

		vbdata.size = bsize;
		vbdata.mapped = ainfo.pMappedData;
		baddr(alloc, vbdata, usage);

		return true;
	}
};
