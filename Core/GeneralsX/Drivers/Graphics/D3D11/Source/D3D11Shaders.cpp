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
//  HLSL shaders, 16-byte aligned cbuffer packing, and ps_1_x translator for D3D11Backend
//  GeneralsX @feature Antigravity 10/12/2026 Phase 3D Direct3D 11 backend
//
////////////////////////////////////////////////////////////////////////////////

#include "D3D11Shaders.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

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
    float4 specular : COLOR1;
    float4 uv0      : TEXCOORD0;
    float4 uv1      : TEXCOORD1;
    float4 uv2      : TEXCOORD2;
    float4 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.position = input.position;
    output.color    = input.color;
    output.specular = float4(0.0, 0.0, 0.0, 0.0);
    output.uv0      = float4(input.uv0, 0.0, 1.0);
    output.uv1      = float4(input.uv1, 0.0, 1.0);
    output.uv2      = float4(input.uv2, 0.0, 1.0);
    output.uv3      = float4(input.uv3, 0.0, 1.0);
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
    float4 specular : COLOR1;
    float4 uv0      : TEXCOORD0;
    float4 uv1      : TEXCOORD1;
    float4 uv2      : TEXCOORD2;
    float4 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
    float4 clip0    : SV_ClipDistance0;
    float2 clip1    : SV_ClipDistance1;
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
    float4                u_fogParams;        // x=fogStart, y=fogEnd, z=fogDensity, w=materialPower
    uint4                 u_miscFlags;        // x=localViewer, y=clipPlaneMask, z=0, w=0
    float4                u_clipPlanes[6];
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
    return float4(0.0, 0.0, 1.0, 0.0);
}

float4 computeStageUV(VSInput input, uint stage, uint fvfFlags, bool preTransformed, float4 cameraPos, float3 camNormal, uint coordIndex, uint transformFlags)
{
    uint genMode = coordIndex & 0xffff0000u;
    float4 coords;
    if (!preTransformed && genMode == 0x00010000u) // D3DTSS_TCI_CAMERASPACENORMAL
    {
        coords = float4(camNormal, 1.0);
    }
    else if (!preTransformed && genMode == 0x00020000u) // D3DTSS_TCI_CAMERASPACEPOSITION
    {
        coords = cameraPos;
    }
    else if (!preTransformed && genMode == 0x00030000u) // D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR
    {
        float camLen = length(cameraPos.xyz);
        float3 viewDir = (camLen > 0.0) ? (cameraPos.xyz / camLen) : float3(0.0, 0.0, 1.0);
        float3 refl = reflect(viewDir, camNormal);
        coords = float4(refl, 1.0);
    }
    else
    {
        uint texIdx = coordIndex & 0xffffu;
        coords = fetchTexCoord(input, texIdx);
        // D3D8 expands 2D (and omitted) UVs to (u, v, 1, 0) so row-2 texture translation offsets work.
        if (texIdx < 4u && (fvfFlags & (1u << (4u + texIdx))) != 0u)
        {
            coords.zw = float2(1.0, 0.0);
        }
    }
    // GeneralsX @bugfix Mr. Meeseeks 22/12/2026 D3D8 pre-transformed (XYZRHW) vertices skip D3DTS_TEXTURE* matrix transforms
    if (!preTransformed && (transformFlags & 0xffu) != 0u)
    {
        coords = mul(u_textureMatrices[stage], coords);
    }
    return coords;
}

VSOutput main(VSInput input)
{
    uint fvfFlags       = u_fogFlags.w;
    bool preTransformed = (fvfFlags & 1u) != 0u;
    bool hasNormal      = (fvfFlags & 2u) != 0u;
    bool hasDiffuse     = (fvfFlags & 4u) != 0u;
    bool hasSpecular    = (fvfFlags & 8u) != 0u;

    float4 clipPos;
    float4 worldPos  = float4(input.position.xyz, 1.0);
    float4 cameraPos = float4(0.0, 0.0, 0.0, 0.0);
    if (preTransformed)
    {
        float vpW  = max(u_viewport.z, 1.0);
        float vpH  = max(u_viewport.w, 1.0);
        float rhw  = (abs(input.position.w) > 1.0e-6) ? input.position.w : 1.0;
        float invW = 1.0 / rhw;
        float xNdc = ((input.position.x - u_viewport.x) / vpW) * 2.0 - 1.0;
        float yNdc = 1.0 - ((input.position.y - u_viewport.y) / vpH) * 2.0;
        clipPos    = float4(xNdc * invW, yNdc * invW, input.position.z * invW, invW);
    }
    else
    {
        worldPos  = mul(u_world, float4(input.position.xyz, 1.0));
        cameraPos = mul(u_worldView, float4(input.position.xyz, 1.0));
        clipPos   = mul(u_projection, cameraPos);
    }

    if (u_viewport.z > 0.0 && u_viewport.w > 0.0)
    {
        clipPos.x += clipPos.w / u_viewport.z;
        clipPos.y -= clipPos.w / u_viewport.w;
    }

    float3 camNormal = float3(0.0, 0.0, 0.0);
    if (!preTransformed && hasNormal)
    {
        camNormal = mul((float3x3)u_normalMatrix, input.normal);
        if (u_lightFlags.z != 0u)
        {
            float nLen = length(camNormal);
            if (nLen > 0.0)
            {
                camNormal /= nLen;
            }
        }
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

    float4 outColor    = diffuseColor;
    float4 outSpecular = specularColor;
    if (!preTransformed && u_lightFlags.x != 0u)
    {
        float4 lightAmbient  = float4(0.0, 0.0, 0.0, 0.0);
        float4 lightDiffuse  = float4(0.0, 0.0, 0.0, 0.0);
        float4 lightSpecular = float4(0.0, 0.0, 0.0, 0.0);
        float eyeLen = length(cameraPos.xyz);
        float3 eyeVec = (u_miscFlags.x != 0u && eyeLen > 1.0e-6)
            ? (-cameraPos.xyz / eyeLen)
            : float3(0.0, 0.0, -1.0);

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
                else if (rho > phi && theta > phi)
                {
                    float t = saturate((rho - phi) / (theta - phi));
                    spot = (u_lights[i].spotAngles.z > 0.0) ? pow(t, u_lights[i].spotAngles.z) : 1.0;
                }
                attenuation *= saturate(spot);
            }

            lightAmbient += u_lights[i].ambient * attenuation;
            if (hasNormal)
            {
                float nDotL = max(dot(camNormal, hitDir), 0.0);
                lightDiffuse += u_lights[i].diffuse * (nDotL * attenuation);
                if (u_lightFlags.w != 0u && nDotL > 0.0 && u_fogParams.w > 0.0)
                {
                    float3 halfRaw = hitDir + eyeVec;
                    float halfLen = length(halfRaw);
                    if (halfLen > 1.0e-6)
                    {
                        float3 halfVec = halfRaw / halfLen;
                        float nDotH = max(dot(camNormal, halfVec), 0.0);
                        float specFactor = (nDotH > 0.0) ? pow(nDotH, u_fogParams.w) : 0.0;
                        lightSpecular += u_lights[i].specular * (specFactor * attenuation);
                    }
                }
            }
        }

        float4 matDiff = pickMaterialSource(u_materialSources.x, u_materialDiffuse,  diffuseColor, specularColor, fvfFlags);
        float4 matAmb  = pickMaterialSource(u_materialSources.y, u_materialAmbient,  diffuseColor, specularColor, fvfFlags);
        float4 matEmis = pickMaterialSource(u_materialSources.z, u_materialEmissive, diffuseColor, specularColor, fvfFlags);
        float4 matSpec = pickMaterialSource(u_materialSources.w, u_materialSpecular, diffuseColor, specularColor, fvfFlags);

        outColor = saturate(matEmis + matAmb * (u_globalAmbient + lightAmbient) + matDiff * lightDiffuse);
        outColor.a = matDiff.a;
        if (u_lightFlags.w != 0u)
        {
            outSpecular = saturate(matSpec * lightSpecular);
        }
    }

    float clipDistances[6] = { 1.0, 1.0, 1.0, 1.0, 1.0, 1.0 };
    if (!preTransformed && u_miscFlags.y != 0u)
    {
        for (int p = 0; p < 6; ++p)
        {
            if ((u_miscFlags.y & (1u << p)) != 0u)
            {
                clipDistances[p] = dot(worldPos, u_clipPlanes[p]);
            }
        }
    }

    VSOutput output;
    output.position = clipPos;
    output.color    = outColor;
    output.specular = outSpecular;
    output.uv0      = computeStageUV(input, 0u, fvfFlags, preTransformed, cameraPos, camNormal, u_texCoordIndex.x, u_texTransformFlags.x);
    output.uv1      = computeStageUV(input, 1u, fvfFlags, preTransformed, cameraPos, camNormal, u_texCoordIndex.y, u_texTransformFlags.y);
    output.uv2      = computeStageUV(input, 2u, fvfFlags, preTransformed, cameraPos, camNormal, u_texCoordIndex.z, u_texTransformFlags.z);
    output.uv3      = computeStageUV(input, 3u, fvfFlags, preTransformed, cameraPos, camNormal, u_texCoordIndex.w, u_texTransformFlags.w);
    output.fog      = fogFactor;
    output.clip0    = float4(clipDistances[0], clipDistances[1], clipDistances[2], clipDistances[3]);
    output.clip1    = float2(clipDistances[4], clipDistances[5]);
    return output;
}
)HLSL";

