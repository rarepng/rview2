#pragma once
#include <cstdint>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <new>
#include <array>
#include <initializer_list>
#include <inplace_vector>
#include <iterator>
#include <utility>
#include <vulkan/vulkan.h>
#include <dbg/metrics.hpp>
#include <tracy/Tracy.hpp>

enum struct rres : uint8_t { colour, depth, draws, ndraws, insts, rows, top, normal, mask, skins, bodies, count };
enum struct ruse : uint8_t { cread, cwrite, vread, pread, indirect, target, ztest, bread, bwrite, pray, cray, sread, count };

struct rhow {
	VkPipelineStageFlags2 stage;
	VkAccessFlags2 access;
	VkImageLayout layout;
	bool write;
};

inline constexpr rhow rhows[] = {
	{VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, false},
	{VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL, true},
	{VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, false},
	{VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL, false},
	{VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED, false},
	{VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
	 VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
	 VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
	 true},
	{VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
	 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
	 VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
	 true},
	{VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED, false},
	{VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
	 VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
	 VK_IMAGE_LAYOUT_UNDEFINED,
	 true},
	{VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR, VK_IMAGE_LAYOUT_UNDEFINED, false},
	{VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR, VK_IMAGE_LAYOUT_UNDEFINED, false},
	{VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR, VK_IMAGE_LAYOUT_UNDEFINED, false},
};
static_assert(std::size(rhows) == std::to_underlying(ruse::count));

inline constexpr VkAccessFlags2 rwbits = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
										 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;

struct rstate {
	VkImage img = VK_NULL_HANDLE;
	VkBuffer buf = VK_NULL_HANDLE;
	VkImageAspectFlags aspect = 0;
	VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
	VkPipelineStageFlags2 wstage = 0;
	VkPipelineStageFlags2 rstage = 0;
	VkAccessFlags2 waccess = 0;
};

inline std::array<rstate, std::to_underlying(rres::count)> g_res{};

inline void rimg(rres r, VkImage img, VkImageAspectFlags aspect, VkPipelineStageFlags2 after = 0) noexcept {
	rstate& s = g_res[std::to_underlying(r)];
	s.img = img;
	s.aspect = aspect;
	s.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	s.wstage |= after;
}

inline void rbuf(rres r, VkBuffer buf) noexcept {
	g_res[std::to_underlying(r)] = rstate{.buf = buf};
}

inline void rshare(rres r, VkBuffer buf) noexcept {
	g_res[std::to_underlying(r)].buf = buf;
}

struct rneed {
	rres res;
	ruse use;
};

inline void rplace(VkCommandBuffer c, const std::inplace_vector<rneed, 12>& needs) noexcept {
	std::inplace_vector<VkImageMemoryBarrier2, 12> imgs;
	std::inplace_vector<VkBufferMemoryBarrier2, 12> bufs;
	std::inplace_vector<VkMemoryBarrier2, 12> mems;

	for (const auto [res, use] : needs) {
		const rhow& h = rhows[std::to_underlying(use)];
		rstate& s = g_res[std::to_underlying(res)];

		const bool pic = s.img != VK_NULL_HANDLE;
		const bool moved = pic && s.layout != h.layout;
		const VkPipelineStageFlags2 from = h.write || moved ? s.wstage | s.rstage : s.wstage;

		if (moved || (from != 0 && (h.write || (s.rstage & h.stage) != h.stage))) {
			if (pic)
				imgs.unchecked_push_back(VkImageMemoryBarrier2{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
															   .pNext = nullptr,
															   .srcStageMask = from,
															   .srcAccessMask = s.waccess,
															   .dstStageMask = h.stage,
															   .dstAccessMask = h.access,
															   .oldLayout = s.layout,
															   .newLayout = h.layout,
															   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
															   .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
															   .image = s.img,
															   .subresourceRange = {s.aspect, 0, 1, 0, 1}});
			else if (s.buf == VK_NULL_HANDLE)
				mems.unchecked_push_back(VkMemoryBarrier2{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
														  .pNext = nullptr,
														  .srcStageMask = from,
														  .srcAccessMask = s.waccess,
														  .dstStageMask = h.stage,
														  .dstAccessMask = h.access});
			else
				bufs.unchecked_push_back(VkBufferMemoryBarrier2{.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
																.pNext = nullptr,
																.srcStageMask = from,
																.srcAccessMask = s.waccess,
																.dstStageMask = h.stage,
																.dstAccessMask = h.access,
																.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
																.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
																.buffer = s.buf,
																.offset = 0,
																.size = VK_WHOLE_SIZE});
		}

		if (h.write) {
			s.wstage = h.stage;
			s.waccess = h.access & rwbits;
			s.rstage = 0;
		} else if (moved) {
			s.wstage |= h.stage;
			s.rstage = h.stage;
		} else {
			s.rstage |= h.stage;
		}

		if (pic)
			s.layout = h.layout;
	}

	if (imgs.empty() && bufs.empty() && mems.empty())
		return;

	VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dep.memoryBarrierCount = static_cast<uint32_t>(mems.size());
	dep.pMemoryBarriers = mems.data();
	dep.bufferMemoryBarrierCount = static_cast<uint32_t>(bufs.size());
	dep.pBufferMemoryBarriers = bufs.data();
	dep.imageMemoryBarrierCount = static_cast<uint32_t>(imgs.size());
	dep.pImageMemoryBarriers = imgs.data();
	vkCmdPipelineBarrier2(c, &dep);
}

