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
//  GLShaders.cpp
//  GLSL 330 Core programs and std140 uniform packing for OpenGLBackend
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3A OpenGL 3.3 Core backend
//
////////////////////////////////////////////////////////////////////////////////

#include "GLShaders.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace OpenGL
{
namespace
{

const char *kCanonicalVertexShader = R"GLSL(
#version 330 core
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv0;
layout(location = 3) in vec2 a_uv1;
layout(location = 4) in vec2 a_uv2;
layout(location = 5) in vec2 a_uv3;
layout(location = 6) in float a_fog;

uniform float u_flipY;

out vec4 v_color;
out vec4 v_specular;
out vec4 v_uv0;
out vec4 v_uv1;
out vec4 v_uv2;
out vec4 v_uv3;
out float v_fog;

void main()
{
    gl_Position = vec4(a_position.x, a_position.y * u_flipY, a_position.z * 2.0 - a_position.w, a_position.w);
    gl_PointSize = 1.0;
    v_color = a_color;
    v_specular = vec4(0.0);
    v_uv0 = vec4(a_uv0, 0.0, 1.0);
    v_uv1 = vec4(a_uv1, 0.0, 1.0);
    v_uv2 = vec4(a_uv2, 0.0, 1.0);
    v_uv3 = vec4(a_uv3, 0.0, 1.0);
    v_fog = a_fog;
}
)GLSL";

const char *kFixedFunctionVertexShader = R"GLSL(
#version 330 core
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec4 a_diffuse;
layout(location = 3) in vec4 a_specular;
layout(location = 4) in vec4 a_uv0;
layout(location = 5) in vec4 a_uv1;
layout(location = 6) in vec4 a_uv2;
layout(location = 7) in vec4 a_uv3;

struct GLLight
{
    uvec4 meta;        // type (1=point, 2=spot, 3=directional), enabled
    vec4 position;
    vec4 direction;
    vec4 diffuse;
    vec4 ambient;
    vec4 specular;
    vec4 attenuation;  // att0, att1, att2, range
    vec4 spotAngles;   // cosHalfTheta, cosHalfPhi, falloff, 0
};

layout(std140) uniform VertexUniforms
{
    mat4 world;
    mat4 view;
    mat4 projection;
    mat4 worldView;
    mat4 worldViewProj;
    mat4 normalMatrix;
    mat4 textureMatrices[4];
    uvec4 texCoordIndex;
    uvec4 texTransformFlags;
    vec4 viewport;         // x, y, width, height
    vec4 materialDiffuse;
    vec4 materialAmbient;
    vec4 materialSpecular;
    vec4 materialEmissive;
    vec4 globalAmbient;
    uvec4 lightFlags;      // x=lightingEnable, y=colorVertex, z=normalizeNormals, w=specularEnable
    uvec4 materialSources; // x=diffuseSource, y=ambientSource, z=emissiveSource, w=specularSource
    uvec4 fogFlags;        // x=fogEnable, y=fogVertexMode, z=rangeFogEnable, w=fvfFlags
    vec4 fogParams;        // x=fogStart, y=fogEnd, z=fogDensity, w=materialPower
    uvec4 miscFlags;       // x=localViewer, y=clipPlaneMask, 0, 0
    vec4 extraParams;      // x=flipY, y=fbWidth, z=fbHeight, w=0
    vec4 clipPlanes[6];
    GLLight lights[8];
} u_vs;

out vec4 v_color;
out vec4 v_specular;
out vec4 v_uv0;
out vec4 v_uv1;
out vec4 v_uv2;
out vec4 v_uv3;
out float v_fog;
out float gl_ClipDistance[6];

vec3 safeNormalize(vec3 v)
{
    float len = length(v);
    return (len > 1.0e-6) ? (v / len) : vec3(0.0);
}

vec4 pickMaterialSource(uint sourceMode, vec4 materialColor, vec4 diffuseColor, vec4 specularColor, uint fvfFlags)
{
    if (u_vs.lightFlags.y != 0u)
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

vec4 fetchTexCoord(uint index)
{
    if (index == 0u) return a_uv0;
    if (index == 1u) return a_uv1;
    if (index == 2u) return a_uv2;
    if (index == 3u) return a_uv3;
    return vec4(0.0, 0.0, 0.0, 1.0);
}

vec4 computeStageUV(uint stage, uint fvfFlags, bool preTransformed, vec4 cameraPos, vec3 camNormal, uint coordIndex, uint transformFlags)
{
    uint genMode = coordIndex & 0xffff0000u;
    vec4 coords;
    if (!preTransformed && genMode == 0x00010000u) // CAMERASPACENORMAL
    {
        coords = vec4(camNormal, 1.0);
    }
    else if (!preTransformed && genMode == 0x00020000u) // CAMERASPACEPOSITION
    {
        coords = cameraPos;
    }
    else if (!preTransformed && genMode == 0x00030000u) // CAMERASPACEREFLECTIONVECTOR
    {
        vec3 eyeDir = safeNormalize(cameraPos.xyz);
        vec3 refl = reflect(eyeDir, camNormal);
        coords = vec4(refl, 1.0);
    }
    else
    {
        uint texSrcIdx = coordIndex & 0xffffu;
        coords = fetchTexCoord(texSrcIdx);
        bool is2D = (texSrcIdx < 4u) && ((fvfFlags & (1u << (4u + texSrcIdx))) != 0u);
        if (is2D)
        {
            coords = vec4(coords.xy, 1.0, 0.0);
        }
    }
    // GeneralsX @bugfix Mr. Meeseeks 22/12/2026 D3D8 pre-transformed (XYZRHW) vertices skip D3DTS_TEXTURE* matrix transforms
    if (!preTransformed && (transformFlags & 0xffu) != 0u)
    {
        coords = u_vs.textureMatrices[stage] * coords;
    }
    return coords;
}

void main()
{
    uint fvfFlags = u_vs.fogFlags.w;
    bool preTransformed = (fvfFlags & 1u) != 0u;
    bool hasNormal      = (fvfFlags & 2u) != 0u;
    bool hasDiffuse     = (fvfFlags & 4u) != 0u;
    bool hasSpecular    = (fvfFlags & 8u) != 0u;

    vec4 worldPos = vec4(a_position.xyz, 1.0);
    vec4 cameraPos = vec4(0.0);
    vec4 clipPos;
    if (preTransformed)
    {
        float vpW = max(u_vs.viewport.z, 1.0);
        float vpH = max(u_vs.viewport.w, 1.0);
        float xNdc = ((a_position.x - u_vs.viewport.x) / vpW) * 2.0 - 1.0;
        float yNdc = 1.0 - ((a_position.y - u_vs.viewport.y) / vpH) * 2.0;
        float invRhw = (abs(a_position.w) > 1.0e-6) ? (1.0 / a_position.w) : 1.0;
        clipPos = vec4(xNdc * invRhw, yNdc * invRhw, a_position.z * invRhw, invRhw);
    }
    else
    {
        cameraPos = u_vs.worldView * worldPos;
        clipPos = u_vs.projection * cameraPos;
    }

    float hpW = (u_vs.extraParams.y > 0.0) ? u_vs.extraParams.y : u_vs.viewport.z;
    float hpH = (u_vs.extraParams.z > 0.0) ? u_vs.extraParams.z : u_vs.viewport.w;
    if (hpW > 0.0 && hpH > 0.0)
    {
        clipPos.x += clipPos.w / hpW;
        clipPos.y -= clipPos.w / hpH;
    }

    gl_Position = vec4(clipPos.x, clipPos.y * u_vs.extraParams.x, clipPos.z * 2.0 - clipPos.w, clipPos.w);
    gl_PointSize = 1.0;

    vec4 diffuseColor = hasDiffuse ? a_diffuse.bgra : vec4(1.0);
    vec4 specularColor = hasSpecular ? a_specular.bgra : vec4(0.0);

    float fogFactor = 1.0;
    if (!preTransformed && u_vs.fogFlags.x != 0u)
    {
        float dist = (u_vs.fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u) // D3DFOG_LINEAR
        {
            float fogStart = u_vs.fogParams.x;
            float fogEnd = u_vs.fogParams.y;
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

    vec3 camNormal = vec3(0.0, 0.0, 1.0);
    if (!preTransformed && hasNormal)
    {
        camNormal = mat3(u_vs.normalMatrix) * a_normal;
        if (u_vs.lightFlags.z != 0u ||
            (u_vs.texCoordIndex.x & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.y & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.z & 0xffff0000u) != 0u ||
            (u_vs.texCoordIndex.w & 0xffff0000u) != 0u)
        {
            camNormal = safeNormalize(camNormal);
        }
    }

    vec4 outColor = diffuseColor;
    vec4 outSpecular = specularColor;
    if (!preTransformed && u_vs.lightFlags.x != 0u)
    {
        vec4 lightAmbient = vec4(0.0);
        vec4 lightDiffuse = vec4(0.0);
        vec4 lightSpecular = vec4(0.0);
        vec3 eyeVec = (u_vs.miscFlags.x != 0u) ? safeNormalize(-cameraPos.xyz) : vec3(0.0, 0.0, -1.0);

        for (int i = 0; i < 8; ++i)
        {
            if (u_vs.lights[i].meta.y == 0u)
            {
                continue;
            }
            uint lType = u_vs.lights[i].meta.x;
            vec3 lightPos = (u_vs.view * vec4(u_vs.lights[i].position.xyz, 1.0)).xyz;
            vec3 lightDir = safeNormalize((u_vs.view * vec4(u_vs.lights[i].direction.xyz, 0.0)).xyz);

            vec3 hitVec = lightPos - cameraPos.xyz;
            float distance = length(hitVec);
            vec3 hitDir = (lType == 3u) ? (-lightDir) : ((distance > 1.0e-6) ? (hitVec / distance) : vec3(0.0));

            float attenuation = 1.0;
            if (lType != 3u)
            {
                if (distance > u_vs.lights[i].attenuation.w)
                {
                    attenuation = 0.0;
                }
                else
                {
                    float denom = u_vs.lights[i].attenuation.x
                        + distance * u_vs.lights[i].attenuation.y
                        + distance * distance * u_vs.lights[i].attenuation.z;
                    attenuation = (denom > 1.0e-6) ? (1.0 / denom) : 1.0;
                }
            }
            if (lType == 2u && attenuation > 0.0) // D3DLIGHT_SPOT
            {
                float rho = -dot(hitDir, lightDir);
                float theta = u_vs.lights[i].spotAngles.x;
                float phi = u_vs.lights[i].spotAngles.y;
                float spot = 0.0;
                if (rho > theta)
                {
                    spot = 1.0;
                }
                else if (rho > phi && theta > phi)
                {
                    float t = clamp((rho - phi) / (theta - phi), 0.0, 1.0);
                    spot = (u_vs.lights[i].spotAngles.z > 0.0) ? pow(t, u_vs.lights[i].spotAngles.z) : 1.0;
                }
                attenuation *= clamp(spot, 0.0, 1.0);
            }

            lightAmbient += u_vs.lights[i].ambient * attenuation;
            if (hasNormal)
            {
                float nDotL = max(dot(camNormal, hitDir), 0.0);
                lightDiffuse += u_vs.lights[i].diffuse * (nDotL * attenuation);
                if (u_vs.lightFlags.w != 0u && nDotL > 0.0 && u_vs.fogParams.w > 0.0)
                {
                    vec3 halfVec = safeNormalize(hitDir + eyeVec);
                    float nDotH = max(dot(camNormal, halfVec), 0.0);
                    float specFactor = (nDotH > 0.0) ? pow(nDotH, u_vs.fogParams.w) : 0.0;
                    lightSpecular += u_vs.lights[i].specular * (specFactor * attenuation);
                }
            }
        }

        vec4 matDiff = pickMaterialSource(u_vs.materialSources.x, u_vs.materialDiffuse, diffuseColor, specularColor, fvfFlags);
        vec4 matAmb  = pickMaterialSource(u_vs.materialSources.y, u_vs.materialAmbient, diffuseColor, specularColor, fvfFlags);
        vec4 matEmis = pickMaterialSource(u_vs.materialSources.z, u_vs.materialEmissive, diffuseColor, specularColor, fvfFlags);
        vec4 matSpec = pickMaterialSource(u_vs.materialSources.w, u_vs.materialSpecular, diffuseColor, specularColor, fvfFlags);

        outColor = clamp(
            matEmis + matAmb * (u_vs.globalAmbient + lightAmbient) + matDiff * lightDiffuse,
            vec4(0.0),
            vec4(1.0));
        outColor.a = matDiff.a;
        if (u_vs.lightFlags.w != 0u)
        {
            outSpecular = clamp(matSpec * lightSpecular, vec4(0.0), vec4(1.0));
        }
    }

    vec4 clipWorldPos = (!preTransformed && u_vs.miscFlags.y != 0u) ? (u_vs.world * worldPos) : vec4(0.0);
    for (int p = 0; p < 6; ++p)
    {
        if (!preTransformed && (u_vs.miscFlags.y & (1u << p)) != 0u)
        {
            gl_ClipDistance[p] = dot(clipWorldPos, u_vs.clipPlanes[p]);
        }
        else
        {
            gl_ClipDistance[p] = 1.0;
        }
    }

    v_color = outColor;
    v_specular = outSpecular;
    v_uv0 = computeStageUV(0u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.x, u_vs.texTransformFlags.x);
    v_uv1 = computeStageUV(1u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.y, u_vs.texTransformFlags.y);
    v_uv2 = computeStageUV(2u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.z, u_vs.texTransformFlags.z);
    v_uv3 = computeStageUV(3u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.w, u_vs.texTransformFlags.w);
    v_fog = fogFactor;
}
)GLSL";

const char *kFixedFunctionInstancedVertexShader = R"GLSL(
#version 330 core
// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.1 hardware rigid mesh instancing vertex shader
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec4 a_diffuse;
layout(location = 3) in vec4 a_specular;
layout(location = 4) in vec4 a_uv0;
layout(location = 5) in vec4 a_uv1;
layout(location = 6) in vec4 a_uv2;
layout(location = 7) in vec4 a_uv3;
layout(location = 8) in vec4 a_instRow0;
layout(location = 9) in vec4 a_instRow1;
layout(location = 10) in vec4 a_instRow2;

struct GLLight
{
    uvec4 meta;
    vec4 position;
    vec4 direction;
    vec4 diffuse;
    vec4 ambient;
    vec4 specular;
    vec4 attenuation;
    vec4 spotAngles;
};

layout(std140) uniform VertexUniforms
{
    mat4 world;
    mat4 view;
    mat4 projection;
    mat4 worldView;
    mat4 worldViewProj;
    mat4 normalMatrix;
    mat4 textureMatrices[4];
    uvec4 texCoordIndex;
    uvec4 texTransformFlags;
    vec4 viewport;
    vec4 materialDiffuse;
    vec4 materialAmbient;
    vec4 materialSpecular;
    vec4 materialEmissive;
    vec4 globalAmbient;
    uvec4 lightFlags;
    uvec4 materialSources;
    uvec4 fogFlags;
    vec4 fogParams;
    uvec4 miscFlags;
    vec4 extraParams;
    vec4 clipPlanes[6];
    GLLight lights[8];
} u_vs;

out vec4 v_color;
out vec4 v_specular;
out vec4 v_uv0;
out vec4 v_uv1;
out vec4 v_uv2;
out vec4 v_uv3;
out float v_fog;
out float gl_ClipDistance[6];

vec3 safeNormalize(vec3 v)
{
    float len = length(v);
    return (len > 1.0e-6) ? (v / len) : vec3(0.0);
}

vec4 pickMaterialSource(uint sourceMode, vec4 materialColor, vec4 diffuseColor, vec4 specularColor, uint fvfFlags)
{
    if (u_vs.lightFlags.y != 0u)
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

vec4 fetchTexCoord(uint index)
{
    if (index == 0u) return a_uv0;
    if (index == 1u) return a_uv1;
    if (index == 2u) return a_uv2;
    if (index == 3u) return a_uv3;
    return vec4(0.0, 0.0, 0.0, 1.0);
}

vec4 computeStageUV(uint stage, uint fvfFlags, bool preTransformed, vec4 cameraPos, vec3 camNormal, uint coordIndex, uint transformFlags)
{
    uint genMode = coordIndex & 0xffff0000u;
    vec4 coords;
    if (!preTransformed && genMode == 0x00010000u)
    {
        coords = vec4(camNormal, 1.0);
    }
    else if (!preTransformed && genMode == 0x00020000u)
    {
        coords = cameraPos;
    }
    else if (!preTransformed && genMode == 0x00030000u)
    {
        vec3 eyeDir = safeNormalize(cameraPos.xyz);
        vec3 refl = reflect(eyeDir, camNormal);
        coords = vec4(refl, 1.0);
    }
    else
    {
        uint texSrcIdx = coordIndex & 0xffffu;
        coords = fetchTexCoord(texSrcIdx);
        bool is2D = (texSrcIdx < 4u) && ((fvfFlags & (1u << (4u + texSrcIdx))) != 0u);
        if (is2D)
        {
            coords = vec4(coords.xy, 1.0, 0.0);
        }
    }
    if (!preTransformed && (transformFlags & 0xffu) != 0u)
    {
        coords = u_vs.textureMatrices[stage] * coords;
    }
    return coords;
}

void main()
{
    uint fvfFlags = u_vs.fogFlags.w;
    bool preTransformed = (fvfFlags & 1u) != 0u;
    bool hasNormal      = (fvfFlags & 2u) != 0u;
    bool hasDiffuse     = (fvfFlags & 4u) != 0u;
    bool hasSpecular    = (fvfFlags & 8u) != 0u;

    vec4 localPos = vec4(a_position.xyz, 1.0);
    // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 a_instRow0..2 carry CPU-premultiplied worldView rows; reuse u_vs.worldView 4th row for bit-exact depth parity with ffp VS.
    mat4 instWorldView = mat4(
        vec4(a_instRow0.x, a_instRow1.x, a_instRow2.x, u_vs.worldView[0].w),
        vec4(a_instRow0.y, a_instRow1.y, a_instRow2.y, u_vs.worldView[1].w),
        vec4(a_instRow0.z, a_instRow1.z, a_instRow2.z, u_vs.worldView[2].w),
        vec4(a_instRow0.w, a_instRow1.w, a_instRow2.w, u_vs.worldView[3].w));
    vec4 cameraPos = instWorldView * localPos;
    vec4 clipPos = u_vs.projection * cameraPos;

    float hpW = (u_vs.extraParams.y > 0.0) ? u_vs.extraParams.y : u_vs.viewport.z;
    float hpH = (u_vs.extraParams.z > 0.0) ? u_vs.extraParams.z : u_vs.viewport.w;
    if (hpW > 0.0 && hpH > 0.0)
    {
        clipPos.x += clipPos.w / hpW;
        clipPos.y -= clipPos.w / hpH;
    }

    gl_Position = vec4(clipPos.x, clipPos.y * u_vs.extraParams.x, clipPos.z * 2.0 - clipPos.w, clipPos.w);
    gl_PointSize = 1.0;

    vec4 diffuseColor = hasDiffuse ? a_diffuse.bgra : vec4(1.0);
    vec4 specularColor = hasSpecular ? a_specular.bgra : vec4(0.0);

    float fogFactor = 1.0;
    if (!preTransformed && u_vs.fogFlags.x != 0u)
    {
        float dist = (u_vs.fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u)
        {
            float fogStart = u_vs.fogParams.x;
            float fogEnd = u_vs.fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0 : 0.0)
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
        else if (fogMode == 0u && hasSpecular)
        {
            fogFactor = specularColor.a;
        }
        fogFactor = clamp(fogFactor, 0.0, 1.0);
    }

    vec3 camNormal = vec3(0.0, 0.0, 1.0);
    if (!preTransformed && hasNormal)
    {
        vec3 r0 = a_instRow0.xyz;
        vec3 r1 = a_instRow1.xyz;
        vec3 r2 = a_instRow2.xyz;
        vec3 cf0 = cross(r1, r2);
        vec3 cf1 = cross(r2, r0);
        vec3 cf2 = cross(r0, r1);
        // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Match D3D8Frontend singular normal-matrix threshold and identity fallback.
        float det = dot(r0, cf0);
        if (abs(det) > 1.0e-20)
        {
            float invDet = 1.0 / det;
            camNormal = vec3(
                dot(cf0, a_normal),
                dot(cf1, a_normal),
                dot(cf2, a_normal)) * invDet;
        }
        else
        {
            camNormal = a_normal;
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

    vec4 outColor = diffuseColor;
    vec4 outSpecular = specularColor;
    if (!preTransformed && u_vs.lightFlags.x != 0u)
    {
        vec4 lightAmbient = vec4(0.0);
        vec4 lightDiffuse = vec4(0.0);
        vec4 lightSpecular = vec4(0.0);
        vec3 eyeVec = (u_vs.miscFlags.x != 0u) ? safeNormalize(-cameraPos.xyz) : vec3(0.0, 0.0, -1.0);

        for (int i = 0; i < 8; ++i)
        {
            if (u_vs.lights[i].meta.y == 0u)
            {
                continue;
            }
            uint lType = u_vs.lights[i].meta.x;
            vec3 lightPos = (u_vs.view * vec4(u_vs.lights[i].position.xyz, 1.0)).xyz;
            vec3 lightDir = safeNormalize((u_vs.view * vec4(u_vs.lights[i].direction.xyz, 0.0)).xyz);

            vec3 hitVec = lightPos - cameraPos.xyz;
            float dist = length(hitVec);
            vec3 hitDir = (lType == 3u) ? (-lightDir) : ((dist > 1.0e-6) ? (hitVec / dist) : vec3(0.0));

            float attenuation = 1.0;
            if (lType != 3u)
            {
                if (dist > u_vs.lights[i].attenuation.w)
                {
                    attenuation = 0.0;
                }
                else
                {
                    float denom = u_vs.lights[i].attenuation.x
                        + dist * u_vs.lights[i].attenuation.y
                        + dist * dist * u_vs.lights[i].attenuation.z;
                    attenuation = (denom > 1.0e-6) ? (1.0 / denom) : 1.0;
                }
            }
            if (lType == 2u && attenuation > 0.0)
            {
                float rho = -dot(hitDir, lightDir);
                float theta = u_vs.lights[i].spotAngles.x;
                float phi = u_vs.lights[i].spotAngles.y;
                float spot = 0.0;
                if (rho > theta)
                {
                    spot = 1.0;
                }
                else if (rho > phi && theta > phi)
                {
                    float t = clamp((rho - phi) / (theta - phi), 0.0, 1.0);
                    spot = (u_vs.lights[i].spotAngles.z > 0.0) ? pow(t, u_vs.lights[i].spotAngles.z) : 1.0;
                }
                attenuation *= clamp(spot, 0.0, 1.0);
            }

            lightAmbient += u_vs.lights[i].ambient * attenuation;
            if (hasNormal)
            {
                float nDotL = max(dot(camNormal, hitDir), 0.0);
                lightDiffuse += u_vs.lights[i].diffuse * (nDotL * attenuation);
                if (u_vs.lightFlags.w != 0u && nDotL > 0.0 && u_vs.fogParams.w > 0.0)
                {
                    vec3 halfVec = safeNormalize(hitDir + eyeVec);
                    float nDotH = max(dot(camNormal, halfVec), 0.0);
                    float specFactor = (nDotH > 0.0) ? pow(nDotH, u_vs.fogParams.w) : 0.0;
                    lightSpecular += u_vs.lights[i].specular * (specFactor * attenuation);
                }
            }
        }

        vec4 matDiff = pickMaterialSource(u_vs.materialSources.x, u_vs.materialDiffuse, diffuseColor, specularColor, fvfFlags);
        vec4 matAmb  = pickMaterialSource(u_vs.materialSources.y, u_vs.materialAmbient, diffuseColor, specularColor, fvfFlags);
        vec4 matEmis = pickMaterialSource(u_vs.materialSources.z, u_vs.materialEmissive, diffuseColor, specularColor, fvfFlags);
        vec4 matSpec = pickMaterialSource(u_vs.materialSources.w, u_vs.materialSpecular, diffuseColor, specularColor, fvfFlags);

        outColor = clamp(
            matEmis + matAmb * (u_vs.globalAmbient + lightAmbient) + matDiff * lightDiffuse,
            vec4(0.0),
            vec4(1.0));
        outColor.a = matDiff.a;
        if (u_vs.lightFlags.w != 0u)
        {
            outSpecular = clamp(matSpec * lightSpecular, vec4(0.0), vec4(1.0));
        }
    }

    for (int p = 0; p < 6; ++p)
    {
        gl_ClipDistance[p] = 1.0;
    }

    v_color = outColor;
    v_specular = outSpecular;
    v_uv0 = computeStageUV(0u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.x, u_vs.texTransformFlags.x);
    v_uv1 = computeStageUV(1u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.y, u_vs.texTransformFlags.y);
    v_uv2 = computeStageUV(2u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.z, u_vs.texTransformFlags.z);
    v_uv3 = computeStageUV(3u, fvfFlags, preTransformed, cameraPos, camNormal, u_vs.texCoordIndex.w, u_vs.texTransformFlags.w);
    v_fog = fogFactor;
}
)GLSL";

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle expansion vertex shader
const char *kFixedFunctionBillboardVertexShader = R"GLSL(
#version 330 core
layout(location = 0) in vec3 a_center;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec4 a_uvRect;
layout(location = 3) in vec4 a_axes;

struct GLLight
{
    uvec4 meta;
    vec4 position;
    vec4 direction;
    vec4 diffuse;
    vec4 ambient;
    vec4 specular;
    vec4 attenuation;
    vec4 spotAngles;
};

layout(std140) uniform VertexUniforms
{
    mat4 world;
    mat4 view;
    mat4 projection;
    mat4 worldView;
    mat4 worldViewProj;
    mat4 normalMatrix;
    mat4 textureMatrices[4];
    uvec4 texCoordIndex;
    uvec4 texTransformFlags;
    vec4 viewport;
    vec4 materialDiffuse;
    vec4 materialAmbient;
    vec4 materialSpecular;
    vec4 materialEmissive;
    vec4 globalAmbient;
    uvec4 lightFlags;
    uvec4 materialSources;
    uvec4 fogFlags;
    vec4 fogParams;
    uvec4 miscFlags;
    vec4 extraParams;      // x=flipY (+1 or -1), y=fbWidth, z=fbHeight, w=unused
    vec4 clipPlanes[6];
    GLLight lights[8];
} u_vs;

out float gl_ClipDistance[6];
out vec4 v_color;
out vec4 v_specular;
out vec4 v_uv0;
out vec4 v_uv1;
out vec4 v_uv2;
out vec4 v_uv3;
out float v_fog;

void main()
{
    int vid = gl_VertexID;
    vec2 corner;
    vec2 uv;
    if (vid == 0 || vid == 5)
    {
        corner = vec2(-1.0, 1.0);
        uv = vec2(a_uvRect.x, a_uvRect.y);
    }
    else if (vid == 1)
    {
        corner = vec2(-1.0, -1.0);
        uv = vec2(a_uvRect.x, a_uvRect.w);
    }
    else if (vid == 2 || vid == 3)
    {
        corner = vec2(1.0, -1.0);
        uv = vec2(a_uvRect.z, a_uvRect.w);
    }
    else
    {
        corner = vec2(1.0, 1.0);
        uv = vec2(a_uvRect.z, a_uvRect.y);
    }

    vec4 cameraPos = vec4(
        a_center.x + corner.x * a_axes.x + corner.y * a_axes.z,
        a_center.y + corner.x * a_axes.y + corner.y * a_axes.w,
        a_center.z,
        1.0);
    vec4 clipPos = u_vs.projection * cameraPos;

    float hpW = (u_vs.extraParams.y > 0.0) ? u_vs.extraParams.y : u_vs.viewport.z;
    float hpH = (u_vs.extraParams.z > 0.0) ? u_vs.extraParams.z : u_vs.viewport.w;
    if (hpW > 0.0 && hpH > 0.0)
    {
        clipPos.x += clipPos.w / hpW;
        clipPos.y -= clipPos.w / hpH;
    }

    gl_Position = vec4(clipPos.x, clipPos.y * u_vs.extraParams.x, clipPos.z * 2.0 - clipPos.w, clipPos.w);
    gl_PointSize = 1.0;

    float fogFactor = 1.0;
    if (u_vs.fogFlags.x != 0u)
    {
        float dist = (u_vs.fogFlags.z != 0u) ? length(cameraPos.xyz) : abs(cameraPos.z);
        uint fogMode = u_vs.fogFlags.y;
        if (fogMode == 3u)
        {
            float fogStart = u_vs.fogParams.x;
            float fogEnd = u_vs.fogParams.y;
            fogFactor = (fogEnd == fogStart)
                ? ((dist <= fogEnd) ? 1.0 : 0.0)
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
        fogFactor = clamp(fogFactor, 0.0, 1.0);
    }

    for (int p = 0; p < 6; ++p)
    {
        if ((u_vs.miscFlags.y & (1u << p)) != 0u)
        {
            gl_ClipDistance[p] = dot(cameraPos, u_vs.clipPlanes[p]);
        }
        else
        {
            gl_ClipDistance[p] = 1.0;
        }
    }

    v_color = a_color.bgra;
    v_specular = vec4(0.0);
    v_uv0 = vec4(uv.x, uv.y, 0.0, 1.0);
    v_uv1 = vec4(0.0, 0.0, 0.0, 1.0);
    v_uv2 = vec4(0.0, 0.0, 0.0, 1.0);
    v_uv3 = vec4(0.0, 0.0, 0.0, 1.0);
    v_fog = fogFactor;
}
)GLSL";

const char *kPixelShaderSharedPreludeGlsl = R"GLSL(
#version 330 core
in vec4 v_color;
in vec4 v_specular;
in vec4 v_uv0;
in vec4 v_uv1;
in vec4 v_uv2;
in vec4 v_uv3;
in float v_fog;

uniform sampler2D u_tex0;
uniform sampler2D u_tex1;
uniform sampler2D u_tex2;
uniform sampler2D u_tex3;
uniform sampler2D u_gammaLut;

layout(std140) uniform CombinerUniforms
{
    uvec4 stages[6];        // 24 packed stage ops/args
    vec4 texture_factor;
    vec4 fog_color;
    uvec4 alpha_params;     // x=uintBitsToFloat(alpha_ref), y=alpha_func, z=alpha_test_enable, w=padding
    uvec4 shader_params;    // x=pixel_shader_mode, y=pixel_shader_texture_count, z=specular_enable, w=padding
    uvec4 color_arg0;
    uvec4 alpha_arg0;
    uvec4 ps_tex_flags;
    uvec4 gamma_flags;      // x=gammaEnable
    vec4 bump_mat[4];
    vec4 bump_lum[4];
} u_ps;

out vec4 frag_color;

float saturate(float x) { return clamp(x, 0.0, 1.0); }
vec3  saturate(vec3 x)  { return clamp(x, vec3(0.0), vec3(1.0)); }
vec4  saturate(vec4 x)  { return clamp(x, vec4(0.0), vec4(1.0)); }

vec2 resolve_stage_uv(vec4 uv, uint texFlags)
{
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

vec4 finalize_pixel_output(vec4 color, float fog)
{
#ifndef SAGE_DISABLE_ALPHA_TEST
    if (u_ps.alpha_params.z != 0u)
    {
        float alpha_ref = uintBitsToFloat(u_ps.alpha_params.x);
        if (!alpha_compare(color.a, alpha_ref, u_ps.alpha_params.y))
        {
            discard;
        }
    }
#endif
    vec3 fogged = mix(u_ps.fog_color.rgb, color.rgb, fog);
    if (u_ps.gamma_flags.x != 0u)
    {
        float r = textureLod(u_gammaLut, vec2(saturate(fogged.r), 0.5), 0.0).r;
        float g = textureLod(u_gammaLut, vec2(saturate(fogged.g), 0.5), 0.0).g;
        float b = textureLod(u_gammaLut, vec2(saturate(fogged.b), 0.5), 0.0).b;
        fogged = vec3(r, g, b);
    }
    return vec4(fogged, color.a);
}
)GLSL";

const char *kCombinerPixelBodyGlsl = R"GLSL(
vec4 texture_argument(uint selector, vec4 texture_color, vec4 diffuse, vec4 specular, vec4 current, vec4 tempReg)
{
    vec4 value;
    uint base = selector & 15u;
    if (base == 1u)      value = current;
    else if (base == 2u) value = texture_color;
    else if (base == 3u) value = u_ps.texture_factor;
    else if (base == 4u) value = specular;
    else if (base == 5u) value = tempReg;
    else                 value = diffuse;

    if ((selector & 32u) != 0u) value = vec4(value.a);
    if ((selector & 16u) != 0u) value = vec4(1.0) - value;
    return value;
}

vec3 combine_color(uint op, vec4 first, vec4 second, vec4 arg0, vec4 texture_color, vec4 diffuse, vec4 current)
{
    if (op == 2u)  return first.rgb;
    if (op == 3u)  return second.rgb;
    if (op == 5u)  return 2.0 * first.rgb * second.rgb;
    if (op == 6u)  return 4.0 * first.rgb * second.rgb;
    if (op == 7u)  return first.rgb + second.rgb;
    if (op == 8u)  return first.rgb + second.rgb - vec3(0.5);
    if (op == 9u)  return 2.0 * (first.rgb + second.rgb - vec3(0.5));
    if (op == 10u) return first.rgb - second.rgb;
    if (op == 11u) return first.rgb + second.rgb - first.rgb * second.rgb;
    if (op == 12u) return mix(second.rgb, first.rgb, diffuse.a);
    if (op == 13u) return mix(second.rgb, first.rgb, texture_color.a);
    if (op == 14u) return mix(second.rgb, first.rgb, u_ps.texture_factor.a);
    if (op == 15u) return first.rgb + second.rgb * (1.0 - first.a);
    if (op == 16u) return mix(second.rgb, first.rgb, current.a);
    if (op == 17u) return first.rgb * second.rgb; // PREMODULATE handles post-step
    if (op == 18u) return first.rgb + second.rgb * first.a;
    if (op == 19u) return first.rgb * second.a + second.rgb;
    if (op == 20u) return (1.0 - first.a) * second.rgb + first.rgb;
    if (op == 21u) return (1.0 - second.a) * first.rgb + second.rgb;
    if (op == 24u) { float d = 4.0 * dot(first.rgb - vec3(0.5), second.rgb - vec3(0.5)); return vec3(d); }
    if (op == 25u) return arg0.rgb + first.rgb * second.rgb;
    if (op == 26u) return mix(second.rgb, first.rgb, arg0.rgb);
    return first.rgb * second.rgb;
}

float combine_alpha(uint op, vec4 first, vec4 second, vec4 arg0, vec4 texture_color, vec4 diffuse, vec4 current)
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
    if (op == 14u) return mix(second.a, first.a, u_ps.texture_factor.a);
    if (op == 15u) return first.a + second.a * (1.0 - first.a);
    if (op == 16u) return mix(second.a, first.a, current.a);
    if (op == 18u) return first.a + second.a * first.a;
    if (op == 19u) return first.a * second.a + second.a;
    if (op == 20u) return (1.0 - first.a) * second.a + first.a;
    if (op == 21u) return (1.0 - second.a) * first.a + second.a;
    if (op == 24u) return 4.0 * dot(first.rgb - vec3(0.5), second.rgb - vec3(0.5));
    if (op == 25u) return arg0.a + first.a * second.a;
    if (op == 26u) return mix(second.a, first.a, arg0.a);
    return first.a * second.a;
}

vec4 apply_stage(vec4 current, vec4 tempReg, vec4 diffuse, vec4 specular, vec4 texture_color, uint color_op, uint color_arg1, uint color_arg2, uint color_arg0, uint alpha_op, uint alpha_arg1, uint alpha_arg2, uint alpha_arg0)
{
    if (color_op == 1u)
    {
        return current;
    }
    vec4 first        = texture_argument(color_arg1, texture_color, diffuse, specular, current, tempReg);
    vec4 second       = texture_argument(color_arg2, texture_color, diffuse, specular, current, tempReg);
    vec4 zeroColor    = texture_argument(color_arg0, texture_color, diffuse, specular, current, tempReg);
    vec4 alpha_first  = texture_argument(alpha_arg1, texture_color, diffuse, specular, current, tempReg);
    vec4 alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, specular, current, tempReg);
    vec4 alpha_zero   = texture_argument(alpha_arg0, texture_color, diffuse, specular, current, tempReg);
    return vec4(
        saturate(combine_color(color_op, first, second, zeroColor, texture_color, diffuse, current)),
        saturate(combine_alpha(alpha_op, alpha_first, alpha_second, alpha_zero, texture_color, diffuse, current))
    );
}

void main()
{
    uint psMode     = u_ps.shader_params.x;
    uint psTexCount = u_ps.shader_params.y;
    vec2 uv0 = resolve_stage_uv(v_uv0, u_ps.ps_tex_flags.x);
    vec2 uv1 = resolve_stage_uv(v_uv1, u_ps.ps_tex_flags.y);
    vec2 uv2 = resolve_stage_uv(v_uv2, u_ps.ps_tex_flags.z);
    vec2 uv3 = resolve_stage_uv(v_uv3, u_ps.ps_tex_flags.w);

    vec4 color = v_color;
    vec4 tempReg = vec4(0.0);
    if (psMode == 1u)
    {
        vec4 tex0 = texture(u_tex0, uv0);
        vec4 tex1 = texture(u_tex1, uv1);
        color = ((tex1 - tex0) * v_color.a + tex0) * v_color;
        if (psTexCount > 2u) color *= texture(u_tex2, uv2);
        if (psTexCount > 3u) color *= texture(u_tex3, uv3);
    }
    else if (psMode == 2u)
    {
        vec4 tex0 = texture(u_tex0, uv0);
        vec4 tex1 = texture(u_tex1, uv1);
        color = tex0 * tex1 * v_color;
        if (psTexCount > 2u) color *= texture(u_tex2, uv2);
        if (psTexCount > 3u) color *= texture(u_tex3, uv3);
    }
    else if (psMode == 3u)
    {
        vec4 tex1 = texture(u_tex1, uv1);
        color = tex1 * v_color;
        if (psTexCount > 2u) color *= texture(u_tex2, uv2);
        if (psTexCount > 3u) color *= texture(u_tex3, uv3);
    }
    else if (psMode == 4u)
    {
        vec4 tex0 = texture(u_tex0, uv0);
        vec4 tex1 = texture(u_tex1, uv1);
        vec4 tex2 = texture(u_tex2, uv2);
        color = tex0 * tex1 * tex2 * v_color;
    }
    else
    {
        vec2 bumpDelta = vec2(0.0);
        float bumpLumScale = 1.0;
        bool hasBumpPerturb = false;
        if (u_ps.stages[0].x != 1u)
        {
            vec4 tex0 = texture(u_tex0, uv0);
            if (u_ps.stages[0].x == 22u || u_ps.stages[0].x == 23u)
            {
                vec2 duv = tex0.xy * 2.0 - 1.0;
                bumpDelta = vec2(duv.x * u_ps.bump_mat[0].x + duv.y * u_ps.bump_mat[0].z,
                                 duv.x * u_ps.bump_mat[0].y + duv.y * u_ps.bump_mat[0].w);
                bumpLumScale = (u_ps.stages[0].x == 23u) ? saturate(tex0.z * u_ps.bump_lum[0].x + u_ps.bump_lum[0].y) : 1.0;
                hasBumpPerturb = true;
            }
            else
            {
                color = apply_stage(color, tempReg, v_color, v_specular, tex0,
                    u_ps.stages[0].x, u_ps.stages[0].y, u_ps.stages[0].z, u_ps.color_arg0.x,
                    u_ps.stages[0].w, u_ps.stages[1].x, u_ps.stages[1].y, u_ps.alpha_arg0.x);
            }
            if (u_ps.stages[1].z != 1u)
            {
                vec2 effUv1 = hasBumpPerturb ? (uv1 + bumpDelta) : uv1;
                vec4 tex1 = texture(u_tex1, effUv1);
                if (hasBumpPerturb)
                {
                    tex1.rgb *= bumpLumScale;
                    hasBumpPerturb = false;
                }
                if (u_ps.stages[1].z == 22u || u_ps.stages[1].z == 23u)
                {
                    vec2 duv = tex1.xy * 2.0 - 1.0;
                    bumpDelta = vec2(duv.x * u_ps.bump_mat[1].x + duv.y * u_ps.bump_mat[1].z,
                                     duv.x * u_ps.bump_mat[1].y + duv.y * u_ps.bump_mat[1].w);
                    bumpLumScale = (u_ps.stages[1].z == 23u) ? saturate(tex1.z * u_ps.bump_lum[1].x + u_ps.bump_lum[1].y) : 1.0;
                    hasBumpPerturb = true;
                }
                else
                {
                    color = apply_stage(color, tempReg, v_color, v_specular, tex1,
                        u_ps.stages[1].z, u_ps.stages[1].w, u_ps.stages[2].x, u_ps.color_arg0.y,
                        u_ps.stages[2].y, u_ps.stages[2].z, u_ps.stages[2].w, u_ps.alpha_arg0.y);
                }
                if (u_ps.stages[3].x != 1u)
                {
                    vec2 effUv2 = hasBumpPerturb ? (uv2 + bumpDelta) : uv2;
                    vec4 tex2 = texture(u_tex2, effUv2);
                    if (hasBumpPerturb)
                    {
                        tex2.rgb *= bumpLumScale;
                        hasBumpPerturb = false;
                    }
                    if (u_ps.stages[3].x == 22u || u_ps.stages[3].x == 23u)
                    {
                        vec2 duv = tex2.xy * 2.0 - 1.0;
                        bumpDelta = vec2(duv.x * u_ps.bump_mat[2].x + duv.y * u_ps.bump_mat[2].z,
                                         duv.x * u_ps.bump_mat[2].y + duv.y * u_ps.bump_mat[2].w);
                        bumpLumScale = (u_ps.stages[3].x == 23u) ? saturate(tex2.z * u_ps.bump_lum[2].x + u_ps.bump_lum[2].y) : 1.0;
                        hasBumpPerturb = true;
                    }
                    else
                    {
                        color = apply_stage(color, tempReg, v_color, v_specular, tex2,
                            u_ps.stages[3].x, u_ps.stages[3].y, u_ps.stages[3].z, u_ps.color_arg0.z,
                            u_ps.stages[3].w, u_ps.stages[4].x, u_ps.stages[4].y, u_ps.alpha_arg0.z);
                    }
                    if (u_ps.stages[4].z != 1u)
                    {
                        vec2 effUv3 = hasBumpPerturb ? (uv3 + bumpDelta) : uv3;
                        vec4 tex3 = texture(u_tex3, effUv3);
                        if (hasBumpPerturb)
                        {
                            tex3.rgb *= bumpLumScale;
                        }
                        color = apply_stage(color, tempReg, v_color, v_specular, tex3,
                            u_ps.stages[4].z, u_ps.stages[4].w, u_ps.stages[5].x, u_ps.color_arg0.w,
                            u_ps.stages[5].y, u_ps.stages[5].z, u_ps.stages[5].w, u_ps.alpha_arg0.w);
                    }
                }
            }
        }
    }

    if (psMode == 0u && u_ps.shader_params.z != 0u)
    {
        color.rgb = saturate(color.rgb + v_specular.rgb);
    }

    frag_color = finalize_pixel_output(color, v_fog);
}
)GLSL";

const std::string &getCombinerPixelShaderGlslStorage()
{
	static const std::string combined = std::string(kPixelShaderSharedPreludeGlsl) + kCombinerPixelBodyGlsl;
	return combined;
}

// GeneralsX @performance Mr. Meeseeks 27/12/2026 Specialized GLSL 330 Core combiner variants without discard.
const std::string &getCombinerNoDiscardFragGlslStorage()
{
	static const std::string combined = []() {
		const char *prelude = kPixelShaderSharedPreludeGlsl;
		const char *afterVersion = std::strstr(prelude, "#version 330 core");
		const char *body = afterVersion ? (afterVersion + std::strlen("#version 330 core")) : prelude;
		return std::string("#version 330 core\n#define SAGE_DISABLE_ALPHA_TEST 1\n") + body + kCombinerPixelBodyGlsl;
	}();
	return combined;
}

const char *kCombinerFastTex0ModFragGlsl = R"GLSL(#version 330 core
in vec4 v_color;
in vec4 v_specular;
in vec4 v_uv0;
in vec4 v_uv1;
in vec4 v_uv2;
in vec4 v_uv3;
in float v_fog;

uniform sampler2D u_tex0;

layout(std140) uniform CombinerUniforms
{
    uvec4 stages[6];
    vec4 texture_factor;
    vec4 fog_color;
    uvec4 alpha_params;
    uvec4 shader_params;
    uvec4 color_arg0;
    uvec4 alpha_arg0;
    uvec4 ps_tex_flags;
    uvec4 gamma_flags;
    vec4 bump_mat[4];
    vec4 bump_lum[4];
} u_ps;

out vec4 frag_color;

void main()
{
    vec4 color = clamp(texture(u_tex0, v_uv0.xy) * v_color, vec4(0.0), vec4(1.0));
    frag_color = vec4(mix(u_ps.fog_color.rgb, color.rgb, v_fog), color.a);
}
)GLSL";

const char *kCombinerFastDiffuseFragGlsl = R"GLSL(#version 330 core
in vec4 v_color;
in vec4 v_specular;
in vec4 v_uv0;
in vec4 v_uv1;
in vec4 v_uv2;
in vec4 v_uv3;
in float v_fog;

layout(std140) uniform CombinerUniforms
{
    uvec4 stages[6];
    vec4 texture_factor;
    vec4 fog_color;
    uvec4 alpha_params;
    uvec4 shader_params;
    uvec4 color_arg0;
    uvec4 alpha_arg0;
    uvec4 ps_tex_flags;
    uvec4 gamma_flags;
    vec4 bump_mat[4];
    vec4 bump_lum[4];
} u_ps;

out vec4 frag_color;

void main()
{
    vec4 color = clamp(v_color, vec4(0.0), vec4(1.0));
    frag_color = vec4(mix(u_ps.fog_color.rgb, color.rgb, v_fog), color.a);
}
)GLSL";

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
			base = (idx < 6u) ? ("r" + std::to_string(idx)) : "vec4(0.0)";
			break;
		case 1u: // D3DSPR_INPUT (v0, v1)
			base = (idx == 0u) ? "v_color" : ((idx == 1u) ? "v_specular" : "vec4(0.0)");
			break;
		case 2u: // D3DSPR_CONST (c0..c7)
			base = (idx < 8u) ? ("ps_c[" + std::to_string(idx) + "]") : "vec4(0.0)";
			break;
		case 3u: // D3DSPR_TEXTURE
			if (isPs14)
			{
				base = (idx < 4u) ? ("vec4(resolve_stage_uv(v_uv" + std::to_string(idx) + ", u_ps.ps_tex_flags[" + std::to_string(idx) + "]), 0.0, 1.0)") : "vec4(0.0,0.0,0.0,1.0)";
			}
			else
			{
				base = (idx < 4u) ? ("t" + std::to_string(idx)) : "vec4(0.0)";
			}
			break;
		default:
			base = "vec4(0.0)";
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
		case 9u:  return "vec4(" + expr + ".xy / max(abs(" + expr + ".z), 1.0e-6), " + expr + ".z, " + expr + ".w)";
		case 10u: return "vec4(" + expr + ".xy / max(abs(" + expr + ".w), 1.0e-6), " + expr + ".z, " + expr + ".w)";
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