const char *kFfpInstancedVertexShaderHlsl = R"HLSL(
// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.1 hardware rigid mesh instancing vertex shader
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
    float4 instRow0 : TEXCOORD5;
    float4 instRow1 : TEXCOORD6;
    float4 instRow2 : TEXCOORD7;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float4 specular : COLOR1;
    float4 uv0      : TEXCOORD0;
    float4 uv1      : TEXCOORD1;
    float4 uv2      : TEXCOORD2;
    float4 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
    float4 clip0    : SV_ClipDistance0;
    float2 clip1    : SV_ClipDistance1;
};

struct D3D11Light
{
    uint4  meta;
    float4 position;
    float4 direction;
    float4 diffuse;
    float4 ambient;
    float4 specular;
    float4 attenuation;
    float4 spotAngles;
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
    float4                u_viewport;
    float4                u_materialDiffuse;
    float4                u_materialAmbient;
    float4                u_materialSpecular;
    float4                u_materialEmissive;
    float4                u_globalAmbient;
    uint4                 u_lightFlags;
    uint4                 u_materialSources;
    uint4                 u_fogFlags;
    float4                u_fogParams;
    uint4                 u_miscFlags;
    float4                u_clipPlanes[6];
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
    return float4(0.0, 0.0, 1.0, 0.0);
}

float4 computeStageUV(VSInput input, uint stage, uint fvfFlags, bool preTransformed, float4 cameraPos, float3 camNormal, uint coordIndex, uint transformFlags)
{
    uint genMode = coordIndex & 0xffff0000u;
    float4 coords;
    if (!preTransformed && genMode == 0x00010000u)
    {
        coords = float4(camNormal, 1.0);
    }
    else if (!preTransformed && genMode == 0x00020000u)
    {
        coords = cameraPos;
    }
    else if (!preTransformed && genMode == 0x00030000u)
    {
        float camLen = length(cameraPos.xyz);
        float3 viewDir = (camLen > 0.0) ? (cameraPos.xyz / camLen) : float3(0.0, 0.0, 1.0);
        float3 refl = reflect(viewDir, camNormal);
        coords = float4(refl, 1.0);
    }
    else
    {
        uint texIdx = coordIndex & 0xffffu;
        coords = fetchTexCoord(input, texIdx);
        if (texIdx < 4u && (fvfFlags & (1u << (4u + texIdx))) != 0u)
        {
            coords.zw = float2(1.0, 0.0);
        }
    }
    if (!preTransformed && (transformFlags & 0xffu) != 0u)
    {
        coords = mul(u_textureMatrices[stage], coords);
    }
    return coords;
}