class alignas(64) RenderGraph {
  public:
	// 1MB [[heap]] but only once at startup ((i hope))
	static constexpr size_t MEMORY_CAPACITY = 1024 * 1024;
	static constexpr size_t MAX_PASSES = 256;

	RenderGraph() {
		// buffer = static_cast<char*>(_aligned_malloc(MEMORY_CAPACITY, 64));
		// mingw :(
		// buffer = new (std::align_val_t{64}) char[MEMORY_CAPACITY];
		buffer = new char[MEMORY_CAPACITY];
	}

	~RenderGraph() {
		clear();
		// _aligned_free(buffer);
		// mingw x2 :(
		// ::operator delete[](buffer, std::align_val_t{64});
		delete[] buffer;
	}

	RenderGraph(const RenderGraph&) = delete;
	RenderGraph& operator=(const RenderGraph&) = delete;

	template <typename F> void add_pass(mpass id, std::initializer_list<rneed> needs, F&& f) {
		using DecayedF = std::decay_t<F>;

		void* ptr = buffer + offset;
		size_t space = MEMORY_CAPACITY - offset;

		void* aligned_ptr = std::align(alignof(DecayedF), sizeof(DecayedF), ptr, space);

		if (!aligned_ptr || pass_count >= MAX_PASSES)
			return;

		offset = MEMORY_CAPACITY - space + sizeof(DecayedF);

		new (aligned_ptr) DecayedF(std::forward<F>(f));

		PassRecord& record = passes[pass_count++];
		record.payload = aligned_ptr;
		record.id = id;
		record.needs = needs;

		record.execute = [](void* data) { (*static_cast<DecayedF*>(data))(); };

		if constexpr (!std::is_trivially_destructible_v<DecayedF>) {
			record.destroy = [](void* data) { static_cast<DecayedF*>(data)->~DecayedF(); };
		} else {
			record.destroy = nullptr;
		}
	}

	template <typename F> void execute(VkCommandBuffer c, F&& wrap) {

		for (uint32_t i = 0; i < pass_count; ++i) {
			// ZoneScopedN("pass");
			wrap(passes[i].id, [c, &r = passes[i]] {
				rplace(c, r.needs);
				r.execute(r.payload);
			});
		}
	}

	inline void clear() {
		for (uint32_t i = pass_count; i-- > 0;) {
			if (passes[i].destroy) {
				passes[i].destroy(passes[i].payload);
			}
		}

		pass_count = 0;
		offset = 0;
	}

  private:
	struct PassRecord {
		void (*execute)(void*);
		void (*destroy)(void*);
		void* payload;
		mpass id;
		std::inplace_vector<rneed, 12> needs;
	};

	char* buffer{nullptr};
	size_t offset{0};

	alignas(64) PassRecord passes[MAX_PASSES]{};
	uint32_t pass_count{0};
};