GLVertexUniformBlock packVertexUniformBlock(
	const RHI::GfxVertexUniforms &src,
	uint32_t fvfFlags,
	bool flipY,
	float fbWidth,
	float fbHeight)
{
	// GeneralsX @performance Mr. Meeseeks 25/12/2026 Skip unused matrices/materials/lights for XYZRHW and unlit draws while preserving zero-init for deterministic memcmp
	GLVertexUniformBlock dst;
	const bool preTransformed = (fvfFlags & kGLFvfFlag_PreTransformed) != 0u;

	std::memcpy(dst.viewport, src.viewport, sizeof(dst.viewport));
	std::memcpy(dst.texCoordIndex, src.texCoordIndex, sizeof(dst.texCoordIndex));

	dst.fogFlags[0] = src.fogEnable;
	dst.fogFlags[1] = src.fogVertexMode;
	dst.fogFlags[2] = src.rangeFogEnable;
	dst.fogFlags[3] = fvfFlags;

	dst.extraParams[0] = flipY ? -1.0f : 1.0f;
	dst.extraParams[1] = fbWidth;
	dst.extraParams[2] = fbHeight;
	dst.extraParams[3] = 0.0f;

	if (preTransformed)
	{
		return dst;
	}

	std::memcpy(dst.world, src.world, sizeof(dst.world));
	std::memcpy(dst.view, src.view, sizeof(dst.view));
	std::memcpy(dst.projection, src.projection, sizeof(dst.projection));
	std::memcpy(dst.worldView, src.worldView, sizeof(dst.worldView));
	std::memcpy(dst.worldViewProj, src.worldViewProj, sizeof(dst.worldViewProj));
	std::memcpy(dst.normalMatrix, src.normalMatrix, sizeof(dst.normalMatrix));
	std::memcpy(dst.textureMatrices, src.textureMatrices, sizeof(dst.textureMatrices));
	std::memcpy(dst.texTransformFlags, src.texTransformFlags, sizeof(dst.texTransformFlags));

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

	dst.lightFlags[0] = src.lightingEnable;
	dst.lightFlags[2] = src.normalizeNormals;

	if (src.lightingEnable != 0u)
	{
		std::memcpy(dst.materialDiffuse, src.materialDiffuse, sizeof(dst.materialDiffuse));
		std::memcpy(dst.materialAmbient, src.materialAmbient, sizeof(dst.materialAmbient));
		std::memcpy(dst.materialSpecular, src.materialSpecular, sizeof(dst.materialSpecular));
		std::memcpy(dst.materialEmissive, src.materialEmissive, sizeof(dst.materialEmissive));
		std::memcpy(dst.globalAmbient, src.globalAmbient, sizeof(dst.globalAmbient));

		dst.lightFlags[1] = src.colorVertex;
		dst.lightFlags[3] = src.specularEnable;

		dst.materialSources[0] = src.diffuseSource;
		dst.materialSources[1] = src.ambientSource;
		dst.materialSources[2] = src.emissiveSource;
		dst.materialSources[3] = src.specularSource;

		for (size_t i = 0; i < 8; ++i)
		{
			const RHI::GfxLightData &lightSrc = src.lights[i];
			GLLightBlock &lightDst = dst.lights[i];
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

	return dst;
}

GLCombinerUniformBlock packGLCombinerUniformBlock(const RHI::GfxDrawBindings &bindings, bool gammaEnable)
{
	GLCombinerUniformBlock dst;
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

GLuint compileGLShaderStage(const GLFunctionTable &gl, GLenum type, const char *source, const char *label, std::string &outError)
{
	GLuint shader = gl.CreateShader(type);
	if (!shader)
	{
		outError = std::string("glCreateShader failed for ") + (label ? label : "unknown");
		return 0;
	}
	gl.ShaderSource(shader, 1, &source, nullptr);
	gl.CompileShader(shader);

	GLint compiled = 0;
	gl.GetShaderiv(shader, kGL_COMPILE_STATUS, &compiled);
	if (!compiled)
	{
		GLint logLength = 0;
		gl.GetShaderiv(shader, kGL_INFO_LOG_LENGTH, &logLength);
		std::string log(static_cast<size_t>(logLength > 1 ? logLength : 1), '\0');
		gl.GetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
		outError = std::string("GLSL compile error (") + (label ? label : "unknown") + "): " + log.c_str();
		gl.DeleteShader(shader);
		return 0;
	}
	return shader;
}

GLuint linkGLProgramPair(const GLFunctionTable &gl, GLuint vertShader, GLuint fragShader, const char *label, std::string &outError)
{
	if (!vertShader || !fragShader)
	{
		outError = "Invalid shader stage handle for linkGLProgramPair";
		return 0;
	}
	GLuint program = gl.CreateProgram();
	if (!program)
	{
		outError = std::string("glCreateProgram failed for ") + (label ? label : "unknown");
		return 0;
	}
	gl.AttachShader(program, vertShader);
	gl.AttachShader(program, fragShader);
	gl.LinkProgram(program);

	GLint linked = 0;
	gl.GetProgramiv(program, kGL_LINK_STATUS, &linked);
	if (!linked)
	{
		GLint logLength = 0;
		gl.GetProgramiv(program, kGL_INFO_LOG_LENGTH, &logLength);
		std::string log(static_cast<size_t>(logLength > 1 ? logLength : 1), '\0');
		gl.GetProgramInfoLog(program, static_cast<GLsizei>(log.size()), nullptr, log.data());
		outError = std::string("GLSL link error (") + (label ? label : "unknown") + "): " + log.c_str();
		gl.DeleteProgram(program);
		return 0;
	}

	gl.UseProgram(program);
	const char *texUniforms[4] = { "u_tex0", "u_tex1", "u_tex2", "u_tex3" };
	for (GLint unit = 0; unit < 4; ++unit)
	{
		const GLint loc = gl.GetUniformLocation(program, texUniforms[unit]);
		if (loc >= 0)
		{
			gl.Uniform1i(loc, unit);
		}
	}
	const GLint gammaLoc = gl.GetUniformLocation(program, "u_gammaLut");
	if (gammaLoc >= 0)
	{
		gl.Uniform1i(gammaLoc, 4);
	}

	const GLuint vertexBlock = gl.GetUniformBlockIndex(program, "VertexUniforms");
	if (vertexBlock != kGL_INVALID_INDEX)
	{
		gl.UniformBlockBinding(program, vertexBlock, 0u);
	}
	const GLuint combinerBlock = gl.GetUniformBlockIndex(program, "CombinerUniforms");
	if (combinerBlock != kGL_INVALID_INDEX)
	{
		gl.UniformBlockBinding(program, combinerBlock, 1u);
	}
	const GLuint vsCustomBlock = gl.GetUniformBlockIndex(program, "VsCustomConstants");
	if (vsCustomBlock != kGL_INVALID_INDEX)
	{
		gl.UniformBlockBinding(program, vsCustomBlock, 2u);
	}
	const GLuint psConstBlock = gl.GetUniformBlockIndex(program, "PsConstants");
	if (psConstBlock != kGL_INVALID_INDEX)
	{
		gl.UniformBlockBinding(program, psConstBlock, 3u);
	}
	gl.UseProgram(0);
	return program;
}

bool translateD3D8PixelShaderToGlsl(const uint32_t *bytecode, uint32_t dwordCount, std::string &outGlsl, std::string *outError)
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
	ss << kPixelShaderSharedPreludeGlsl << "\n";
	ss << "layout(std140) uniform PsConstants\n{\n    vec4 psConst[8];\n} u_psConsts;\n\n";
	ss << "void main()\n{\n";
	ss << "    vec4 ps_c[8];\n";
	ss << "    for (int i = 0; i < 8; ++i) ps_c[i] = u_psConsts.psConst[i];\n";
	ss << "    vec4 r0 = vec4(0.0, 0.0, 0.0, 1.0);\n";
	ss << "    vec4 r1 = vec4(0.0);\n";
	ss << "    vec4 r2 = vec4(0.0);\n";
	ss << "    vec4 r3 = vec4(0.0);\n";
	ss << "    vec4 r4 = vec4(0.0);\n";
	ss << "    vec4 r5 = vec4(0.0);\n";
	ss << "    vec4 t0 = vec4(resolve_stage_uv(v_uv0, u_ps.ps_tex_flags.x), 0.0, 1.0);\n";
	ss << "    vec4 t1 = vec4(resolve_stage_uv(v_uv1, u_ps.ps_tex_flags.y), 0.0, 1.0);\n";
	ss << "    vec4 t2 = vec4(resolve_stage_uv(v_uv2, u_ps.ps_tex_flags.z), 0.0, 1.0);\n";
	ss << "    vec4 t3 = vec4(resolve_stage_uv(v_uv3, u_ps.ps_tex_flags.w), 0.0, 1.0);\n";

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
				ss << "    ps_c[" << inst.defIdx << "] = vec4("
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
			return "texture(u_tex" + std::to_string(stage) + ", " + coordExpr + ")";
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
				ss << "    t" << dstRegIdx << " = vec4(resolve_stage_uv(v_uv" << dstRegIdx
				   << ", u_ps.ps_tex_flags[" << dstRegIdx << "]), 0.0, 1.0);\n";
			}
			continue;
		}
		if (inst.op == 65u /* TEXKILL */)
		{
			ss << "    if (any(lessThan(" << dstName << ".xyz, vec3(0.0)))) discard;\n";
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
				const std::string uvExpr = "resolve_stage_uv(v_uv" + std::to_string(dstRegIdx)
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
				ss << "        vec4 _bump = " << bump << ";\n";
				ss << "        vec2 _duv = _bump.xy * 2.0 - 1.0;\n";
				ss << "        vec2 _uv = resolve_stage_uv(v_uv" << sIdx << ", u_ps.ps_tex_flags[" << sIdx << "]) + vec2(_duv.x * u_ps.bump_mat[" << sIdx << "].x + _duv.y * u_ps.bump_mat[" << sIdx << "].z, _duv.x * u_ps.bump_mat[" << sIdx << "].y + _duv.y * u_ps.bump_mat[" << sIdx << "].w);\n";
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
			return sIdx < inst.srcs.size() ? formatSourceRegister(inst.srcs[sIdx], isPs14) : "vec4(0.0)";
		};
		switch (inst.op)
		{
			case 1u:  rhs = arg(0); break;
			case 2u:  rhs = "(" + arg(0) + " + " + arg(1) + ")"; break;
			case 3u:  rhs = "(" + arg(0) + " - " + arg(1) + ")"; break;
			case 4u:  rhs = "(" + arg(0) + " * " + arg(1) + " + " + arg(2) + ")"; break;
			case 5u:  rhs = "(" + arg(0) + " * " + arg(1) + ")"; break;
			case 8u:  rhs = "vec4(dot((" + arg(0) + ").xyz, (" + arg(1) + ").xyz))"; break;
			case 9u:  rhs = "vec4(dot(" + arg(0) + ", " + arg(1) + "))"; break;
			case 18u: rhs = "mix(" + arg(2) + ", " + arg(1) + ", " + arg(0) + ")"; break;
			case 80u: rhs = "mix(" + arg(2) + ", " + arg(1) + ", greaterThan(vec4(" + arg(0) + "), vec4(0.5)))"; break;
			case 88u: rhs = "mix(" + arg(2) + ", " + arg(1) + ", greaterThanEqual(vec4(" + arg(0) + "), vec4(0.0)))"; break;
			default:
				if (outError) *outError = "unsupported ps opcode " + std::to_string(inst.op);
				return false;
		}

		const std::string modded = applyResultModifiers(inst.dst, rhs);
		const bool nextCoissue = (idx + 1u < parsed.size()) && parsed[idx + 1u].coissue;
		if (inst.coissue || nextCoissue)
		{
			const std::string tmp = "co_tmp_" + std::to_string(tempSeq++);
			ss << "    vec4 " << tmp << " = " << modded << ";\n";
			pendingWrites.push_back({ tmp, dstName, writeMask });
		}
		else
		{
			ss << "    " << dstName << "." << writeMask << " = vec4(" << modded << ")." << writeMask << ";\n";
		}
	}
	flushPending();

	ss << "    r0 = saturate(r0);\n";
	ss << "    frag_color = finalize_pixel_output(r0, v_fog);\n";
	ss << "}\n";
	outGlsl = ss.str();
	return true;
}

