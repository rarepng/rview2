#include "hit.slang"

[shader("compute")]
[numthreads(64, 1, 1)]
void rowmain(uint3 id : SV_DispatchThreadID) {
	if (id.x >= pc.stride)
		return;

	const GPUEntityState e = entityStates[pc.frameIndex][id.x];
	const float4x4 m = buildTransform(e.position, e.rotation, e.scale);
	const bool casts = (e.flags & ENOSHADOW) == 0 && (e.tint >> 24) == 255;
	const uint place = e.flags >> EPOSE;
	uint2* table = (uint2*)full(pc.table);
	srow* rows = (srow*)full(pc.rows);

	srow r;
	r.r0 = m[0];
	r.r1 = m[1];
	r.r2 = m[2];
	r.idmask = id.x | ((casts ? RAYCAM | RAYSHADOW : RAYCAM) << 24);
	r.offflags = 0;
	r.addr = uint2(0, 0);

	if (place != 0) {
		if (pc.nposes != 0)
			r.addr = pc.homes[place];
	} else if (e.modelID != 0xFFFFFFFF) {
		r.addr = table[e.modelID];
	}

	rows[id.x] = r;
}

[shader("pixel")]
float4 rvmain(float4 pix : SV_Position) : SV_Target {
	RayDesc ray;
	ray.Origin = cammats[pc.frameIndex].camPos;
	ray.TMin = 0.0;
	ray.Direction = normalize(relpos(pix.xy, 0.5));
	ray.TMax = 100000.0;

	RayQuery<RAY_FLAG_NONE> q;
	q.TraceRayInline(RaytracingAccelerationStructure(full(pc.top)), RAY_FLAG_NONE, RAYCAM, ray);

	while (q.Proceed()) {
		if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
			scounts(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
			q.CommitNonOpaqueTriangleHit();
	}

	if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
		return float4(0.0, 0.0, 0.0, 1.0);

	const surf s = sfind(q.CommittedInstanceID(), q.CommittedGeometryIndex(), q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics());
	return float4(scolour(s).rgb * (0.25 + 0.75 * abs(dot(s.nor, ray.Direction))), 1.0);
}
