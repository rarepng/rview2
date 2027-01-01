#include "bend.slang"

[shader("compute")]
[numthreads(64, 1, 1)]
void skmain(uint3 gid: SV_GroupID, uint tindex: SV_GroupIndex) {
	const uint g = pc.stride + gid.x;
	uint3 hit = uint3(0);

	if (WaveIsFirstLane()) {
		uint at = 0;

		for (uint n = pc.nposes; n > 1; n -= n / 2) {
			const uint mid = at + n / 2;
			at = pc.poses[mid].block <= g ? mid : at;
		}

		const spose p = pc.poses[at];
		const uint first = (g - p.block) * SKINBLOCK;
		const ModelMetadata m = modelRegistry[entityStates[pc.frameIndex][p.inst].modelID];
		uint part = m.firstPrimitiveIndex;

		for (uint n = m.primitiveCount; n > 1; n -= n / 2) {
			const uint mid = part + n / 2;
			part = primitiveRegistry[mid].vfirst <= first ? mid : part;
		}

		hit = uint3(p.inst, p.block, part);
	}

	hit = WaveReadLaneFirst(hit);

	const PrimitiveMetadata prim = primitiveRegistry[hit.z];
	const uint v = (g - hit.y) * SKINBLOCK - prim.vfirst + tindex;

	if (v >= prim.vertexCount)
		return;

	const GPUEntityState e = entityStates[pc.frameIndex][hit.x];
	const bent b = vbend(prim, v, e.isSkinned, e.jointOffset, e.morphWeightOffset);
	const bool bad = any((asuint(b.pos) & 0x7F800000) == 0x7F800000);
	const svert s = { bad ? float3(0) : b.pos, bad ? NOVERT : npack(b.nor) };

	pc.skins[g * SKINBLOCK + tindex] = s;
}