VSOutput main(VSInput input)
{
    uint fvfFlags       = u_fogFlags.w;
    bool preTransformed = (fvfFlags & 1u) != 0u;
    bool hasNormal      = (fvfFlags & 2u) != 0u;
    bool hasDiffuse     = (fvfFlags & 4u) != 0u;
    bool hasSpecular    = (fvfFlags & 8u) != 0u;

    float4 localPos  = float4(input.position.xyz, 1.0);
    // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 input.instRow0..2 carry CPU-premultiplied worldView rows; reuse u_worldView[3] for bit-exact depth parity with ffp_vs.
    float4x4 instWorldView = float4x4(input.instRow0, input.instRow1, input.instRow2, u_worldView[3]);
    float4 cameraPos = mul(instWorldView, localPos);
    float4 clipPos   = mul(u_projection, cameraPos);

    if (u_viewport.z > 0.0 && u_viewport.w > 0.0)
    {
        clipPos.x += clipPos.w / u_viewport.z;
        clipPos.y -= clipPos.w / u_viewport.w;
    }

    float3 camNormal = float3(0.0, 0.0, 0.0);
    if (!preTransformed && hasNormal)
    {
        float3 r0 = input.instRow0.xyz;
        float3 r1 = input.instRow1.xyz;
        float3 r2 = input.instRow2.xyz;
        float3 cf0 = cross(r1, r2);
        float3 cf1 = cross(r2, r0);
        float3 cf2 = cross(r0, r1);
        // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Match D3D8Frontend singular normal-matrix threshold and identity fallback.
        float det = dot(r0, cf0);
        if (abs(det) > 1.0e-20)
        {
            float invDet = 1.0 / det;
            camNormal = float3(
                dot(cf0, input.normal),
                dot(cf1, input.normal),
                dot(cf2, input.normal)) * invDet;
        }
        else
        {
            camNormal = input.normal;
        }
        if (u_lightFlags.z != 0u)
        {
            float nLen = length(camNormal);
            if (nLen > 0.0)
            {
                camNormal /= nLen;
            }
        }
    }

    float4 diffuseColor  = hasDiffuse  ? input.diffuse  : float4(1.0, 1.0, 1.0, 1.0);
    float4 specularColor = hasSpecular ? input.specular : float4(0.0, 0.0, 0.0, 0.0);

    float fogFactor = 1.0;
    if (!preTransformed && u_fogFlags.x != 0u)
    {
        float dist   = (u_fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_fogFlags.y;
        if (fogMode == 3u)
        {
            float fogStart = u_fogParams.x;
            float fogEnd   = u_fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0 : 0.0)
                : ((fogEnd - dist) / (fogEnd - fogStart));
        }
        else if (fogMode == 1u)
        {
            fogFactor = exp(-u_fogParams.z * dist);
        }
        else if (fogMode == 2u)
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

    float4 outColor    = diffuseColor;
    float4 outSpecular = specularColor;
    if (!preTransformed && u_lightFlags.x != 0u)
    {
        float4 lightAmbient  = float4(0.0, 0.0, 0.0, 0.0);
        float4 lightDiffuse  = float4(0.0, 0.0, 0.0, 0.0);
        float4 lightSpecular = float4(0.0, 0.0, 0.0, 0.0);
        float eyeLen = length(cameraPos.xyz);
        float3 eyeVec = (u_miscFlags.x != 0u && eyeLen > 1.0e-6)
            ? (-cameraPos.xyz / eyeLen)
            : float3(0.0, 0.0, -1.0);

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
            if (lType == 3u)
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
            if (lType == 2u)
            {
                float rho   = -dot(hitDir, lightDir);
                float theta = u_lights[i].spotAngles.x;
                float phi   = u_lights[i].spotAngles.y;
                float spot  = 0.0;
                if (rho > theta)
                {
                    spot = 1.0;
                }
                else if (rho > phi && theta > phi)
                {
                    float t = saturate((rho - phi) / (theta - phi));
                    spot = (u_lights[i].spotAngles.z > 0.0) ? pow(t, u_lights[i].spotAngles.z) : 1.0;
                }
                attenuation *= saturate(spot);
            }

            lightAmbient += u_lights[i].ambient * attenuation;
            if (hasNormal)
            {
                float nDotL = max(dot(camNormal, hitDir), 0.0);
                lightDiffuse += u_lights[i].diffuse * (nDotL * attenuation);
                if (u_lightFlags.w != 0u && nDotL > 0.0 && u_fogParams.w > 0.0)
                {
                    float3 halfRaw = hitDir + eyeVec;
                    float halfLen = length(halfRaw);
                    if (halfLen > 1.0e-6)
                    {
                        float3 halfVec = halfRaw / halfLen;
                        float nDotH = max(dot(camNormal, halfVec), 0.0);
                        float specFactor = (nDotH > 0.0) ? pow(nDotH, u_fogParams.w) : 0.0;
                        lightSpecular += u_lights[i].specular * (specFactor * attenuation);
                    }
                }
            }
        }

        float4 matDiff = pickMaterialSource(u_materialSources.x, u_materialDiffuse,  diffuseColor, specularColor, fvfFlags);
        float4 matAmb  = pickMaterialSource(u_materialSources.y, u_materialAmbient,  diffuseColor, specularColor, fvfFlags);
        float4 matEmis = pickMaterialSource(u_materialSources.z, u_materialEmissive, diffuseColor, specularColor, fvfFlags);
        float4 matSpec = pickMaterialSource(u_materialSources.w, u_materialSpecular, diffuseColor, specularColor, fvfFlags);

        outColor = saturate(matEmis + matAmb * (u_globalAmbient + lightAmbient) + matDiff * lightDiffuse);
        outColor.a = matDiff.a;
        if (u_lightFlags.w != 0u)
        {
            outSpecular = saturate(matSpec * lightSpecular);
        }
    }

    float clipDistances[6] = { 1.0, 1.0, 1.0, 1.0, 1.0, 1.0 };

    VSOutput output;
    output.position = clipPos;
    output.color    = outColor;
    output.specular = outSpecular;
    output.uv0      = computeStageUV(input, 0u, fvfFlags, preTransformed, cameraPos, camNormal, u_texCoordIndex.x, u_texTransformFlags.x);
    output.uv1      = computeStageUV(input, 1u, fvfFlags, preTransformed, cameraPos, camNormal, u_texCoordIndex.y, u_texTransformFlags.y);
    output.uv2      = computeStageUV(input, 2u, fvfFlags, preTransformed, cameraPos, camNormal, u_texCoordIndex.z, u_texTransformFlags.z);
    output.uv3      = computeStageUV(input, 3u, fvfFlags, preTransformed, cameraPos, camNormal, u_texCoordIndex.w, u_texTransformFlags.w);
    output.fog      = fogFactor;
    output.clip0    = float4(clipDistances[0], clipDistances[1], clipDistances[2], clipDistances[3]);
    output.clip1    = float2(clipDistances[4], clipDistances[5]);
    return output;
}
)HLSL";

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle expansion vertex shader
const char *kFfpBillboardVertexShaderHlsl = R"HLSL(
struct VSInput
{
    float3 center : TEXCOORD0;
    // DXGI_FORMAT_B8G8R8A8_UNORM already swizzles BGRA bytes into RGBA on vertex fetch.
    float4 color  : COLOR0;
    float4 uvRect : TEXCOORD1;
    float4 axes   : TEXCOORD2;
    uint   vid    : SV_VertexID;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float4 specular : COLOR1;
    float4 uv0      : TEXCOORD0;
    float4 uv1      : TEXCOORD1;
    float4 uv2      : TEXCOORD2;
    float4 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
    float4 clip0    : SV_ClipDistance0;
    float2 clip1    : SV_ClipDistance1;
};

struct D3D11Light
{
    uint4  meta;
    float4 position;
    float4 direction;
    float4 diffuse;
    float4 ambient;
    float4 specular;
    float4 attenuation;
    float4 spotAngles;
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
    float4                u_viewport;
    float4                u_materialDiffuse;
    float4                u_materialAmbient;
    float4                u_materialSpecular;
    float4                u_materialEmissive;
    float4                u_globalAmbient;
    uint4                 u_lightFlags;
    uint4                 u_materialSources;
    uint4                 u_fogFlags;
    float4                u_fogParams;
    uint4                 u_miscFlags;
    float4                u_clipPlanes[6];
    D3D11Light            u_lights[8];
};

VSOutput main(VSInput input)
{
    float2 corner;
    float2 uv;
    if (input.vid == 0u || input.vid == 5u)
    {
        corner = float2(-1.0, 1.0);
        uv = float2(input.uvRect.x, input.uvRect.y);
    }
    else if (input.vid == 1u)
    {
        corner = float2(-1.0, -1.0);
        uv = float2(input.uvRect.x, input.uvRect.w);
    }
    else if (input.vid == 2u || input.vid == 3u)
    {
        corner = float2(1.0, -1.0);
        uv = float2(input.uvRect.z, input.uvRect.w);
    }
    else
    {
        corner = float2(1.0, 1.0);
        uv = float2(input.uvRect.z, input.uvRect.y);
    }

    float4 cameraPos = float4(
        input.center.x + corner.x * input.axes.x + corner.y * input.axes.z,
        input.center.y + corner.x * input.axes.y + corner.y * input.axes.w,
        input.center.z,
        1.0);
    float4 clipPos = mul(u_projection, cameraPos);

    if (u_viewport.z > 0.0 && u_viewport.w > 0.0)
    {
        clipPos.x += clipPos.w / u_viewport.z;
        clipPos.y -= clipPos.w / u_viewport.w;
    }

    float fogFactor = 1.0;
    if (u_fogFlags.x != 0u)
    {
        float dist = (u_fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_fogFlags.y;
        if (fogMode == 3u)
        {
            float fogStart = u_fogParams.x;
            float fogEnd   = u_fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0 : 0.0)
                : ((fogEnd - dist) / (fogEnd - fogStart));
        }
        else if (fogMode == 1u)
        {
            fogFactor = exp(-u_fogParams.z * dist);
        }
        else if (fogMode == 2u)
        {
            float dd = u_fogParams.z * dist;
            fogFactor = exp(-(dd * dd));
        }
        fogFactor = clamp(fogFactor, 0.0, 1.0);
    }

    float clipDistances[6] = { 1.0, 1.0, 1.0, 1.0, 1.0, 1.0 };
    if (u_miscFlags.y != 0u)
    {
        for (int p = 0; p < 6; ++p)
        {
            if ((u_miscFlags.y & (1u << p)) != 0u)
            {
                clipDistances[p] = dot(cameraPos, u_clipPlanes[p]);
            }
        }
    }

    VSOutput output;
    output.position = clipPos;
    output.color    = input.color;
    output.specular = float4(0.0, 0.0, 0.0, 0.0);
    output.uv0      = float4(uv.x, uv.y, 0.0, 1.0);
    output.uv1      = float4(0.0, 0.0, 0.0, 1.0);
    output.uv2      = float4(0.0, 0.0, 0.0, 1.0);
    output.uv3      = float4(0.0, 0.0, 0.0, 1.0);
    output.fog      = fogFactor;
    output.clip0    = float4(clipDistances[0], clipDistances[1], clipDistances[2], clipDistances[3]);
    output.clip1    = float2(clipDistances[4], clipDistances[5]);
    return output;
}
)HLSL";

