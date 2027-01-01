#include "bend.slang"

static const float PI = 3.14159265359;
static const float MIN_ROUGHNESS = 0.04;






struct PBRInfo {
  float NdotL;
  float NdotV;
  float NdotH;
  float LdotH;
  float VdotH;
  float perceptualRoughness;
  float metalness;
  float3 reflectance0;
  float3 reflectance90;
  float alphaRoughness;
  float3 diffuseColor;
  float3 specularColor;
};






float3x3 getNormalMatrix(float4x4 worldTransform) {
  float3x3 M = (float3x3)worldTransform;
  float3 c0 = cross(M[1], M[2]);
  float3 c1 = cross(M[2], M[0]);
  float3 c2 = cross(M[0], M[1]);
  float det = dot(M[0], c0);
  return float3x3(c0, c1, c2) / det;
}

float3 getNormalFromMap(float3 worldPos, float3 normal, float2 uv,
                        uint normalIdx, float normalScale) {
  float3 tangentNormal = tex[normalIdx].Sample(uv).rgb * 2.0 - 1.0;
  tangentNormal.xy *= normalScale;

  float3 Q1 = ddx(worldPos);
  float3 Q2 = ddy(worldPos);
  float2 st1 = ddx(uv);
  float2 st2 = ddy(uv);

  float3 N = normalize(normal);
  float3 T = Q1 * st2.y - Q2 * st1.y;
  if (dot(T, T) == 0.0)
    return N;

  // negative where the UVs are mirrored
  float s = (st1.x * st2.y - st2.x * st1.y) < 0.0 ? -1.0 : 1.0;
  T = s * normalize(T);
  float3 B = s * normalize(cross(N, T));

  float3x3 TBN = float3x3(T, B, N);

  return normalize(mul(tangentNormal, TBN));
}
float2 DirToUV(float3 dir) {
  float2 uv = float2(atan2(dir.z, dir.x), asin(-dir.y));
  uv *= float2(0.1591, 0.3183);
  uv += 0.5;
  return uv;
}

float2 EnvBRDFApprox(float Roughness, float NoV) {
  const float4 c0 = float4(-1, -0.0275, -0.572, 0.022);
  const float4 c1 = float4(1, 0.0425, 1.04, -0.04);
  float4 r = Roughness * c0 + c1;
  float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
  float2 AB = float2(-1.04, 1.04) * a004 + r.zw;
  return AB;
}

float3 diffuse(PBRInfo pbrInputs) { return pbrInputs.diffuseColor / PI; }

float3 specularReflection(PBRInfo pbrInputs) {
  return pbrInputs.reflectance0 +
         (pbrInputs.reflectance90 - pbrInputs.reflectance0) *
             pow(clamp(1.0 - pbrInputs.VdotH, 0.0, 1.0), 5.0);
}

float geometricOcclusion(PBRInfo pbrInputs) {
  float NdotL = pbrInputs.NdotL;
  float NdotV = pbrInputs.NdotV;
  float r = pbrInputs.alphaRoughness;

  float attenuationL =
      2.0 * NdotL / (NdotL + sqrt(r * r + (1.0 - r * r) * (NdotL * NdotL)));
  float attenuationV =
      2.0 * NdotV / (NdotV + sqrt(r * r + (1.0 - r * r) * (NdotV * NdotV)));
  return attenuationL * attenuationV;
}

float microfacetDistribution(PBRInfo pbrInputs) {
  float roughnessSq = pbrInputs.alphaRoughness * pbrInputs.alphaRoughness;
  float f =
      (pbrInputs.NdotH * roughnessSq - pbrInputs.NdotH) * pbrInputs.NdotH + 1.0;
  return roughnessSq / (PI * f * f);
}

float3 getIBLContribution(PBRInfo pbrInputs, float3 n, float3 reflection,
                          float envMapMaxLod) {
  float lod = (pbrInputs.perceptualRoughness * envMapMaxLod);

  float2 brdf = EnvBRDFApprox(pbrInputs.perceptualRoughness, pbrInputs.NdotV);

  float3 diffuseLight = envMap.SampleLevel(DirToUV(n), 20.0).rgb;

  float3 specularLight = envMap.SampleLevel(DirToUV(reflection), lod).rgb;

  float3 diff = diffuseLight * pbrInputs.diffuseColor;
  float3 spec = specularLight * (pbrInputs.specularColor * brdf.x + brdf.y);

  return diff + spec;
}


