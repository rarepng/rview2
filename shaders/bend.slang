#ifndef RVBEND
#define RVBEND

#include "binds.slang"

float3 LoadFloatVec3(uint buf, uint offset) {
	uint aligned = offset & ~3;
	uint localOffset = offset & 3;
	if (localOffset == 0)
		return asfloat(vertexBuffers[buf].Load3(aligned));

	uint4 w = vertexBuffers[buf].Load4(aligned);
	uint shift = localOffset * 8;
	uint invShift = 32 - shift;
	uint xBits = (w.x >> shift) | (w.y << invShift);
	uint yBits = (w.y >> shift) | (w.z << invShift);
	uint zBits = (w.z >> shift) | (w.w << invShift);
	return asfloat(uint3(xBits, yBits, zBits));
}

float3 LoadInt8Vec3(uint buf, uint offset) {
	uint aligned = offset & ~3;
	uint shift = (offset & 3) * 8;
	uint2 w = vertexBuffers[buf].Load2(aligned);

	uint packedData;
	if (shift == 0)
		packedData = w.x;
	else if (shift == 8)
		packedData = (w.x >> 8) | (w.y << 24);
	else if (shift == 16)
		packedData = (w.x >> 16) | (w.y << 16);
	else
		packedData = (w.x >> 24) | (w.y << 8);

	return max(float3(bit_cast<int8_t4>(packedData).xyz) / 127.0, -1.0);
}

float3 LoadInt16Vec3(uint buf, uint offset) {
	uint aligned = offset & ~3;
	uint shift = (offset & 3) * 8;
	uint3 w = vertexBuffers[buf].Load3(aligned);

	uint2 packed16;
	if (shift == 0) {
		packed16 = w.xy;
	} else if (shift == 8) {
		packed16.x = (w.x >> 8) | (w.y << 24);
		packed16.y = (w.y >> 8) | (w.z << 24);
	} else if (shift == 16) {
		packed16.x = (w.x >> 16) | (w.y << 16);
		packed16.y = (w.y >> 16) | (w.z << 16);
	} else {
		packed16.x = (w.x >> 24) | (w.y << 8);
		packed16.y = (w.y >> 24) | (w.z << 8);
	}

	int16_t4 casted = bit_cast<int16_t4>(packed16);
	return max(float3(casted.xyz) / 32767.0, -1.0);
}

struct bent {
	float3 pos;
	float3 nor;
};

