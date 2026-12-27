/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

////////////////////////////////////////////////////////////////////////////////
//
//  MetalShaders.cpp
//  MSL shaders and 16-byte aligned uniform packing for MetalBackend
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3B Metal backend
//
////////////////////////////////////////////////////////////////////////////////

#include "MetalShaders.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace Metal
{
namespace
{

const char *kMetalFragmentPrelude = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct FragIn
{
    float4 position [[position]];
    float4 color;
    float4 specular;
    float4 uv0;
    float4 uv1;
    float4 uv2;
    float4 uv3;
    float  fog;
};

struct CombinerUniforms
{
    uint4  stages[6];
    float4 texture_factor;
    float4 fog_color;
    uint4  alpha_params;  // x=as_type<float>(alpha_ref), y=alpha_func, z=alpha_test_enable, w=padding
    uint4  shader_params; // x=pixel_shader_mode, y=pixel_shader_texture_count, z=specular_enable, w=padding
    uint4  color_arg0;
    uint4  alpha_arg0;
    uint4  ps_tex_flags;
    uint4  gamma_flags;   // x=gammaEnable
    float4 bump_mat[4];
    float4 bump_lum[4];
    float4 mip_lod_bias;
    float4 border_color[4];
    uint4  border_enable_mask;
};

static float2 resolve_stage_uv(float4 uv, uint texFlags)
{
    if ((texFlags & 0x100u) != 0u)
    {
        float q = ((texFlags & 0xffu) == 4u) ? uv.w : uv.z;
        return (abs(q) > 1.0e-20f) ? (uv.xy / q) : uv.xy;
    }
    return uv.xy;
}

static float4 sample_stage_tex(
    texture2d<float> tex,
    sampler samp,
    float2 uv,
    float lodBias,
    uint borderMask,
    float4 borderCol)
{
    if (((borderMask & 1u) != 0u && (uv.x < 0.0f || uv.x > 1.0f)) ||
        ((borderMask & 2u) != 0u && (uv.y < 0.0f || uv.y > 1.0f)))
    {
        return borderCol;
    }
    return tex.sample(samp, uv, bias(lodBias));
}

static bool alpha_compare(float value, float alpha_ref, uint alpha_func)
{
    float qVal = floor(saturate(value) * 255.0f + 0.5f);
    float qRef = floor(saturate(alpha_ref) * 255.0f + 0.5f);
    if (alpha_func == 1u) return false;
    if (alpha_func == 2u) return qVal < qRef;
    if (alpha_func == 3u) return qVal == qRef;
    if (alpha_func == 4u) return qVal <= qRef;
    if (alpha_func == 5u) return qVal > qRef;
    if (alpha_func == 6u) return qVal != qRef;
    if (alpha_func == 7u) return qVal >= qRef;
    return true;
}

static float4 finalize_pixel_output_impl(
    float4 color,
    float fog,
    constant CombinerUniforms &u_ps,
    texture2d<float> gammaLut,
    sampler gammaSamp,
    bool allowAlphaTest)
{
    if (allowAlphaTest && u_ps.alpha_params.z != 0u)
    {
        float alpha_ref = as_type<float>(u_ps.alpha_params.x);
        if (!alpha_compare(color.a, alpha_ref, u_ps.alpha_params.y))
        {
            discard_fragment();
        }
    }
    float3 fogged = mix(u_ps.fog_color.rgb, color.rgb, fog);
    if (u_ps.gamma_flags.x != 0u)
    {
        constexpr sampler kLutSampler(filter::linear, address::clamp_to_edge);
        (void)gammaSamp;
        float r = gammaLut.sample(kLutSampler, float2(saturate(fogged.r), 0.5f), level(0.0f)).r;
        float g = gammaLut.sample(kLutSampler, float2(saturate(fogged.g), 0.5f), level(0.0f)).g;
        float b = gammaLut.sample(kLutSampler, float2(saturate(fogged.b), 0.5f), level(0.0f)).b;
        fogged = float3(r, g, b);
    }
    return float4(fogged, color.a);
}

static float4 finalize_pixel_output(
    float4 color,
    float fog,
    constant CombinerUniforms &u_ps,
    texture2d<float> gammaLut,
    sampler gammaSamp)
{
    return finalize_pixel_output_impl(color, fog, u_ps, gammaLut, gammaSamp, true);
}
)MSL";

const char *kMetalMainBody = R"MSL(
struct CanonicalIn
{
    float4 position [[attribute(0)]];
    float4 color    [[attribute(1)]];
    float2 uv0      [[attribute(2)]];
    float2 uv1      [[attribute(3)]];
    float2 uv2      [[attribute(4)]];
    float2 uv3      [[attribute(5)]];
    float  fog      [[attribute(6)]];
};

struct FfpIn
{
    float4 position [[attribute(0)]];
    float3 normal   [[attribute(1)]];
    float4 diffuse  [[attribute(2)]];
    float4 specular [[attribute(3)]];
    float4 uv0      [[attribute(4)]];
    float4 uv1      [[attribute(5)]];
    float4 uv2      [[attribute(6)]];
    float4 uv3      [[attribute(7)]];
};

struct VertexOut
{
    float4 position [[position]];
    float4 color;
    float4 specular;
    float4 uv0;
    float4 uv1;
    float4 uv2;
    float4 uv3;
    float  fog;
    float  clipDist [[clip_distance]] [6];
    float  pointSize [[point_size]];
};

struct MetalLight
{
    uint4  meta;        // type (1=point, 2=spot, 3=directional), enabled
    float4 position;
    float4 direction;
    float4 diffuse;
    float4 ambient;
    float4 specular;
    float4 attenuation; // att0, att1, att2, range
    float4 spotAngles;  // cosHalfTheta, cosHalfPhi, falloff, 0
};

struct MetalVertexUniforms
{
    float4x4 world;
    float4x4 view;
    float4x4 projection;
    float4x4 worldView;
    float4x4 worldViewProj;
    float4x4 normalMatrix;
    float4x4 textureMatrices[4];
    uint4    texCoordIndex;
    uint4    texTransformFlags;
    float4   viewport;         // x, y, width, height
    float4   materialDiffuse;
    float4   materialAmbient;
    float4   materialSpecular;
    float4   materialEmissive;
    float4   globalAmbient;
    uint4    lightFlags;       // x=lightingEnable, y=colorVertex, z=normalizeNormals, w=specularEnable
    uint4    materialSources;  // x=diffuseSource, y=ambientSource, z=emissiveSource, w=specularSource
    uint4    fogFlags;         // x=fogEnable, y=fogVertexMode, z=rangeFogEnable, w=fvfFlags
    float4   fogParams;        // x=fogStart, y=fogEnd, z=fogDensity, w=materialPower
    uint4    miscFlags;        // x=localViewer, y=clipPlaneMask, 0, 0
    float4   physicalViewport; // pixW, pixH, 0, 0
    float4   clipPlanes[6];
    MetalLight lights[8];
};

static float3 safeNormalize(float3 v)
{
    float len = length(v);
    return (len > 1.0e-6f) ? (v / len) : float3(0.0f);
}

vertex VertexOut canonical_vs(CanonicalIn in [[stage_in]])
{
    VertexOut out;
    out.position  = in.position;
    out.color     = in.color;
    out.specular  = float4(0.0f);
    out.uv0       = float4(in.uv0, 0.0f, 1.0f);
    out.uv1       = float4(in.uv1, 0.0f, 1.0f);
    out.uv2       = float4(in.uv2, 0.0f, 1.0f);
    out.uv3       = float4(in.uv3, 0.0f, 1.0f);
    out.fog       = in.fog;
    for (int i = 0; i < 6; ++i) out.clipDist[i] = 1.0f;
    out.pointSize = 1.0f;
    return out;
}

static float4 pickMaterialSource(
    uint sourceMode,
    float4 materialColor,
    float4 diffuseColor,
    float4 specularColor,
    uint colorVertex,
    uint fvfFlags)
{
    if (colorVertex != 0u)
    {
        if (sourceMode == 1u && (fvfFlags & 4u) != 0u)
        {
            return diffuseColor;
        }
        if (sourceMode == 2u && (fvfFlags & 8u) != 0u)
        {
            return specularColor;
        }
    }
    return materialColor;
}

static float4 fetchTexCoord(thread const FfpIn &in, uint index)
{
    if (index == 0u) return in.uv0;
    if (index == 1u) return in.uv1;
    if (index == 2u) return in.uv2;
    if (index == 3u) return in.uv3;
    return float4(0.0f, 0.0f, 0.0f, 1.0f);
}

static float4 computeStageUV(
    thread const FfpIn &in,
    constant MetalVertexUniforms &u_vs,
    uint stage,
    uint fvfFlags,
    bool preTransformed,
    float4 cameraPos,
    float3 camNormal,
    uint coordIndex,
    uint transformFlags)
{
    uint genMode = coordIndex & 0xffff0000u;
    float4 coords;
    if (!preTransformed && genMode == 0x00010000u) // CAMERASPACENORMAL
    {
        coords = float4(camNormal, 1.0f);
    }
    else if (!preTransformed && genMode == 0x00020000u) // CAMERASPACEPOSITION
    {
        coords = cameraPos;
    }
    else if (!preTransformed && genMode == 0x00030000u) // CAMERASPACEREFLECTIONVECTOR
    {
        float3 eyeDir = safeNormalize(cameraPos.xyz);
        float3 refl = reflect(eyeDir, camNormal);
        coords = float4(refl, 1.0f);
    }
    else
    {
        uint texSrcIdx = coordIndex & 0xffffu;
        coords = fetchTexCoord(in, texSrcIdx);
        bool is2D = (texSrcIdx < 4u) && ((fvfFlags & (1u << (4u + texSrcIdx))) != 0u);
        if (is2D)
        {
            coords = float4(coords.xy, 1.0f, 0.0f);
        }
    }
    // GeneralsX @bugfix Mr. Meeseeks 22/12/2026 D3D8 pre-transformed (XYZRHW) vertices skip D3DTS_TEXTURE* matrix transforms
    if (!preTransformed && (transformFlags & 0xffu) != 0u)
    {
        coords = u_vs.textureMatrices[stage] * coords;
    }
    return coords;
}

vertex VertexOut ffp_vs(
    FfpIn in [[stage_in]],
    constant MetalVertexUniforms &u_vs [[buffer(2)]])
{
    uint fvfFlags       = u_vs.fogFlags.w;
    bool preTransformed = (fvfFlags & 1u) != 0u;
    bool hasNormal      = (fvfFlags & 2u) != 0u;
    bool hasDiffuse     = (fvfFlags & 4u) != 0u;
    bool hasSpecular    = (fvfFlags & 8u) != 0u;

    float4 worldPos = float4(in.position.xyz, 1.0f);
    float4 cameraPos = float4(0.0f);
    float4 clipPos;
    if (preTransformed)
    {
        float vpW = max(u_vs.viewport.z, 1.0f);
        float vpH = max(u_vs.viewport.w, 1.0f);
        float xNdc = ((in.position.x - u_vs.viewport.x) / vpW) * 2.0f - 1.0f;
        float yNdc = 1.0f - ((in.position.y - u_vs.viewport.y) / vpH) * 2.0f;
        float invRhw = (abs(in.position.w) > 1.0e-6f) ? (1.0f / in.position.w) : 1.0f;
        clipPos = float4(xNdc * invRhw, yNdc * invRhw, in.position.z * invRhw, invRhw);
    }
    else
    {
        cameraPos = u_vs.worldView * worldPos;
        clipPos   = u_vs.projection * cameraPos;
    }

    float hpW = (u_vs.physicalViewport.x > 0.0f) ? u_vs.physicalViewport.x : u_vs.viewport.z;
    float hpH = (u_vs.physicalViewport.y > 0.0f) ? u_vs.physicalViewport.y : u_vs.viewport.w;
    if (hpW > 0.0f && hpH > 0.0f)
    {
        clipPos.x += clipPos.w / hpW;
        clipPos.y -= clipPos.w / hpH;
    }

    float4 diffuseColor  = hasDiffuse  ? in.diffuse.bgra  : float4(1.0f);
    float4 specularColor = hasSpecular ? in.specular.bgra : float4(0.0f);

    float fogFactor = 1.0f;
    if (!preTransformed && u_vs.fogFlags.x != 0u)
    {
        float dist = (u_vs.fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u) // D3DFOG_LINEAR
        {
            float fogStart = u_vs.fogParams.x;
            float fogEnd   = u_vs.fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0f : 0.0f)
                : ((fogEnd - dist) / (fogEnd - fogStart));
        }
        else if (fogMode == 1u) // D3DFOG_EXP
        {
            fogFactor = exp(-u_vs.fogParams.z * dist);
        }
        else if (fogMode == 2u) // D3DFOG_EXP2
        {
            float dd = u_vs.fogParams.z * dist;
            fogFactor = exp(-(dd * dd));
        }
        else if (fogMode == 0u && hasSpecular)
        {
            fogFactor = specularColor.a;
        }
        fogFactor = clamp(fogFactor, 0.0f, 1.0f);
    }
    else if (u_vs.fogFlags.x != 0u && hasSpecular && u_vs.fogFlags.y == 0u)
    {
        fogFactor = specularColor.a;
    }

    float3 camNormal = float3(0.0f, 0.0f, 1.0f);
    if (!preTransformed && hasNormal)
    {
        float3x3 normalMat3 = float3x3(
            u_vs.normalMatrix[0].xyz,
            u_vs.normalMatrix[1].xyz,
            u_vs.normalMatrix[2].xyz);
        camNormal = normalMat3 * in.normal;
        if (u_vs.lightFlags.z != 0u ||
            (u_vs.texCoordIndex.x & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.y & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.z & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.w & 0xffff0000u) != 0u)
        {
            camNormal = safeNormalize(camNormal);
        }
    }

    float4 outColor = diffuseColor;
    float4 outSpecular = specularColor;
    if (!preTransformed && u_vs.lightFlags.x != 0u)
    {
        float4 lightAmbient = float4(0.0f);
        float4 lightDiffuse = float4(0.0f);
        float4 lightSpecular = float4(0.0f);
        float3 eyeVec = (u_vs.miscFlags.x != 0u) ? safeNormalize(-cameraPos.xyz) : float3(0.0f, 0.0f, -1.0f);

        for (int i = 0; i < 8; ++i)
        {
            if (u_vs.lights[i].meta.y == 0u)
            {
                continue;
            }
            uint lType = u_vs.lights[i].meta.x;
            float3 lightPos = (u_vs.view * float4(u_vs.lights[i].position.xyz, 1.0f)).xyz;
            float3 lightDir = safeNormalize((u_vs.view * float4(u_vs.lights[i].direction.xyz, 0.0f)).xyz);

            float3 hitVec = lightPos - cameraPos.xyz;
            float distance = length(hitVec);
            float3 hitDir = (lType == 3u) ? (-lightDir) : ((distance > 1.0e-6f) ? (hitVec / distance) : float3(0.0f));

            float attenuation = 1.0f;
            if (lType != 3u)
            {
                if (distance > u_vs.lights[i].attenuation.w)
                {
                    attenuation = 0.0f;
                }
                else
                {
                    float denom = u_vs.lights[i].attenuation.x
                        + distance * u_vs.lights[i].attenuation.y
                        + distance * distance * u_vs.lights[i].attenuation.z;
                    attenuation = (denom > 1.0e-6f) ? (1.0f / denom) : 1.0f;
                }
            }
            if (lType == 2u && attenuation > 0.0f) // D3DLIGHT_SPOT
            {
                float rho = -dot(hitDir, lightDir);
                float theta = u_vs.lights[i].spotAngles.x;
                float phi = u_vs.lights[i].spotAngles.y;
                float spot = 0.0f;
                if (rho > theta)
                {
                    spot = 1.0f;
                }
                else if (rho > phi && theta > phi)
                {
                    float t = clamp((rho - phi) / (theta - phi), 0.0f, 1.0f);
                    spot = (u_vs.lights[i].spotAngles.z > 0.0f) ? pow(t, u_vs.lights[i].spotAngles.z) : 1.0f;
                }
                attenuation *= clamp(spot, 0.0f, 1.0f);
            }

            lightAmbient += u_vs.lights[i].ambient * attenuation;
            if (hasNormal)
            {
                float nDotL = max(dot(camNormal, hitDir), 0.0f);
                lightDiffuse += u_vs.lights[i].diffuse * (nDotL * attenuation);
                if (u_vs.lightFlags.w != 0u && nDotL > 0.0f && u_vs.fogParams.w > 0.0f)
                {
                    float3 halfVec = safeNormalize(hitDir + eyeVec);
                    float nDotH = max(dot(camNormal, halfVec), 0.0f);
                    float specFactor = (nDotH > 0.0f) ? pow(nDotH, u_vs.fogParams.w) : 0.0f;
                    lightSpecular += u_vs.lights[i].specular * (specFactor * attenuation);
                }
            }
        }

        float4 matDiff = pickMaterialSource(u_vs.materialSources.x, u_vs.materialDiffuse, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);
        float4 matAmb  = pickMaterialSource(u_vs.materialSources.y, u_vs.materialAmbient, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);
        float4 matEmis = pickMaterialSource(u_vs.materialSources.z, u_vs.materialEmissive, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);
        float4 matSpec = pickMaterialSource(u_vs.materialSources.w, u_vs.materialSpecular, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);

        outColor = saturate(matEmis + matAmb * (u_vs.globalAmbient + lightAmbient) + matDiff * lightDiffuse);
        outColor.a = matDiff.a;
        if (u_vs.lightFlags.w != 0u)
        {
            outSpecular = saturate(matSpec * lightSpecular);
        }
    }

    VertexOut out;
    out.position = clipPos;
    out.color    = outColor;
    out.specular = outSpecular;
    out.uv0      = computeStageUV(in, u_vs, 0u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.x, u_vs.texTransformFlags.x);
    out.uv1      = computeStageUV(in, u_vs, 1u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.y, u_vs.texTransformFlags.y);
    out.uv2      = computeStageUV(in, u_vs, 2u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.z, u_vs.texTransformFlags.z);
    out.uv3      = computeStageUV(in, u_vs, 3u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.w, u_vs.texTransformFlags.w);
    out.fog      = fogFactor;
    float4 clipWorldPos = (!preTransformed && u_vs.miscFlags.y != 0u) ? (u_vs.world * worldPos) : float4(0.0f);
    for (int p = 0; p < 6; ++p)
    {
        if (!preTransformed && (u_vs.miscFlags.y & (1u << p)) != 0u)
        {
            out.clipDist[p] = dot(clipWorldPos, u_vs.clipPlanes[p]);
        }
        else
        {
            out.clipDist[p] = 1.0f;
        }
    }
    out.pointSize = 1.0f;
    return out;
}

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.1 hardware rigid mesh instancing vertex shader
struct MetalRigidInstanceData
{
    float4 row0;
    float4 row1;
    float4 row2;
};

