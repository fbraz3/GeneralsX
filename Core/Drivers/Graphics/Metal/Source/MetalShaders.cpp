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

#include <cstring>

namespace GeneralsX
{
namespace Graphics
{
namespace Metal
{
namespace
{

void copyTransposed4x4(const float (&src)[16], float (&dst)[16])
{
	for (int r = 0; r < 4; ++r)
	{
		for (int c = 0; c < 4; ++c)
		{
			dst[c * 4 + r] = src[r * 4 + c];
		}
	}
}

const char *kMetalShaderSource = R"MSL(
#include <metal_stdlib>
using namespace metal;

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
    float2 uv0;
    float2 uv1;
    float2 uv2;
    float2 uv3;
    float  fog;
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
    float4   fogParams;        // x=fogStart, y=fogEnd, z=fogDensity, w=unused
    MetalLight lights[8];
};

struct CombinerUniforms
{
    uint4  stages[6];
    float4 texture_factor;
    float4 fog_color;
    uint4  alpha_params;  // x=as_type<float>(alpha_ref), y=alpha_func, z=alpha_test_enable, w=padding
    uint4  shader_params; // x=pixel_shader_mode, y=pixel_shader_texture_count, z=specular_enable, w=padding
};

vertex VertexOut canonical_vs(CanonicalIn in [[stage_in]])
{
    VertexOut out;
    out.position = in.position;
    out.color    = in.color;
    out.uv0      = in.uv0;
    out.uv1      = in.uv1;
    out.uv2      = in.uv2;
    out.uv3      = in.uv3;
    out.fog      = in.fog;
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
    return float4(0.0, 0.0, 0.0, 1.0);
}

static float2 computeStageUV(
    thread const FfpIn &in,
    constant MetalVertexUniforms &u_vs,
    uint stage,
    bool preTransformed,
    float4 cameraPos,
    uint coordIndex,
    uint transformFlags)
{
    uint genMode = coordIndex & 0xffff0000u;
    float4 coords;
    // D3DTSS_TCI_CAMERASPACEPOSITION == 0x00020000u
    if (!preTransformed && genMode == 0x00020000u)
    {
        coords = cameraPos;
    }
    else
    {
        coords = fetchTexCoord(in, coordIndex & 0xffffu);
        coords.zw = float2(0.0, 1.0);
    }
    if (transformFlags != 0u)
    {
        coords = coords * u_vs.textureMatrices[stage];
    }
    return coords.xy;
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

    float4 clipPos;
    float4 cameraPos = float4(0.0);
    if (preTransformed)
    {
        float vpW = max(u_vs.viewport.z, 1.0);
        float vpH = max(u_vs.viewport.w, 1.0);
        float xNdc = ((in.position.x - u_vs.viewport.x) / vpW) * 2.0 - 1.0;
        float yNdc = 1.0 - ((in.position.y - u_vs.viewport.y) / vpH) * 2.0;
        clipPos = float4(xNdc, yNdc, in.position.z, 1.0);
    }
    else
    {
        float4 worldPos = float4(in.position.xyz, 1.0);
        cameraPos = worldPos * u_vs.worldView;
        clipPos   = cameraPos * u_vs.projection;
    }

    if (u_vs.viewport.z > 0.0 && u_vs.viewport.w > 0.0)
    {
        clipPos.x += clipPos.w / u_vs.viewport.z;
        clipPos.y -= clipPos.w / u_vs.viewport.w;
    }

    // D3D8 vertices packaged as ColorBGRA8 are read normalized as RGBA with BGRA swizzle in OpenGL;
    // in Metal, MTLVertexFormatUChar4Normalized reads bytes [B, G, R, A] into [x, y, z, w], so .bgra yields [R, G, B, A].
    float4 diffuseColor  = hasDiffuse  ? in.diffuse.bgra  : float4(1.0);
    float4 specularColor = hasSpecular ? in.specular.bgra : float4(0.0);

    float fogFactor = 1.0;
    if (!preTransformed && u_vs.fogFlags.x != 0u)
    {
        float dist = (u_vs.fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u) // D3DFOG_LINEAR
        {
            float fogStart = u_vs.fogParams.x;
            float fogEnd   = u_vs.fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0 : 0.0)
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
        fogFactor = clamp(fogFactor, 0.0, 1.0);
    }
    else if (u_vs.fogFlags.x != 0u && hasSpecular && u_vs.fogFlags.y == 0u)
    {
        fogFactor = specularColor.a;
    }

    float4 outColor = diffuseColor;
    if (!preTransformed && hasNormal && u_vs.lightFlags.x != 0u)
    {
        float3x3 normalMat3 = float3x3(
            u_vs.normalMatrix[0].xyz,
            u_vs.normalMatrix[1].xyz,
            u_vs.normalMatrix[2].xyz);
        float3 camNormal = in.normal * normalMat3;
        if (u_vs.lightFlags.z != 0u)
        {
            float nLen = length(camNormal);
            if (nLen > 0.0)
            {
                camNormal /= nLen;
            }
        }

        float4 lightAmbient = float4(0.0);
        float4 lightDiffuse = float4(0.0);
        for (int i = 0; i < 8; ++i)
        {
            if (u_vs.lights[i].meta.y == 0u)
            {
                continue;
            }
            uint lType = u_vs.lights[i].meta.x;
            float3 lightPos = (float4(u_vs.lights[i].position.xyz, 1.0) * u_vs.view).xyz;
            float3 lightDir = (float4(u_vs.lights[i].direction.xyz, 0.0) * u_vs.view).xyz;
            float dirLen = length(lightDir);
            if (dirLen > 0.0)
            {
                lightDir /= dirLen;
            }

            float3 hitDir = lightPos - cameraPos.xyz;
            float distance = length(hitDir);
            if (lType == 3u) // D3DLIGHT_DIRECTIONAL
            {
                hitDir = -lightDir;
            }
            else if (distance > 0.0)
            {
                hitDir /= distance;
            }

            float attenuation = 1.0;
            if (lType != 3u)
            {
                float denom = u_vs.lights[i].attenuation.x
                    + distance * u_vs.lights[i].attenuation.y
                    + distance * distance * u_vs.lights[i].attenuation.z;
                attenuation = (denom > 0.0) ? (1.0 / denom) : 1.0e30;
                if (distance > u_vs.lights[i].attenuation.w)
                {
                    attenuation = 0.0;
                }
            }
            if (lType == 2u) // D3DLIGHT_SPOT
            {
                float rho = -dot(hitDir, lightDir);
                float theta = u_vs.lights[i].spotAngles.x;
                float phi = u_vs.lights[i].spotAngles.y;
                float spot = 0.0;
                if (rho > theta)
                {
                    spot = 1.0;
                }
                else if (rho > phi && theta != phi)
                {
                    spot = pow((rho - phi) / (theta - phi), u_vs.lights[i].spotAngles.z);
                }
                attenuation *= clamp(spot, 0.0, 1.0);
            }

            float nDotL = clamp(dot(camNormal, hitDir), 0.0, 1.0) * attenuation;
            lightAmbient += u_vs.lights[i].ambient * attenuation;
            lightDiffuse += u_vs.lights[i].diffuse * nDotL;
        }

        float4 matDiff = pickMaterialSource(u_vs.materialSources.x, u_vs.materialDiffuse, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);
        float4 matAmb  = pickMaterialSource(u_vs.materialSources.y, u_vs.materialAmbient, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);
        float4 matEmis = pickMaterialSource(u_vs.materialSources.z, u_vs.materialEmissive, diffuseColor, specularColor, u_vs.lightFlags.y, fvfFlags);

        outColor = clamp(
            matEmis + matAmb * (u_vs.globalAmbient + lightAmbient) + matDiff * lightDiffuse,
            float4(0.0),
            float4(1.0));
        outColor.a = matDiff.a;
    }

    VertexOut out;
    out.position = clipPos;
    out.color    = outColor;
    out.uv0      = computeStageUV(in, u_vs, 0u, preTransformed, cameraPos, u_vs.texCoordIndex.x, u_vs.texTransformFlags.x);
    out.uv1      = computeStageUV(in, u_vs, 1u, preTransformed, cameraPos, u_vs.texCoordIndex.y, u_vs.texTransformFlags.y);
    out.uv2      = computeStageUV(in, u_vs, 2u, preTransformed, cameraPos, u_vs.texCoordIndex.z, u_vs.texTransformFlags.z);
    out.uv3      = computeStageUV(in, u_vs, 3u, preTransformed, cameraPos, u_vs.texCoordIndex.w, u_vs.texTransformFlags.w);
    out.fog      = fogFactor;
    return out;
}

static float4 texture_argument(uint selector, float4 texture_color, float4 diffuse, float4 current, float4 texture_factor)
{
    float4 value;
    uint base = selector & 15u;
    if (base == 1u)      value = current;
    else if (base == 2u) value = texture_color;
    else if (base == 3u) value = texture_factor;
    else                 value = diffuse;

    if ((selector & 32u) != 0u) value = float4(value.a);
    if ((selector & 16u) != 0u) value = float4(1.0) - value;
    return value;
}

static float3 combine_color(uint op, float4 first, float4 second, float4 texture_color, float4 diffuse, float4 current, float4 texture_factor)
{
    if (op == 2u)  return first.rgb;
    if (op == 3u)  return second.rgb;
    if (op == 5u)  return 2.0 * first.rgb * second.rgb;
    if (op == 6u)  return 4.0 * first.rgb * second.rgb;
    if (op == 7u)  return first.rgb + second.rgb;
    if (op == 8u)  return first.rgb + second.rgb - float3(0.5);
    if (op == 9u)  return 2.0 * (first.rgb + second.rgb - float3(0.5));
    if (op == 10u) return first.rgb - second.rgb;
    if (op == 11u) return first.rgb + second.rgb - first.rgb * second.rgb;
    if (op == 12u) return mix(second.rgb, first.rgb, diffuse.a);
    if (op == 13u) return mix(second.rgb, first.rgb, texture_color.a);
    if (op == 14u) return mix(second.rgb, first.rgb, texture_factor.a);
    if (op == 15u) return first.rgb + second.rgb * (1.0 - first.a);
    if (op == 16u) return mix(second.rgb, first.rgb, current.a);
    if (op == 18u) return first.rgb + second.rgb * first.a;
    if (op == 19u) return first.rgb * second.a + second.rgb;
    if (op == 20u) return (1.0 - first.a) * second.rgb + first.rgb;
    if (op == 21u) return (1.0 - second.a) * first.rgb + second.rgb;
    if (op == 24u) { float d = 4.0 * dot(first.rgb - float3(0.5), second.rgb - float3(0.5)); return float3(d); }
    if (op == 25u) return first.rgb * second.rgb + current.rgb;
    if (op == 26u) return mix(second.rgb, first.rgb, current.rgb);
    return first.rgb * second.rgb;
}

static float combine_alpha(uint op, float4 first, float4 second, float4 texture_color, float4 diffuse, float4 current, float4 texture_factor)
{
    if (op == 1u)  return current.a;
    if (op == 2u)  return first.a;
    if (op == 3u)  return second.a;
    if (op == 5u)  return 2.0 * first.a * second.a;
    if (op == 6u)  return 4.0 * first.a * second.a;
    if (op == 7u)  return first.a + second.a;
    if (op == 8u)  return first.a + second.a - 0.5;
    if (op == 9u)  return 2.0 * (first.a + second.a - 0.5);
    if (op == 10u) return first.a - second.a;
    if (op == 11u) return first.a + second.a - first.a * second.a;
    if (op == 12u) return mix(second.a, first.a, diffuse.a);
    if (op == 13u) return mix(second.a, first.a, texture_color.a);
    if (op == 14u) return mix(second.a, first.a, texture_factor.a);
    if (op == 16u) return mix(second.a, first.a, current.a);
    return first.a * second.a;
}

static float4 apply_stage(float4 current, float4 diffuse, float4 texture_color, float4 texture_factor,
    uint color_op, uint color_arg1, uint color_arg2, uint alpha_op, uint alpha_arg1, uint alpha_arg2)
{
    if (color_op == 1u)
    {
        return current;
    }
    float4 first = texture_argument(color_arg1, texture_color, diffuse, current, texture_factor);
    float4 second = texture_argument(color_arg2, texture_color, diffuse, current, texture_factor);
    float4 alpha_first = texture_argument(alpha_arg1, texture_color, diffuse, current, texture_factor);
    float4 alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, current, texture_factor);
    return float4(
        clamp(combine_color(color_op, first, second, texture_color, diffuse, current, texture_factor), float3(0.0), float3(1.0)),
        clamp(combine_alpha(alpha_op, alpha_first, alpha_second, texture_color, diffuse, current, texture_factor), 0.0, 1.0)
    );
}

static bool alpha_compare(float value, float alpha_ref, uint alpha_func)
{
    if (alpha_func == 1u) return false;
    if (alpha_func == 2u) return value < alpha_ref;
    if (alpha_func == 3u) return value == alpha_ref;
    if (alpha_func == 4u) return value <= alpha_ref;
    if (alpha_func == 5u) return value > alpha_ref;
    if (alpha_func == 6u) return value != alpha_ref;
    if (alpha_func == 7u) return value >= alpha_ref;
    return true;
}

fragment float4 combiner_fs(
    VertexOut in [[stage_in]],
    constant CombinerUniforms &u_ps [[buffer(0)]],
    texture2d<float> tex0 [[texture(0)]],
    texture2d<float> tex1 [[texture(1)]],
    texture2d<float> tex2 [[texture(2)]],
    texture2d<float> tex3 [[texture(3)]],
    sampler samp0 [[sampler(0)]],
    sampler samp1 [[sampler(1)]],
    sampler samp2 [[sampler(2)]],
    sampler samp3 [[sampler(3)]])
{
    float4 t0 = tex0.sample(samp0, in.uv0);
    float4 t1 = tex1.sample(samp1, in.uv1);
    float4 t2 = tex2.sample(samp2, in.uv2);
    float4 t3 = tex3.sample(samp3, in.uv3);

    float4 color;
    uint psMode = u_ps.shader_params.x;
    uint psTexCount = u_ps.shader_params.y;
    if (psMode == 1u)
    {
        color = ((t1 - t0) * in.color.a + t0) * in.color;
        if (psTexCount > 2u) color *= t2;
        if (psTexCount > 3u) color *= t3;
    }
    else if (psMode == 2u)
    {
        color = t0 * t1 * in.color;
        if (psTexCount > 2u) color *= t2;
        if (psTexCount > 3u) color *= t3;
    }
    else if (psMode == 3u)
    {
        color = t1 * in.color;
        if (psTexCount > 2u) color *= t2;
        if (psTexCount > 3u) color *= t3;
    }
    else if (psMode == 4u)
    {
        color = t0 * t1;
        color *= t2;
        color *= in.color;
    }
    else
    {
        color = apply_stage(in.color, in.color, t0, u_ps.texture_factor,
            u_ps.stages[0].x, u_ps.stages[0].y, u_ps.stages[0].z,
            u_ps.stages[0].w, u_ps.stages[1].x, u_ps.stages[1].y);
        if (u_ps.stages[1].z != 1u)
        {
            color = apply_stage(color, in.color, t1, u_ps.texture_factor,
                u_ps.stages[1].z, u_ps.stages[1].w, u_ps.stages[2].x,
                u_ps.stages[2].y, u_ps.stages[2].z, u_ps.stages[2].w);
            if (u_ps.stages[3].x != 1u)
            {
                color = apply_stage(color, in.color, t2, u_ps.texture_factor,
                    u_ps.stages[3].x, u_ps.stages[3].y, u_ps.stages[3].z,
                    u_ps.stages[3].w, u_ps.stages[4].x, u_ps.stages[4].y);
                if (u_ps.stages[4].z != 1u)
                {
                    color = apply_stage(color, in.color, t3, u_ps.texture_factor,
                        u_ps.stages[4].z, u_ps.stages[4].w, u_ps.stages[5].x,
                        u_ps.stages[5].y, u_ps.stages[5].z, u_ps.stages[5].w);
                }
            }
        }
    }

    if (u_ps.alpha_params.z != 0u)
    {
        float alpha_ref = as_type<float>(u_ps.alpha_params.x);
        if (!alpha_compare(color.a, alpha_ref, u_ps.alpha_params.y))
        {
            discard_fragment();
        }
    }

    return float4(mix(u_ps.fog_color.rgb, color.rgb, in.fog), color.a);
}
)MSL";

} // namespace