float D_GGX(float NdotH, float roughness) {
  float a = roughness * roughness;
  float a2 = a * a;
  float denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
  return a2 / (PI * denom * denom);
}

float V_SmithGGXCorrelated(float NdotL, float NdotV, float roughness) {
  float a2 = roughness * roughness;
  float GGXV = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
  float GGXL = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
  return 0.5 / (GGXV + GGXL);
}

float3 F_Schlick(float cosTheta, float3 F0) {
  return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

float3 ACESToneMapping(float3 color) {
  const float A = 2.51;
  const float B = 0.03;
  const float C = 2.43;
  const float D = 0.59;
  const float E = 0.14;
  return saturate((color * (A * color + B)) / (color * (C * color + D) + E));
}

//stolen functions from doom hehe
float D_GGX_Anisotropic(float NdotH, float3 H, float3 T, float3 B, float at,
                        float ab) {
  float TdotH = dot(T, H);
  float BdotH = dot(B, H);
  float a2 = at * ab;
  float3 d = float3(ab * TdotH, at * BdotH, a2 * NdotH);
  float d2 = dot(d, d);
  float b2 = a2 / d2;
  return a2 * b2 * b2 / PI;
}
float V_SmithGGXCorrelated_Anisotropic(float at, float ab, float TdotV,
                                       float BdotV, float TdotL, float BdotL,
                                       float NdotV, float NdotL) {
  float lambdaV = NdotL * length(float3(at * TdotV, ab * BdotV, NdotV));
  float lambdaL = NdotV * length(float3(at * TdotL, ab * BdotL, NdotL));
  return 0.5 / (lambdaV + lambdaL);
}
float3 ACES_Fitted(float3 color) {
  const float3x3 ACESInputMat =
      float3x3(0.59719, 0.35458, 0.04823, 0.07600, 0.90834, 0.01566, 0.02840,
               0.13383, 0.83777);
  color = mul(ACESInputMat, color);
  float3 a = color * (color + 0.0245786) - 0.000090537;
  float3 b = color * (0.983729 * color + 0.4329510) + 0.238081;
  return saturate(a / b);
}
float3 ACESFilm(float3 x) {
  float a = 2.51f;
  float b = 0.03f;
  float c = 2.43f;
  float d = 0.59f;
  float e = 0.14f;
  return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}
float3 LinearToSRGB(float3 color) { return pow(color, 1.0 / 2.2); }

// [[EXPERIMENTAL]]

[shader("vertex")]
PXin vxmain(uint vertexID: SV_VertexID, uint id: SV_VulkanInstanceID) {
  PXin out;
  out.sv_pos = float4(0, 0, 0, 0);
  out.worldPos = float3(0);
  out.uv = float2(0);
  out.normal = float3(0, 1, 0);
  out.tangent = float3(0);
  out.bitangent = float3(0);
  out.vColor = float4(1);
  out.tint = 0xFFFFFFFF; // dbg
  out.lift = 0;

  uint16_t2 unpacked = bit_cast<uint16_t2>(id);
  uint globalPrimID = WaveReadLaneFirst((uint)unpacked.x);
  uint instanceID = WaveReadLaneFirst((uint)unpacked.y);

  GPUInstanceData inst = instanceData[pc.frameIndex][instanceID];
  PrimitiveMetadata prim = primitiveRegistry[globalPrimID];

  if (prim.posIdx == 0xFFFFFFFF)
    return out;

  uint vertexIndex = vertexID;

  if (prim.indexType < 3) {
    if (prim.indexType == 0) {
      vertexIndex =
          vertexBuffers[prim.idxIdx].Load<uint8_t>(prim.indexByteOffset + vertexID);
    } else if (prim.indexType == 1) {
      vertexIndex =
          vertexBuffers[prim.idxIdx].Load<uint16_t>(prim.indexByteOffset + (vertexID * 2));
    } else if (prim.indexType == 2) {
      vertexIndex =
          vertexBuffers[prim.idxIdx].Load<uint>(prim.indexByteOffset + (vertexID * 4));
    }
  }
  // safest but slowest
  // if (prim.indexType < 3) {
  //   uint byteOffset = prim.indexByteOffset;
  //   if (prim.indexType == 0) {
  //     uint offset = byteOffset + vertexID;
  //     uint word = rawIndexBuffer.Load(offset & ~3);
  //     vertexIndex = (word >> ((offset & 3) * 8)) & 0xFF;
  //   } else if (prim.indexType == 1) {
  //     uint offset = byteOffset + (vertexID * 2);
  //     uint word = rawIndexBuffer.Load(offset & ~3);
  //     vertexIndex = (word >> ((offset & 2) * 8)) & 0xFFFF;
  //   } else if (prim.indexType == 2) {
  //     uint offset = byteOffset + (vertexID * 4);
  //     uint alignedOffset = offset & ~3;
  //     uint word0 = rawIndexBuffer.Load(alignedOffset);

  //     if ((offset & 3) == 0) {
  //       vertexIndex = word0;
  //     } else {
  //       uint word1 = rawIndexBuffer.Load(alignedOffset + 4);
  //       uint shift = (offset & 3) * 8;
  //       vertexIndex = (word0 >> shift) | (word1 << (32 - shift));
  //     }
  //   }
  // }
  // could be replaced with this if i can gauarantee 4byte alignment
  // if (prim.indexType < 3) {
  //   if (prim.indexType == 0) {
  //     vertexIndex = rawIndexBuffer.Load<uint8_t>(prim.indexByteOffset + vertexID);
  //   } else if (prim.indexType == 1) {
  //     vertexIndex = rawIndexBuffer.Load<uint16_t>(prim.indexByteOffset + (vertexID * 2));
  //   } else if (prim.indexType == 2) {
  //     vertexIndex = rawIndexBuffer.Load<uint>(prim.indexByteOffset + (vertexID * 4));
  //   }
  // }

  uint posSize = 0;
  vertexBuffers[prim.posIdx].GetDimensions(posSize);
  if ((vertexIndex * 12) + 12 > posSize)
    return out;

  float2 inUv = float2(0, 0);
  if (prim.texIdx < 0xFFFFFFFF) {
    inUv = vertexBuffers[prim.texIdx].Load<float2>(vertexIndex * 8);
  }

  bent b;
  if (inst.posed != NOPOSE) {
    svert s = pc.skins[inst.posed + prim.vfirst + vertexIndex];

    if (s.nor == NOVERT)
      return out;

    b.pos = s.pos;
    b.nor = nopen(s.nor);
  } else {
    b = vbend(prim, vertexIndex, inst.isSkinned, inst.jointOffset, inst.morphWeightOffset);
  }

  float4 worldPos = mul(inst.worldTransform, float4(b.pos, 1.0));
  float3x3 normalMat = (float3x3)inst.normalTransform;
  float3 inNormal = b.nor;

  out.worldPos = worldPos.xyz;
  out.sv_pos = mul(mul(cammats[pc.frameIndex].projection, cammats[pc.frameIndex].view), worldPos);
  out.uv = inUv;

  out.materialID = prim.materialID;
  out.tint = inst.tint;
  out.normal = normalize(mul(normalMat, inNormal));
  out.lift = dot(out.worldPos - cammats[pc.frameIndex].camPos, out.normal);

  return out;
}

[shader("pixel")]
float4 pxmain(PXin in) : SV_Target {

  uint matID = in.materialID;
  MaterialData mat = materials[matID];

  float3 N;
  if (mat.normalIdx < 0xAAAAAAAA) {
    // temporarily bypassing tangent until i unify float4 n float3 ones
    N = getNormalFromMap(in.worldPos, in.normal, in.uv, mat.normalIdx,
                         mat.normalScale);
  } else {
    // Fallback if no normal map
    N = normalize(in.normal);
  }

  float3 V = normalize(cammats[pc.frameIndex].camPos - in.worldPos);

  float perceptualRoughness = mat.roughnessFactor;
  float metallic = mat.metallicFactor;
  float3 baseColor = mat.baseColorFactor.rgb * in.vColor.rgb;
  float alpha = mat.baseColorFactor.a * in.vColor.a;

  // DBG
  float4 tint = float4(float(in.tint & 0xFF), float((in.tint >> 8) & 0xFF), float((in.tint >> 16) & 0xFF), float(in.tint >> 24)) / 255.0;
  baseColor *= tint.rgb;
  alpha *= tint.a;

  if (mat.albedoIdx < 0xAAAAAAAA) {
    float4 texColor = tex[mat.albedoIdx].Sample(in.uv);
    baseColor *= texColor.rgb;
    alpha *= texColor.a;
  }

  if (alpha < 0.01)
    discard;

  float occlusion = 1.0;

  if (mat.ormIdx < 0xAAAAAAAA) {
    float4 orm = tex[mat.ormIdx].Sample(in.uv);
    perceptualRoughness = orm.g * perceptualRoughness;
    metallic = orm.b * metallic;

    if (mat.occlusionIdx == mat.ormIdx)
      occlusion = orm.r;
  }

  if (mat.occlusionIdx != mat.ormIdx && mat.occlusionIdx < 0xAAAAAAAA)
    occlusion = tex[mat.occlusionIdx].Sample(in.uv).r;

  perceptualRoughness = clamp(perceptualRoughness, MIN_ROUGHNESS, 1.0);
  metallic = clamp(metallic, 0.0, 1.0);
  float alphaRoughness = perceptualRoughness * perceptualRoughness;

  float3 f0 = float3(0.04);
  float3 diffuseColor = baseColor * (float3(1.0) - f0);
  diffuseColor *= 1.0 - metallic;

  float3 specularColor = lerp(f0, baseColor, metallic);

  float reflectance =
      max(max(specularColor.r, specularColor.g), specularColor.b);
  float reflectance90 = clamp(reflectance * 25.0, 0.0, 1.0);
  float3 specularEnvironmentR0 = specularColor;
  float3 specularEnvironmentR90 = float3(1.0, 1.0, 1.0) * reflectance90;

  float3 L = float3(0, 1, 0);
  float3 H = normalize(L + V);
  float3 reflection = normalize(reflect(-V, N));

  float NdotL = clamp(dot(N, L), 0.001, 1.0);
  float NdotV = clamp(abs(dot(N, V)), 0.001, 1.0);
  float NdotH = clamp(dot(N, H), 0.0, 1.0);
  float LdotH = clamp(dot(L, H), 0.0, 1.0);
  float VdotH = clamp(dot(V, H), 0.0, 1.0);

  PBRInfo pbrInputs;
  pbrInputs.NdotL = NdotL;
  pbrInputs.NdotV = NdotV;
  pbrInputs.NdotH = NdotH;
  pbrInputs.LdotH = LdotH;
  pbrInputs.VdotH = VdotH;
  pbrInputs.perceptualRoughness = perceptualRoughness;
  pbrInputs.metalness = metallic;
  pbrInputs.reflectance0 = specularEnvironmentR0;
  pbrInputs.reflectance90 = specularEnvironmentR90;
  pbrInputs.alphaRoughness = alphaRoughness;
  pbrInputs.diffuseColor = diffuseColor;
  pbrInputs.specularColor = specularColor;

  float3 color = getIBLContribution(pbrInputs, N, reflection, mat.envMapMaxLod);

  // ig occlusion gotta be done some other way idk about
  color = lerp(color, color * occlusion, mat.occlusionStrength);

  float3 emissive = mat.emissiveFactor;
  if (mat.emissiveIdx < 0xAAAAAAAA) {
    emissive *= tex[mat.emissiveIdx].Sample(in.uv).rgb;
  }
  color += emissive;

  color *= 0.6;

  return float4(color, alpha);
}
bool IsVisible(float3 aabbMin, float3 aabbMax, float4x4 mvp) {
  float3 center = (aabbMin + aabbMax) * 0.5f;
  float3 extents = (aabbMax - aabbMin) * 0.5f;
  float4 clipCenter = mul(mvp, float4(center, 1.0f));
  float4x4 absMvp;
  absMvp[0] = abs(mvp[0]);
  absMvp[1] = abs(mvp[1]);
  absMvp[2] = abs(mvp[2]);
  absMvp[3] = abs(mvp[3]);
  float4 clipExtent = mul(absMvp, float4(extents, 0.0f));
  float minX = clipCenter.x - clipExtent.x;
  float maxX = clipCenter.x + clipExtent.x;
  float minY = clipCenter.y - clipExtent.y;
  float maxY = clipCenter.y + clipExtent.y;
  float minZ = clipCenter.z - clipExtent.z;
  float maxZ = clipCenter.z + clipExtent.z;
  float maxW = clipCenter.w + clipExtent.w;

  if (maxW <= 0.01f)
    return false;
  if (maxX < -maxW || minX > maxW)
    return false;
  if (maxY < -maxW || minY > maxW)
    return false;
  if (maxZ < 0.0f || minZ > maxW)
    return false;

  return true;
}

bool IsVisibleTESTING(float3 aabbMin, float3 aabbMax, float4x4 mvp) {
  float3 center = (aabbMin + aabbMax) * 0.5f;
  float3 extents = (aabbMax - aabbMin) * 0.5f;
  float4 clipCenter = mul(mvp, float4(center, 1.0f));
  float4x4 absMvp;
  absMvp[0] = abs(mvp[0]);
  absMvp[1] = abs(mvp[1]);
  absMvp[2] = abs(mvp[2]);
  absMvp[3] = abs(mvp[3]);
  float4 clipExtent = mul(absMvp, float4(extents, 0.0f));
  float minX = clipCenter.x - clipExtent.x;
  float maxX = clipCenter.x + clipExtent.x;
  float minY = clipCenter.y - clipExtent.y;
  float maxY = clipCenter.y + clipExtent.y;
  float minZ = clipCenter.z - clipExtent.z;
  float maxZ = clipCenter.z + clipExtent.z;
  float maxW = clipCenter.w + clipExtent.w;

  if (maxW <= 0.01f)
    return false;
  if (minZ > maxW)
    return false;
  if (minX > 0.0f || maxX < -maxW)
    return false;
  if (minY > 0.0f || maxY < -maxW)
    return false;

  return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void cxmain(uint3 threadID: SV_DispatchThreadID) {
  uint instanceID = threadID.x;

  if (instanceID >= pc.stride)
    return;

  GPUEntityState state = entityStates[pc.frameIndex][instanceID];
  if (state.modelID == 0xFFFFFFFF) return;

  float4x4 worldTransform = buildTransform(state.position, state.rotation, state.scale);
  
  float3x3 norm3x3 = getNormalMatrix(worldTransform);
  float4x4 normalTransform = {
    norm3x3[0][0], norm3x3[0][1], norm3x3[0][2], 0.0,
    norm3x3[1][0], norm3x3[1][1], norm3x3[1][2], 0.0,
    norm3x3[2][0], norm3x3[2][1], norm3x3[2][2], 0.0,
    0.0,           0.0,           0.0,           1.0
  };

  uint place = state.flags >> EPOSE;
  uint posed = NOPOSE;
  if (place != 0 && pc.nposes != 0)
    posed = pc.starts[place];

  instanceData[pc.frameIndex][instanceID].worldTransform = worldTransform;
  instanceData[pc.frameIndex][instanceID].normalTransform = normalTransform;
  instanceData[pc.frameIndex][instanceID].modelID = state.modelID;
  instanceData[pc.frameIndex][instanceID].jointOffset = state.jointOffset;
  instanceData[pc.frameIndex][instanceID].isSkinned = state.isSkinned;
  instanceData[pc.frameIndex][instanceID].tint = state.tint; //dbg
  instanceData[pc.frameIndex][instanceID].posed = posed;
  instanceData[pc.frameIndex][instanceID].vertexOffset = 0;
  instanceData[pc.frameIndex][instanceID].morphWeightOffset = state.morphWeightOffset;

  float4x4 vp = mul(cammats[pc.frameIndex].projection, cammats[pc.frameIndex].view);
  float4x4 mvp = mul(vp, worldTransform);

  ModelMetadata model = modelRegistry[state.modelID];

  // if (!IsVisibleTESTING(model.GetMin(), model.GetMax(), mvp)) return;
  if (!IsVisible(model.GetMin(), model.GetMax(), mvp))
    return;

  uint pcount = min(model.primitiveCount, MAXMODELPRIMS);
  for (uint i = 0; i < pcount; i++) {
    uint globalPrimID = model.firstPrimitiveIndex + i;
    PrimitiveMetadata prim = primitiveRegistry[globalPrimID];

    float3 minB = prim.GetMin();
    float3 maxB = prim.GetMax();

    uint skinMode = state.isSkinned & 0xFFFF; // i forgot why this was necessary
    if (skinMode > 0) {
      float3 center = (minB + maxB) * 0.5f;
      float3 extents = (maxB - minB) * 0.5f;
      float3 paddedExtents = extents * 1.25f;

      minB = center - paddedExtents;
      maxB = center + paddedExtents;
    }

    // if (!IsVisibleTESTING(minB, maxB, mvp)) continue;
    bool isVisible = IsVisible(minB, maxB, mvp);

    //override
    // isVisible = true;

    if (isVisible) {
      uint waveCount = WaveActiveCountBits(true);
      uint waveOffset = WavePrefixCountBits(true);
      uint baseIndex = 0;

      if (waveOffset == 0) {
          // Hardcode it to buffer 1
          InterlockedAdd(indirectDrawCount[pc.frameIndex], waveCount,
                         baseIndex);
      }

      baseIndex = WaveReadLaneFirst(baseIndex);
      uint cmdIndex = baseIndex + waveOffset;

      if (cmdIndex < MAXDRAWS) { // idk if i can do it better than this or at all
        uint packedID = (instanceID << 16) | (globalPrimID & 0xFFFF);
        VkDrawIndirectCommand cmd;
        cmd.vertexCount = prim.indexCount;
        cmd.instanceCount = 1;
        cmd.firstVertex = 0;
        cmd.firstInstance = packedID;

        indirectCommands[pc.frameIndex][cmdIndex] = cmd;
      }
    }
  }
}

// decoding helpers
// float3 LoadInt8Vec3(uint offset) {
//   uint aligned = offset & ~3;
//   uint shift = (offset & 3) * 8;
//   uint2 w = morphDeltas.Load2(aligned);

//   int x, y, z;
//   if (shift == 0) {
//     x = int(w.x << 24) >> 24;
//     y = int((w.x >> 8) << 24) >> 24;
//     z = int((w.x >> 16) << 24) >> 24;
//   } else if (shift == 8) {
//     x = int((w.x >> 8) << 24) >> 24;
//     y = int((w.x >> 16) << 24) >> 24;
//     z = int((w.x >> 24) << 24) >> 24;
//   } else if (shift == 16) {
//     x = int((w.x >> 16) << 24) >> 24;
//     y = int((w.x >> 24) << 24) >> 24;
//     z = int(w.y << 24) >> 24;
//   } else {
//     x = int((w.x >> 24) << 24) >> 24;
//     y = int(w.y << 24) >> 24;
//     z = int((w.y >> 8) << 24) >> 24;
//   }
//   return max(float3(x, y, z) / 127.0, -1.0);
// }
// int Read16(uint3 w, uint byteOffset) {
//   uint bitOffset = byteOffset * 8;
//   uint wordIdx = bitOffset / 32;
//   uint bitInWord = bitOffset % 32;

//   uint val = 0;
//   if (wordIdx == 0) {
//     val = (bitInWord <= 16)
//               ? ((w.x >> bitInWord) & 0xFFFF)
//               : (((w.x >> bitInWord) | (w.y << (32 - bitInWord))) & 0xFFFF);
//   } else if (wordIdx == 1) {
//     val = (bitInWord <= 16)
//               ? ((w.y >> bitInWord) & 0xFFFF)
//               : (((w.y >> bitInWord) | (w.z << (32 - bitInWord))) & 0xFFFF);
//   } else {
//     val = (w.z >> bitInWord) & 0xFFFF;
//   }
//   return (int(val) << 16) >> 16;
// }
// float3 LoadInt16Vec3(uint offset) {
//   uint aligned = offset & ~3;
//   uint3 w = morphDeltas.Load3(aligned);
//   uint localOffset = offset & 3;

//   int x = Read16(w, localOffset);
//   int y = Read16(w, localOffset + 2);
//   int z = Read16(w, localOffset + 4);

//   return max(float3(x, y, z) / 32767.0, -1.0);
// }