vertex VertexOut ffp_instanced_vs(
    FfpIn in [[stage_in]],
    constant MetalVertexUniforms &u_vs [[buffer(2)]],
    constant MetalRigidInstanceData *u_instances [[buffer(3)]],
    uint instanceId [[instance_id]])
{
    constant MetalRigidInstanceData &inst = u_instances[instanceId];
    uint fvfFlags       = u_vs.fogFlags.w;
    bool preTransformed = (fvfFlags & 1u) != 0u;
    bool hasNormal      = (fvfFlags & 2u) != 0u;
    bool hasDiffuse     = (fvfFlags & 4u) != 0u;
    bool hasSpecular    = (fvfFlags & 8u) != 0u;

    float4 localPos = float4(in.position.xyz, 1.0f);
    // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 inst.row0..2 carry CPU-premultiplied worldView rows; reuse u_vs.worldView 4th row for bit-exact depth parity with ffp_vs.
    float4x4 instWorldView = float4x4(
        float4(inst.row0.x, inst.row1.x, inst.row2.x, u_vs.worldView[0].w),
        float4(inst.row0.y, inst.row1.y, inst.row2.y, u_vs.worldView[1].w),
        float4(inst.row0.z, inst.row1.z, inst.row2.z, u_vs.worldView[2].w),
        float4(inst.row0.w, inst.row1.w, inst.row2.w, u_vs.worldView[3].w));
    float4 cameraPos = instWorldView * localPos;
    float4 clipPos   = u_vs.projection * cameraPos;

    float hpW = (u_vs.physicalViewport.x > 0.0f) ? u_vs.physicalViewport.x : u_vs.viewport.z;
    float hpH = (u_vs.physicalViewport.y > 0.0f) ? u_vs.physicalViewport.y : u_vs.viewport.w;
    if (hpW > 0.0f && hpH > 0.0f)
    {
        clipPos.x += clipPos.w / hpW;
        clipPos.y -= clipPos.w / hpH;
    }

    float4 diffuseColor  = hasDiffuse  ? in.diffuse.bgra  : float4(1.0f);
    float4 specularColor = hasSpecular ? in.specular.bgra : float4(0.0f);

    float fogFactor = 1.0f;
    if (!preTransformed && u_vs.fogFlags.x != 0u)
    {
        float dist = (u_vs.fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u) // D3DFOG_LINEAR
        {
            float fogStart = u_vs.fogParams.x;
            float fogEnd   = u_vs.fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0f : 0.0f)
                : ((fogEnd - dist) / (fogEnd - fogStart));
        }
        else if (fogMode == 1u) // D3DFOG_EXP
        {
            fogFactor = exp(-u_vs.fogParams.z * dist);
        }
        else if (fogMode == 2u) // D3DFOG_EXP2
        {
            float dd = u_vs.fogParams.z * dist;
            fogFactor = exp(-(dd * dd));
        }
        else if (fogMode == 0u && hasSpecular)
        {
            fogFactor = specularColor.a;
        }
        fogFactor = clamp(fogFactor, 0.0f, 1.0f);
    }

    float3 camNormal = float3(0.0f, 0.0f, 1.0f);
    if (!preTransformed && hasNormal)
    {
        float3 r0 = inst.row0.xyz;
        float3 r1 = inst.row1.xyz;
        float3 r2 = inst.row2.xyz;
        float3 cf0 = cross(r1, r2);
        float3 cf1 = cross(r2, r0);
        float3 cf2 = cross(r0, r1);
        // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Match D3D8Frontend singular normal-matrix threshold and identity fallback.
        float det = dot(r0, cf0);
        if (abs(det) > 1.0e-20f)
        {
            float invDet = 1.0f / det;
            camNormal = float3(
                dot(cf0, in.normal),
                dot(cf1, in.normal),
                dot(cf2, in.normal)) * invDet;
        }
        else
        {
            camNormal = in.normal;
        }
        if (u_vs.lightFlags.z != 0u ||
            (u_vs.texCoordIndex.x & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.y & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.z & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.w & 0xffff0000u) != 0u)
        {
            camNormal = safeNormalize(camNormal);
        }
    }

    float4 outColor = diffuseColor;
    float4 outSpecular = specularColor;
    if (!preTransformed && u_vs.lightFlags.x != 0u)
    {
        float4 lightAmbient = float4(0.0f);
        float4 lightDiffuse = float4(0.0f);
        float4 lightSpecular = float4(0.0f);
        float3 eyeVec = (u_vs.miscFlags.x != 0u) ? safeNormalize(-cameraPos.xyz) : float3(0.0f, 0.0f, -1.0f);

        for (int i = 0; i < 8; ++i)
        {
            if (u_vs.lights[i].meta.y == 0u)
            {
                continue;
            }
            uint lType = u_vs.lights[i].meta.x;
            float3 lightPos = (u_vs.view * float4(u_vs.lights[i].position.xyz, 1.0f)).xyz;
            float3 lightDir = safeNormalize((u_vs.view * float4(u_vs.lights[i].direction.xyz, 0.0f)).xyz);

            float3 hitVec = lightPos - cameraPos.xyz;
            float distance = length(hitVec);
            float3 hitDir = (lType == 3u) ? (-lightDir) : ((distance > 1.0e-6f) ? (hitVec / distance) : float3(0.0f));

            float attenuation = 1.0f;
            if (lType != 3u)
            {
                if (distance > u_vs.lights[i].attenuation.w)
                {
                    attenuation = 0.0f;
                }
                else
                {
                    float denom = u_vs.lights[i].attenuation.x
                        + distance * u_vs.lights[i].attenuation.y
                        + distance * distance * u_vs.lights[i].attenuation.z;
                    attenuation = (denom > 1.0e-6f) ? (1.0f / denom) : 1.0f;
                }
            }
            if (lType == 2u && attenuation > 0.0f) // D3DLIGHT_SPOT
            {
                float rho = -dot(hitDir, lightDir);
                float theta = u_vs.lights[i].spotAngles.x;
                float phi = u_vs.lights[i].spotAngles.y;
                float spot = 0.0f;
                if (rho > theta)
                {
                    spot = 1.0f;
                }
                else if (rho > phi && theta > phi)
                {
                    float t = clamp((rho - phi) / (theta - phi), 0.0f, 1.0f);
                    spot = (u_vs.lights[i].spotAngles.z > 0.0f) ? pow(t, u_vs.lights[i].spotAngles.z) : 1.0f;
                }
                attenuation *= clamp(spot, 0.0f, 1.0f);
            }

            lightAmbient += u_vs.lights[i].ambient * attenuation;
            if (hasNormal)
            {
                float nDotL = max(dot(camNormal, hitDir), 0.0f);
                lightDiffuse += u_vs.lights[i].diffuse * (nDotL * attenuation);
                if (u_vs.lightFlags.w != 0u && nDotL > 0.0f && u_vs.fogParams.w > 0.0f)
                {
                    float3 halfVec = safeNormalize(hitDir + eyeVec);
                    float nDotH = max(dot(camNormal, halfVec), 0.0f);
                    float specFactor = (nDotH > 0.0f) ? pow(nDotH, u_vs.fogParams.w) : 0.0f;
                    lightSpecular += u_vs.lights[i].specular * (specFactor * attenuation);
                }
            }
        }

        float4 matDiff = pickMaterialSource(u_vs.materialSources.x, u_vs.materialDiffuse, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);
        float4 matAmb  = pickMaterialSource(u_vs.materialSources.y, u_vs.materialAmbient, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);
        float4 matEmis = pickMaterialSource(u_vs.materialSources.z, u_vs.materialEmissive, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);
        float4 matSpec = pickMaterialSource(u_vs.materialSources.w, u_vs.materialSpecular, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);

        outColor = saturate(matEmis + matAmb * (u_vs.globalAmbient + lightAmbient) + matDiff * lightDiffuse);
        outColor.a = matDiff.a;
        if (u_vs.lightFlags.w != 0u)
        {
            outSpecular = saturate(matSpec * lightSpecular);
        }
    }

    VertexOut out;
    out.position = clipPos;
    out.color    = outColor;
    out.specular = outSpecular;
    out.uv0      = computeStageUV(in, u_vs, 0u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.x, u_vs.texTransformFlags.x);
    out.uv1      = computeStageUV(in, u_vs, 1u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.y, u_vs.texTransformFlags.y);
    out.uv2      = computeStageUV(in, u_vs, 2u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.z, u_vs.texTransformFlags.z);
    out.uv3      = computeStageUV(in, u_vs, 3u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.w, u_vs.texTransformFlags.w);
    out.fog      = fogFactor;
    for (int p = 0; p < 6; ++p)
    {
        out.clipDist[p] = 1.0f;
    }
    out.pointSize = 1.0f;
    return out;
}

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle expansion shader
struct MetalBillboardInstanceData
{
    float  cx;
    float  cy;
    float  cz;
    uint   color;
    float4 uvRect;
    float4 axes;
};

