#pragma once
#include <SDL3/SDL_events.h>
#include <vulkan/vulkan.h>
#include <core/rvk.hpp>

namespace client {
	void boot(rvkbucket& mvkobjs);
	void event(rvkbucket& mvkobjs, const SDL_Event& e);
	void frame(rvkbucket& mvkobjs);
	void ui(rvkbucket& mvkobjs, VkCommandBuffer c);
	void quit(rvkbucket& mvkobjs);
}
