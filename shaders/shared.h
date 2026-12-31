#ifndef RVSHARED
#define RVSHARED

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

using svec2 = glm::vec2;
using svec3 = glm::vec3;
using svec4 = glm::vec4;
using smat4 = glm::mat4;
using squat = glm::quat;

#define SCONST inline constexpr
#define SALIGN alignas(16)
#define SDEF(x) = x
#else
typedef float2 svec2;
typedef float3 svec3;
typedef float4 svec4;
typedef float4x4 smat4;
typedef float4 squat;

#define SCONST static const
#define SALIGN
#define SDEF(x)
#endif
struct SALIGN MaterialData {
	uint32_t albedoIdx;
	uint32_t normalIdx;
	uint32_t ormIdx;
	uint32_t emissiveIdx;

	uint32_t transmissionIdx;
	uint32_t sheenIdx;
	uint32_t clearcoatIdx;
	uint32_t thicknessIdx;

	svec4 baseColorFactor;
	svec3 emissiveFactor;
	float normalScale;

	float roughnessFactor;
	float metallicFactor;
	float transmissionFactor;
	float ior;

	svec3 sheenColorFactor;
	float sheenRoughnessFactor;
	float clearcoatFactor;
	float clearcoatRoughnessFactor;

	float thicknessFactor;
	float envMapMaxLod;

	uint32_t occlusionIdx;
	float occlusionStrength;
	uint32_t alphaMode;
	float alphaCutoff;
};

struct SALIGN GPUInstanceData {
	smat4 worldTransform;
	smat4 normalTransform;
	uint32_t modelID;
	uint32_t jointOffset;
	uint32_t isSkinned;
	uint32_t tint; // dbg :P can replace whenever
	uint32_t firstIndex;
	int32_t vertexOffset;
	uint32_t morphWeightOffset;
};

struct SALIGN GPUEntityState {
	svec3 position;
	uint32_t tint; // dbg counterpart ^^^^^^
	squat rotation;
	svec4 scale;
	uint32_t modelID;
	uint32_t jointOffset;
	uint32_t isSkinned;
	uint32_t morphWeightOffset;
};

struct SALIGN DualQuatScale {
	squat real SDEF({});
	squat dual SDEF({});
	svec4 scale SDEF({});
};

struct PrimitiveMetadata {
	uint32_t indexCount SDEF(0);
	uint32_t indexByteOffset SDEF(0);
	uint32_t indexType SDEF(0);
	uint32_t posIdx SDEF(0xFFFFFFFF);
	uint32_t norIdx SDEF(0xFFFFFFFF);
	uint32_t tanIdx SDEF(0xFFFFFFFF);
	uint32_t texIdx SDEF(0xFFFFFFFF);
	uint32_t joiIdx SDEF(0xFFFFFFFF);
	uint32_t weiIdx SDEF(0xFFFFFFFF);
	uint32_t materialID SDEF(0);
	uint32_t jointFmt SDEF(0);
	uint32_t weightFmt SDEF(2);
	uint32_t targetCount SDEF(0);
	uint32_t morphDeltaIdx SDEF(0xFFFFFFFF);
	uint32_t morphFormat SDEF(0);
	uint32_t vertexCount SDEF(0);
	float aabbMinX SDEF(0.0f);
	float aabbMinY SDEF(0.0f);
	float aabbMinZ SDEF(0.0f);
	float aabbMaxX SDEF(0.0f);
	float aabbMaxY SDEF(0.0f);
	float aabbMaxZ SDEF(0.0f);
	uint32_t morphBase SDEF(0);
	uint32_t idxIdx SDEF(0xFFFFFFFF);
	uint32_t morIdx SDEF(0xFFFFFFFF);
#ifdef __cplusplus
	void setAABB(svec3 min, svec3 max) {
		aabbMinX = min.x;
		aabbMinY = min.y;
		aabbMinZ = min.z;
		aabbMaxX = max.x;
		aabbMaxY = max.y;
		aabbMaxZ = max.z;
	}
#else
	float3 GetMin() { return float3(aabbMinX, aabbMinY, aabbMinZ); }
	float3 GetMax() { return float3(aabbMaxX, aabbMaxY, aabbMaxZ); }
#endif
};

struct ModelMetadata {
	uint32_t firstPrimitiveIndex;
	uint32_t primitiveCount;
	float aabbMinX SDEF(0.0f);
	float aabbMinY SDEF(0.0f);
	float aabbMinZ SDEF(0.0f);
	float aabbMaxX SDEF(0.0f);
	float aabbMaxY SDEF(0.0f);
	float aabbMaxZ SDEF(0.0f);
#ifdef __cplusplus
	void setAABB(svec3 min, svec3 max) {
		aabbMinX = min.x;
		aabbMinY = min.y;
		aabbMinZ = min.z;
		aabbMaxX = max.x;
		aabbMaxY = max.y;
		aabbMaxZ = max.z;
	}
#else
	float3 GetMin() { return float3(aabbMinX, aabbMinY, aabbMinZ); }
	float3 GetMax() { return float3(aabbMaxX, aabbMaxY, aabbMaxZ); }
#endif
};

struct vkpushconstants {
	uint32_t stride;
	uint32_t frameIndex;
	uint32_t mode;
};

struct SALIGN cams {
	smat4 view;
	smat4 projection;
	svec3 camPos;
	float _pad;
	smat4 invrel;
	svec4 screen;
};

SCONST uint32_t ALPHASOLID = 0;
SCONST uint32_t ALPHACUT = 1;
SCONST uint32_t ALPHABLEND = 2;
SCONST uint32_t MAXDRAWS = 100000;
SCONST uint32_t MAXMODELPRIMS = 1024;
SCONST uint32_t TEXDEPTH = 32767;
SCONST uint32_t VIEWDEPTH = 1;

#ifdef __cplusplus
static_assert(sizeof(MaterialData) == 128 && offsetof(MaterialData, normalScale) == 60 && offsetof(MaterialData, sheenRoughnessFactor) == 92);
static_assert(sizeof(GPUInstanceData) == 160 && offsetof(GPUInstanceData, tint) == 140);
static_assert(sizeof(GPUEntityState) == 64 && offsetof(GPUEntityState, tint) == 12 && offsetof(GPUEntityState, rotation) == 16);
static_assert(sizeof(DualQuatScale) == 48);
static_assert(sizeof(PrimitiveMetadata) == 100);
static_assert(sizeof(ModelMetadata) == 32);
static_assert(sizeof(cams) == 224 && offsetof(cams, camPos) == 128 && offsetof(cams, invrel) == 144 && offsetof(cams, screen) == 208);
static_assert(sizeof(vkpushconstants) == 12);
#endif

#endif
