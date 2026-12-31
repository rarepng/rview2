#ifndef RVBINDS
#define RVBINDS

#include "shared.h"

struct VkDrawIndirectCommand {
  uint vertexCount;
  uint instanceCount;
  uint firstVertex;
  uint firstInstance;
};

struct VkDrawIndexedIndirectCommand {
  uint indexCount;
  uint instanceCount;
  uint firstIndex;
  int vertexOffset;
  uint firstInstance;
};

//complete mess idfk

[[vk::binding(0, 0)]]
Sampler2D tex[];
[[vk::binding(1, 0)]]
ConstantBuffer<cams> cammats[];
[[vk::binding(2, 0)]]
StructuredBuffer<DualQuatScale> globalJoints[];
[[vk::binding(3, 0)]]
Sampler2D envMap;
[[vk::binding(4, 0)]]
StructuredBuffer<MaterialData> materials;
[[vk::binding(5, 0)]]
ByteAddressBuffer vertexBuffers[];
[[vk::binding(7, 0)]]
RWStructuredBuffer<GPUInstanceData> instanceData[];
[[vk::binding(8, 0)]]
RWStructuredBuffer<VkDrawIndexedIndirectCommand> indirectIDXCommands[];

[[vk::binding(13, 0)]]
StructuredBuffer<PrimitiveMetadata> primitiveRegistry;
[[vk::binding(14, 0)]]
StructuredBuffer<ModelMetadata> modelRegistry;
[[vk::binding(15, 0)]]
RWStructuredBuffer<VkDrawIndirectCommand> indirectCommands[];
[[vk::binding(16, 0)]]
RWStructuredBuffer<uint> indirectDrawCount;
[[vk::binding(18, 0)]]
StructuredBuffer<float> morphWeights[];
[[vk::binding(19, 0)]]
StructuredBuffer<DualQuatScale> staticAnimBuffers[];
[[vk::binding(20, 0)]]
StructuredBuffer<GPUEntityState> entityStates[];

[vk_push_constant]
ConstantBuffer<vkpushconstants> pc;

float3 relpos(float2 pix, float z) {
	const float2 ndc = pix * cammats[pc.frameIndex].screen.zw * 2.0 - 1.0;
	const float4 p = mul(cammats[pc.frameIndex].invrel, float4(ndc.x, -ndc.y, z, 1.0));
	return p.xyz / p.w;
}

#endif
