#pragma once
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>
#include <atomic>
#include <core/rvk.hpp>
#include <cstdint>
#include <playout.hpp>
#include <rend/switches.hpp>
#include <vkrenderer.hpp>
#include <vulkan/vulkan.h>
#include "../../shaders/shared.h"

struct rpict {
	VkImage img = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VmaAllocation alloc = nullptr;
	VkExtent2D ext{};
};

struct lpic {
	VkFormat format;
	VkImageUsageFlags usage;
	uint32_t slot;
	uint32_t sslot = 0xFFFFFFFF;
	std::atomic<rpict*> there{nullptr};
	bool asked = false;
	bool bound = false;
	uint64_t used = 0;
	uint64_t frame = 0;
};

inline lpic normpic{
	.format = VK_FORMAT_R16G16B16A16_SFLOAT,
	.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
	.slot = TEXNORMAL,
};

inline lpic maskpic{
	.format = VK_FORMAT_R16_UNORM,
	.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
	.slot = TEXMASK,
	.sslot = PICMASK,
};

inline lpic* g_pics[] = {&normpic, &maskpic};

inline rpict* imake(rdev& objs, const lpic& l, VkExtent2D ext) noexcept {
	const VkImageCreateInfo iinfo{
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = l.format,
		.extent = {ext.width, ext.height, 1},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.usage = l.usage,
	};
	const VmaAllocationCreateInfo ainfo{
		.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
		.usage = VMA_MEMORY_USAGE_AUTO,
		.priority = 1.0f,
	};

	rpict p{.ext = ext};

	if (vmaCreateImage(objs.alloc, &iinfo, &ainfo, &p.img, &p.alloc, nullptr) != VK_SUCCESS)
		return nullptr;

	const VkImageViewCreateInfo vinfo{
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = p.img,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = l.format,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};

	if (vkCreateImageView(objs.vkdevice.device, &vinfo, nullptr, &p.view) != VK_SUCCESS) {
		vmaDestroyImage(objs.alloc, p.img, p.alloc);
		return nullptr;
	}

	return new rpict{p};
}

inline void iwrite(rdev& objs, const lpic& l, VkImageView view) noexcept {
	const VkDescriptorImageInfo seen{.sampler = objs.samplerz[0], .imageView = view, .imageLayout = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL};
	const VkDescriptorImageInfo made{.imageView = view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};

	const VkWriteDescriptorSet writes[] = {
		{
			.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			.dstSet = rview::core::globalBindlessSet,
			.dstBinding = 0,
			.dstArrayElement = l.slot,
			.descriptorCount = 1,
			.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			.pImageInfo = &seen,
		},
		{
			.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			.dstSet = rview::core::globalBindlessSet,
			.dstBinding = 21,
			.dstArrayElement = l.sslot,
			.descriptorCount = 1,
			.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
			.pImageInfo = &made,
		},
	};

	vkUpdateDescriptorSets(objs.vkdevice.device, l.sslot == 0xFFFFFFFF ? 1u : 2u, writes, 0, nullptr);
}

inline void idrop(lpic& l) noexcept {
	const rpict* const p = l.there.load(std::memory_order_acquire);

	if (p == nullptr)
		return;

	vkrenderer::g_asset_death_row.push_back({.textures = {texdata{.img = p->img, .imgview = p->view, .alloc = p->alloc}}});
	l.there.store(nullptr, std::memory_order_relaxed);
	l.asked = false;
	l.bound = false;
	delete p;
}

static_assert(rview::core::MAX_FRAMES_IN_FLIGHT <= 3, "a new size writes its place in binding 0 three frames after the last use");

inline rpict* iget(rvkbucket& objs, lpic& l, VkExtent2D ext) noexcept {
	l.used = SDL_GetTicks();
	l.frame = rview::core::global_frame_counter;
	rpict* const p = l.there.load(std::memory_order_acquire);

	if (p == nullptr) {
		if (l.asked || !gjobs.isrun())
			return nullptr;

		l.asked = true;
		gjobs.enqueue(
			[o = &objs, lp = &l, ext]() noexcept {
				if (rpict* const made = imake(*o, *lp, ext))
					lp->there.store(made, std::memory_order_release);
				else
					SDL_Log("[rview2] pics: the picture at %u could not be made, what needs it stays off", lp->slot);
			},
			jprio::low);

		return nullptr;
	}

	if (p->ext.width != ext.width || p->ext.height != ext.height) {
		idrop(l);
		return nullptr;
	}

	if (!l.bound) {
		iwrite(objs, l, p->view);
		l.bound = true;
	}

	return p;
}

inline void isweep() noexcept {
	static uint32_t turn = 0;

	if ((++turn & 63) != 0)
		return;

	const uint64_t now = SDL_GetTicks();
	const uint64_t frame = rview::core::global_frame_counter;

	for (lpic* const l : g_pics) {
		if (now - l->used >= pickeep && frame - l->frame > 1)
			idrop(*l);
	}
}

inline void iclean() noexcept {
	for (lpic* const l : g_pics)
		idrop(*l);
}