vertex VertexOut ffp_billboard_vs(
    uint vid [[vertex_id]],
    uint iid [[instance_id]],
    constant MetalVertexUniforms &u_vs [[buffer(2)]],
    constant MetalBillboardInstanceData *instances [[buffer(3)]])
{
    MetalBillboardInstanceData inst = instances[iid];
    float2 corner;
    float2 uv;
    if (vid == 0u || vid == 5u)
    {
        corner = float2(-1.0f, 1.0f);
        uv = float2(inst.uvRect.x, inst.uvRect.y);
    }
    else if (vid == 1u)
    {
        corner = float2(-1.0f, -1.0f);
        uv = float2(inst.uvRect.x, inst.uvRect.w);
    }
    else if (vid == 2u || vid == 3u)
    {
        corner = float2(1.0f, -1.0f);
        uv = float2(inst.uvRect.z, inst.uvRect.w);
    }
    else
    {
        corner = float2(1.0f, 1.0f);
        uv = float2(inst.uvRect.z, inst.uvRect.y);
    }

    float4 cameraPos = float4(
        inst.cx + corner.x * inst.axes.x + corner.y * inst.axes.z,
        inst.cy + corner.x * inst.axes.y + corner.y * inst.axes.w,
        inst.cz,
        1.0f);
    float4 clipPos = u_vs.projection * cameraPos;

    float hpW = (u_vs.physicalViewport.x > 0.0f) ? u_vs.physicalViewport.x : u_vs.viewport.z;
    float hpH = (u_vs.physicalViewport.y > 0.0f) ? u_vs.physicalViewport.y : u_vs.viewport.w;
    if (hpW > 0.0f && hpH > 0.0f)
    {
        clipPos.x += clipPos.w / hpW;
        clipPos.y -= clipPos.w / hpH;
    }

    uint c = inst.color;
    float4 outColor = float4(
        float((c >> 16u) & 0xffu),
        float((c >> 8u) & 0xffu),
        float(c & 0xffu),
        float((c >> 24u) & 0xffu)) * (1.0f / 255.0f);

    float fogFactor = 1.0f;
    if (u_vs.fogFlags.x != 0u)
    {
        float dist = (u_vs.fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u)
        {
            float fogStart = u_vs.fogParams.x;
            float fogEnd   = u_vs.fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0f : 0.0f)
                : ((fogEnd - dist) / (fogEnd - fogStart));
        }
        else if (fogMode == 1u)
        {
            fogFactor = exp(-u_vs.fogParams.z * dist);
        }
        else if (fogMode == 2u)
        {
            float dd = u_vs.fogParams.z * dist;
            fogFactor = exp(-(dd * dd));
        }
        fogFactor = clamp(fogFactor, 0.0f, 1.0f);
    }

    VertexOut out;
    out.position = clipPos;
    out.color    = outColor;
    out.specular = float4(0.0f);
    out.uv0      = float4(uv.x, uv.y, 0.0f, 1.0f);
    out.uv1      = float4(0.0f, 0.0f, 0.0f, 1.0f);
    out.uv2      = float4(0.0f, 0.0f, 0.0f, 1.0f);
    out.uv3      = float4(0.0f, 0.0f, 0.0f, 1.0f);
    out.fog      = fogFactor;
    for (int p = 0; p < 6; ++p)
    {
        if ((u_vs.miscFlags.y & (1u << p)) != 0u)
        {
            out.clipDist[p] = dot(cameraPos, u_vs.clipPlanes[p]);
        }
        else
        {
            out.clipDist[p] = 1.0f;
        }
    }
    out.pointSize = 1.0f;
    return out;
}
)MSL";

const char *kMetalCombinerBody = R"MSL(
static float4 texture_argument(uint selector, float4 texture_color, float4 diffuse, float4 specular, float4 current, float4 tempReg, float4 texture_factor)
{
    float4 value;
    uint base = selector & 15u;
    if (base == 1u)      value = current;
    else if (base == 2u) value = texture_color;
    else if (base == 3u) value = texture_factor;
    else if (base == 4u) value = specular;
    else if (base == 5u) value = tempReg;
    else                 value = diffuse;

    if ((selector & 32u) != 0u) value = float4(value.a);
    if ((selector & 16u) != 0u) value = float4(1.0f) - value;
    return value;
}

static float3 combine_color(uint op, float4 first, float4 second, float4 arg0, float4 texture_color, float4 diffuse, float4 current, float4 texture_factor)
{
    if (op == 2u)  return first.rgb;
    if (op == 3u)  return second.rgb;
    if (op == 5u)  return 2.0f * first.rgb * second.rgb;
    if (op == 6u)  return 4.0f * first.rgb * second.rgb;
    if (op == 7u)  return first.rgb + second.rgb;
    if (op == 8u)  return first.rgb + second.rgb - float3(0.5f);
    if (op == 9u)  return 2.0f * (first.rgb + second.rgb - float3(0.5f));
    if (op == 10u) return first.rgb - second.rgb;
    if (op == 11u) return first.rgb + second.rgb - first.rgb * second.rgb;
    if (op == 12u) return mix(second.rgb, first.rgb, diffuse.a);
    if (op == 13u) return mix(second.rgb, first.rgb, texture_color.a);
    if (op == 14u) return mix(second.rgb, first.rgb, texture_factor.a);
    if (op == 15u) return first.rgb + second.rgb * (1.0f - first.a);
    if (op == 16u) return mix(second.rgb, first.rgb, current.a);
    if (op == 18u) return first.rgb + second.rgb * first.a;
    if (op == 19u) return first.rgb * second.a + second.rgb;
    if (op == 20u) return (1.0f - first.a) * second.rgb + first.rgb;
    if (op == 21u) return (1.0f - second.a) * first.rgb + second.rgb;
    if (op == 24u) { float d = 4.0f * dot(first.rgb - float3(0.5f), second.rgb - float3(0.5f)); return float3(d); }
    if (op == 25u) return arg0.rgb + first.rgb * second.rgb;
    if (op == 26u) return mix(second.rgb, first.rgb, arg0.rgb);
    return first.rgb * second.rgb;
}

