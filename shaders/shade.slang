#ifndef RVSHADE
#define RVSHADE

#include "red.slang"

struct shade {
	float3 base;
	float alpha;
	float metal;
	float rough;
	float3 nor;
	float3 view;
	float occ;
	float occstr;
	float3 emissive;
	float envlod;
};

float3 slight(shade s, uint arrive) {
	const float3 f0 = float3(0.04);
	const float3 matt = s.base * (float3(1.0) - f0) * (1.0 - s.metal);
	const float3 spec = lerp(f0, s.base, s.metal);
	const float2 brdf = EnvBRDFApprox(s.rough, clamp(abs(dot(s.nor, s.view)), 0.001, 1.0));

	float3 directed = float3(0.0);
	for (uint i = 0; i < cammats[pc.frameIndex].nlight; ++i) {
		const float facing = max(0.0, dot(s.nor, cammats[pc.frameIndex].edir[i].xyz));
		directed += cammats[pc.frameIndex].ecol[i].rgb * (facing * float((arrive >> i) & 1));
	}

	const float3 flat = envMap.SampleLevel(DirToUV(s.nor), 20.0).rgb;
	const float3 mirror = envMap.SampleLevel(DirToUV(normalize(reflect(-s.view, s.nor))), s.rough * s.envlod).rgb;
	const float3 color = lerp(flat, directed, cammats[pc.frameIndex].eamount) * matt + mirror * (spec * brdf.x + brdf.y);

	return lerp(color, color * s.occ, s.occstr) + s.emissive;
}

#endif