const char *kPixelShaderSharedPreludeHlsl = R"HLSL(
struct PSInput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float4 specular : COLOR1;
    float4 uv0      : TEXCOORD0;
    float4 uv1      : TEXCOORD1;
    float4 uv2      : TEXCOORD2;
    float4 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
};

Texture2D u_tex0     : register(t0);
Texture2D u_tex1     : register(t1);
Texture2D u_tex2     : register(t2);
Texture2D u_tex3     : register(t3);
Texture1D u_gammaLut : register(t4);

SamplerState u_samp0     : register(s0);
SamplerState u_samp1     : register(s1);
SamplerState u_samp2     : register(s2);
SamplerState u_samp3     : register(s3);
SamplerState u_gammaSamp : register(s4);

cbuffer CombinerUniforms : register(b0)
{
    uint4  u_stages[6];
    float4 u_texture_factor;
    float4 u_fog_color;
    uint4  u_alpha_params;  // x=asfloat(alpha_ref), y=alpha_func, z=alpha_test_enable, w=padding
    uint4  u_shader_params; // x=pixel_shader_mode, y=pixel_shader_texture_count, z=specular_enable, w=padding
    uint4  u_color_arg0;
    uint4  u_alpha_arg0;
    uint4  u_ps_tex_flags;
    uint4  u_gamma_flags;   // x=gammaEnable
    float4 u_bump_mat[4];   // m00, m01, m10, m11
    float4 u_bump_lum[4];   // lscale, loffset, 0, 0
};

float2 resolve_stage_uv(float4 uv, uint texFlags)
{
    // D3DTTFF_PROJECTED == 0x100u, D3DTTFF_COUNT4 == 4u
    if ((texFlags & 0x100u) != 0u)
    {
        float q = ((texFlags & 0xffu) == 4u) ? uv.w : uv.z;
        return (abs(q) > 1.0e-20) ? (uv.xy / q) : uv.xy;
    }
    return uv.xy;
}

bool alpha_compare(float value, float alpha_ref, uint alpha_func)
{
    float qVal = floor(saturate(value) * 255.0 + 0.5);
    float qRef = floor(saturate(alpha_ref) * 255.0 + 0.5);
    if (alpha_func == 1u) return false;
    if (alpha_func == 2u) return qVal < qRef;
    if (alpha_func == 3u) return qVal == qRef;
    if (alpha_func == 4u) return qVal <= qRef;
    if (alpha_func == 5u) return qVal > qRef;
    if (alpha_func == 6u) return qVal != qRef;
    if (alpha_func == 7u) return qVal >= qRef;
    return true;
}

float4 finalize_pixel_output(float4 color, float fog)
{
#ifndef SAGE_DISABLE_ALPHA_TEST
    if (u_alpha_params.z != 0u)
    {
        float alpha_ref = asfloat(u_alpha_params.x);
        if (!alpha_compare(color.a, alpha_ref, u_alpha_params.y))
        {
            discard;
        }
    }
#endif
    float3 fogged = lerp(u_fog_color.rgb, color.rgb, fog);
    if (u_gamma_flags.x != 0u)
    {
        float r = u_gammaLut.SampleLevel(u_gammaSamp, saturate(fogged.r), 0.0).r;
        float g = u_gammaLut.SampleLevel(u_gammaSamp, saturate(fogged.g), 0.0).g;
        float b = u_gammaLut.SampleLevel(u_gammaSamp, saturate(fogged.b), 0.0).b;
        fogged = float3(r, g, b);
    }
    return float4(fogged, color.a);
}
)HLSL";

const char *kCombinerPixelBodyHlsl = R"HLSL(
float4 texture_argument(uint selector, float4 texture_color, float4 diffuse, float4 specular, float4 current)
{
    float4 value;
    uint base = selector & 15u;
    if (base == 1u)      value = current;
    else if (base == 2u) value = texture_color;
    else if (base == 3u) value = u_texture_factor;
    else if (base == 4u) value = specular;
    else                 value = diffuse;

    if ((selector & 32u) != 0u) value = float4(value.a, value.a, value.a, value.a);
    if ((selector & 16u) != 0u) value = float4(1.0, 1.0, 1.0, 1.0) - value;
    return value;
}

float3 combine_color(uint op, float4 first, float4 second, float4 arg0, float4 texture_color, float4 diffuse, float4 current)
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
    if (op == 25u) return arg0.rgb + first.rgb * second.rgb;
    if (op == 26u) return lerp(second.rgb, first.rgb, arg0.rgb);
    return first.rgb * second.rgb;
}

float combine_alpha(uint op, float4 first, float4 second, float4 arg0, float4 texture_color, float4 diffuse, float4 current)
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
    if (op == 15u) return first.a + second.a * (1.0 - first.a);
    if (op == 16u) return lerp(second.a, first.a, current.a);
    if (op == 18u) return first.a + second.a * first.a;
    if (op == 19u) return first.a * second.a + second.a;
    if (op == 20u) return (1.0 - first.a) * second.a + first.a;
    if (op == 21u) return (1.0 - second.a) * first.a + second.a;
    if (op == 24u) return 4.0 * dot(first.rgb - float3(0.5, 0.5, 0.5), second.rgb - float3(0.5, 0.5, 0.5));
    if (op == 25u) return arg0.a + first.a * second.a;
    if (op == 26u) return lerp(second.a, first.a, arg0.a);
    return first.a * second.a;
}

float4 apply_stage(float4 current, float4 diffuse, float4 specular, float4 texture_color, uint color_op, uint color_arg1, uint color_arg2, uint color_arg0, uint alpha_op, uint alpha_arg1, uint alpha_arg2, uint alpha_arg0)
{
    if (color_op == 1u)
    {
        return current;
    }
    float4 first        = texture_argument(color_arg1, texture_color, diffuse, specular, current);
    float4 second       = texture_argument(color_arg2, texture_color, diffuse, specular, current);
    float4 zeroColor    = texture_argument(color_arg0, texture_color, diffuse, specular, current);
    float4 alpha_first  = texture_argument(alpha_arg1, texture_color, diffuse, specular, current);
    float4 alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, specular, current);
    float4 alpha_zero   = texture_argument(alpha_arg0, texture_color, diffuse, specular, current);
    return float4(
        saturate(combine_color(color_op, first, second, zeroColor, texture_color, diffuse, current)),
        saturate(combine_alpha(alpha_op, alpha_first, alpha_second, alpha_zero, texture_color, diffuse, current))
    );
}

