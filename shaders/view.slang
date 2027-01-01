#include "binds.slang"

[shader("vertex")]
float4 fxmain(uint id : SV_VertexID) : SV_Position {
	const float2 uv = float2((id << 1) & 2, id & 2);
	return float4(uv * 2.0 - 1.0, 0.0, 1.0);
}

[shader("fragment")]
float4 dvmain(float4 pos : SV_Position) : SV_Target {
	if (pc.mode == VIEWNORMAL || pc.mode == VIEWLIFT) {
		const float4 n = tex[TEXNORMAL].Load(int3(int2(pos.xy), 0));
		return float4((pc.mode == VIEWNORMAL ? octi(n.xy) * 0.5 + 0.5 : float3(n.z * 20.0)) * n.w, 1.0);
	}

	float grey = 0.0;

	if (pc.mode == VIEWDEPTH) {
		const float z = tex[TEXDEPTH].Load(int3(int2(pos.xy), 0)).r;
		const float d = length(relpos(pos.xy, z));
		grey = 1.0 - saturate(log2(1.0 + d) / 13.0);
	}

	if (pc.mode == VIEWMASK) {
		const uint nray = cammats[pc.frameIndex].nray;
		const uint bits = uint(tex[TEXMASK].Load(int3(int2(pos.xy), 0)).r * 65535.0 + 0.5);
		grey = float(countbits(bits & ((1u << nray) - 1u))) / float(nray);
	}

	return float4(grey, grey, grey, 1.0);
}