static float combine_alpha(uint op, float4 first, float4 second, float4 arg0, float4 texture_color, float4 diffuse, float4 current, float4 texture_factor)
{
    if (op == 1u)  return current.a;
    if (op == 2u)  return first.a;
    if (op == 3u)  return second.a;
    if (op == 5u)  return 2.0f * first.a * second.a;
    if (op == 6u)  return 4.0f * first.a * second.a;
    if (op == 7u)  return first.a + second.a;
    if (op == 8u)  return first.a + second.a - 0.5f;
    if (op == 9u)  return 2.0f * (first.a + second.a - 0.5f);
    if (op == 10u) return first.a - second.a;
    if (op == 11u) return first.a + second.a - first.a * second.a;
    if (op == 12u) return mix(second.a, first.a, diffuse.a);
    if (op == 13u) return mix(second.a, first.a, texture_color.a);
    if (op == 14u) return mix(second.a, first.a, texture_factor.a);
    if (op == 15u) return first.a + second.a * (1.0f - first.a);
    if (op == 16u) return mix(second.a, first.a, current.a);
    if (op == 18u) return first.a + second.a * first.a;
    if (op == 19u) return first.a * second.a + second.a;
    if (op == 20u) return (1.0f - first.a) * second.a + first.a;
    if (op == 21u) return (1.0f - second.a) * first.a + second.a;
    if (op == 24u) return 4.0f * dot(first.rgb - float3(0.5f), second.rgb - float3(0.5f));
    if (op == 25u) return arg0.a + first.a * second.a;
    if (op == 26u) return mix(second.a, first.a, arg0.a);
    return first.a * second.a;
}

static float4 apply_stage(float4 current, float4 tempReg, float4 diffuse, float4 specular, float4 texture_color, float4 texture_factor,
    uint color_op, uint color_arg1, uint color_arg2, uint color_arg0, uint alpha_op, uint alpha_arg1, uint alpha_arg2, uint alpha_arg0)
{
    if (color_op == 1u)
    {
        return current;
    }
    float4 first        = texture_argument(color_arg1, texture_color, diffuse, specular, current, tempReg, texture_factor);
    float4 second       = texture_argument(color_arg2, texture_color, diffuse, specular, current, tempReg, texture_factor);
    float4 zeroColor    = texture_argument(color_arg0, texture_color, diffuse, specular, current, tempReg, texture_factor);
    float4 alpha_first  = texture_argument(alpha_arg1, texture_color, diffuse, specular, current, tempReg, texture_factor);
    float4 alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, specular, current, tempReg, texture_factor);
    float4 alpha_zero   = texture_argument(alpha_arg0, texture_color, diffuse, specular, current, tempReg, texture_factor);
    return float4(
        saturate(combine_color(color_op, first, second, zeroColor, texture_color, diffuse, current, texture_factor)),
        saturate(combine_alpha(alpha_op, alpha_first, alpha_second, alpha_zero, texture_color, diffuse, current, texture_factor))
    );
}

static float4 eval_combiner(
    FragIn in,
    constant CombinerUniforms &u_ps,
    texture2d<float> tex0,
    texture2d<float> tex1,
    texture2d<float> tex2,
    texture2d<float> tex3,
    texture2d<float> gammaLut,
    sampler samp0,
    sampler samp1,
    sampler samp2,
    sampler samp3,
    bool allowAlphaTest)
{
    uint psMode     = u_ps.shader_params.x;
    uint psTexCount = u_ps.shader_params.y;
    float2 uv0 = resolve_stage_uv(in.uv0, u_ps.ps_tex_flags.x);
    float2 uv1 = resolve_stage_uv(in.uv1, u_ps.ps_tex_flags.y);
    float2 uv2 = resolve_stage_uv(in.uv2, u_ps.ps_tex_flags.z);
    float2 uv3 = resolve_stage_uv(in.uv3, u_ps.ps_tex_flags.w);

    float4 color = in.color;
    float4 tempReg = float4(0.0f);
    if (psMode == 1u)
    {
        float4 t0 = sample_stage_tex(tex0, samp0, uv0, u_ps.mip_lod_bias.x, u_ps.border_enable_mask.x, u_ps.border_color[0]);
        float4 t1 = sample_stage_tex(tex1, samp1, uv1, u_ps.mip_lod_bias.y, u_ps.border_enable_mask.y, u_ps.border_color[1]);
        color = ((t1 - t0) * in.color.a + t0) * in.color;
        if (psTexCount > 2u) color *= sample_stage_tex(tex2, samp2, uv2, u_ps.mip_lod_bias.z, u_ps.border_enable_mask.z, u_ps.border_color[2]);
        if (psTexCount > 3u) color *= sample_stage_tex(tex3, samp3, uv3, u_ps.mip_lod_bias.w, u_ps.border_enable_mask.w, u_ps.border_color[3]);
    }
    else if (psMode == 2u)
    {
        float4 t0 = sample_stage_tex(tex0, samp0, uv0, u_ps.mip_lod_bias.x, u_ps.border_enable_mask.x, u_ps.border_color[0]);
        float4 t1 = sample_stage_tex(tex1, samp1, uv1, u_ps.mip_lod_bias.y, u_ps.border_enable_mask.y, u_ps.border_color[1]);
        color = t0 * t1 * in.color;
        if (psTexCount > 2u) color *= sample_stage_tex(tex2, samp2, uv2, u_ps.mip_lod_bias.z, u_ps.border_enable_mask.z, u_ps.border_color[2]);
        if (psTexCount > 3u) color *= sample_stage_tex(tex3, samp3, uv3, u_ps.mip_lod_bias.w, u_ps.border_enable_mask.w, u_ps.border_color[3]);
    }
    else if (psMode == 3u)
    {
        float4 t1 = sample_stage_tex(tex1, samp1, uv1, u_ps.mip_lod_bias.y, u_ps.border_enable_mask.y, u_ps.border_color[1]);
        color = t1 * in.color;
        if (psTexCount > 2u) color *= sample_stage_tex(tex2, samp2, uv2, u_ps.mip_lod_bias.z, u_ps.border_enable_mask.z, u_ps.border_color[2]);
        if (psTexCount > 3u) color *= sample_stage_tex(tex3, samp3, uv3, u_ps.mip_lod_bias.w, u_ps.border_enable_mask.w, u_ps.border_color[3]);
    }
    else if (psMode == 4u)
    {
        float4 t0 = sample_stage_tex(tex0, samp0, uv0, u_ps.mip_lod_bias.x, u_ps.border_enable_mask.x, u_ps.border_color[0]);
        float4 t1 = sample_stage_tex(tex1, samp1, uv1, u_ps.mip_lod_bias.y, u_ps.border_enable_mask.y, u_ps.border_color[1]);
        float4 t2 = sample_stage_tex(tex2, samp2, uv2, u_ps.mip_lod_bias.z, u_ps.border_enable_mask.z, u_ps.border_color[2]);
        color = t0 * t1 * t2 * in.color;
    }
    else
    {
        float2 bumpDelta = float2(0.0f);
        float bumpLumScale = 1.0f;
        bool hasBumpPerturb = false;
        if (u_ps.stages[0].x != 1u)
        {
            float4 t0 = sample_stage_tex(tex0, samp0, uv0, u_ps.mip_lod_bias.x, u_ps.border_enable_mask.x, u_ps.border_color[0]);
            if (u_ps.stages[0].x == 22u || u_ps.stages[0].x == 23u)
            {
                float2 duv = t0.xy * 2.0f - 1.0f;
                bumpDelta = float2(duv.x * u_ps.bump_mat[0].x + duv.y * u_ps.bump_mat[0].z,
                                   duv.x * u_ps.bump_mat[0].y + duv.y * u_ps.bump_mat[0].w);
                bumpLumScale = (u_ps.stages[0].x == 23u) ? saturate(t0.z * u_ps.bump_lum[0].x + u_ps.bump_lum[0].y) : 1.0f;
                hasBumpPerturb = true;
            }
            else
            {
                color = apply_stage(color, tempReg, in.color, in.specular, t0, u_ps.texture_factor,
                    u_ps.stages[0].x, u_ps.stages[0].y, u_ps.stages[0].z, u_ps.color_arg0.x,
                    u_ps.stages[0].w, u_ps.stages[1].x, u_ps.stages[1].y, u_ps.alpha_arg0.x);
            }
            if (u_ps.stages[1].z != 1u)
            {
                float2 effUv1 = hasBumpPerturb ? (uv1 + bumpDelta) : uv1;
                float4 t1 = sample_stage_tex(tex1, samp1, effUv1, u_ps.mip_lod_bias.y, u_ps.border_enable_mask.y, u_ps.border_color[1]);
                if (hasBumpPerturb)
                {
                    t1.rgb *= bumpLumScale;
                    hasBumpPerturb = false;
                }
                if (u_ps.stages[1].z == 22u || u_ps.stages[1].z == 23u)
                {
                    float2 duv = t1.xy * 2.0f - 1.0f;
                    bumpDelta = float2(duv.x * u_ps.bump_mat[1].x + duv.y * u_ps.bump_mat[1].z,
                                       duv.x * u_ps.bump_mat[1].y + duv.y * u_ps.bump_mat[1].w);
                    bumpLumScale = (u_ps.stages[1].z == 23u) ? saturate(t1.z * u_ps.bump_lum[1].x + u_ps.bump_lum[1].y) : 1.0f;
                    hasBumpPerturb = true;
                }
                else
                {
                    color = apply_stage(color, tempReg, in.color, in.specular, t1, u_ps.texture_factor,
                        u_ps.stages[1].z, u_ps.stages[1].w, u_ps.stages[2].x, u_ps.color_arg0.y,
                        u_ps.stages[2].y, u_ps.stages[2].z, u_ps.stages[2].w, u_ps.alpha_arg0.y);
                }
                if (u_ps.stages[3].x != 1u)
                {
                    float2 effUv2 = hasBumpPerturb ? (uv2 + bumpDelta) : uv2;
                    float4 t2 = sample_stage_tex(tex2, samp2, effUv2, u_ps.mip_lod_bias.z, u_ps.border_enable_mask.z, u_ps.border_color[2]);
                    if (hasBumpPerturb)
                    {
                        t2.rgb *= bumpLumScale;
                        hasBumpPerturb = false;
                    }
                    if (u_ps.stages[3].x == 22u || u_ps.stages[3].x == 23u)
                    {
                        float2 duv = t2.xy * 2.0f - 1.0f;
                        bumpDelta = float2(duv.x * u_ps.bump_mat[2].x + duv.y * u_ps.bump_mat[2].z,
                                           duv.x * u_ps.bump_mat[2].y + duv.y * u_ps.bump_mat[2].w);
                        bumpLumScale = (u_ps.stages[3].x == 23u) ? saturate(t2.z * u_ps.bump_lum[2].x + u_ps.bump_lum[2].y) : 1.0f;
                        hasBumpPerturb = true;
                    }
                    else
                    {
                        color = apply_stage(color, tempReg, in.color, in.specular, t2, u_ps.texture_factor,
                            u_ps.stages[3].x, u_ps.stages[3].y, u_ps.stages[3].z, u_ps.color_arg0.z,
                            u_ps.stages[3].w, u_ps.stages[4].x, u_ps.stages[4].y, u_ps.alpha_arg0.z);
                    }
                    if (u_ps.stages[4].z != 1u)
                    {
                        float2 effUv3 = hasBumpPerturb ? (uv3 + bumpDelta) : uv3;
                        float4 t3 = sample_stage_tex(tex3, samp3, effUv3, u_ps.mip_lod_bias.w, u_ps.border_enable_mask.w, u_ps.border_color[3]);
                        if (hasBumpPerturb)
                        {
                            t3.rgb *= bumpLumScale;
                        }
                        color = apply_stage(color, tempReg, in.color, in.specular, t3, u_ps.texture_factor,
                            u_ps.stages[4].z, u_ps.stages[4].w, u_ps.stages[5].x, u_ps.color_arg0.w,
                            u_ps.stages[5].y, u_ps.stages[5].z, u_ps.stages[5].w, u_ps.alpha_arg0.w);
                    }
                }
            }
        }
    }

    if (psMode == 0u && u_ps.shader_params.z != 0u)
    {
        color.rgb = saturate(color.rgb + in.specular.rgb);
    }

    return finalize_pixel_output_impl(color, in.fog, u_ps, gammaLut, samp0, allowAlphaTest);
}