float4 main(PSInput input) : SV_TARGET
{
    uint psMode     = u_shader_params.x;
    uint psTexCount = u_shader_params.y;
    float2 uv0 = resolve_stage_uv(input.uv0, u_ps_tex_flags.x);
    float2 uv1 = resolve_stage_uv(input.uv1, u_ps_tex_flags.y);
    float2 uv2 = resolve_stage_uv(input.uv2, u_ps_tex_flags.z);
    float2 uv3 = resolve_stage_uv(input.uv3, u_ps_tex_flags.w);

    float4 color = input.color;
    if (psMode == 1u)
    {
        float4 tex0 = u_tex0.Sample(u_samp0, uv0);
        float4 tex1 = u_tex1.Sample(u_samp1, uv1);
        color = ((tex1 - tex0) * input.color.a + tex0) * input.color;
        if (psTexCount > 2u) color *= u_tex2.Sample(u_samp2, uv2);
        if (psTexCount > 3u) color *= u_tex3.Sample(u_samp3, uv3);
    }
    else if (psMode == 2u)
    {
        float4 tex0 = u_tex0.Sample(u_samp0, uv0);
        float4 tex1 = u_tex1.Sample(u_samp1, uv1);
        color = tex0 * tex1 * input.color;
        if (psTexCount > 2u) color *= u_tex2.Sample(u_samp2, uv2);
        if (psTexCount > 3u) color *= u_tex3.Sample(u_samp3, uv3);
    }
    else if (psMode == 3u)
    {
        float4 tex1 = u_tex1.Sample(u_samp1, uv1);
        color = tex1 * input.color;
        if (psTexCount > 2u) color *= u_tex2.Sample(u_samp2, uv2);
        if (psTexCount > 3u) color *= u_tex3.Sample(u_samp3, uv3);
    }
    else if (psMode == 4u)
    {
        float4 tex0 = u_tex0.Sample(u_samp0, uv0);
        float4 tex1 = u_tex1.Sample(u_samp1, uv1);
        float4 tex2 = u_tex2.Sample(u_samp2, uv2);
        color = tex0 * tex1 * tex2 * input.color;
    }
    else
    {
        float2 bumpDelta = float2(0.0, 0.0);
        float  bumpLumScale = 1.0;
        bool   hasBumpPerturb = false;
        if (u_stages[0].x != 1u)
        {
            float4 tex0 = u_tex0.Sample(u_samp0, uv0);
            if (u_stages[0].x == 22u || u_stages[0].x == 23u)
            {
                float2 duv = tex0.xy * 2.0 - 1.0;
                bumpDelta = float2(duv.x * u_bump_mat[0].x + duv.y * u_bump_mat[0].z,
                                   duv.x * u_bump_mat[0].y + duv.y * u_bump_mat[0].w);
                bumpLumScale = (u_stages[0].x == 23u) ? saturate(tex0.z * u_bump_lum[0].x + u_bump_lum[0].y) : 1.0;
                hasBumpPerturb = true;
            }
            else
            {
                color = apply_stage(input.color, input.color, input.specular, tex0,
                    u_stages[0].x, u_stages[0].y, u_stages[0].z, u_color_arg0.x,
                    u_stages[0].w, u_stages[1].x, u_stages[1].y, u_alpha_arg0.x);
            }
            if (u_stages[1].z != 1u)
            {
                float2 effUv1 = hasBumpPerturb ? (uv1 + bumpDelta) : uv1;
                float4 tex1 = u_tex1.Sample(u_samp1, effUv1);
                if (hasBumpPerturb)
                {
                    tex1.rgb *= bumpLumScale;
                    hasBumpPerturb = false;
                }
                if (u_stages[1].z == 22u || u_stages[1].z == 23u)
                {
                    float2 duv = tex1.xy * 2.0 - 1.0;
                    bumpDelta = float2(duv.x * u_bump_mat[1].x + duv.y * u_bump_mat[1].z,
                                       duv.x * u_bump_mat[1].y + duv.y * u_bump_mat[1].w);
                    bumpLumScale = (u_stages[1].z == 23u) ? saturate(tex1.z * u_bump_lum[1].x + u_bump_lum[1].y) : 1.0;
                    hasBumpPerturb = true;
                }
                else
                {
                    color = apply_stage(color, input.color, input.specular, tex1,
                        u_stages[1].z, u_stages[1].w, u_stages[2].x, u_color_arg0.y,
                        u_stages[2].y, u_stages[2].z, u_stages[2].w, u_alpha_arg0.y);
                }
                if (u_stages[3].x != 1u)
                {
                    float2 effUv2 = hasBumpPerturb ? (uv2 + bumpDelta) : uv2;
                    float4 tex2 = u_tex2.Sample(u_samp2, effUv2);
                    if (hasBumpPerturb)
                    {
                        tex2.rgb *= bumpLumScale;
                        hasBumpPerturb = false;
                    }
                    if (u_stages[3].x == 22u || u_stages[3].x == 23u)
                    {
                        float2 duv = tex2.xy * 2.0 - 1.0;
                        bumpDelta = float2(duv.x * u_bump_mat[2].x + duv.y * u_bump_mat[2].z,
                                           duv.x * u_bump_mat[2].y + duv.y * u_bump_mat[2].w);
                        bumpLumScale = (u_stages[3].x == 23u) ? saturate(tex2.z * u_bump_lum[2].x + u_bump_lum[2].y) : 1.0;
                        hasBumpPerturb = true;
                    }
                    else
                    {
                        color = apply_stage(color, input.color, input.specular, tex2,
                            u_stages[3].x, u_stages[3].y, u_stages[3].z, u_color_arg0.z,
                            u_stages[3].w, u_stages[4].x, u_stages[4].y, u_alpha_arg0.z);
                    }
                    if (u_stages[4].z != 1u)
                    {
                        float2 effUv3 = hasBumpPerturb ? (uv3 + bumpDelta) : uv3;
                        float4 tex3 = u_tex3.Sample(u_samp3, effUv3);
                        if (hasBumpPerturb)
                        {
                            tex3.rgb *= bumpLumScale;
                        }
                        color = apply_stage(color, input.color, input.specular, tex3,
                            u_stages[4].z, u_stages[4].w, u_stages[5].x, u_color_arg0.w,
                            u_stages[5].y, u_stages[5].z, u_stages[5].w, u_alpha_arg0.w);
                    }
                }
            }
        }
    }

    if (psMode == 0u && u_shader_params.z != 0u)
    {
        color.rgb = saturate(color.rgb + input.specular.rgb);
    }

    return finalize_pixel_output(color, input.fog);
}
)HLSL";

const std::string &getCombinerPixelShaderHlslStorage()
{
	static const std::string combined = std::string(kPixelShaderSharedPreludeHlsl) + kCombinerPixelBodyHlsl;
	return combined;
}

// GeneralsX @performance Mr. Meeseeks 27/12/2026 Specialized HLSL combiner variants without discard to preserve Early-Z/Hi-Z.
const std::string &getCombinerNoDiscardPixelShaderHlslStorage()
{
	static const std::string combined = std::string("#define SAGE_DISABLE_ALPHA_TEST 1\n") +
		kPixelShaderSharedPreludeHlsl + kCombinerPixelBodyHlsl;
	return combined;
}

const char *kCombinerFastTex0ModPixelShaderHlsl = R"HLSL(
struct PSInput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float4 specular : COLOR1;
    float4 uv0      : TEXCOORD0;
    float4 uv1      : TEXCOORD1;
    float4 uv2      : TEXCOORD2;
    float4 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
};

Texture2D u_tex0 : register(t0);
SamplerState u_samp0 : register(s0);

cbuffer CombinerUniforms : register(b0)
{
    uint4  u_stages[6];
    float4 u_texture_factor;
    float4 u_fog_color;
    uint4  u_alpha_params;
    uint4  u_shader_params;
    uint4  u_color_arg0;
    uint4  u_alpha_arg0;
    uint4  u_ps_tex_flags;
    uint4  u_gamma_flags;
    float4 u_bump_mat[4];
    float4 u_bump_lum[4];
};

