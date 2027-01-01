#ifndef RVHIT
#define RVHIT

#include "binds.slang"

uint64_t full(uint2 a) {
	return uint64_t(a.x) | (uint64_t(a.y) << 32);
}

struct surf {
	float3 pos;
	float3 nor;
	float2 uv;
	uint mat;
	uint tint;
};

float2 tmix2(uint buf, uint3 v, float3 w) {
	return asfloat(vertexBuffers[NonUniformResourceIndex(buf)].Load2(v.x * 8)) * w.x +
		   asfloat(vertexBuffers[NonUniformResourceIndex(buf)].Load2(v.y * 8)) * w.y +
		   asfloat(vertexBuffers[NonUniformResourceIndex(buf)].Load2(v.z * 8)) * w.z;
}

float3 tmix3(uint buf, uint3 v, float3 w) {
	return asfloat(vertexBuffers[NonUniformResourceIndex(buf)].Load3(v.x * 12)) * w.x +
		   asfloat(vertexBuffers[NonUniformResourceIndex(buf)].Load3(v.y * 12)) * w.y +
		   asfloat(vertexBuffers[NonUniformResourceIndex(buf)].Load3(v.z * 12)) * w.z;
}

uint3 scorner(PrimitiveMetadata p, uint tri) {
	uint3 v = 3 * tri + uint3(0, 1, 2);

	if (p.indexType == 1) {
		const uint at = p.indexByteOffset + v.x * 2;
		const uint2 two = vertexBuffers[NonUniformResourceIndex(p.idxIdx)].Load2(at & ~3u);
		v = (at & 2) == 0 ? uint3(two.x & 0xFFFF, two.x >> 16, two.y & 0xFFFF) : uint3(two.x >> 16, two.y & 0xFFFF, two.y >> 16);
	} else if (p.indexType == 2) {
		v = vertexBuffers[NonUniformResourceIndex(p.idxIdx)].Load3(p.indexByteOffset + v.x * 4);
	}

	return v;
}

surf sfind(uint inst, uint geo, uint tri, float2 bary) {
	const GPUEntityState e = entityStates[pc.frameIndex][inst];
	const PrimitiveMetadata p = primitiveRegistry[modelRegistry[e.modelID].firstPrimitiveIndex + geo];
	const float3 w = float3(1.0 - bary.x - bary.y, bary.x, bary.y);
	const uint3 v = scorner(p, tri);
	const uint place = e.flags >> EPOSE;
	uint posed = NOPOSE;

	if (place != 0 && pc.nposes != 0)
		posed = pc.starts[place];

	float3 pos;
	float3 nor = float3(0.0, 1.0, 0.0);
	float2 uv = float2(0.0, 0.0);

	if (posed != NOPOSE) {
		const svert a = pc.skins[posed + p.vfirst + v.x];
		const svert b = pc.skins[posed + p.vfirst + v.y];
		const svert c = pc.skins[posed + p.vfirst + v.z];

		pos = a.pos * w.x + b.pos * w.y + c.pos * w.z;
		nor = nopen(a.nor) * w.x + nopen(b.nor) * w.y + nopen(c.nor) * w.z;
	} else {
		pos = tmix3(p.posIdx, v, w);

		if (p.norIdx != 0xFFFFFFFF)
			nor = tmix3(p.norIdx, v, w);
	}

	if (p.texIdx != 0xFFFFFFFF)
		uv = tmix2(p.texIdx, v, w);

	nor /= e.scale;

	surf s;
	s.pos = mul(buildTransform(e.position, e.rotation, e.scale), float4(pos, 1.0)).xyz;
	s.nor = normalize(nor + 2.0 * cross(e.rotation.xyz, cross(e.rotation.xyz, nor) + e.rotation.w * nor));
	s.uv = uv;
	s.mat = p.materialID;
	s.tint = e.tint;
	return s;
}

bool scounts(uint inst, uint geo, uint tri, float2 bary) {
	const PrimitiveMetadata p = primitiveRegistry[modelRegistry[entityStates[pc.frameIndex][inst].modelID].firstPrimitiveIndex + geo];
	const MaterialData m = materials[p.materialID];
	float alpha = m.baseColorFactor.a;

	if (m.albedoIdx < 0xAAAAAAAA) {
		float2 uv = float2(0.0, 0.0);

		if (p.texIdx != 0xFFFFFFFF)
			uv = tmix2(p.texIdx, scorner(p, tri), float3(1.0 - bary.x - bary.y, bary.x, bary.y));

		alpha *= tex[NonUniformResourceIndex(m.albedoIdx)].SampleLevel(uv, 0.0).a;
	}

	return alpha >= (m.alphaMode == ALPHACUT ? m.alphaCutoff : 0.5);
}

float4 scolour(surf s) {
	const MaterialData m = materials[s.mat];
	const float4 tint = float4(uint4(s.tint, s.tint >> 8, s.tint >> 16, s.tint >> 24) & 0xFFu) / 255.0;
	float4 albedo = float4(1.0, 1.0, 1.0, 1.0);

	if (m.albedoIdx < 0xAAAAAAAA)
		albedo = tex[NonUniformResourceIndex(m.albedoIdx)].SampleLevel(s.uv, 0.0);

	return m.baseColorFactor * tint * albedo;
}

#endif
