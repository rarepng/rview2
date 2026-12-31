#include "binds.slang"

[shader("fragment")]
float4 npmain(PXin in) : SV_Target {
	const MaterialData mat = materials[in.materialID];
	const uint talpha = in.tint >> 24;

	if (mat.alphaMode == ALPHABLEND || talpha < 255)
		discard;

	float alpha = mat.baseColorFactor.a * (float(talpha) / 255.0);

	if (mat.albedoIdx < 0xAAAAAAAA)
		alpha *= tex[mat.albedoIdx].Sample(in.uv).a;

	if (alpha < 0.01 || (mat.alphaMode == ALPHACUT && alpha < mat.alphaCutoff))
		discard;

	const float lift = max(0.0, in.lift - dot(in.worldPos - cammats[pc.frameIndex].camPos, in.normal));

	return float4(octo(normalize(in.normal)), lift, 1.0);
}