float4 main(PSInput input) : SV_TARGET
{
    float4 color = saturate(u_tex0.Sample(u_samp0, input.uv0.xy) * input.color);
    return float4(lerp(u_fog_color.rgb, color.rgb, input.fog), color.a);
}
)HLSL";

const char *kCombinerFastDiffusePixelShaderHlsl = R"HLSL(
struct PSInput
{
    float4 position : SV_POSITION;
    float4 color    : COLOR0;
    float4 specular : COLOR1;
    float4 uv0      : TEXCOORD0;
    float4 uv1      : TEXCOORD1;
    float4 uv2      : TEXCOORD2;
    float4 uv3      : TEXCOORD3;
    float  fog      : TEXCOORD4;
};

cbuffer CombinerUniforms : register(b0)
{
    uint4  u_stages[6];
    float4 u_texture_factor;
    float4 u_fog_color;
    uint4  u_alpha_params;
    uint4  u_shader_params;
    uint4  u_color_arg0;
    uint4  u_alpha_arg0;
    uint4  u_ps_tex_flags;
    uint4  u_gamma_flags;
    float4 u_bump_mat[4];
    float4 u_bump_lum[4];
};

float4 main(PSInput input) : SV_TARGET
{
    float4 color = saturate(input.color);
    return float4(lerp(u_fog_color.rgb, color.rgb, input.fog), color.a);
}
)HLSL";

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
			base = (idx < 6u) ? ("r" + std::to_string(idx)) : "float4(0.0,0.0,0.0,0.0)";
			break;
		case 1u: // D3DSPR_INPUT (v0, v1)
			base = (idx == 0u) ? "input.color" : ((idx == 1u) ? "input.specular" : "float4(0.0,0.0,0.0,0.0)");
			break;
		case 2u: // D3DSPR_CONST (c0..c7)
			base = (idx < 8u) ? ("ps_c[" + std::to_string(idx) + "]") : "float4(0.0,0.0,0.0,0.0)";
			break;
		case 3u: // D3DSPR_TEXTURE
			if (isPs14)
			{
				base = (idx < 4u) ? ("float4(resolve_stage_uv(input.uv" + std::to_string(idx) + ", u_ps_tex_flags[" + std::to_string(idx) + "]), 0.0, 1.0)") : "float4(0.0,0.0,0.0,1.0)";
			}
			else
			{
				base = (idx < 4u) ? ("t" + std::to_string(idx)) : "float4(0.0,0.0,0.0,0.0)";
			}
			break;
		default:
			base = "float4(0.0,0.0,0.0,0.0)";
			break;
	}

	std::string expr = base + formatSwizzle(token);
	const uint32_t srcMod = (token >> 24) & 0xFu;
	switch (srcMod)
	{
		case 0u:  return expr;
		case 1u:  return "(-" + expr + ")";
		case 2u:  return "(" + expr + " - 0.5)";
		case 3u:  return "(0.5 - " + expr + ")";
		case 4u:  return "(2.0 * (" + expr + " - 0.5))";
		case 5u:  return "(-2.0 * (" + expr + " - 0.5))";
		case 6u:  return "(1.0 - " + expr + ")";
		case 7u:  return "(2.0 * " + expr + ")";
		case 8u:  return "(-2.0 * " + expr + ")";
		case 9u:  return "float4(" + expr + ".xy / max(abs(" + expr + ".z), 1.0e-6), " + expr + ".z, " + expr + ".w)";
		case 10u: return "float4(" + expr + ".xy / max(abs(" + expr + ".w), 1.0e-6), " + expr + ".z, " + expr + ".w)";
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
		case 1u:  out = "((" + out + ") * 2.0)"; break;
		case 2u:  out = "((" + out + ") * 4.0)"; break;
		case 3u:  out = "((" + out + ") * 8.0)"; break;
		case 15u: out = "((" + out + ") * 0.5)"; break;
		case 14u: out = "((" + out + ") * 0.25)"; break;
		case 13u: out = "((" + out + ") * 0.125)"; break;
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
	return s;
}

} // namespace

