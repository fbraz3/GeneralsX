#version 450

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

struct VkLight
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

layout(set = 0, binding = 0, std140) uniform VertexUniforms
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
    vec4 fogParams;        // x=fogStart, y=fogEnd, z=fogDensity, w=unused
    VkLight lights[8];
} u_vs;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv0;
layout(location = 2) out vec2 v_uv1;
layout(location = 3) out vec2 v_uv2;
layout(location = 4) out vec2 v_uv3;
layout(location = 5) out float v_fog;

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

vec2 computeStageUV(uint stage, bool preTransformed, vec4 cameraPos, uint coordIndex, uint transformFlags)
{
    uint genMode = coordIndex & 0xffff0000u;
    vec4 coords;
    // D3DTSS_TCI_CAMERASPACEPOSITION == 0x00020000u
    if (!preTransformed && genMode == 0x00020000u)
    {
        coords = cameraPos;
    }
    else
    {
        coords = fetchTexCoord(coordIndex & 0xffffu);
        coords.zw = vec2(0.0, 1.0);
    }
    if (!preTransformed && (transformFlags & 0xffu) != 0u)
    {
        coords = u_vs.textureMatrices[stage] * coords;
    }
    return coords.xy;
}

void main()
{
    uint fvfFlags = u_vs.fogFlags.w;
    bool preTransformed = (fvfFlags & 1u) != 0u;
    bool hasNormal      = (fvfFlags & 2u) != 0u;
    bool hasDiffuse     = (fvfFlags & 4u) != 0u;
    bool hasSpecular    = (fvfFlags & 8u) != 0u;

    vec4 localPos = vec4(a_position.xyz, 1.0);
    // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 a_instRow0..2 carry CPU-premultiplied worldView rows; reuse u_vs.worldView 4th row for bit-exact depth parity with ffp.vert.
    mat4 instWorldView = mat4(
        vec4(a_instRow0.x, a_instRow1.x, a_instRow2.x, u_vs.worldView[0].w),
        vec4(a_instRow0.y, a_instRow1.y, a_instRow2.y, u_vs.worldView[1].w),
        vec4(a_instRow0.z, a_instRow1.z, a_instRow2.z, u_vs.worldView[2].w),
        vec4(a_instRow0.w, a_instRow1.w, a_instRow2.w, u_vs.worldView[3].w));
    vec4 cameraPos = instWorldView * localPos;
    vec4 clipPos = u_vs.projection * cameraPos;

    if (u_vs.viewport.z > 0.0 && u_vs.viewport.w > 0.0)
    {
        clipPos.x += clipPos.w / u_vs.viewport.z;
        clipPos.y -= clipPos.w / u_vs.viewport.w;
    }

    gl_Position = vec4(clipPos.x, -clipPos.y, clipPos.z, clipPos.w);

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

    vec4 outColor = diffuseColor;
    if (!preTransformed && hasNormal && u_vs.lightFlags.x != 0u)
    {
        vec3 r0 = a_instRow0.xyz;
        vec3 r1 = a_instRow1.xyz;
        vec3 r2 = a_instRow2.xyz;
        vec3 cf0 = cross(r1, r2);
        vec3 cf1 = cross(r2, r0);
        vec3 cf2 = cross(r0, r1);
        // GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Match D3D8Frontend singular normal-matrix threshold and identity fallback.
        float det = dot(r0, cf0);
        vec3 camNormal;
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
        if (u_vs.lightFlags.z != 0u)
        {
            float nLen = length(camNormal);
            if (nLen > 0.0)
            {
                camNormal /= nLen;
            }
        }

        vec4 lightAmbient = vec4(0.0);
        vec4 lightDiffuse = vec4(0.0);
        for (int i = 0; i < 8; ++i)
        {
            if (u_vs.lights[i].meta.y == 0u)
            {
                continue;
            }
            uint lType = u_vs.lights[i].meta.x;
            vec3 lightPos = (u_vs.view * vec4(u_vs.lights[i].position.xyz, 1.0)).xyz;
            vec3 lightDir = (u_vs.view * vec4(u_vs.lights[i].direction.xyz, 0.0)).xyz;
            float dirLen = length(lightDir);
            if (dirLen > 0.0)
            {
                lightDir /= dirLen;
            }

            vec3 hitDir = lightPos - cameraPos.xyz;
            float dist = length(hitDir);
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
                float denom = u_vs.lights[i].attenuation.x
                    + dist * u_vs.lights[i].attenuation.y
                    + dist * dist * u_vs.lights[i].attenuation.z;
                attenuation = (denom > 0.0) ? (1.0 / denom) : 1.0e30;
                if (dist > u_vs.lights[i].attenuation.w)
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

        vec4 matDiff = pickMaterialSource(u_vs.materialSources.x, u_vs.materialDiffuse, diffuseColor, specularColor, fvfFlags);
        vec4 matAmb  = pickMaterialSource(u_vs.materialSources.y, u_vs.materialAmbient, diffuseColor, specularColor, fvfFlags);
        vec4 matEmis = pickMaterialSource(u_vs.materialSources.z, u_vs.materialEmissive, diffuseColor, specularColor, fvfFlags);

        outColor = clamp(
            matEmis + matAmb * (u_vs.globalAmbient + lightAmbient) + matDiff * lightDiffuse,
            vec4(0.0),
            vec4(1.0));
        outColor.a = matDiff.a;
    }

    v_color = outColor;
    v_uv0 = computeStageUV(0u, preTransformed, cameraPos, u_vs.texCoordIndex.x, u_vs.texTransformFlags.x);
    v_uv1 = computeStageUV(1u, preTransformed, cameraPos, u_vs.texCoordIndex.y, u_vs.texTransformFlags.y);
    v_uv2 = computeStageUV(2u, preTransformed, cameraPos, u_vs.texCoordIndex.z, u_vs.texTransformFlags.z);
    v_uv3 = computeStageUV(3u, preTransformed, cameraPos, u_vs.texCoordIndex.w, u_vs.texTransformFlags.w);
    v_fog = fogFactor;
}
