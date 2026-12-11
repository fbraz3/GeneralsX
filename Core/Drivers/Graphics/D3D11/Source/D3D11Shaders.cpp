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
//  D3D11Shaders.cpp
//  HLSL shaders and 16-byte aligned cbuffer uniform packing for D3D11Backend
//  GeneralsX @feature Antigravity 10/12/2026 Phase 3D Direct3D 11 backend
//
////////////////////////////////////////////////////////////////////////////////

#include "D3D11Shaders.h"

#include <cstring>

namespace GeneralsX
{
namespace Graphics
{
namespace D3D11
{
namespace
{

const char *kCanonicalVertexShaderHlsl = R"HLSL(
struct VSInput
{
    float4 position : POSITION;
    float4 color    : COLOR0;
    float2 uv0      : TEXCOORD0;
    float2 uv1      : TEXCOORD1;
    float2 uv2      : TEXCOORD2;
    float2 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float2 uv0      : TEXCOORD0;
    float2 uv1      : TEXCOORD1;
    float2 uv2      : TEXCOORD2;
    float2 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.position = input.position;
    output.color    = input.color;
    output.uv0      = input.uv0;
    output.uv1      = input.uv1;
    output.uv2      = input.uv2;
    output.uv3      = input.uv3;
    output.fog      = input.fog;
    return output;
}
)HLSL";

const char *kFfpVertexShaderHlsl = R"HLSL(
struct VSInput
{
    float4 position : POSITION;
    float3 normal   : NORMAL;
    float4 diffuse  : COLOR0;
    float4 specular : COLOR1;
    float4 uv0      : TEXCOORD0;
    float4 uv1      : TEXCOORD1;
    float4 uv2      : TEXCOORD2;
    float4 uv3      : TEXCOORD3;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float2 uv0      : TEXCOORD0;
    float2 uv1      : TEXCOORD1;
    float2 uv2      : TEXCOORD2;
    float2 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
};

struct D3D11Light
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

cbuffer VertexUniforms : register(b0)
{
    column_major float4x4 u_world;
    column_major float4x4 u_view;
    column_major float4x4 u_projection;
    column_major float4x4 u_worldView;
    column_major float4x4 u_worldViewProj;
    column_major float4x4 u_normalMatrix;
    column_major float4x4 u_textureMatrices[4];
    uint4                 u_texCoordIndex;
    uint4                 u_texTransformFlags;
    float4                u_viewport;         // x, y, width, height
    float4                u_materialDiffuse;
    float4                u_materialAmbient;
    float4                u_materialSpecular;
    float4                u_materialEmissive;
    float4                u_globalAmbient;
    uint4                 u_lightFlags;       // x=lightingEnable, y=colorVertex, z=normalizeNormals, w=specularEnable
    uint4                 u_materialSources;  // x=diffuseSource, y=ambientSource, z=emissiveSource, w=specularSource
    uint4                 u_fogFlags;         // x=fogEnable, y=fogVertexMode, z=rangeFogEnable, w=fvfFlags
    float4                u_fogParams;        // x=fogStart, y=fogEnd, z=fogDensity, w=unused
    D3D11Light            u_lights[8];
};

float4 pickMaterialSource(uint sourceMode, float4 materialColor, float4 diffuseColor, float4 specularColor, uint fvfFlags)
{
    if (u_lightFlags.y != 0u)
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

float4 fetchTexCoord(VSInput input, uint index)
{
    if (index == 0u) return input.uv0;
    if (index == 1u) return input.uv1;
    if (index == 2u) return input.uv2;
    if (index == 3u) return input.uv3;
    return float4(0.0, 0.0, 0.0, 1.0);
}

float2 computeStageUV(VSInput input, uint stage, bool preTransformed, float4 cameraPos, uint coordIndex, uint transformFlags)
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
        coords = fetchTexCoord(input, coordIndex & 0xffffu);
        coords.zw = float2(0.0, 1.0);
    }
    if (transformFlags != 0u)
    {
        coords = mul(u_textureMatrices[stage], coords);
    }
    return coords.xy;
}

VSOutput main(VSInput input)
{
    uint fvfFlags       = u_fogFlags.w;
    bool preTransformed = (fvfFlags & 1u) != 0u;
    bool hasNormal      = (fvfFlags & 2u) != 0u;
    bool hasDiffuse     = (fvfFlags & 4u) != 0u;
    bool hasSpecular    = (fvfFlags & 8u) != 0u;

    float4 clipPos;
    float4 cameraPos = float4(0.0, 0.0, 0.0, 0.0);
    if (preTransformed)
    {
        float vpW  = max(u_viewport.z, 1.0);
        float vpH  = max(u_viewport.w, 1.0);
        float xNdc = ((input.position.x - u_viewport.x) / vpW) * 2.0 - 1.0;
        float yNdc = 1.0 - ((input.position.y - u_viewport.y) / vpH) * 2.0;
        clipPos    = float4(xNdc, yNdc, input.position.z, 1.0);
    }
    else
    {
        float4 worldPos = float4(input.position.xyz, 1.0);
        cameraPos       = mul(u_worldView, worldPos);
        clipPos         = mul(u_projection, cameraPos);
    }

    if (u_viewport.z > 0.0 && u_viewport.w > 0.0)
    {
        clipPos.x += clipPos.w / u_viewport.z;
        clipPos.y -= clipPos.w / u_viewport.w;
    }

    // DXGI_FORMAT_B8G8R8A8_UNORM already swizzles BGRA bytes into RGBA on vertex fetch.
    float4 diffuseColor  = hasDiffuse  ? input.diffuse  : float4(1.0, 1.0, 1.0, 1.0);
    float4 specularColor = hasSpecular ? input.specular : float4(0.0, 0.0, 0.0, 0.0);

    float fogFactor = 1.0;
    if (!preTransformed && u_fogFlags.x != 0u)
    {
        float dist   = (u_fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_fogFlags.y;
        if (fogMode == 3u) // D3DFOG_LINEAR
        {
            float fogStart = u_fogParams.x;
            float fogEnd   = u_fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0 : 0.0)
                : ((fogEnd - dist) / (fogEnd - fogStart));
        }
        else if (fogMode == 1u) // D3DFOG_EXP
        {
            fogFactor = exp(-u_fogParams.z * dist);
        }
        else if (fogMode == 2u) // D3DFOG_EXP2
        {
            float dd = u_fogParams.z * dist;
            fogFactor = exp(-(dd * dd));
        }
        else if (fogMode == 0u && hasSpecular)
        {
            fogFactor = specularColor.a;
        }
        fogFactor = saturate(fogFactor);
    }
    else if (u_fogFlags.x != 0u && hasSpecular && u_fogFlags.y == 0u)
    {
        fogFactor = specularColor.a;
    }

    float4 outColor = diffuseColor;
    if (!preTransformed && hasNormal && u_lightFlags.x != 0u)
    {
        float3 camNormal = mul((float3x3)u_normalMatrix, input.normal);
        if (u_lightFlags.z != 0u)
        {
            float nLen = length(camNormal);
            if (nLen > 0.0)
            {
                camNormal /= nLen;
            }
        }

        float4 lightAmbient = float4(0.0, 0.0, 0.0, 0.0);
        float4 lightDiffuse = float4(0.0, 0.0, 0.0, 0.0);
        for (int i = 0; i < 8; ++i)
        {
            if (u_lights[i].meta.y == 0u)
            {
                continue;
            }
            uint lType      = u_lights[i].meta.x;
            float3 lightPos = mul(u_view, float4(u_lights[i].position.xyz, 1.0)).xyz;
            float3 lightDir = mul(u_view, float4(u_lights[i].direction.xyz, 0.0)).xyz;
            float dirLen    = length(lightDir);
            if (dirLen > 0.0)
            {
                lightDir /= dirLen;
            }

            float3 hitDir = lightPos - cameraPos.xyz;
            float dist    = length(hitDir);
            if (lType == 3u) // D3DLIGHT_DIRECTIONAL
            {
                hitDir = -lightDir;
            }
            else if (dist > 0.0)
            {
                hitDir /= dist;
            }

            float attenuation = 1.0;
            if (lType != 3u)
            {
                float denom = u_lights[i].attenuation.x
                    + dist * u_lights[i].attenuation.y
                    + dist * dist * u_lights[i].attenuation.z;
                attenuation = (denom > 0.0) ? (1.0 / denom) : 1.0e30;
                if (dist > u_lights[i].attenuation.w)
                {
                    attenuation = 0.0;
                }
            }
            if (lType == 2u) // D3DLIGHT_SPOT
            {
                float rho   = -dot(hitDir, lightDir);
                float theta = u_lights[i].spotAngles.x;
                float phi   = u_lights[i].spotAngles.y;
                float spot  = 0.0;
                if (rho > theta)
                {
                    spot = 1.0;
                }
                else if (rho > phi && theta != phi)
                {
                    spot = pow((rho - phi) / (theta - phi), u_lights[i].spotAngles.z);
                }
                attenuation *= saturate(spot);
            }

            float nDotL = saturate(dot(camNormal, hitDir)) * attenuation;
            lightAmbient += u_lights[i].ambient * attenuation;
            lightDiffuse += u_lights[i].diffuse * nDotL;
        }

        float4 matDiff = pickMaterialSource(u_materialSources.x, u_materialDiffuse,  diffuseColor, specularColor, fvfFlags);
        float4 matAmb  = pickMaterialSource(u_materialSources.y, u_materialAmbient,  diffuseColor, specularColor, fvfFlags);
        float4 matEmis = pickMaterialSource(u_materialSources.z, u_materialEmissive, diffuseColor, specularColor, fvfFlags);

        outColor = saturate(matEmis + matAmb * (u_globalAmbient + lightAmbient) + matDiff * lightDiffuse);
        outColor.a = matDiff.a;
    }

    VSOutput output;
    output.position = clipPos;
    output.color    = outColor;
    output.uv0      = computeStageUV(input, 0u, preTransformed, cameraPos, u_texCoordIndex.x, u_texTransformFlags.x);
    output.uv1      = computeStageUV(input, 1u, preTransformed, cameraPos, u_texCoordIndex.y, u_texTransformFlags.y);
    output.uv2      = computeStageUV(input, 2u, preTransformed, cameraPos, u_texCoordIndex.z, u_texTransformFlags.z);
    output.uv3      = computeStageUV(input, 3u, preTransformed, cameraPos, u_texCoordIndex.w, u_texTransformFlags.w);
    output.fog      = fogFactor;
    return output;
}
)HLSL";

const char *kCombinerPixelShaderHlsl = R"HLSL(
struct PSInput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float2 uv0      : TEXCOORD0;
    float2 uv1      : TEXCOORD1;
    float2 uv2      : TEXCOORD2;
    float2 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
};