bool translateD3D8VertexShaderToGlsl(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount,
	std::string &outGlsl,
	std::vector<GLVsInputElement> &outInputs,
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
		std::string base = "vec4(0.0)";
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
				base = "u_vsCustom.vsConst[clamp(int(floor(a0.x + 0.5)) + " + std::to_string(idx + constOffset) + ", 0, 95)]";
			}
			else
			{
				const uint32_t cIdx = idx + constOffset;
				base = (cIdx < 96u) ? ("u_vsCustom.vsConst[" + std::to_string(cIdx) + "]") : "vec4(0.0)";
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
	ss << "#version 330 core\n";
	if (outInputs.empty())
	{
		ss << "layout(location = 0) in vec4 a_v0;\n";
	}
	else
	{
		for (const auto &el : outInputs)
		{
			ss << "layout(location = " << el.semanticIndex << ") in vec4 a_v" << el.semanticIndex << ";\n";
		}
	}
	ss << "\nlayout(std140) uniform VsCustomConstants\n{\n"
	   << "    vec4 vsConst[96];\n"
	   << "    vec4 viewport;\n"
	   << "    uvec4 flags;\n"
	   << "    vec4 extraParams;\n"
	   << "} u_vsCustom;\n\n";
	ss << "out vec4 v_color;\n"
	   << "out vec4 v_specular;\n"
	   << "out vec4 v_uv0;\n"
	   << "out vec4 v_uv1;\n"
	   << "out vec4 v_uv2;\n"
	   << "out vec4 v_uv3;\n"
	   << "out float v_fog;\n"
	   << "out float gl_ClipDistance[6];\n\n";
	ss << "void main()\n{\n";
	for (const auto &el : outInputs)
	{
		if (el.dataType == 4u /* D3DCOLOR BGRA normalized */)
		{
			ss << "    vec4 v" << el.semanticIndex << " = a_v" << el.semanticIndex << ".zyxw;\n";
		}
		else if (el.dataType == 6u /* SHORT2 */)
		{
			ss << "    vec4 v" << el.semanticIndex << " = vec4(a_v" << el.semanticIndex << ".xy, 0.0, 1.0);\n";
		}
		else
		{
			ss << "    vec4 v" << el.semanticIndex << " = a_v" << el.semanticIndex << ";\n";
		}
	}
	for (uint32_t r = 0u; r < 12u; ++r)
	{
		ss << "    vec4 r" << r << " = vec4(0.0);\n";
	}
	ss << "    vec4 a0 = vec4(0.0);\n"
	   << "    vec4 oPos = vec4(0.0, 0.0, 0.0, 1.0);\n"
	   << "    vec4 oFog = vec4(1.0);\n"
	   << "    vec4 oPts = vec4(1.0);\n"
	   << "    vec4 oD0 = vec4(1.0);\n"
	   << "    vec4 oD1 = vec4(0.0);\n";
	for (uint32_t t = 0u; t < 8u; ++t)
	{
		ss << "    vec4 oT" << t << " = vec4(0.0, 0.0, 0.0, 1.0);\n";
	}
	ss << "    vec4 vs_discard_out = vec4(0.0);\n";

	bool wroteFog = false;
	for (const VsInst &inst : parsed)
	{
		const std::string dstName = formatVsDest(inst.dst, wroteFog);
		const uint32_t maskBits = (inst.dst >> 16) & 0xFu;
		const std::string writeMask = formatWriteMask(maskBits);
		auto arg = [&](size_t idx, uint32_t off = 0u) -> std::string {
			return idx < inst.srcs.size() ? formatVsSource(inst.srcs[idx], off) : "vec4(0.0)";
		};

		if (inst.op >= 20u && inst.op <= 24u) // M4x4..M3x2
		{
			const uint32_t rows = (inst.op == 20u || inst.op == 22u) ? 4u : (inst.op == 24u ? 2u : 3u);
			const uint32_t cols = (inst.op == 20u || inst.op == 21u) ? 4u : 3u;
			static constexpr char kCh[4] = { 'x', 'y', 'z', 'w' };
			ss << "    {\n        vec4 _v = " << arg(0) << ";\n";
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
			case 6u:  rhs = "{ float _d = (" + arg(0) + ").w; float _r = (abs(_d) > 1.0e-20) ? (1.0 / _d) : ((_d < 0.0) ? -1.0e20 : 1.0e20); " + dstName + "." + writeMask + " = vec4(_r)." + writeMask + "; }"; break;
			case 7u:  rhs = "{ float _a = abs((" + arg(0) + ").w); float _r = (_a > 1.0e-20) ? inversesqrt(_a) : 1.0e20; " + dstName + "." + writeMask + " = vec4(_r)." + writeMask + "; }"; break;
			case 8u:  rhs = "vec4(dot((" + arg(0) + ").xyz, (" + arg(1) + ").xyz))"; break;
			case 9u:  rhs = "vec4(dot(" + arg(0) + ", " + arg(1) + "))"; break;
			case 10u: rhs = "min(" + arg(0) + ", " + arg(1) + ")"; break;
			case 11u: rhs = "max(" + arg(0) + ", " + arg(1) + ")"; break;
			case 12u: rhs = "mix(vec4(0.0), vec4(1.0), lessThan(" + arg(0) + ", " + arg(1) + "))"; break;
			case 13u: rhs = "mix(vec4(0.0), vec4(1.0), greaterThanEqual(" + arg(0) + ", " + arg(1) + "))"; break;
			case 14u:
			case 78u:
				rhs = "{ float _w = (" + arg(0) + ").w; float _fl = floor(_w); vec4 _e = vec4(exp2(_fl), _w - _fl, exp2(_w), 1.0); " + dstName + "." + writeMask + " = _e." + writeMask + "; }";
				break;
			case 15u:
			case 79u:
				rhs = "{ float _v = abs((" + arg(0) + ").w); vec4 _l = (_v > 1.0e-20) ? vec4(floor(log2(_v)), _v / exp2(floor(log2(_v))), log2(_v), 1.0) : vec4(-1.0e20, 1.0, -1.0e20, 1.0); " + dstName + "." + writeMask + " = _l." + writeMask + "; }";
				break;
			case 16u:
				rhs = "{ vec4 _s = " + arg(0) + "; float _p = clamp(_s.w, -127.9961, 127.9961); vec4 _lt = vec4(1.0, max(_s.x, 0.0), (_s.x > 0.0 && _s.y > 0.0) ? pow(_s.y, _p) : 0.0, 1.0); " + dstName + "." + writeMask + " = _lt." + writeMask + "; }";
				break;
			case 17u:
				rhs = "{ vec4 _a = " + arg(0) + "; vec4 _b = " + arg(1) + "; vec4 _ds = vec4(1.0, _a.y * _b.y, _a.z, _b.w); " + dstName + "." + writeMask + " = _ds." + writeMask + "; }";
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
			ss << "    " << dstName << "." << writeMask << " = vec4(" << rhs << ")." << writeMask << ";\n";
		}
	}

	ss << "    float _hpW = (u_vsCustom.extraParams.y > 0.0) ? u_vsCustom.extraParams.y : u_vsCustom.viewport.z;\n"
	   << "    float _hpH = (u_vsCustom.extraParams.z > 0.0) ? u_vsCustom.extraParams.z : u_vsCustom.viewport.w;\n"
	   << "    if (_hpW > 0.0 && _hpH > 0.0)\n    {\n"
	   << "        oPos.x += oPos.w / _hpW;\n"
	   << "        oPos.y -= oPos.w / _hpH;\n    }\n"
	   << "    gl_Position = vec4(oPos.x, oPos.y * u_vsCustom.extraParams.x, oPos.z * 2.0 - oPos.w, oPos.w);\n"
	   << "    gl_PointSize = max(1.0, oPts.x);\n"
	   << "    for (int p = 0; p < 6; ++p) gl_ClipDistance[p] = 1.0;\n"
	   << "    v_color = clamp(oD0, vec4(0.0), vec4(1.0));\n"
	   << "    v_specular = clamp(oD1, vec4(0.0), vec4(1.0));\n"
	   << "    v_uv0 = oT0;\n"
	   << "    v_uv1 = oT1;\n"
	   << "    v_uv2 = oT2;\n"
	   << "    v_uv3 = oT3;\n"
	   << "    v_fog = " << (wroteFog ? "((u_vsCustom.flags.x != 0u) ? clamp(oFog.x, 0.0, 1.0) : 1.0)" : "1.0") << ";\n"
	   << "}\n";
	outGlsl = ss.str();
	return true;
}

