#include "shade.slang"

shade sfill(PXin in) {
	const MaterialData mat = materials[in.materialID];

	shade s;
	s.base = mat.baseColorFactor.rgb * in.vColor.rgb;
	s.alpha = mat.baseColorFactor.a * in.vColor.a;
	s.metal = mat.metallicFactor;
	s.rough = mat.roughnessFactor;
	s.view = normalize(cammats[pc.frameIndex].camPos - in.worldPos);
	s.occ = 1.0;
	s.occstr = mat.occlusionStrength;
	s.emissive = mat.emissiveFactor;
	s.envlod = mat.envMapMaxLod;

	if (mat.normalIdx < 0xAAAAAAAA)
		s.nor = getNormalFromMap(in.worldPos, in.normal, in.uv, mat.normalIdx, mat.normalScale);
	else
		s.nor = normalize(in.normal);

	const float4 tint = float4(float(in.tint & 0xFF), float((in.tint >> 8) & 0xFF), float((in.tint >> 16) & 0xFF), float(in.tint >> 24)) / 255.0;
	s.base *= tint.rgb;
	s.alpha *= tint.a;

	if (mat.albedoIdx < 0xAAAAAAAA) {
		const float4 texel = tex[mat.albedoIdx].Sample(in.uv);
		s.base *= texel.rgb;
		s.alpha *= texel.a;
	}

	if (mat.ormIdx < 0xAAAAAAAA) {
		const float4 orm = tex[mat.ormIdx].Sample(in.uv);
		s.rough *= orm.g;
		s.metal *= orm.b;

		if (mat.occlusionIdx == mat.ormIdx)
			s.occ = orm.r;
	}

	if (mat.occlusionIdx != mat.ormIdx && mat.occlusionIdx < 0xAAAAAAAA)
		s.occ = tex[mat.occlusionIdx].Sample(in.uv).r;

	if (mat.emissiveIdx < 0xAAAAAAAA)
		s.emissive *= tex[mat.emissiveIdx].Sample(in.uv).rgb;

	s.rough = clamp(s.rough, MIN_ROUGHNESS, 1.0);
	s.metal = clamp(s.metal, 0.0, 1.0);

	return s;
}

[shader("pixel")]
float4 lxmain(PXin in) : SV_Target {
	const shade s = sfill(in);

	if (s.alpha < 0.01)
		discard;

	uint arrive = 0xFFFF;

	if (pc.mode == LITMASK && materials[in.materialID].alphaMode != ALPHABLEND && (in.tint >> 24) == 0xFF) {
		const uint nray = cammats[pc.frameIndex].nray;
		const float m = tex[TEXMASK].Load(int3(int2(in.sv_pos.xy), 0)).r;
		arrive = uint(m * 65535.0 + 0.5) | ((0xFFFFu >> nray) << nray);
	}

	return float4(slight(s, arrive) * 0.6, s.alpha);
}
