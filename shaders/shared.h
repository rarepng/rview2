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
using suvec2 = glm::uvec2;
using smat4 = glm::mat4;
using squat = glm::quat;

#define SCONST inline constexpr
#define SALIGN alignas(16)
#define SDEF(x) = x
#define SPTR(T) uint64_t
#else
typedef float2 svec2;
typedef float3 svec3;
typedef float4 svec4;
typedef uint2 suvec2;
typedef float4x4 smat4;
typedef float4 squat;

#define SCONST static const
#define SALIGN
#define SDEF(x)
#define SPTR(T) T*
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
	uint32_t posed;
	int32_t vertexOffset;
	uint32_t morphWeightOffset;
};

struct SALIGN GPUEntityState {
	svec3 position;
	uint32_t tint; // dbg counterpart ^^^^^^
	squat rotation;
	svec3 scale;
	uint32_t flags;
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
	uint32_t vfirst SDEF(0);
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

struct srow {
	svec4 r0;
	svec4 r1;
	svec4 r2;
	uint32_t idmask;
	uint32_t offflags;
	suvec2 addr;
};

struct spose {
	uint32_t inst;
	uint32_t block;
};

struct svert {
	svec3 pos;
	uint32_t nor;
};

struct vkpushconstants {
	uint32_t stride;
	uint32_t frameIndex;
	uint32_t mode;
	uint32_t nposes;
	suvec2 rows;
	suvec2 table;
	suvec2 top;
	SPTR(spose) poses;
	SPTR(svert) skins;
	SPTR(uint32_t) starts;
	SPTR(suvec2) homes;
};

SCONST uint32_t ENVLIGHTS = 16;

struct SALIGN cams {
	smat4 view;
	smat4 projection;
	svec3 camPos;
	float _pad;
	smat4 invrel;
	svec4 screen;
	svec4 edir[ENVLIGHTS];
	svec4 ecol[ENVLIGHTS];
	float eamount;
	uint32_t nlight;
	uint32_t nray;
	uint32_t _pad2;
};

SCONST uint32_t ALPHASOLID = 0;
SCONST uint32_t ALPHACUT = 1;
SCONST uint32_t ALPHABLEND = 2;
SCONST uint32_t MAXDRAWS = 100000;
SCONST uint32_t MAXMODELPRIMS = 1024;
SCONST uint32_t TEXDEPTH = 32767;
SCONST uint32_t TEXNORMAL = 32766;
SCONST uint32_t TEXMASK = 32765;
SCONST uint32_t PICMASK = 0;
SCONST uint32_t VIEWDEPTH = 1;
SCONST uint32_t ENOSHADOW = 1;
SCONST uint32_t EPOSE = 16;
SCONST uint32_t NOPOSE = 0xFFFFFFFF;
SCONST uint32_t NOVERT = 0x80008000;
SCONST uint32_t RAYCAM = 1;
SCONST uint32_t RAYSHADOW = 2;
SCONST uint32_t VIEWRAYS = 2;
SCONST uint32_t VIEWNORMAL = 3;
SCONST uint32_t VIEWLIFT = 4;
SCONST uint32_t VIEWMASK = 5;
SCONST uint32_t LITMASK = 1;
SCONST uint32_t SKINBLOCK = 64;

#ifdef __cplusplus
static_assert(sizeof(MaterialData) == 128 && offsetof(MaterialData, normalScale) == 60 && offsetof(MaterialData, sheenRoughnessFactor) == 92);
static_assert(sizeof(GPUInstanceData) == 160 && offsetof(GPUInstanceData, tint) == 140);
static_assert(sizeof(GPUEntityState) == 64 && offsetof(GPUEntityState, tint) == 12 && offsetof(GPUEntityState, rotation) == 16 &&
			  offsetof(GPUEntityState, flags) == 44);
static_assert(sizeof(DualQuatScale) == 48);
static_assert(sizeof(PrimitiveMetadata) == 104);
static_assert(sizeof(ModelMetadata) == 32);
static_assert(sizeof(cams) == 752 && offsetof(cams, camPos) == 128 && offsetof(cams, invrel) == 144 && offsetof(cams, screen) == 208 &&
			  offsetof(cams, edir) == 224 && offsetof(cams, ecol) == 480 && offsetof(cams, eamount) == 736);
static_assert(sizeof(srow) == 64 && offsetof(srow, idmask) == 48 && offsetof(srow, addr) == 56);
static_assert(sizeof(spose) == 8);
static_assert(sizeof(svert) == 16);
static_assert(sizeof(vkpushconstants) == 72 && offsetof(vkpushconstants, rows) == 16 && offsetof(vkpushconstants, top) == 32 &&
			  offsetof(vkpushconstants, poses) == 40 && offsetof(vkpushconstants, skins) == 48 && offsetof(vkpushconstants, starts) == 56 &&
			  offsetof(vkpushconstants, homes) == 64);
#endif

#endif