fragment float4 combiner_fs(
    FragIn in [[stage_in]],
    constant CombinerUniforms &u_ps [[buffer(0)]],
    texture2d<float> tex0 [[texture(0)]],
    texture2d<float> tex1 [[texture(1)]],
    texture2d<float> tex2 [[texture(2)]],
    texture2d<float> tex3 [[texture(3)]],
    texture2d<float> gammaLut [[texture(4)]],
    sampler samp0 [[sampler(0)]],
    sampler samp1 [[sampler(1)]],
    sampler samp2 [[sampler(2)]],
    sampler samp3 [[sampler(3)]])
{
    return eval_combiner(in, u_ps, tex0, tex1, tex2, tex3, gammaLut, samp0, samp1, samp2, samp3, true);
}

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Specialized Metal combiner variants without discard_fragment() to preserve Apple Silicon Early-Z/HSR and improve fillrate.
fragment float4 combiner_no_discard_fs(
    FragIn in [[stage_in]],
    constant CombinerUniforms &u_ps [[buffer(0)]],
    texture2d<float> tex0 [[texture(0)]],
    texture2d<float> tex1 [[texture(1)]],
    texture2d<float> tex2 [[texture(2)]],
    texture2d<float> tex3 [[texture(3)]],
    texture2d<float> gammaLut [[texture(4)]],
    sampler samp0 [[sampler(0)]],
    sampler samp1 [[sampler(1)]],
    sampler samp2 [[sampler(2)]],
    sampler samp3 [[sampler(3)]])
{
    return eval_combiner(in, u_ps, tex0, tex1, tex2, tex3, gammaLut, samp0, samp1, samp2, samp3, false);
}

fragment float4 combiner_fast_tex0_mod_fs(
    FragIn in [[stage_in]],
    constant CombinerUniforms &u_ps [[buffer(0)]],
    texture2d<float> tex0 [[texture(0)]],
    sampler samp0 [[sampler(0)]])
{
    float4 t0 = tex0.sample(samp0, in.uv0.xy, bias(u_ps.mip_lod_bias.x));
    float4 color = saturate(t0 * in.color);
    float3 fogged = mix(u_ps.fog_color.rgb, color.rgb, in.fog);
    return float4(fogged, color.a);
}

fragment float4 combiner_fast_diffuse_fs(
    FragIn in [[stage_in]],
    constant CombinerUniforms &u_ps [[buffer(0)]])
{
    float4 color = saturate(in.color);
    float3 fogged = mix(u_ps.fog_color.rgb, color.rgb, in.fog);
    return float4(fogged, color.a);
}
)MSL";

const std::string &getCombinedMetalSource()
{
	static const std::string src = std::string(kMetalFragmentPrelude) + kMetalMainBody + kMetalCombinerBody;
	return src;
}

uint32_t getRegType(uint32_t token)
{
	return ((token >> 28) & 0x7u) | (((token >> 11) & 0x3u) << 3);
}

uint32_t getRegIndex(uint32_t token)
{
	return token & 0x7FFu;
}

std::string formatWriteMask(uint32_t maskBits)
{
	if (maskBits == 0u || maskBits == 0xFu)
	{
		return "xyzw";
	}
	std::string mask;
	if (maskBits & 1u) mask += 'x';
	if (maskBits & 2u) mask += 'y';
	if (maskBits & 4u) mask += 'z';
	if (maskBits & 8u) mask += 'w';
	return mask.empty() ? "xyzw" : mask;
}

std::string formatSwizzle(uint32_t token)
{
	const uint32_t swz = (token >> 16) & 0xFFu;
	if (swz == 0xE4u)
	{
		return "";
	}
	static constexpr char kComps[4] = { 'x', 'y', 'z', 'w' };
	std::string result = ".";
	result += kComps[swz & 3u];
	result += kComps[(swz >> 2) & 3u];
	result += kComps[(swz >> 4) & 3u];
	result += kComps[(swz >> 6) & 3u];
	return result;
}

std::string formatSourceRegister(uint32_t token, bool isPs14)
{
	const uint32_t type = getRegType(token);
	const uint32_t idx = getRegIndex(token);
	std::string base;
	switch (type)
	{
		case 0u: // D3DSPR_TEMP (r0..r5)
			base = (idx < 6u) ? ("r" + std::to_string(idx)) : "float4(0.0f)";
			break;
		case 1u: // D3DSPR_INPUT (v0, v1)
			base = (idx == 0u) ? "in.color" : ((idx == 1u) ? "in.specular" : "float4(0.0f)");
			break;
		case 2u: // D3DSPR_CONST (c0..c7)
			base = (idx < 8u) ? ("ps_c[" + std::to_string(idx) + "]") : "float4(0.0f)";
			break;
		case 3u: // D3DSPR_TEXTURE
			if (isPs14)
			{
				base = (idx < 4u) ? ("float4(resolve_stage_uv(in.uv" + std::to_string(idx) + ", u_ps.ps_tex_flags[" + std::to_string(idx) + "]), 0.0f, 1.0f)") : "float4(0.0f,0.0f,0.0f,1.0f)";
			}
			else
			{
				base = (idx < 4u) ? ("t" + std::to_string(idx)) : "float4(0.0f)";
			}
			break;
		default:
			base = "float4(0.0f)";
			break;
	}

	std::string expr = base + formatSwizzle(token);
	const uint32_t srcMod = (token >> 24) & 0xFu;
	switch (srcMod)
	{
		case 0u:  return expr;
		case 1u:  return "(-" + expr + ")";
		case 2u:  return "(" + expr + " - 0.5f)";
		case 3u:  return "(0.5f - " + expr + ")";
		case 4u:  return "(2.0f * (" + expr + " - 0.5f))";
		case 5u:  return "(-2.0f * (" + expr + " - 0.5f))";
		case 6u:  return "(1.0f - " + expr + ")";
		case 7u:  return "(2.0f * " + expr + ")";
		case 8u:  return "(-2.0f * " + expr + ")";
		case 9u:  return "float4(" + expr + ".xy / max(abs(" + expr + ".z), 1.0e-6f), " + expr + ".z, " + expr + ".w)";
		case 10u: return "float4(" + expr + ".xy / max(abs(" + expr + ".w), 1.0e-6f), " + expr + ".z, " + expr + ".w)";
		case 11u: return "abs(" + expr + ")";
		case 12u: return "(-abs(" + expr + "))";
		default:  return expr;
	}
}

std::string formatDestName(uint32_t token)
{
	const uint32_t type = getRegType(token);
	const uint32_t idx = getRegIndex(token);
	if (type == 0u && idx < 6u)
	{
		return "r" + std::to_string(idx);
	}
	if (type == 3u && idx < 4u)
	{
		return "t" + std::to_string(idx);
	}
	return "r0";
}

std::string applyResultModifiers(uint32_t dstToken, const std::string &expr)
{
	const uint32_t shift = (dstToken >> 24) & 0xFu;
	const uint32_t dstMod = (dstToken >> 20) & 0xFu;
	std::string out = expr;
	switch (shift)
	{
		case 1u:  out = "((" + out + ") * 2.0f)"; break;
		case 2u:  out = "((" + out + ") * 4.0f)"; break;
		case 3u:  out = "((" + out + ") * 8.0f)"; break;
		case 15u: out = "((" + out + ") * 0.5f)"; break;
		case 14u: out = "((" + out + ") * 0.25f)"; break;
		case 13u: out = "((" + out + ") * 0.125f)"; break;
		default:  break;
	}
	if ((dstMod & 1u) != 0u) // D3DSPDM_SATURATE
	{
		out = "saturate(" + out + ")";
	}
	return out;
}

std::string floatLiteral(uint32_t rawBits)
{
	float f = 0.0f;
	std::memcpy(&f, &rawBits, sizeof(f));
	char buf[48] = {};
	std::snprintf(buf, sizeof(buf), "%.8g", static_cast<double>(f));
	std::string s(buf);
	if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos)
	{
		s += ".0";
	}
	s += "f";
	return s;
}

} // namespace