Texture2D u_tex0 : register(t0);
Texture2D u_tex1 : register(t1);
Texture2D u_tex2 : register(t2);
Texture2D u_tex3 : register(t3);

SamplerState u_samp0 : register(s0);
SamplerState u_samp1 : register(s1);
SamplerState u_samp2 : register(s2);
SamplerState u_samp3 : register(s3);

cbuffer CombinerUniforms : register(b0)
{
    uint4  u_stages[6];
    float4 u_texture_factor;
    float4 u_fog_color;
    uint4  u_alpha_params;  // x=asfloat(alpha_ref), y=alpha_func, z=alpha_test_enable, w=padding
    uint4  u_shader_params; // x=pixel_shader_mode, y=pixel_shader_texture_count, z=specular_enable, w=padding
};

float4 texture_argument(uint selector, float4 texture_color, float4 diffuse, float4 current)
{
    float4 value;
    uint base = selector & 15u;
    if (base == 1u)      value = current;
    else if (base == 2u) value = texture_color;
    else if (base == 3u) value = u_texture_factor;
    else                 value = diffuse;

    if ((selector & 32u) != 0u) value = float4(value.a, value.a, value.a, value.a);
    if ((selector & 16u) != 0u) value = float4(1.0, 1.0, 1.0, 1.0) - value;
    return value;
}

