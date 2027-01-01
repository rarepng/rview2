#include "hit.slang"

[shader("compute")]
[numthreads(8, 8, 1)]
void mkmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= uint2(cammats[pc.frameIndex].screen.xy)))
		return;

	const int3 at = int3(int2(id.xy), 0);
	const float z = tex[TEXDEPTH].Load(at).r;
	const float4 n = tex[TEXNORMAL].Load(at);
	uint bits = 0xFFFF;

	if (z != 0.0 && n.w != 0.0) {
		const uint nray = cammats[pc.frameIndex].nray;
		const float3 nor = octi(n.xy);
		const float3 rel = relpos(float2(id.xy) + 0.5, z);
		const float3 pos = cammats[pc.frameIndex].camPos + rel;
		const float m = max(abs(pos.x), max(abs(pos.y), abs(pos.z)));

		RayDesc ray;
		ray.Origin = pos + nor * (n.z + 0.0005 + 0.0000003 * m + 0.00002 * length(rel));
		ray.TMin = 0.0;
		ray.TMax = 100000.0;

		for (uint i = 0; i < nray; ++i) {
			ray.Direction = cammats[pc.frameIndex].edir[i].xyz;
			bool clear = dot(nor, ray.Direction) > 0.0;

			if (clear) {
				RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
				q.TraceRayInline(RaytracingAccelerationStructure(full(pc.top)), RAY_FLAG_NONE, RAYSHADOW, ray);

				while (q.Proceed()) {
					if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
						scounts(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
						q.CommitNonOpaqueTriangleHit();
				}

				clear = q.CommittedStatus() == COMMITTED_NOTHING;
			}

			bits ^= uint(!clear) << i;
		}
	}

	outpics[PICMASK][id.xy] = float(bits) / 65535.0;
}