// GeneralsX @performance Antigravity 25/12/2026 Skip unused matrices/materials/lights for XYZRHW and unlit draws
void packD3D11VertexUniformBlockInto(D3D11VertexUniformBlock &dst, const RHI::GfxVertexUniforms &src, uint32_t fvfFlags)
{
	const bool preTransformed = (fvfFlags & kD3D11FvfFlag_PreTransformed) != 0u;
	std::memcpy(dst.viewport, src.viewport, sizeof(dst.viewport));
	std::memcpy(dst.texCoordIndex, src.texCoordIndex, sizeof(dst.texCoordIndex));
	dst.fogFlags[0] = src.fogEnable;
	dst.fogFlags[1] = src.fogVertexMode;
	dst.fogFlags[2] = src.rangeFogEnable;
	dst.fogFlags[3] = fvfFlags;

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
	std::memcpy(dst.texTransformFlags, src.texTransformFlags, sizeof(dst.texTransformFlags));
	for (size_t s = 0; s < 4; ++s)
	{
		if ((src.texTransformFlags[s] & 0xffu) != 0u)
		{
			std::memcpy(dst.textureMatrices[s], src.textureMatrices[s], sizeof(dst.textureMatrices[s]));
		}
	}

	// normalizeNormals (lightFlags[2]) is read by camNormal even when lightingEnable == 0.
	dst.lightFlags[0] = src.lightingEnable;
	dst.lightFlags[1] = src.colorVertex;
	dst.lightFlags[2] = src.normalizeNormals;
	dst.lightFlags[3] = src.specularEnable;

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

	if (src.lightingEnable == 0u)
	{
		return;
	}

	std::memcpy(dst.materialDiffuse, src.materialDiffuse, sizeof(dst.materialDiffuse));
	std::memcpy(dst.materialAmbient, src.materialAmbient, sizeof(dst.materialAmbient));
	std::memcpy(dst.materialSpecular, src.materialSpecular, sizeof(dst.materialSpecular));
	std::memcpy(dst.materialEmissive, src.materialEmissive, sizeof(dst.materialEmissive));
	std::memcpy(dst.globalAmbient, src.globalAmbient, sizeof(dst.globalAmbient));

	dst.materialSources[0] = src.diffuseSource;
	dst.materialSources[1] = src.ambientSource;
	dst.materialSources[2] = src.emissiveSource;
	dst.materialSources[3] = src.specularSource;

	for (size_t i = 0; i < 8; ++i)
	{
		const RHI::GfxLightData &lightSrc = src.lights[i];
		D3D11LightBlock &lightDst = dst.lights[i];
		lightDst.meta[0] = lightSrc.type;
		lightDst.meta[1] = lightSrc.enabled;
		lightDst.meta[2] = 0u;
		lightDst.meta[3] = 0u;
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

D3D11VertexUniformBlock packD3D11VertexUniformBlock(const RHI::GfxVertexUniforms &src, uint32_t fvfFlags)
{
	D3D11VertexUniformBlock dst;
	packD3D11VertexUniformBlockInto(dst, src, fvfFlags);
	return dst;
}

D3D11CombinerUniformBlock packD3D11CombinerUniformBlock(const RHI::GfxDrawBindings &bindings, bool gammaEnable)
{
	D3D11CombinerUniformBlock dst;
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
	}
	dst.gammaFlags[0] = gammaEnable ? 1u : 0u;
	return dst;
}

bool translateD3D8PixelShaderToHlsl(const uint32_t *bytecode, uint32_t dwordCount, std::string &outHlsl, std::string *outError)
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
	ss << kPixelShaderSharedPreludeHlsl << "\n";
	ss << "cbuffer PsConstants : register(b1)\n{\n    float4 u_psConst[8];\n};\n\n";
	ss << "float4 main(PSInput input) : SV_TARGET\n{\n";
	ss << "    float4 ps_c[8] = u_psConst;\n";
	ss << "    float4 r0 = float4(0.0, 0.0, 0.0, 1.0);\n";
	ss << "    float4 r1 = float4(0.0, 0.0, 0.0, 0.0);\n";
	ss << "    float4 r2 = float4(0.0, 0.0, 0.0, 0.0);\n";
	ss << "    float4 r3 = float4(0.0, 0.0, 0.0, 0.0);\n";
	ss << "    float4 r4 = float4(0.0, 0.0, 0.0, 0.0);\n";
	ss << "    float4 r5 = float4(0.0, 0.0, 0.0, 0.0);\n";
	ss << "    float4 t0 = float4(resolve_stage_uv(input.uv0, u_ps_tex_flags.x), 0.0, 1.0);\n";
	ss << "    float4 t1 = float4(resolve_stage_uv(input.uv1, u_ps_tex_flags.y), 0.0, 1.0);\n";
	ss << "    float4 t2 = float4(resolve_stage_uv(input.uv2, u_ps_tex_flags.z), 0.0, 1.0);\n";
	ss << "    float4 t3 = float4(resolve_stage_uv(input.uv3, u_ps_tex_flags.w), 0.0, 1.0);\n";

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
			return "u_tex" + s + ".Sample(u_samp" + s + ", " + coordExpr + ")";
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
				ss << "    t" << dstRegIdx << " = float4(resolve_stage_uv(input.uv" << dstRegIdx
				   << ", u_ps_tex_flags[" << dstRegIdx << "]), 0.0, 1.0);\n";
			}
			continue;
		}
		if (inst.op == 65u /* TEXKILL */)
		{
			ss << "    clip(" << dstName << ".xyz);\n";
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
				const std::string uvExpr = "resolve_stage_uv(input.uv" + std::to_string(dstRegIdx)
					+ ", u_ps_tex_flags[" + std::to_string(dstRegIdx) + "])";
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
				ss << "        float2 _duv = _bump.xy * 2.0 - 1.0;\n";
				ss << "        float2 _uv = resolve_stage_uv(input.uv" << sIdx << ", u_ps_tex_flags[" << sIdx << "]) + float2(_duv.x * u_bump_mat[" << sIdx << "].x + _duv.y * u_bump_mat[" << sIdx << "].z, _duv.x * u_bump_mat[" << sIdx << "].y + _duv.y * u_bump_mat[" << sIdx << "].w);\n";
				ss << "        t" << sIdx << " = " << sampleStage(dstRegIdx, "_uv") << ";\n";
				if (inst.op == 69u)
				{
					ss << "        t" << sIdx << ".rgb *= saturate(_bump.z * u_bump_lum[" << sIdx << "].x + u_bump_lum[" << sIdx << "].y);\n";
				}
				ss << "    }\n";
			}
			continue;
		}

		std::string rhs;
		auto arg = [&](size_t sIdx) -> std::string {
			return sIdx < inst.srcs.size() ? formatSourceRegister(inst.srcs[sIdx], isPs14) : "float4(0.0,0.0,0.0,0.0)";
		};
		switch (inst.op)
		{
			case 1u:  // MOV
				rhs = arg(0);
				break;
			case 2u:  // ADD
				rhs = "(" + arg(0) + " + " + arg(1) + ")";
				break;
			case 3u:  // SUB
				rhs = "(" + arg(0) + " - " + arg(1) + ")";
				break;
			case 4u:  // MAD
				rhs = "(" + arg(0) + " * " + arg(1) + " + " + arg(2) + ")";
				break;
			case 5u:  // MUL
				rhs = "(" + arg(0) + " * " + arg(1) + ")";
				break;
			case 8u:  // DP3
				rhs = "(dot((" + arg(0) + ").xyz, (" + arg(1) + ").xyz).xxxx)";
				break;
			case 9u:  // DP4
				rhs = "(dot(" + arg(0) + ", " + arg(1) + ").xxxx)";
				break;
			case 18u: // LRP
				rhs = "lerp(" + arg(2) + ", " + arg(1) + ", " + arg(0) + ")";
				break;
			case 80u: // CND
				rhs = "((" + arg(0) + " > 0.5) ? (" + arg(1) + ") : (" + arg(2) + "))";
				break;
			case 88u: // CMP
				rhs = "((" + arg(0) + " >= 0.0) ? (" + arg(1) + ") : (" + arg(2) + "))";
				break;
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
			ss << "    " << dstName << "." << writeMask << " = (" << modded << ")." << writeMask << ";\n";
		}
	}
	flushPending();

	ss << "    r0 = saturate(r0);\n";
	ss << "    return finalize_pixel_output(r0, input.fog);\n";
	ss << "}\n";
	outHlsl = ss.str();
	return true;
}