MetalVertexUniformBlock packMetalVertexUniformBlock(const RHI::GfxVertexUniforms &src, uint32_t fvfFlags)
{
	MetalVertexUniformBlock dst;
	copyTransposed4x4(src.world, dst.world);
	copyTransposed4x4(src.view, dst.view);
	copyTransposed4x4(src.projection, dst.projection);
	copyTransposed4x4(src.worldView, dst.worldView);
	copyTransposed4x4(src.worldViewProj, dst.worldViewProj);
	copyTransposed4x4(src.normalMatrix, dst.normalMatrix);
	for (size_t stage = 0; stage < 4; ++stage)
	{
		copyTransposed4x4(src.textureMatrices[stage], dst.textureMatrices[stage]);
	}

	std::memcpy(dst.texCoordIndex, src.texCoordIndex, sizeof(dst.texCoordIndex));
	std::memcpy(dst.texTransformFlags, src.texTransformFlags, sizeof(dst.texTransformFlags));
	std::memcpy(dst.viewport, src.viewport, sizeof(dst.viewport));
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

	dst.fogFlags[0] = src.fogEnable;
	dst.fogFlags[1] = src.fogVertexMode;
	dst.fogFlags[2] = src.rangeFogEnable;
	dst.fogFlags[3] = fvfFlags;

	dst.fogParams[0] = src.fogStart;
	dst.fogParams[1] = src.fogEnd;
	dst.fogParams[2] = src.fogDensity;
	dst.fogParams[3] = 1.0f;

	for (size_t i = 0; i < 8; ++i)
	{
		const RHI::GfxLightData &lightSrc = src.lights[i];
		MetalLightBlock &lightDst = dst.lights[i];
		lightDst.meta[0] = lightSrc.type;
		lightDst.meta[1] = lightSrc.enabled;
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

	return dst;
}

const char *getMetalShaderSource()
{
	return kMetalShaderSource;
}

} // namespace Metal
} // namespace Graphics
} // namespace GeneralsX