float3 combine_color(uint op, float4 first, float4 second, float4 texture_color, float4 diffuse, float4 current)
{
    if (op == 2u)  return first.rgb;
    if (op == 3u)  return second.rgb;
    if (op == 5u)  return 2.0 * first.rgb * second.rgb;
    if (op == 6u)  return 4.0 * first.rgb * second.rgb;
    if (op == 7u)  return first.rgb + second.rgb;
    if (op == 8u)  return first.rgb + second.rgb - float3(0.5, 0.5, 0.5);
    if (op == 9u)  return 2.0 * (first.rgb + second.rgb - float3(0.5, 0.5, 0.5));
    if (op == 10u) return first.rgb - second.rgb;
    if (op == 11u) return first.rgb + second.rgb - first.rgb * second.rgb;
    if (op == 12u) return lerp(second.rgb, first.rgb, diffuse.a);
    if (op == 13u) return lerp(second.rgb, first.rgb, texture_color.a);
    if (op == 14u) return lerp(second.rgb, first.rgb, u_texture_factor.a);
    if (op == 15u) return first.rgb + second.rgb * (1.0 - first.a);
    if (op == 16u) return lerp(second.rgb, first.rgb, current.a);
    if (op == 18u) return first.rgb + second.rgb * first.a;
    if (op == 19u) return first.rgb * second.a + second.rgb;
    if (op == 20u) return (1.0 - first.a) * second.rgb + first.rgb;
    if (op == 21u) return (1.0 - second.a) * first.rgb + second.rgb;
    if (op == 24u) { float d = 4.0 * dot(first.rgb - float3(0.5, 0.5, 0.5), second.rgb - float3(0.5, 0.5, 0.5)); return float3(d, d, d); }
    if (op == 25u) return first.rgb * second.rgb + current.rgb;
    if (op == 26u) return lerp(second.rgb, first.rgb, current.rgb);
    return first.rgb * second.rgb;
}

