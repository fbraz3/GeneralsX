#version 450

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle expansion vertex shader

layout(location = 0) in vec3 a_center;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec4 a_uvRect;
layout(location = 3) in vec4 a_axes;

struct VkLight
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

void main()
{
    int vid = gl_VertexIndex;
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

    if (u_vs.viewport.z > 0.0 && u_vs.viewport.w > 0.0)
    {
        clipPos.x += clipPos.w / u_vs.viewport.z;
        clipPos.y -= clipPos.w / u_vs.viewport.w;
    }

    gl_Position = vec4(clipPos.x, -clipPos.y, clipPos.z, clipPos.w);

    float fogFactor = 1.0;
    if (u_vs.fogFlags.x != 0u)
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
        fogFactor = clamp(fogFactor, 0.0, 1.0);
    }

    v_color = a_color.bgra;
    v_uv0 = uv;
    v_uv1 = vec2(0.0);
    v_uv2 = vec2(0.0);
    v_uv3 = vec2(0.0);
    v_fog = fogFactor;
}