bent vbend(PrimitiveMetadata prim, uint v, uint isSkinned, uint jointOffset, uint morphWeightOffset) {
	float3 inPos = vertexBuffers[prim.posIdx].Load<float3>(v * 12);

	float3 inNormal = float3(0, 1, 0);
	if (prim.norIdx < 0xFFFFFFFF) {
		inNormal = vertexBuffers[prim.norIdx].Load<float3>(v * 12);
	}

	uint4 inJoint = uint4(0);
	float4 inWeight = float4(0.0);

	if (prim.joiIdx != 0xFFFFFFFF) {
		if (prim.jointFmt == 1) {
			uint2 words = vertexBuffers[prim.joiIdx].Load2(v * 8);
			inJoint = uint4(bit_cast<uint16_t4>(words));
		} else {
			uint word = vertexBuffers[prim.joiIdx].Load(v * 4);
			inJoint = uint4(bit_cast<uint8_t4>(word));
		}
	}

	if (prim.weiIdx != 0xFFFFFFFF) {
		if (prim.weightFmt == 2) {
			inWeight = vertexBuffers[prim.weiIdx].Load<float4>(v * 16);
		} else if (prim.weightFmt == 1) {
			uint2 words = vertexBuffers[prim.weiIdx].Load2(v * 8);
			inWeight = float4(bit_cast<uint16_t4>(words)) / 65535.0;
		} else {
			uint word = vertexBuffers[prim.weiIdx].Load(v * 4);
			inWeight = float4(bit_cast<uint8_t4>(word)) / 255.0;
		}
	}

	// if (prim.jointIdx != 0xFFFFFFFF) {
	//   if (prim.jointFmt == 1) {
	//     uint2 words = vertexBuffers[prim.jointIdx].Load2(vertexIndex * 8);
	//     inJoint = uint4(words.x & 0xFFFF, words.x >> 16, words.y & 0xFFFF,
	//                     words.y >> 16);
	//   } else {
	//     uint word = vertexBuffers[prim.jointIdx].Load(vertexIndex * 4);
	//     inJoint = uint4(word & 0xFF, (word >> 8) & 0xFF, (word >> 16) & 0xFF,
	//                     word >> 24);
	//   }
	// }

	// if (prim.weightIdx != 0xFFFFFFFF) {
	//   if (prim.weightFmt == 2) {
	//     inWeight = vertexBuffers[prim.weightIdx].Load<float4>(vertexIndex * 16);
	//   } else if (prim.weightFmt == 1) {
	//     uint2 words = vertexBuffers[prim.weightIdx].Load2(vertexIndex * 8);
	//     inWeight = float4(words.x & 0xFFFF, words.x >> 16, words.y & 0xFFFF,
	//                       words.y >> 16) /
	//                65535.0;
	//   } else {
	//     uint word = vertexBuffers[prim.weightIdx].Load(vertexIndex * 4);
	//     inWeight = float4(word & 0xFF, (word >> 8) & 0xFF, (word >> 16) & 0xFF,
	//                       word >> 24) /
	//                255.0;
	//   }
	// }
	if (prim.targetCount > 0 && prim.morphDeltaIdx != 0xFFFFFFFF &&
			morphWeightOffset != 0xFFFFFFFF) {
		uint bytesPerComponent =
				(prim.morphFormat == 2) ? 1 : ((prim.morphFormat == 1) ? 2 : 4);
		uint targetByteSize = prim.vertexCount * bytesPerComponent * 3;
		uint weightBase = morphWeightOffset + prim.morphBase;

		float3 morphPosDelta = float3(0.0);
		float3 morphNormDelta = float3(0.0);

		for (uint t = 0; t < prim.targetCount; t++) {
			float weight = morphWeights[pc.frameIndex][weightBase + t];

			if (abs(weight) > 0.001) {
				uint targetBaseOffset = prim.morphDeltaIdx + (t * targetByteSize * 2);
				uint posOffset =
						targetBaseOffset + (v * bytesPerComponent * 3);
				uint normOffset = targetBaseOffset + targetByteSize +
						(v * bytesPerComponent * 3);

				if (prim.morphFormat == 2) {
					morphPosDelta += LoadInt8Vec3(prim.morIdx, posOffset) * weight;
					morphNormDelta += LoadInt8Vec3(prim.morIdx, normOffset) * weight;
				} else if (prim.morphFormat == 1) {
					morphPosDelta += LoadInt16Vec3(prim.morIdx, posOffset) * weight;
					morphNormDelta += LoadInt16Vec3(prim.morIdx, normOffset) * weight;
				} else {
					morphPosDelta += LoadFloatVec3(prim.morIdx, posOffset) * weight;
					morphNormDelta += LoadFloatVec3(prim.morIdx, normOffset) * weight;
				}
			}
		}
		inPos += morphPosDelta;
		inNormal += morphNormDelta;
	}

	if (isSkinned > 0) {
		uint skinMode = isSkinned & 0xFFFF;
		uint bindlessPoolID = isSkinned >> 16;

		// DualQuatScale dq0, dq1, dq2, dq3; // just sick of seeing the useless warning..
		DualQuatScale identityDQ = { float4(0.0, 0.0, 0.0, 1.0), float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 0.0) };
		DualQuatScale dq0 = identityDQ;
		DualQuatScale dq1 = identityDQ;
		DualQuatScale dq2 = identityDQ;
		DualQuatScale dq3 = identityDQ;

		if (skinMode == 1) {
			dq0 = globalJoints[pc.frameIndex][jointOffset + inJoint.x];
			dq1 = globalJoints[pc.frameIndex][jointOffset + inJoint.y];
			dq2 = globalJoints[pc.frameIndex][jointOffset + inJoint.z];
			dq3 = globalJoints[pc.frameIndex][jointOffset + inJoint.w];
		} else if (skinMode == 2) {
			dq0 = staticAnimBuffers[bindlessPoolID][jointOffset + inJoint.x];
			dq1 = staticAnimBuffers[bindlessPoolID][jointOffset + inJoint.y];
			dq2 = staticAnimBuffers[bindlessPoolID][jointOffset + inJoint.z];
			dq3 = staticAnimBuffers[bindlessPoolID][jointOffset + inJoint.w];
		}

		if (dot(dq0.real, dq1.real) < 0.0) {
			dq1.real *= -1.0;
			dq1.dual *= -1.0;
		}
		if (dot(dq0.real, dq2.real) < 0.0) {
			dq2.real *= -1.0;
			dq2.dual *= -1.0;
		}
		if (dot(dq0.real, dq3.real) < 0.0) {
			dq3.real *= -1.0;
			dq3.dual *= -1.0;
		}

		float4 blendReal = dq0.real * inWeight.x + dq1.real * inWeight.y +
				dq2.real * inWeight.z + dq3.real * inWeight.w;
		float4 blendDual = dq0.dual * inWeight.x + dq1.dual * inWeight.y +
				dq2.dual * inWeight.z + dq3.dual * inWeight.w;
		float3 blendScale = dq0.scale.xyz * inWeight.x +
				dq1.scale.xyz * inWeight.y +
				dq2.scale.xyz * inWeight.z + dq3.scale.xyz * inWeight.w;

		float invLen = 1.0 / length(blendReal);
		blendReal *= invLen;
		blendDual *= invLen;

		float3 scaledPos = inPos * blendScale;

		float3 rCrossV = cross(blendReal.xyz, scaledPos) + blendReal.w * scaledPos;
		float3 rotatedPos = scaledPos + 2.0 * cross(blendReal.xyz, rCrossV);

		float3 translation =
				2.0 * (blendReal.w * blendDual.xyz - blendDual.w * blendReal.xyz +
				cross(blendReal.xyz, blendDual.xyz));

		inPos = rotatedPos + translation;

		float3 rCrossN = cross(blendReal.xyz, inNormal) + blendReal.w * inNormal;
		float3 finalNormal = inNormal + 2.0 * cross(blendReal.xyz, rCrossN);

		inNormal = finalNormal;
	}

	return { inPos, inNormal };
}

#endif
