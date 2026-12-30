#pragma once
#include <vulkan/vulkan.h>
#include <core/rvk.hpp>
#include <fastgltf/core.hpp>
namespace vkvbo {

	inline bool init(VmaAllocator alloc, GpuBuffer& vbdata, VkDeviceSize bsize, VkBufferUsageFlags usage) {
		VkBufferCreateInfo binfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		binfo.size = bsize;
		binfo.usage = usage;
		binfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo bainfo{};
		bainfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		if (vmaCreateBuffer(alloc, &binfo, &bainfo, &vbdata.buffer, &vbdata.alloc, nullptr) != VK_SUCCESS) {
			std::cerr << "gpu out of memory probably, memory attempted to allocate: " << bsize << "\n";
			return false;
		}

		vbdata.size = bsize;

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

		return true;
	}
};