void packMetalVertexUniformBlockInto(
	MetalVertexUniformBlock &dst,
	const RHI::GfxVertexUniforms &src,
	uint32_t fvfFlags,
	float fbWidth,
	float fbHeight)
{
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Skip matrices/materials/lights for XYZRHW draws and lights when lighting is off.
	const bool preTransformed = (fvfFlags & 1u) != 0u;
	std::memcpy(dst.viewport, src.viewport, sizeof(dst.viewport));
	std::memcpy(dst.texCoordIndex, src.texCoordIndex, sizeof(dst.texCoordIndex));
	dst.fogFlags[0] = src.fogEnable;
	dst.fogFlags[1] = src.fogVertexMode;
	dst.fogFlags[2] = src.rangeFogEnable;
	dst.fogFlags[3] = fvfFlags;
	dst.physicalViewport[0] = fbWidth;
	dst.physicalViewport[1] = fbHeight;
	dst.physicalViewport[2] = 0.0f;
	dst.physicalViewport[3] = 0.0f;

	if (preTransformed)
	{
		return;
	}

	std::memcpy(dst.world, src.world, sizeof(dst.world));
	std::memcpy(dst.view, src.view, sizeof(dst.view));
	std::memcpy(dst.projection, src.projection, sizeof(dst.projection));
	std::memcpy(dst.worldView, src.worldView, sizeof(dst.worldView));
	std::memcpy(dst.worldViewProj, src.worldViewProj, sizeof(dst.worldViewProj));
	std::memcpy(dst.normalMatrix, src.normalMatrix, sizeof(dst.normalMatrix));
	std::memcpy(dst.textureMatrices, src.textureMatrices, sizeof(dst.textureMatrices));

	std::memcpy(dst.texTransformFlags, src.texTransformFlags, sizeof(dst.texTransformFlags));
	std::memcpy(dst.materialDiffuse, src.materialDiffuse, sizeof(dst.materialDiffuse));
	std::memcpy(dst.materialAmbient, src.materialAmbient, sizeof(dst.materialAmbient));
	std::memcpy(dst.materialSpecular, src.materialSpecular, sizeof(dst.materialSpecular));
	std::memcpy(dst.materialEmissive, src.materialEmissive, sizeof(dst.materialEmissive));
	std::memcpy(dst.globalAmbient, src.globalAmbient, sizeof(dst.globalAmbient));

	dst.lightFlags[0] = src.lightingEnable;
	dst.lightFlags[1] = src.colorVertex;
	dst.lightFlags[2] = src.normalizeNormals;
	dst.lightFlags[3] = src.specularEnable;

	dst.materialSources[0] = src.diffuseSource;
	dst.materialSources[1] = src.ambientSource;
	dst.materialSources[2] = src.emissiveSource;
	dst.materialSources[3] = src.specularSource;

	dst.fogParams[0] = src.fogStart;
	dst.fogParams[1] = src.fogEnd;
	dst.fogParams[2] = src.fogDensity;
	dst.fogParams[3] = src.materialPower;

	dst.miscFlags[0] = src.localViewer;
	dst.miscFlags[1] = src.clipPlaneMask;
	dst.miscFlags[2] = 0u;
	dst.miscFlags[3] = 0u;

	if (src.clipPlaneMask != 0u)
	{
		std::memcpy(dst.clipPlanes, src.clipPlanes, sizeof(dst.clipPlanes));
	}

	if (src.lightingEnable != 0u)
	{
		for (size_t i = 0; i < 8; ++i)
		{
			const RHI::GfxLightData &lightSrc = src.lights[i];
			MetalLightBlock &lightDst = dst.lights[i];
			lightDst.meta[0] = lightSrc.type;
			lightDst.meta[1] = lightSrc.enabled;
			if (lightSrc.enabled != 0u)
			{
				std::memcpy(lightDst.position, lightSrc.position, sizeof(lightDst.position));
				std::memcpy(lightDst.direction, lightSrc.direction, sizeof(lightDst.direction));
				std::memcpy(lightDst.diffuse, lightSrc.diffuse, sizeof(lightDst.diffuse));
				std::memcpy(lightDst.ambient, lightSrc.ambient, sizeof(lightDst.ambient));
				std::memcpy(lightDst.specular, lightSrc.specular, sizeof(lightDst.specular));
				lightDst.attenuation[0] = lightSrc.attenuation[0];
				lightDst.attenuation[1] = lightSrc.attenuation[1];
				lightDst.attenuation[2] = lightSrc.attenuation[2];
				lightDst.attenuation[3] = lightSrc.range;
				lightDst.spotAngles[0] = lightSrc.spotAngles[0];
				lightDst.spotAngles[1] = lightSrc.spotAngles[1];
				lightDst.spotAngles[2] = lightSrc.falloff;
				lightDst.spotAngles[3] = 0.0f;
			}
		}
	}
}

MetalVertexUniformBlock packMetalVertexUniformBlock(
	const RHI::GfxVertexUniforms &src,
	uint32_t fvfFlags,
	float fbWidth,
	float fbHeight)
{
	MetalVertexUniformBlock dst;
	packMetalVertexUniformBlockInto(dst, src, fvfFlags, fbWidth, fbHeight);
	return dst;
}

MetalCombinerUniformBlock packMetalCombinerUniformBlock(const RHI::GfxDrawBindings &bindings, bool gammaEnable)
{
	MetalCombinerUniformBlock dst;
	dst.base = bindings.uniforms;
	for (size_t i = 0; i < 4; ++i)
	{
		dst.colorArg0[i] = bindings.colorArg0[i];
		dst.alphaArg0[i] = bindings.alphaArg0[i];
		dst.texTransformFlags[i] = bindings.texTransformFlags[i];
		for (size_t c = 0; c < 4; ++c)
		{
			dst.bumpEnvMat[i][c] = bindings.bumpEnvMat[i][c];
		}
		dst.bumpEnvLum[i][0] = bindings.bumpEnvLum[i][0];
		dst.bumpEnvLum[i][1] = bindings.bumpEnvLum[i][1];

		const RHI::GfxSamplerState &s = bindings.samplers[i];
		dst.mipLodBias[i] = s.mipLodBias;
		const uint32_t bc = s.borderColor;
		dst.borderColor[i][0] = static_cast<float>((bc >> 16) & 0xffu) / 255.0f;
		dst.borderColor[i][1] = static_cast<float>((bc >> 8) & 0xffu) / 255.0f;
		dst.borderColor[i][2] = static_cast<float>(bc & 0xffu) / 255.0f;
		dst.borderColor[i][3] = static_cast<float>((bc >> 24) & 0xffu) / 255.0f;
		uint32_t mask = 0u;
		if (s.addressU == RHI::GfxAddressMode::Border) mask |= 1u;
		if (s.addressV == RHI::GfxAddressMode::Border) mask |= 2u;
		dst.borderEnableMask[i] = mask;
	}
	dst.gammaFlags[0] = gammaEnable ? 1u : 0u;
	return dst;
}

bool translateD3D8PixelShaderToMsl(
	const uint32_t *bytecode,
	uint32_t dwordCount,
	std::string &outMsl,
	std::string *outError)
{
	if (!bytecode || dwordCount < 2u || bytecode[0] < 0xFFFF0100u || bytecode[0] > 0xFFFF0104u)
	{
		if (outError) *outError = "invalid ps_1_x header";
		return false;
	}
	const bool isPs14 = bytecode[0] >= 0xFFFF0104u;

	struct PendingWrite
	{
		std::string tempName;
		std::string dstName;
		std::string mask;
	};
	struct Instruction
	{
		uint32_t op = 0u;
		bool coissue = false;
		uint32_t dst = 0u;
		std::vector<uint32_t> srcs;
		uint32_t defIdx = 0u;
		uint32_t defVals[4] = {};
	};

	std::vector<Instruction> parsed;
	constexpr uint32_t kParamBit = 0x80000000u;
	constexpr uint32_t kOpComment = 0xFFFEu;
	constexpr uint32_t kOpEnd = 0xFFFFu;
	constexpr uint32_t kOpPhase = 0xFFFDu;
	constexpr uint32_t kOpDef = 81u;

	bool foundEnd = false;
	uint32_t pos = 1u;
	while (pos < dwordCount)
	{
		const uint32_t token = bytecode[pos++];
		if (token == kOpEnd)
		{
			foundEnd = true;
			break;
		}
		if ((token & kParamBit) != 0u)
		{
			if (outError) *outError = "unexpected parameter token";
			return false;
		}
		const uint32_t op = token & 0xFFFFu;
		if (op == kOpComment)
		{
			const uint32_t skip = (token >> 16) & 0x7FFFu;
			if (pos + skip > dwordCount)
			{
				if (outError) *outError = "truncated comment";
				return false;
			}
			pos += skip;
			continue;
		}
		if (op == kOpPhase || op == 0u /* NOP */)
		{
			continue;
		}
		if (op == kOpDef)
		{
			if (pos + 5u > dwordCount)
			{
				if (outError) *outError = "truncated def";
				return false;
			}
			Instruction inst;
			inst.op = kOpDef;
			inst.defIdx = getRegIndex(bytecode[pos++]);
			for (int k = 0; k < 4; ++k)
			{
				inst.defVals[k] = bytecode[pos++];
			}
			parsed.push_back(inst);
			continue;
		}

		std::vector<uint32_t> params;
		while (pos < dwordCount && (bytecode[pos] & kParamBit) != 0u)
		{
			params.push_back(bytecode[pos++]);
		}
		if (params.empty())
		{
			if (outError) *outError = "opcode missing destination operand";
			return false;
		}
		Instruction inst;
		inst.op = op;
		inst.coissue = (token & 0x40000000u) != 0u;
		inst.dst = params[0];
		for (size_t k = 1; k < params.size(); ++k)
		{
			inst.srcs.push_back(params[k]);
		}
		parsed.push_back(std::move(inst));
	}

	if (!foundEnd)
	{
		if (outError) *outError = "missing ps end token";
		return false;
	}

	std::ostringstream ss;
	ss << kMetalFragmentPrelude << "\n";
	ss << "struct PsConstants\n{\n    float4 psConst[8];\n};\n\n";
	ss << "fragment float4 custom_ps(\n"
	   << "    FragIn in [[stage_in]],\n"
	   << "    constant CombinerUniforms &u_ps [[buffer(0)]],\n"
	   << "    constant PsConstants &u_psConsts [[buffer(1)]],\n"
	   << "    texture2d<float> tex0 [[texture(0)]],\n"
	   << "    texture2d<float> tex1 [[texture(1)]],\n"
	   << "    texture2d<float> tex2 [[texture(2)]],\n"
	   << "    texture2d<float> tex3 [[texture(3)]],\n"
	   << "    texture2d<float> gammaLut [[texture(4)]],\n"
	   << "    sampler samp0 [[sampler(0)]],\n"
	   << "    sampler samp1 [[sampler(1)]],\n"
	   << "    sampler samp2 [[sampler(2)]],\n"
	   << "    sampler samp3 [[sampler(3)]])\n{\n";
	ss << "    float4 ps_c[8];\n";
	ss << "    for (int i = 0; i < 8; ++i) ps_c[i] = u_psConsts.psConst[i];\n";
	ss << "    float4 r0 = float4(0.0f, 0.0f, 0.0f, 1.0f);\n";
	ss << "    float4 r1 = float4(0.0f);\n";
	ss << "    float4 r2 = float4(0.0f);\n";
	ss << "    float4 r3 = float4(0.0f);\n";
	ss << "    float4 r4 = float4(0.0f);\n";
	ss << "    float4 r5 = float4(0.0f);\n";
	ss << "    float4 t0 = float4(resolve_stage_uv(in.uv0, u_ps.ps_tex_flags.x), 0.0f, 1.0f);\n";
	ss << "    float4 t1 = float4(resolve_stage_uv(in.uv1, u_ps.ps_tex_flags.y), 0.0f, 1.0f);\n";
	ss << "    float4 t2 = float4(resolve_stage_uv(in.uv2, u_ps.ps_tex_flags.z), 0.0f, 1.0f);\n";
	ss << "    float4 t3 = float4(resolve_stage_uv(in.uv3, u_ps.ps_tex_flags.w), 0.0f, 1.0f);\n";

	std::vector<PendingWrite> pendingWrites;
	auto flushPending = [&]() {
		for (const PendingWrite &pw : pendingWrites)
		{
			ss << "    " << pw.dstName << "." << pw.mask << " = " << pw.tempName << "." << pw.mask << ";\n";
		}
		pendingWrites.clear();
	};

	uint32_t tempSeq = 0u;
	for (size_t idx = 0; idx < parsed.size(); ++idx)
	{
		const Instruction &inst = parsed[idx];
		if (!inst.coissue && !pendingWrites.empty())
		{
			flushPending();
		}

		if (inst.op == kOpDef)
		{
			if (inst.defIdx < 8u)
			{
				ss << "    ps_c[" << inst.defIdx << "] = float4("
				   << floatLiteral(inst.defVals[0]) << ", "
				   << floatLiteral(inst.defVals[1]) << ", "
				   << floatLiteral(inst.defVals[2]) << ", "
				   << floatLiteral(inst.defVals[3]) << ");\n";
			}
			continue;
		}

		const uint32_t dstRegIdx = getRegIndex(inst.dst);
		const std::string dstName = formatDestName(inst.dst);
		const std::string writeMask = formatWriteMask((inst.dst >> 16) & 0xFu);

		auto sampleStage = [](uint32_t stage, const std::string &coordExpr) -> std::string {
			const std::string s = std::to_string(stage);
			static constexpr char kSw[4] = { 'x', 'y', 'z', 'w' };
			return "sample_stage_tex(tex" + s + ", samp" + s + ", " + coordExpr
				+ ", u_ps.mip_lod_bias." + kSw[stage] + ", u_ps.border_enable_mask." + kSw[stage]
				+ ", u_ps.border_color[" + s + "])";
		};

		if (inst.op == 64u /* TEXCOORD / TEXCRD */)
		{
			if (isPs14 && !inst.srcs.empty())
			{
				const std::string src = formatSourceRegister(inst.srcs[0], true);
				ss << "    " << dstName << "." << writeMask << " = (" << src << ")." << writeMask << ";\n";
			}
			else if (dstRegIdx < 4u)
			{
				ss << "    t" << dstRegIdx << " = float4(resolve_stage_uv(in.uv" << dstRegIdx
				   << ", u_ps.ps_tex_flags[" << dstRegIdx << "]), 0.0f, 1.0f);\n";
			}
			continue;
		}
		if (inst.op == 65u /* TEXKILL */)
		{
			ss << "    if (any(" << dstName << ".xyz < float3(0.0f))) discard_fragment();\n";
			continue;
		}
		if (inst.op == 66u /* TEX / TEXLD */)
		{
			if (isPs14 && !inst.srcs.empty())
			{
				if (dstRegIdx < 4u)
				{
					const std::string src = formatSourceRegister(inst.srcs[0], true);
					ss << "    " << dstName << " = " << sampleStage(dstRegIdx, src + ".xy") << ";\n";
				}
			}
			else if (dstRegIdx < 4u)
			{
				const std::string uvExpr = "resolve_stage_uv(in.uv" + std::to_string(dstRegIdx)
					+ ", u_ps.ps_tex_flags[" + std::to_string(dstRegIdx) + "])";
				ss << "    t" << dstRegIdx << " = " << sampleStage(dstRegIdx, uvExpr) << ";\n";
			}
			continue;
		}
		if (inst.op == 68u /* TEXBEM */ || inst.op == 69u /* TEXBEML */)
		{
			if (dstRegIdx < 4u && !inst.srcs.empty())
			{
				const std::string bump = formatSourceRegister(inst.srcs[0], isPs14);
				const std::string sIdx = std::to_string(dstRegIdx);
				ss << "    {\n";
				ss << "        float4 _bump = " << bump << ";\n";
				ss << "        float2 _duv = _bump.xy * 2.0f - 1.0f;\n";
				ss << "        float2 _uv = resolve_stage_uv(in.uv" << sIdx << ", u_ps.ps_tex_flags[" << sIdx << "]) + float2(_duv.x * u_ps.bump_mat[" << sIdx << "].x + _duv.y * u_ps.bump_mat[" << sIdx << "].z, _duv.x * u_ps.bump_mat[" << sIdx << "].y + _duv.y * u_ps.bump_mat[" << sIdx << "].w);\n";
				ss << "        t" << sIdx << " = " << sampleStage(dstRegIdx, "_uv") << ";\n";
				if (inst.op == 69u)
				{
					ss << "        t" << sIdx << ".rgb *= saturate(_bump.z * u_ps.bump_lum[" << sIdx << "].x + u_ps.bump_lum[" << sIdx << "].y);\n";
				}
				ss << "    }\n";
			}
			continue;
		}

		std::string rhs;
		auto arg = [&](size_t sIdx) -> std::string {
			return sIdx < inst.srcs.size() ? formatSourceRegister(inst.srcs[sIdx], isPs14) : "float4(0.0f)";
		};
		switch (inst.op)
		{
			case 1u:  rhs = arg(0); break;
			case 2u:  rhs = "(" + arg(0) + " + " + arg(1) + ")"; break;
			case 3u:  rhs = "(" + arg(0) + " - " + arg(1) + ")"; break;
			case 4u:  rhs = "(" + arg(0) + " * " + arg(1) + " + " + arg(2) + ")"; break;
			case 5u:  rhs = "(" + arg(0) + " * " + arg(1) + ")"; break;
			case 8u:  rhs = "float4(dot((" + arg(0) + ").xyz, (" + arg(1) + ").xyz))"; break;
			case 9u:  rhs = "float4(dot(" + arg(0) + ", " + arg(1) + "))"; break;
			case 18u: rhs = "mix(" + arg(2) + ", " + arg(1) + ", " + arg(0) + ")"; break;
			case 80u: rhs = "select(" + arg(2) + ", " + arg(1) + ", (float4(" + arg(0) + ") > float4(0.5f)))"; break;
			case 88u: rhs = "select(" + arg(2) + ", " + arg(1) + ", (float4(" + arg(0) + ") >= float4(0.0f)))"; break;
			default:
				if (outError) *outError = "unsupported ps opcode " + std::to_string(inst.op);
				return false;
		}

		const std::string modded = applyResultModifiers(inst.dst, rhs);
		const bool nextCoissue = (idx + 1u < parsed.size()) && parsed[idx + 1u].coissue;
		if (inst.coissue || nextCoissue)
		{
			const std::string tmp = "co_tmp_" + std::to_string(tempSeq++);
			ss << "    float4 " << tmp << " = " << modded << ";\n";
			pendingWrites.push_back({ tmp, dstName, writeMask });
		}
		else
		{
			ss << "    " << dstName << "." << writeMask << " = float4(" << modded << ")." << writeMask << ";\n";
		}
	}
	flushPending();

	ss << "    r0 = saturate(r0);\n";
	ss << "    return finalize_pixel_output(r0, in.fog, u_ps, gammaLut, samp0);\n";
	ss << "}\n";
	outMsl = ss.str();
	return true;
}