float combine_alpha(uint op, float4 first, float4 second, float4 texture_color, float4 diffuse, float4 current)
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
    if (op == 12u) return lerp(second.a, first.a, diffuse.a);
    if (op == 13u) return lerp(second.a, first.a, texture_color.a);
    if (op == 14u) return lerp(second.a, first.a, u_texture_factor.a);
    if (op == 16u) return lerp(second.a, first.a, current.a);
    return first.a * second.a;
}

float4 apply_stage(float4 current, float4 diffuse, float4 texture_color, uint color_op, uint color_arg1, uint color_arg2, uint alpha_op, uint alpha_arg1, uint alpha_arg2)
{
    if (color_op == 1u)
    {
        return current;
    }
    float4 first        = texture_argument(color_arg1, texture_color, diffuse, current);
    float4 second       = texture_argument(color_arg2, texture_color, diffuse, current);
    float4 alpha_first  = texture_argument(alpha_arg1, texture_color, diffuse, current);
    float4 alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, current);
    return float4(
        saturate(combine_color(color_op, first, second, texture_color, diffuse, current)),
        saturate(combine_alpha(alpha_op, alpha_first, alpha_second, texture_color, diffuse, current))
    );
}

bool alpha_compare(float value, float alpha_ref, uint alpha_func)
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