const char *getFixedFunctionInstancedVertexShaderGlsl()
{
	return kFixedFunctionInstancedVertexShader;
}

const char *getFixedFunctionBillboardVertexShaderGlsl()
{
	return kFixedFunctionBillboardVertexShader;
}

const char *getCombinerNoDiscardFragGlsl()
{
	return getCombinerNoDiscardFragGlslStorage().c_str();
}

const char *getCombinerFastTex0ModFragGlsl()
{
	return kCombinerFastTex0ModFragGlsl;
}

const char *getCombinerFastDiffuseFragGlsl()
{
	return kCombinerFastDiffuseFragGlsl;
}

bool createGLShaderPrograms(const GLFunctionTable &gl, GLShaderPrograms &outPrograms, std::string &outError)
{
	destroyGLShaderPrograms(gl, outPrograms);

	outPrograms.combinerFrag = compileGLShaderStage(
		gl,
		kGL_FRAGMENT_SHADER,
		getCombinerPixelShaderGlslStorage().c_str(),
		"SharedFragment",
		outError);
	if (!outPrograms.combinerFrag)
	{
		return false;
	}

	outPrograms.canonicalVert = compileGLShaderStage(gl, kGL_VERTEX_SHADER, kCanonicalVertexShader, "CanonicalVertex", outError);
	if (!outPrograms.canonicalVert)
	{
		destroyGLShaderPrograms(gl, outPrograms);
		return false;
	}

	outPrograms.ffpVert = compileGLShaderStage(gl, kGL_VERTEX_SHADER, kFixedFunctionVertexShader, "FixedFunctionVertex", outError);
	if (!outPrograms.ffpVert)
	{
		destroyGLShaderPrograms(gl, outPrograms);
		return false;
	}

	outPrograms.canonicalProgram = linkGLProgramPair(gl, outPrograms.canonicalVert, outPrograms.combinerFrag, "CanonicalProgram", outError);
	if (!outPrograms.canonicalProgram)
	{
		destroyGLShaderPrograms(gl, outPrograms);
		return false;
	}
	outPrograms.canonicalFlipYLoc = gl.GetUniformLocation(outPrograms.canonicalProgram, "u_flipY");

	outPrograms.ffpProgram = linkGLProgramPair(gl, outPrograms.ffpVert, outPrograms.combinerFrag, "FixedFunctionProgram", outError);
	if (!outPrograms.ffpProgram)
	{
		destroyGLShaderPrograms(gl, outPrograms);
		return false;
	}

	// GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Keep legacy GL programs usable if optional instanced/billboard shaders fail.
	std::string optionalErr;
	outPrograms.ffpInstancedVert = compileGLShaderStage(gl, kGL_VERTEX_SHADER, kFixedFunctionInstancedVertexShader, "FixedFunctionInstancedVertex", optionalErr);
	if (outPrograms.ffpInstancedVert)
	{
		outPrograms.ffpInstancedProgram = linkGLProgramPair(gl, outPrograms.ffpInstancedVert, outPrograms.combinerFrag, "FixedFunctionInstancedProgram", optionalErr);
	}
	if (!outPrograms.ffpInstancedProgram)
	{
		fprintf(stderr, "[GeneralsX/OpenGL] Optional instanced shader unavailable, falling back to non-instanced path: %s\n", optionalErr.c_str());
		fflush(stderr);
		if (outPrograms.ffpInstancedVert && gl.DeleteShader)
		{
			gl.DeleteShader(outPrograms.ffpInstancedVert);
		}
		outPrograms.ffpInstancedVert = 0;
		outPrograms.ffpInstancedProgram = 0;
	}

	optionalErr.clear();
	outPrograms.ffpBillboardVert = compileGLShaderStage(gl, kGL_VERTEX_SHADER, kFixedFunctionBillboardVertexShader, "FixedFunctionBillboardVertex", optionalErr);
	if (outPrograms.ffpBillboardVert)
	{
		outPrograms.ffpBillboardProgram = linkGLProgramPair(gl, outPrograms.ffpBillboardVert, outPrograms.combinerFrag, "FixedFunctionBillboardProgram", optionalErr);
	}
	if (!outPrograms.ffpBillboardProgram)
	{
		fprintf(stderr, "[GeneralsX/OpenGL] Optional billboard shader unavailable, falling back to CPU particles: %s\n", optionalErr.c_str());
		fflush(stderr);
		if (outPrograms.ffpBillboardVert && gl.DeleteShader)
		{
			gl.DeleteShader(outPrograms.ffpBillboardVert);
		}
		outPrograms.ffpBillboardVert = 0;
		outPrograms.ffpBillboardProgram = 0;
	}

	// GeneralsX @performance Mr. Meeseeks 27/12/2026 Compile optional specialized fragment stages; keep legacy programs usable on failure.
	auto compileOptionalFrag = [&](const char *src, const char *label, GLuint &outFrag) {
		optionalErr.clear();
		outFrag = compileGLShaderStage(gl, kGL_FRAGMENT_SHADER, src, label, optionalErr);
		if (!outFrag)
		{
			fprintf(stderr, "[GeneralsX/OpenGL] Optional %s shader unavailable, using fallback: %s\n", label, optionalErr.c_str());
			fflush(stderr);
		}
	};
	compileOptionalFrag(getCombinerNoDiscardFragGlsl(), "CombinerNoDiscardFrag", outPrograms.combinerNoDiscardFrag);
	compileOptionalFrag(getCombinerFastTex0ModFragGlsl(), "CombinerFastTex0ModFrag", outPrograms.combinerFastTex0ModFrag);
	compileOptionalFrag(getCombinerFastDiffuseFragGlsl(), "CombinerFastDiffuseFrag", outPrograms.combinerFastDiffuseFrag);

	outPrograms.canonicalVariantPrograms[0] = outPrograms.canonicalProgram;
	outPrograms.canonicalVariantFlipYLoc[0] = outPrograms.canonicalFlipYLoc;
	outPrograms.canonicalVariantAttempted[0] = true;
	outPrograms.ffpVariantPrograms[0][0] = outPrograms.ffpProgram;
	outPrograms.ffpVariantAttempted[0][0] = true;
	outPrograms.ffpVariantPrograms[1][0] = outPrograms.ffpInstancedProgram;
	outPrograms.ffpVariantAttempted[1][0] = true;
	outPrograms.ffpVariantPrograms[2][0] = outPrograms.ffpBillboardProgram;
	outPrograms.ffpVariantAttempted[2][0] = true;

	return true;
}