bool translateD3D8VertexShaderToMsl(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount,
	std::string &outMsl,
	std::vector<MetalVsInputElement> &outInputs,
	std::string *outError)
{
	if (!declaration || !function || declDwordCount < 1u || funcDwordCount < 2u)
	{
		if (outError) *outError = "invalid vs_1_x input";
		return false;
	}
	if (function[0] != 0xFFFE0100u && function[0] != 0xFFFE0101u)
	{
		if (outError) *outError = "invalid vs_1_x version token";
		return false;
	}

	outInputs.clear();
	uint32_t streamOffset = 0u;
	bool hasStream = false;
	bool declEnded = false;
	for (uint32_t i = 0u; i < declDwordCount; ++i)
	{
		const uint32_t tok = declaration[i];
		if (tok == 0xFFFFFFFFu /* D3DVSD_END */)
		{
			declEnded = true;
			break;
		}
		const uint32_t tokType = (tok >> 29) & 0x7u;
		if (tokType == 1u /* STREAM */)
		{
			if ((tok & 0x10000000u) != 0u || (tok & 0xFu) != 0u)
			{
				if (outError) *outError = "unsupported non-stream0 or tess stream";
				return false;
			}
			hasStream = true;
			streamOffset = 0u;
			continue;
		}
		if (tokType != 2u /* STREAMDATA */ || !hasStream)
		{
			if (outError) *outError = "unsupported vs declaration token";
			return false;
		}
		if ((tok & 0x10000000u) != 0u /* SKIP */)
		{
			streamOffset += ((tok >> 16) & 0xFu) * 4u;
			continue;
		}
		const uint32_t dataType = (tok >> 16) & 0xFu;
		uint32_t dataSize = 0u;
		switch (dataType)
		{
			case 0u: dataSize = 4u; break;
			case 1u: dataSize = 8u; break;
			case 2u: dataSize = 12u; break;
			case 3u: dataSize = 16u; break;
			case 4u:
			case 5u:
			case 6u: dataSize = 4u; break;
			case 7u: dataSize = 8u; break;
			default:
				if (outError) *outError = "unsupported vs declaration dataType";
				return false;
		}
		outInputs.push_back({ tok & 0xFu, dataType, streamOffset });
		streamOffset += dataSize;
	}
	if (!declEnded)
	{
		if (outError) *outError = "missing vs declaration end";
		return false;
	}

	struct VsInst
	{
		uint32_t op = 0u;
		uint32_t dst = 0u;
		std::vector<uint32_t> srcs;
	};
	std::vector<VsInst> parsed;
	bool funcEnded = false;
	uint32_t pos = 1u;
	while (pos < funcDwordCount)
	{
		const uint32_t tok = function[pos++];
		const uint32_t op = tok & 0xFFFFu;
		if (op == 0xFFFFu /* END */)
		{
			funcEnded = true;
			break;
		}
		if (op == 0xFFFEu /* COMMENT */)
		{
			const uint32_t skip = (tok >> 16) & 0x7FFFu;
			if (pos + skip > funcDwordCount)
			{
				if (outError) *outError = "truncated vs comment";
				return false;
			}
			pos += skip;
			continue;
		}
		if (op == 0u /* NOP */)
		{
			continue;
		}
		uint32_t srcCount = 0u;
		switch (op)
		{
			case 1u: case 6u: case 7u: case 14u: case 15u: case 16u: case 19u: case 78u: case 79u:
				srcCount = 1u;
				break;
			case 2u: case 3u: case 5u: case 8u: case 9u: case 10u: case 11u:
			case 12u: case 13u: case 17u: case 20u: case 21u: case 22u: case 23u: case 24u:
				srcCount = 2u;
				break;
			case 4u:
				srcCount = 3u;
				break;
			default:
				if (outError) *outError = "unsupported vs opcode " + std::to_string(op);
				return false;
		}
		if (pos + 1u + srcCount > funcDwordCount)
		{
			if (outError) *outError = "truncated vs instruction";
			return false;
		}
		VsInst inst;
		inst.op = op;
		inst.dst = function[pos++];
		for (uint32_t s = 0u; s < srcCount; ++s)
		{
			inst.srcs.push_back(function[pos++]);
		}
		parsed.push_back(std::move(inst));
	}
	if (!funcEnded)
	{
		if (outError) *outError = "missing vs end token";
		return false;
	}

	auto formatVsSource = [](uint32_t token, uint32_t constOffset) -> std::string {
		const uint32_t type = getRegType(token);
		const uint32_t idx = getRegIndex(token);
		std::string base = "float4(0.0f)";
		if (type == 0u /* TEMP */ && idx < 12u)
		{
			base = "r" + std::to_string(idx);
		}
		else if (type == 1u /* INPUT */ && idx < 16u)
		{
			base = "v" + std::to_string(idx);
		}
		else if (type == 2u /* CONST */)
		{
			const bool relative = (token & 0x2000u) != 0u;
			if (relative)
			{
				base = "u_vsCustom.vsConst[clamp(int(floor(a0.x + 0.5f)) + " + std::to_string(idx + constOffset) + ", 0, 95)]";
			}
			else
			{
				const uint32_t cIdx = idx + constOffset;
				base = (cIdx < 96u) ? ("u_vsCustom.vsConst[" + std::to_string(cIdx) + "]") : "float4(0.0f)";
			}
		}
		else if (type == 3u /* ADDR */)
		{
			base = "a0";
		}
		std::string expr = base + formatSwizzle(token);
		if (((token >> 24) & 0xFu) == 1u /* D3DSPSM_NEG */)
		{
			expr = "(-" + expr + ")";
		}
		return expr;
	};

	auto formatVsDest = [](uint32_t token, bool &outWroteFog) -> std::string {
		const uint32_t type = getRegType(token);
		const uint32_t idx = getRegIndex(token);
		if (type == 0u && idx < 12u) return "r" + std::to_string(idx);
		if (type == 3u) return "a0";
		if (type == 4u)
		{
			if (idx == 0u) return "oPos";
			if (idx == 1u)
			{
				if ((token & 0x00010000u) != 0u) outWroteFog = true;
				return "oFog";
			}
			if (idx == 2u) return "oPts";
		}
		if (type == 5u && idx < 2u) return "oD" + std::to_string(idx);
		if (type == 6u && idx < 8u) return "oT" + std::to_string(idx);
		return "vs_discard_out";
	};

	std::ostringstream ss;
	ss << "#include <metal_stdlib>\nusing namespace metal;\n\n"
	   << "struct VsCustomConstants\n{\n"
	   << "    float4 vsConst[96];\n"
	   << "    float4 viewport;\n"
	   << "    uint4  flags;\n"
	   << "    float4 physicalViewport;\n"
	   << "};\n\n"
	   << "struct VSInput\n{\n";
	if (outInputs.empty())
	{
		ss << "    float4 v0 [[attribute(0)]];\n";
	}
	else
	{
		for (const auto &el : outInputs)
		{
			const char *declType = "float4";
			if (el.dataType == 5u /* UBYTE4 */) declType = "uint4";
			else if (el.dataType == 6u /* SHORT2 */ || el.dataType == 7u /* SHORT4 */) declType = "int4";
			ss << "    " << declType << " v" << el.semanticIndex << " [[attribute(" << el.semanticIndex << ")]];\n";
		}
	}
	ss << "};\n\n";
	ss << "struct VertexOut\n{\n"
	   << "    float4 position [[position]];\n"
	   << "    float4 color;\n"
	   << "    float4 specular;\n"
	   << "    float4 uv0;\n"
	   << "    float4 uv1;\n"
	   << "    float4 uv2;\n"
	   << "    float4 uv3;\n"
	   << "    float  fog;\n"
	   << "    float  clipDist [[clip_distance]] [6];\n"
	   << "    float  pointSize [[point_size]];\n"
	   << "};\n\n";
	ss << "vertex VertexOut custom_vs(\n"
	   << "    VSInput input [[stage_in]],\n"
	   << "    constant VsCustomConstants &u_vsCustom [[buffer(2)]])\n{\n";
	for (const auto &el : outInputs)
	{
		if (el.dataType == 4u /* D3DCOLOR BGRA normalized */)
		{
			ss << "    float4 v" << el.semanticIndex << " = input.v" << el.semanticIndex << ".bgra;\n";
		}
		else if (el.dataType == 5u || el.dataType == 7u)
		{
			ss << "    float4 v" << el.semanticIndex << " = float4(input.v" << el.semanticIndex << ");\n";
		}
		else if (el.dataType == 6u)
		{
			ss << "    float4 v" << el.semanticIndex << " = float4(float(input.v" << el.semanticIndex << ".x), float(input.v" << el.semanticIndex << ".y), 0.0f, 1.0f);\n";
		}
		else
		{
			ss << "    float4 v" << el.semanticIndex << " = input.v" << el.semanticIndex << ";\n";
		}
	}
	for (uint32_t r = 0u; r < 12u; ++r)
	{
		ss << "    float4 r" << r << " = float4(0.0f);\n";
	}
	ss << "    float4 a0 = float4(0.0f);\n"
	   << "    float4 oPos = float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
	   << "    float4 oFog = float4(1.0f);\n"
	   << "    float4 oPts = float4(1.0f);\n"
	   << "    float4 oD0 = float4(1.0f);\n"
	   << "    float4 oD1 = float4(0.0f);\n";
	for (uint32_t t = 0u; t < 8u; ++t)
	{
		ss << "    float4 oT" << t << " = float4(0.0f, 0.0f, 0.0f, 1.0f);\n";
	}
	ss << "    float4 vs_discard_out = float4(0.0f);\n";

	bool wroteFog = false;
	for (const VsInst &inst : parsed)
	{
		const std::string dstName = formatVsDest(inst.dst, wroteFog);
		const uint32_t maskBits = (inst.dst >> 16) & 0xFu;
		const std::string writeMask = formatWriteMask(maskBits);
		auto arg = [&](size_t idx, uint32_t off = 0u) -> std::string {
			return idx < inst.srcs.size() ? formatVsSource(inst.srcs[idx], off) : "float4(0.0f)";
		};

		if (inst.op >= 20u && inst.op <= 24u)
		{
			const uint32_t rows = (inst.op == 20u || inst.op == 22u) ? 4u : (inst.op == 24u ? 2u : 3u);
			const uint32_t cols = (inst.op == 20u || inst.op == 21u) ? 4u : 3u;
			static constexpr char kCh[4] = { 'x', 'y', 'z', 'w' };
			ss << "    {\n        float4 _v = " << arg(0) << ";\n";
			for (uint32_t row = 0u; row < rows; ++row)
			{
				const uint32_t bit = 1u << row;
				if (maskBits != 0u && (maskBits & bit) == 0u)
				{
					continue;
				}
				const std::string swz = (cols == 4u) ? "" : ".xyz";
				ss << "        " << dstName << "." << kCh[row] << " = dot(_v" << swz << ", (" << arg(1, row) << ")" << swz << ");\n";
			}
			ss << "    }\n";
			continue;
		}

		std::string rhs;
		switch (inst.op)
		{
			case 1u:  rhs = arg(0); break;
			case 2u:  rhs = "(" + arg(0) + " + " + arg(1) + ")"; break;
			case 3u:  rhs = "(" + arg(0) + " - " + arg(1) + ")"; break;
			case 4u:  rhs = "(" + arg(0) + " * " + arg(1) + " + " + arg(2) + ")"; break;
			case 5u:  rhs = "(" + arg(0) + " * " + arg(1) + ")"; break;
			case 6u:  rhs = "{ float _d = (" + arg(0) + ").w; float _r = (abs(_d) > 1.0e-20f) ? (1.0f / _d) : ((_d < 0.0f) ? -1.0e20f : 1.0e20f); " + dstName + "." + writeMask + " = float4(_r)." + writeMask + "; }"; break;
			case 7u:  rhs = "{ float _a = abs((" + arg(0) + ").w); float _r = (_a > 1.0e-20f) ? rsqrt(_a) : 1.0e20f; " + dstName + "." + writeMask + " = float4(_r)." + writeMask + "; }"; break;
			case 8u:  rhs = "float4(dot((" + arg(0) + ").xyz, (" + arg(1) + ").xyz))"; break;
			case 9u:  rhs = "float4(dot(" + arg(0) + ", " + arg(1) + "))"; break;
			case 10u: rhs = "min(" + arg(0) + ", " + arg(1) + ")"; break;
			case 11u: rhs = "max(" + arg(0) + ", " + arg(1) + ")"; break;
			case 12u: rhs = "select(float4(0.0f), float4(1.0f), (" + arg(0) + " < " + arg(1) + "))"; break;
			case 13u: rhs = "select(float4(0.0f), float4(1.0f), (" + arg(0) + " >= " + arg(1) + "))"; break;
			case 14u:
			case 78u:
				rhs = "{ float _w = (" + arg(0) + ").w; float _fl = floor(_w); float4 _e = float4(exp2(_fl), _w - _fl, exp2(_w), 1.0f); " + dstName + "." + writeMask + " = _e." + writeMask + "; }";
				break;
			case 15u:
			case 79u:
				rhs = "{ float _v = abs((" + arg(0) + ").w); float4 _l = (_v > 1.0e-20f) ? float4(floor(log2(_v)), _v / exp2(floor(log2(_v))), log2(_v), 1.0f) : float4(-1.0e20f, 1.0f, -1.0e20f, 1.0f); " + dstName + "." + writeMask + " = _l." + writeMask + "; }";
				break;
			case 16u:
				rhs = "{ float4 _s = " + arg(0) + "; float _p = clamp(_s.w, -127.9961f, 127.9961f); float4 _lt = float4(1.0f, max(_s.x, 0.0f), (_s.x > 0.0f && _s.y > 0.0f) ? pow(_s.y, _p) : 0.0f, 1.0f); " + dstName + "." + writeMask + " = _lt." + writeMask + "; }";
				break;
			case 17u:
				rhs = "{ float4 _a = " + arg(0) + "; float4 _b = " + arg(1) + "; float4 _ds = float4(1.0f, _a.y * _b.y, _a.z, _b.w); " + dstName + "." + writeMask + " = _ds." + writeMask + "; }";
				break;
			case 19u:
				rhs = "fract(" + arg(0) + ")";
				break;
			default:
				if (outError) *outError = "unhandled vs opcode " + std::to_string(inst.op);
				return false;
		}
		if (inst.op == 6u || inst.op == 7u || inst.op == 14u || inst.op == 78u || inst.op == 15u || inst.op == 79u || inst.op == 16u || inst.op == 17u)
		{
			ss << "    " << rhs << "\n";
		}
		else
		{
			ss << "    " << dstName << "." << writeMask << " = float4(" << rhs << ")." << writeMask << ";\n";
		}
	}

	ss << "    float _hpW = (u_vsCustom.physicalViewport.x > 0.0f) ? u_vsCustom.physicalViewport.x : u_vsCustom.viewport.z;\n"
	   << "    float _hpH = (u_vsCustom.physicalViewport.y > 0.0f) ? u_vsCustom.physicalViewport.y : u_vsCustom.viewport.w;\n"
	   << "    if (_hpW > 0.0f && _hpH > 0.0f)\n    {\n"
	   << "        oPos.x += oPos.w / _hpW;\n"
	   << "        oPos.y -= oPos.w / _hpH;\n    }\n"
	   << "    VertexOut output;\n"
	   << "    output.position  = oPos;\n"
	   << "    output.color     = saturate(oD0);\n"
	   << "    output.specular  = saturate(oD1);\n"
	   << "    output.uv0       = oT0;\n"
	   << "    output.uv1       = oT1;\n"
	   << "    output.uv2       = oT2;\n"
	   << "    output.uv3       = oT3;\n"
	   << "    output.fog       = " << (wroteFog ? "((u_vsCustom.flags.x != 0u) ? saturate(oFog.x) : 1.0f)" : "1.0f") << ";\n"
	   << "    for (int p = 0; p < 6; ++p) output.clipDist[p] = 1.0f;\n"
	   << "    output.pointSize = max(1.0f, oPts.x);\n"
	   << "    return output;\n}\n";
	outMsl = ss.str();
	return true;
}

const char *getMetalShaderSource()
{
	return getCombinedMetalSource().c_str();
}

} // namespace Metal
} // namespace Graphics
} // namespace GeneralsX