float4 main(PSInput input) : SV_TARGET
{
    float4 tex0 = u_tex0.Sample(u_samp0, input.uv0);
    float4 tex1 = u_tex1.Sample(u_samp1, input.uv1);
    float4 tex2 = u_tex2.Sample(u_samp2, input.uv2);
    float4 tex3 = u_tex3.Sample(u_samp3, input.uv3);

    float4 color;
    uint psMode     = u_shader_params.x;
    uint psTexCount = u_shader_params.y;
    if (psMode == 1u)
    {
        color = ((tex1 - tex0) * input.color.a + tex0) * input.color;
        if (psTexCount > 2u) color *= tex2;
        if (psTexCount > 3u) color *= tex3;
    }
    else if (psMode == 2u)
    {
        color = tex0 * tex1 * input.color;
        if (psTexCount > 2u) color *= tex2;
        if (psTexCount > 3u) color *= tex3;
    }
    else if (psMode == 3u)
    {
        color = tex1 * input.color;
        if (psTexCount > 2u) color *= tex2;
        if (psTexCount > 3u) color *= tex3;
    }
    else if (psMode == 4u)
    {
        color = tex0 * tex1;
        color *= tex2;
        color *= input.color;
    }
    else
    {
        color = apply_stage(input.color, input.color, tex0,
            u_stages[0].x, u_stages[0].y, u_stages[0].z,
            u_stages[0].w, u_stages[1].x, u_stages[1].y);
        if (u_stages[1].z != 1u)
        {
            color = apply_stage(color, input.color, tex1,
                u_stages[1].z, u_stages[1].w, u_stages[2].x,
                u_stages[2].y, u_stages[2].z, u_stages[2].w);
            if (u_stages[3].x != 1u)
            {
                color = apply_stage(color, input.color, tex2,
                    u_stages[3].x, u_stages[3].y, u_stages[3].z,
                    u_stages[3].w, u_stages[4].x, u_stages[4].y);
                if (u_stages[4].z != 1u)
                {
                    color = apply_stage(color, input.color, tex3,
                        u_stages[4].z, u_stages[4].w, u_stages[5].x,
                        u_stages[5].y, u_stages[5].z, u_stages[5].w);
                }
            }
        }
    }

    if (u_alpha_params.z != 0u)
    {
        float alpha_ref = asfloat(u_alpha_params.x);
        if (!alpha_compare(color.a, alpha_ref, u_alpha_params.y))
        {
            discard;
        }
    }

    return float4(lerp(u_fog_color.rgb, color.rgb, input.fog), color.a);
}
)HLSL";

} // namespace

D3D11VertexUniformBlock packD3D11VertexUniformBlock(const RHI::GfxVertexUniforms &src, uint32_t fvfFlags)
{
	D3D11VertexUniformBlock dst;
	std::memcpy(dst.world, src.world, sizeof(dst.world));
	std::memcpy(dst.view, src.view, sizeof(dst.view));
	std::memcpy(dst.projection, src.projection, sizeof(dst.projection));
	std::memcpy(dst.worldView, src.worldView, sizeof(dst.worldView));
	std::memcpy(dst.worldViewProj, src.worldViewProj, sizeof(dst.worldViewProj));
	std::memcpy(dst.normalMatrix, src.normalMatrix, sizeof(dst.normalMatrix));
	std::memcpy(dst.textureMatrices, src.textureMatrices, sizeof(dst.textureMatrices));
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
		D3D11LightBlock &lightDst = dst.lights[i];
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

const char *getCanonicalVertexShaderHlsl()
{
	return kCanonicalVertexShaderHlsl;
}

const char *getFfpVertexShaderHlsl()
{
	return kFfpVertexShaderHlsl;
}

const char *getCombinerPixelShaderHlsl()
{
	return kCombinerPixelShaderHlsl;
}

} // namespace D3D11
} // namespace Graphics
} // namespace GeneralsX
