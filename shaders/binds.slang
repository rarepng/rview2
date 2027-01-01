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

struct PXin {
	float4 sv_pos : SV_Position;
	float3 worldPos;
	float3 normal;
	float3 tangent;
	float3 bitangent;
	float2 uv;
	float4 vColor;
	nointerpolation uint materialID;
	nointerpolation uint tint;
	float lift;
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
[[vk::binding(21, 0)]]
[[vk::image_format("r16")]]
RWTexture2D<float> outpics[];

[vk_push_constant]
ConstantBuffer<vkpushconstants> pc;

float4x4 buildTransform(float3 pos, float4 q, float3 s) {
	float qxx = q.x * q.x; float qyy = q.y * q.y; float qzz = q.z * q.z;
	float qxz = q.x * q.z; float qxy = q.x * q.y; float qyz = q.y * q.z;
	float qwx = q.w * q.x; float qwy = q.w * q.y; float qwz = q.w * q.z;

	float4x4 m;
	m[0][0] = (1.0 - 2.0 * (qyy + qzz)) * s.x;
	m[1][0] = (2.0 * (qxy + qwz))       * s.x;
	m[2][0] = (2.0 * (qxz - qwy))       * s.x;
	m[3][0] = 0.0;
	m[0][1] = (2.0 * (qxy - qwz))       * s.y;
	m[1][1] = (1.0 - 2.0 * (qxx + qzz)) * s.y;
	m[2][1] = (2.0 * (qyz + qwx))       * s.y;
	m[3][1] = 0.0;
	m[0][2] = (2.0 * (qxz + qwy))       * s.z;
	m[1][2] = (2.0 * (qyz - qwx))       * s.z;
	m[2][2] = (1.0 - 2.0 * (qxx + qyy)) * s.z;
	m[3][2] = 0.0;
	m[0][3] = pos.x;
	m[1][3] = pos.y;
	m[2][3] = pos.z;
	m[3][3] = 1.0;

	return m;
}

float3 relpos(float2 pix, float z) {
	const float2 ndc = pix * cammats[pc.frameIndex].screen.zw * 2.0 - 1.0;
	const float4 p = mul(cammats[pc.frameIndex].invrel, float4(ndc.x, -ndc.y, z, 1.0));
	return p.xyz / p.w;
}

float2 octo(float3 n) {
	const float2 p = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
	return n.z >= 0.0 ? p : (1.0 - abs(p.yx)) * select(p >= 0.0, float2(1.0), float2(-1.0));
}

float3 octi(float2 e) {
	const float z = 1.0 - abs(e.x) - abs(e.y);
	const float t = saturate(-z);
	return normalize(float3(e - select(e >= 0.0, float2(t), float2(-t)), z));
}

uint npack(float3 n) {
	const float3 m = dot(n, n) > 0.0 ? n : float3(0, 1, 0);
	return bit_cast<uint>(int16_t2(round(octo(m) * 32767.0)));
}

float3 nopen(uint p) {
	return octi(float2(bit_cast<int16_t2>(p)) / 32767.0);
}

#endif