bool translateD3D8VertexShaderToHlsl(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount,
	std::string &outHlsl,
	std::vector<D3D11VsInputElement> &outInputs,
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
		std::string base = "float4(0.0,0.0,0.0,0.0)";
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
				base = "u_vsConst[clamp((int)floor(a0.x + 0.5) + " + std::to_string(idx + constOffset) + ", 0, 95)]";
			}
			else
			{
				const uint32_t cIdx = idx + constOffset;
				base = (cIdx < 96u) ? ("u_vsConst[" + std::to_string(cIdx) + "]") : "float4(0.0,0.0,0.0,0.0)";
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
	ss << "cbuffer VsCustomConstants : register(b2)\n{\n    float4 u_vsConst[96];\n    float4 u_vsViewport;\n    uint4  u_vsFlags;\n};\n\n";
	ss << "struct VSInput\n{\n";
	if (outInputs.empty())
	{
		ss << "    float4 v0 : TEXCOORD0;\n";
	}
	else
	{
		for (const auto &el : outInputs)
		{
			const char *declType = "float4";
			if (el.dataType == 5u /* UBYTE4 */) declType = "uint4";
			else if (el.dataType == 6u /* SHORT2 */ || el.dataType == 7u /* SHORT4 */) declType = "int4";
			ss << "    " << declType << " v" << el.semanticIndex << " : TEXCOORD" << el.semanticIndex << ";\n";
		}
	}
	ss << "};\n\n";
	ss << "struct VSOutput\n{\n"
	   << "    float4 position : SV_POSITION;\n"
	   << "    float4 color    : COLOR0;\n"
	   << "    float4 specular : COLOR1;\n"
	   << "    float4 uv0      : TEXCOORD0;\n"
	   << "    float4 uv1      : TEXCOORD1;\n"
	   << "    float4 uv2      : TEXCOORD2;\n"
	   << "    float4 uv3      : TEXCOORD3;\n"
	   << "    float  fog      : TEXCOORD4;\n"
	   << "    float4 clip0    : SV_ClipDistance0;\n"
	   << "    float2 clip1    : SV_ClipDistance1;\n"
	   << "};\n\n";
	ss << "VSOutput main(VSInput input)\n{\n";
	for (const auto &el : outInputs)
	{
		if (el.dataType == 5u || el.dataType == 7u)
		{
			ss << "    float4 v" << el.semanticIndex << " = (float4)input.v" << el.semanticIndex << ";\n";
		}
		else if (el.dataType == 6u)
		{
			ss << "    float4 v" << el.semanticIndex << " = float4((float)input.v" << el.semanticIndex << ".x, (float)input.v" << el.semanticIndex << ".y, 0.0, 1.0);\n";
		}
		else
		{
			ss << "    float4 v" << el.semanticIndex << " = input.v" << el.semanticIndex << ";\n";
		}
	}
	for (uint32_t r = 0u; r < 12u; ++r)
	{
		ss << "    float4 r" << r << " = float4(0.0, 0.0, 0.0, 0.0);\n";
	}
	ss << "    float4 a0 = float4(0.0, 0.0, 0.0, 0.0);\n"
	   << "    float4 oPos = float4(0.0, 0.0, 0.0, 1.0);\n"
	   << "    float4 oFog = float4(1.0, 1.0, 1.0, 1.0);\n"
	   << "    float4 oPts = float4(1.0, 1.0, 1.0, 1.0);\n"
	   << "    float4 oD0 = float4(1.0, 1.0, 1.0, 1.0);\n"
	   << "    float4 oD1 = float4(0.0, 0.0, 0.0, 0.0);\n";
	for (uint32_t t = 0u; t < 8u; ++t)
	{
		ss << "    float4 oT" << t << " = float4(0.0, 0.0, 0.0, 1.0);\n";
	}
	ss << "    float4 vs_discard_out = float4(0.0, 0.0, 0.0, 0.0);\n";

	bool wroteFog = false;
	for (const VsInst &inst : parsed)
	{
		const std::string dstName = formatVsDest(inst.dst, wroteFog);
		const uint32_t maskBits = (inst.dst >> 16) & 0xFu;
		const std::string writeMask = formatWriteMask(maskBits);
		auto arg = [&](size_t idx, uint32_t off = 0u) -> std::string {
			return idx < inst.srcs.size() ? formatVsSource(inst.srcs[idx], off) : "float4(0.0,0.0,0.0,0.0)";
		};

		if (inst.op >= 20u && inst.op <= 24u) // M4x4, M4x3, M3x4, M3x3, M3x2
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
			case 6u:  rhs = "{ float _d = (" + arg(0) + ").w; float _r = (abs(_d) > 1.0e-20) ? (1.0 / _d) : ((_d < 0.0) ? -1.0e20 : 1.0e20); " + dstName + "." + writeMask + " = float4(_r,_r,_r,_r)." + writeMask + "; }"; break;
			case 7u:  rhs = "{ float _a = abs((" + arg(0) + ").w); float _r = (_a > 1.0e-20) ? rsqrt(_a) : 1.0e20; " + dstName + "." + writeMask + " = float4(_r,_r,_r,_r)." + writeMask + "; }"; break;
			case 8u:  rhs = "(dot((" + arg(0) + ").xyz, (" + arg(1) + ").xyz).xxxx)"; break;
			case 9u:  rhs = "(dot(" + arg(0) + ", " + arg(1) + ").xxxx)"; break;
			case 10u: rhs = "min(" + arg(0) + ", " + arg(1) + ")"; break;
			case 11u: rhs = "max(" + arg(0) + ", " + arg(1) + ")"; break;
			case 12u: rhs = "step(" + arg(0) + ", " + arg(1) + " - 1.0e-6)"; break; // slt -> a < b => 1.0 - step(b, a)
			case 13u: rhs = "step(" + arg(1) + ", " + arg(0) + ")"; break;
			case 14u:
			case 78u:
				rhs = "{ float _w = (" + arg(0) + ").w; float _fl = floor(_w); float4 _e = float4(exp2(_fl), _w - _fl, exp2(_w), 1.0); " + dstName + "." + writeMask + " = _e." + writeMask + "; }";
				break;
			case 15u:
			case 79u:
				rhs = "{ float _v = abs((" + arg(0) + ").w); float4 _l = (_v > 1.0e-20) ? float4(floor(log2(_v)), _v / exp2(floor(log2(_v))), log2(_v), 1.0) : float4(-1.0e20, 1.0, -1.0e20, 1.0); " + dstName + "." + writeMask + " = _l." + writeMask + "; }";
				break;
			case 16u:
				rhs = "{ float4 _s = " + arg(0) + "; float _p = clamp(_s.w, -127.9961, 127.9961); float4 _lt = float4(1.0, max(_s.x, 0.0), (_s.x > 0.0 && _s.y > 0.0) ? pow(_s.y, _p) : 0.0, 1.0); " + dstName + "." + writeMask + " = _lt." + writeMask + "; }";
				break;
			case 17u:
				rhs = "{ float4 _a = " + arg(0) + "; float4 _b = " + arg(1) + "; float4 _ds = float4(1.0, _a.y * _b.y, _a.z, _b.w); " + dstName + "." + writeMask + " = _ds." + writeMask + "; }";
				break;
			case 19u:
				rhs = "frac(" + arg(0) + ")";
				break;
			default:
				if (outError) *outError = "unhandled vs opcode " + std::to_string(inst.op);
				return false;
		}
		if (inst.op == 12u)
		{
			// Precise slt: (a < b) ? 1.0 : 0.0 component-wise.
			rhs = "((" + arg(0) + " < " + arg(1) + ") ? float4(1.0,1.0,1.0,1.0) : float4(0.0,0.0,0.0,0.0))";
		}
		if (inst.op == 6u || inst.op == 7u || inst.op == 14u || inst.op == 78u || inst.op == 15u || inst.op == 79u || inst.op == 16u || inst.op == 17u)
		{
			ss << "    " << rhs << "\n";
		}
		else
		{
			ss << "    " << dstName << "." << writeMask << " = (" << rhs << ")." << writeMask << ";\n";
		}
	}

	ss << "    if (u_vsViewport.z > 0.0 && u_vsViewport.w > 0.0)\n    {\n"
	   << "        oPos.x += oPos.w / u_vsViewport.z;\n"
	   << "        oPos.y -= oPos.w / u_vsViewport.w;\n    }\n"
	   << "    VSOutput output;\n"
	   << "    output.position = oPos;\n"
	   << "    output.color    = saturate(oD0);\n"
	   << "    output.specular = saturate(oD1);\n"
	   << "    output.uv0      = oT0;\n"
	   << "    output.uv1      = oT1;\n"
	   << "    output.uv2      = oT2;\n"
	   << "    output.uv3      = oT3;\n"
	   << "    output.fog      = " << (wroteFog ? "((u_vsFlags.x != 0u) ? saturate(oFog.x) : 1.0)" : "1.0") << ";\n"
	   << "    output.clip0    = float4(1.0, 1.0, 1.0, 1.0);\n"
	   << "    output.clip1    = float2(1.0, 1.0);\n"
	   << "    return output;\n}\n";
	outHlsl = ss.str();
	return true;
}

const char *getCanonicalVertexShaderHlsl()
{
	return kCanonicalVertexShaderHlsl;
}

const char *getFfpVertexShaderHlsl()
{
	return kFfpVertexShaderHlsl;
}

const char *getFfpInstancedVertexShaderHlsl()
{
	return kFfpInstancedVertexShaderHlsl;
}

const char *getFfpBillboardVertexShaderHlsl()
{
	return kFfpBillboardVertexShaderHlsl;
}

const char *getCombinerPixelShaderHlsl()
{
	return getCombinerPixelShaderHlslStorage().c_str();
}

const char *getCombinerNoDiscardPixelShaderHlsl()
{
	return getCombinerNoDiscardPixelShaderHlslStorage().c_str();
}

const char *getCombinerFastTex0ModPixelShaderHlsl()
{
	return kCombinerFastTex0ModPixelShaderHlsl;
}

const char *getCombinerFastDiffusePixelShaderHlsl()
{
	return kCombinerFastDiffusePixelShaderHlsl;
}

} // namespace D3D11
} // namespace Graphics
} // namespace GeneralsX