void destroyGLShaderPrograms(const GLFunctionTable &gl, GLShaderPrograms &programs)
{
	if (gl.DeleteProgram)
	{
		for (int v = 1; v < 4; ++v)
		{
			if (programs.canonicalVariantPrograms[v])
			{
				gl.DeleteProgram(programs.canonicalVariantPrograms[v]);
			}
			for (int m = 0; m < 3; ++m)
			{
				if (programs.ffpVariantPrograms[m][v])
				{
					gl.DeleteProgram(programs.ffpVariantPrograms[m][v]);
				}
			}
		}
	}
	if (programs.canonicalProgram && gl.DeleteProgram)
	{
		gl.DeleteProgram(programs.canonicalProgram);
	}
	if (programs.ffpProgram && gl.DeleteProgram)
	{
		gl.DeleteProgram(programs.ffpProgram);
	}
	if (programs.ffpInstancedProgram && gl.DeleteProgram)
	{
		gl.DeleteProgram(programs.ffpInstancedProgram);
	}
	if (programs.ffpBillboardProgram && gl.DeleteProgram)
	{
		gl.DeleteProgram(programs.ffpBillboardProgram);
	}
	if (programs.canonicalVert && gl.DeleteShader)
	{
		gl.DeleteShader(programs.canonicalVert);
	}
	if (programs.ffpVert && gl.DeleteShader)
	{
		gl.DeleteShader(programs.ffpVert);
	}
	if (programs.ffpInstancedVert && gl.DeleteShader)
	{
		gl.DeleteShader(programs.ffpInstancedVert);
	}
	if (programs.ffpBillboardVert && gl.DeleteShader)
	{
		gl.DeleteShader(programs.ffpBillboardVert);
	}
	if (programs.combinerFrag && gl.DeleteShader)
	{
		gl.DeleteShader(programs.combinerFrag);
	}
	if (programs.combinerNoDiscardFrag && gl.DeleteShader)
	{
		gl.DeleteShader(programs.combinerNoDiscardFrag);
	}
	if (programs.combinerFastTex0ModFrag && gl.DeleteShader)
	{
		gl.DeleteShader(programs.combinerFastTex0ModFrag);
	}
	if (programs.combinerFastDiffuseFrag && gl.DeleteShader)
	{
		gl.DeleteShader(programs.combinerFastDiffuseFrag);
	}
	programs = {};
}

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
