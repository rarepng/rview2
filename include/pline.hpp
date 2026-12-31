#pragma once
#include <core/rvk.hpp>
#include <SDL3/SDL_log.h>
#include <array>
#include <atomic>
#include <inplace_vector>
#include <string>
#include <string_view>
#include <vulkan/vulkan.h>
#include <vector>
#include <vkshader.hpp>
#include <VkBootstrap.h>
#include <glm/glm.hpp>

namespace pline {
	struct pinfo {
		std::string_view vx;
		std::string_view px;
		std::inplace_vector<VkFormat, 2> colours{};
		VkFormat depth = VK_FORMAT_UNDEFINED;
		bool blend = false;
		VkCullModeFlags cull = VK_CULL_MODE_BACK_BIT;
	};

	struct lpline {
		std::atomic<VkPipeline> pipe{VK_NULL_HANDLE};
		std::atomic<bool> asked{false};
	};

	using pmake = bool (*)(rvkbucket&, VkPipeline&) noexcept;

	inline bool init(rdev& objs, VkPipelineLayout layout, VkPipeline& pipeline, const pinfo& p) {
		const VkDevice dev = objs.vkdevice.device;
		const std::array<VkShaderModule, 2> shaders{vkshader::loadshader(dev, p.vx), vkshader::loadshader(dev, p.px)};

		const auto drop = [&] {
			for (const auto& s : shaders)
				vkDestroyShaderModule(dev, s, nullptr);
		};

		if (shaders[0] == VK_NULL_HANDLE || shaders[1] == VK_NULL_HANDLE) {
			drop();
			return false;
		}

		std::array<VkPipelineShaderStageCreateInfo, 2> shaderStageInfo{};
		for (size_t i{0}; i < shaders.size(); i++) {
			shaderStageInfo[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			shaderStageInfo[i].module = shaders[i];
			shaderStageInfo[i].pName = "main";
		}

		shaderStageInfo.front().stage = VK_SHADER_STAGE_VERTEX_BIT;
		shaderStageInfo.back().stage = VK_SHADER_STAGE_FRAGMENT_BIT;

		VkPipelineVertexInputStateCreateInfo vertexInputInfo{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
		vertexInputInfo.vertexBindingDescriptionCount = 0;
		vertexInputInfo.pVertexBindingDescriptions = nullptr;
		vertexInputInfo.vertexAttributeDescriptionCount = 0;
		vertexInputInfo.pVertexAttributeDescriptions = nullptr;

		VkPipelineInputAssemblyStateCreateInfo inputAssemblyInfo{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
		inputAssemblyInfo.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		inputAssemblyInfo.primitiveRestartEnable = VK_FALSE;

		VkPipelineViewportStateCreateInfo viewportStateInfo{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
		viewportStateInfo.viewportCount = 1;
		viewportStateInfo.scissorCount = 1;

		VkPipelineRasterizationStateCreateInfo rasterizerInfo{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
		rasterizerInfo.depthClampEnable = VK_FALSE;
		rasterizerInfo.rasterizerDiscardEnable = VK_FALSE;
		rasterizerInfo.polygonMode = VK_POLYGON_MODE_FILL;
		rasterizerInfo.lineWidth = 1.0f;
		rasterizerInfo.cullMode = p.cull;
		rasterizerInfo.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		rasterizerInfo.depthBiasEnable = VK_FALSE;

		VkPipelineMultisampleStateCreateInfo multisamplingInfo{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
		multisamplingInfo.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineColorBlendAttachmentState colorBlendAttachment{};
		colorBlendAttachment.colorWriteMask =
			VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		colorBlendAttachment.blendEnable = VK_FALSE;
		colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
		colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

		std::array<VkPipelineColorBlendAttachmentState, 2> blends{colorBlendAttachment, colorBlendAttachment};
		blends[0].blendEnable = p.blend ? VK_TRUE : VK_FALSE;

		VkPipelineColorBlendStateCreateInfo colorBlendingInfo{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
		colorBlendingInfo.attachmentCount = static_cast<uint32_t>(p.colours.size());
		colorBlendingInfo.pAttachments = blends.data();

		const VkBool32 ztest = p.depth != VK_FORMAT_UNDEFINED ? VK_TRUE : VK_FALSE;

		VkPipelineDepthStencilStateCreateInfo depthStencilInfo{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
		depthStencilInfo.depthTestEnable = ztest;
		depthStencilInfo.depthWriteEnable = ztest;
		depthStencilInfo.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
		depthStencilInfo.minDepthBounds = 0.0f;
		depthStencilInfo.maxDepthBounds = 1.0f;

		constexpr std::array dynStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_LINE_WIDTH};
		VkPipelineDynamicStateCreateInfo dynStatesInfo{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
		dynStatesInfo.dynamicStateCount = static_cast<uint32_t>(dynStates.size());
		dynStatesInfo.pDynamicStates = dynStates.data();

		VkPipelineRenderingCreateInfo plinerenderinginfo{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
		plinerenderinginfo.colorAttachmentCount = static_cast<uint32_t>(p.colours.size());
		plinerenderinginfo.pColorAttachmentFormats = p.colours.data();
		plinerenderinginfo.depthAttachmentFormat = p.depth;

		VkGraphicsPipelineCreateInfo pipelineCreateInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
		pipelineCreateInfo.pNext = &plinerenderinginfo;
		pipelineCreateInfo.stageCount = static_cast<uint32_t>(shaderStageInfo.size());
		pipelineCreateInfo.pStages = shaderStageInfo.data();
		pipelineCreateInfo.pVertexInputState = &vertexInputInfo;
		pipelineCreateInfo.pInputAssemblyState = &inputAssemblyInfo;
		pipelineCreateInfo.pViewportState = &viewportStateInfo;
		pipelineCreateInfo.pRasterizationState = &rasterizerInfo;
		pipelineCreateInfo.pMultisampleState = &multisamplingInfo;
		pipelineCreateInfo.pColorBlendState = &colorBlendingInfo;
		pipelineCreateInfo.pDepthStencilState = &depthStencilInfo;
		pipelineCreateInfo.pDynamicState = &dynStatesInfo;
		pipelineCreateInfo.layout = layout;

		const bool ok = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipelineCreateInfo, nullptr, &pipeline) == VK_SUCCESS;
		drop();
		return ok;
	}
	inline bool initcompute(rdev& objs, VkPipelineLayout layout, VkPipeline& pipeline, std::string_view file) {
		const VkDevice dev = objs.vkdevice.device;
		const VkShaderModule shader = vkshader::loadshader(dev, file);

		if (shader == VK_NULL_HANDLE)
			return false;

		VkComputePipelineCreateInfo pipelineCreateInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
		pipelineCreateInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		pipelineCreateInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		pipelineCreateInfo.stage.module = shader;
		pipelineCreateInfo.stage.pName = "main";
		pipelineCreateInfo.layout = layout;

		const bool ok = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipelineCreateInfo, nullptr, &pipeline) == VK_SUCCESS;
		vkDestroyShaderModule(dev, shader, nullptr);
		return ok;
	}

	inline VkPipeline pget(rvkbucket& objs, lpline& l, pmake make) noexcept {
		const VkPipeline p = l.pipe.load(std::memory_order_acquire);

		if (p != VK_NULL_HANDLE || l.asked.load(std::memory_order_relaxed) || !gjobs.isrun() || l.asked.exchange(true, std::memory_order_relaxed))
			return p;

		gjobs.enqueue(
			[o = &objs, lp = &l, make]() noexcept {
				VkPipeline made = VK_NULL_HANDLE;

				if (make(*o, made))
					lp->pipe.store(made, std::memory_order_release);
				else
					SDL_Log("pline: a switched pipeline could not be made, its pass stays off");
			},
			jprio::low);

		return VK_NULL_HANDLE;
	}

	inline void cleanup(rdev& mvkobjs, VkPipeline& pipeline) {
		vkDestroyPipeline(mvkobjs.vkdevice.device, pipeline, nullptr);
	}
	inline void cleanup(rdev& mvkobjs, lpline& l) {
		vkDestroyPipeline(mvkobjs.vkdevice.device, l.pipe.exchange(VK_NULL_HANDLE, std::memory_order_acq_rel), nullptr);
	}

};
