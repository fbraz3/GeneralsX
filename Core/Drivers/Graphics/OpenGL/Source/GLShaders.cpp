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

#include <cstring>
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
out vec2 v_uv0;
out vec2 v_uv1;
out vec2 v_uv2;
out vec2 v_uv3;
out float v_fog;

void main()
{
    gl_Position = vec4(a_position.x, a_position.y * u_flipY, a_position.z * 2.0 - a_position.w, a_position.w);
    v_color = a_color;
    v_uv0 = a_uv0;
    v_uv1 = a_uv1;
    v_uv2 = a_uv2;
    v_uv3 = a_uv3;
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
    vec4 fogParams;        // x=fogStart, y=fogEnd, z=fogDensity, w=flipY
    GLLight lights[8];
} u_vs;

out vec4 v_color;
out vec2 v_uv0;
out vec2 v_uv1;
out vec2 v_uv2;
out vec2 v_uv3;
out float v_fog;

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
    if (transformFlags != 0u)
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

    vec4 clipPos;
    vec4 cameraPos = vec4(0.0);
    if (preTransformed)
    {
        float vpW = max(u_vs.viewport.z, 1.0);
        float vpH = max(u_vs.viewport.w, 1.0);
        float xNdc = ((a_position.x - u_vs.viewport.x) / vpW) * 2.0 - 1.0;
        float yNdc = 1.0 - ((a_position.y - u_vs.viewport.y) / vpH) * 2.0;
        clipPos = vec4(xNdc, yNdc, a_position.z, 1.0);
    }
    else
    {
        vec4 worldPos = vec4(a_position.xyz, 1.0);
        cameraPos = u_vs.worldView * worldPos;
        clipPos = u_vs.projection * cameraPos;
    }

    if (u_vs.viewport.z > 0.0 && u_vs.viewport.w > 0.0)
    {
        clipPos.x += clipPos.w / u_vs.viewport.z;
        clipPos.y -= clipPos.w / u_vs.viewport.w;
    }

    gl_Position = vec4(clipPos.x, clipPos.y * u_vs.fogParams.w, clipPos.z * 2.0 - clipPos.w, clipPos.w);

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

    vec4 outColor = diffuseColor;
    if (!preTransformed && hasNormal && u_vs.lightFlags.x != 0u)
    {
        vec3 camNormal = mat3(u_vs.normalMatrix) * a_normal;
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
)GLSL";

const char *kSharedFragmentShader = R"GLSL(
#version 330 core
in vec4 v_color;
in vec2 v_uv0;
in vec2 v_uv1;
in vec2 v_uv2;
in vec2 v_uv3;
in float v_fog;

uniform sampler2D u_tex0;
uniform sampler2D u_tex1;
uniform sampler2D u_tex2;
uniform sampler2D u_tex3;

// Matches RHI::GfxCombinerUniforms (160 bytes) strictly in std140
layout(std140) uniform CombinerUniforms
{
    uvec4 stages[6];        // 24 packed stage ops/args
    vec4 texture_factor;
    vec4 fog_color;
    uvec4 alpha_params;     // x=uintBitsToFloat(alpha_ref), y=alpha_func, z=alpha_test_enable, w=padding
    uvec4 shader_params;    // x=pixel_shader_mode, y=pixel_shader_texture_count, z=specular_enable, w=padding
} u_ps;

out vec4 frag_color;

vec4 texture_argument(uint selector, vec4 texture_color, vec4 diffuse, vec4 current)
{
    vec4 value;
    uint base = selector & 15u;
    if (base == 1u)      value = current;
    else if (base == 2u) value = texture_color;
    else if (base == 3u) value = u_ps.texture_factor;
    else                 value = diffuse;

    if ((selector & 32u) != 0u) value = vec4(value.a);
    if ((selector & 16u) != 0u) value = vec4(1.0) - value;
    return value;
}

vec3 combine_color(uint op, vec4 first, vec4 second, vec4 texture_color, vec4 diffuse, vec4 current)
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
    if (op == 18u) return first.rgb + second.rgb * first.a;
    if (op == 19u) return first.rgb * second.a + second.rgb;
    if (op == 20u) return (1.0 - first.a) * second.rgb + first.rgb;
    if (op == 21u) return (1.0 - second.a) * first.rgb + second.rgb;
    if (op == 24u) { float d = 4.0 * dot(first.rgb - vec3(0.5), second.rgb - vec3(0.5)); return vec3(d); }
    if (op == 25u) return first.rgb * second.rgb + current.rgb;
    if (op == 26u) return mix(second.rgb, first.rgb, current.rgb);
    return first.rgb * second.rgb;
}

float combine_alpha(uint op, vec4 first, vec4 second, vec4 texture_color, vec4 diffuse, vec4 current)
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
    if (op == 16u) return mix(second.a, first.a, current.a);
    return first.a * second.a;
}

vec4 apply_stage(vec4 current, vec4 diffuse, vec4 texture_color, uint color_op, uint color_arg1, uint color_arg2, uint alpha_op, uint alpha_arg1, uint alpha_arg2)
{
    if (color_op == 1u)
    {
        return current;
    }
    vec4 first = texture_argument(color_arg1, texture_color, diffuse, current);
    vec4 second = texture_argument(color_arg2, texture_color, diffuse, current);
    vec4 alpha_first = texture_argument(alpha_arg1, texture_color, diffuse, current);
    vec4 alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, current);
    return vec4(
        clamp(combine_color(color_op, first, second, texture_color, diffuse, current), vec3(0.0), vec3(1.0)),
        clamp(combine_alpha(alpha_op, alpha_first, alpha_second, texture_color, diffuse, current), 0.0, 1.0)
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

void main()
{
    vec4 tex0 = texture(u_tex0, v_uv0);
    vec4 tex1 = texture(u_tex1, v_uv1);
    vec4 tex2 = texture(u_tex2, v_uv2);
    vec4 tex3 = texture(u_tex3, v_uv3);

    vec4 color;
    uint psMode = u_ps.shader_params.x;
    uint psTexCount = u_ps.shader_params.y;
    if (psMode == 1u)
    {
        color = ((tex1 - tex0) * v_color.a + tex0) * v_color;
        if (psTexCount > 2u) color *= tex2;
        if (psTexCount > 3u) color *= tex3;
    }
    else if (psMode == 2u)
    {
        color = tex0 * tex1 * v_color;
        if (psTexCount > 2u) color *= tex2;
        if (psTexCount > 3u) color *= tex3;
    }
    else if (psMode == 3u)
    {
        color = tex1 * v_color;
        if (psTexCount > 2u) color *= tex2;
        if (psTexCount > 3u) color *= tex3;
    }
    else if (psMode == 4u)
    {
        color = tex0 * tex1;
        color *= tex2;
        color *= v_color;
    }
    else
    {
        color = apply_stage(v_color, v_color, tex0,
            u_ps.stages[0].x, u_ps.stages[0].y, u_ps.stages[0].z,
            u_ps.stages[0].w, u_ps.stages[1].x, u_ps.stages[1].y);
        if (u_ps.stages[1].z != 1u)
        {
            color = apply_stage(color, v_color, tex1,
                u_ps.stages[1].z, u_ps.stages[1].w, u_ps.stages[2].x,
                u_ps.stages[2].y, u_ps.stages[2].z, u_ps.stages[2].w);
            if (u_ps.stages[3].x != 1u)
            {
                color = apply_stage(color, v_color, tex2,
                    u_ps.stages[3].x, u_ps.stages[3].y, u_ps.stages[3].z,
                    u_ps.stages[3].w, u_ps.stages[4].x, u_ps.stages[4].y);
                if (u_ps.stages[4].z != 1u)
                {
                    color = apply_stage(color, v_color, tex3,
                        u_ps.stages[4].z, u_ps.stages[4].w, u_ps.stages[5].x,
                        u_ps.stages[5].y, u_ps.stages[5].z, u_ps.stages[5].w);
                }
            }
        }
    }

    if (u_ps.alpha_params.z != 0u)
    {
        float alpha_ref = uintBitsToFloat(u_ps.alpha_params.x);
        if (!alpha_compare(color.a, alpha_ref, u_ps.alpha_params.y))
        {
            discard;
        }
    }

    frag_color = vec4(mix(u_ps.fog_color.rgb, color.rgb, v_fog), color.a);
}
)GLSL";

GLuint compileShader(const GLFunctionTable &gl, GLenum type, const char *source, const char *label, std::string &outError)
{
	GLuint shader = gl.CreateShader(type);
	if (!shader)
	{
		outError = std::string("glCreateShader failed for ") + label;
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
		outError = std::string("GLSL compile error (") + label + "): " + log.c_str();
		gl.DeleteShader(shader);
		return 0;
	}
	return shader;
}

GLuint linkProgram(const GLFunctionTable &gl, const char *vsSource, const char *vsLabel, GLuint fragShader, std::string &outError)
{
	GLuint vs = compileShader(gl, kGL_VERTEX_SHADER, vsSource, vsLabel, outError);
	if (!vs)
	{
		return 0;
	}
	GLuint program = gl.CreateProgram();
	if (!program)
	{
		gl.DeleteShader(vs);
		outError = std::string("glCreateProgram failed for ") + vsLabel;
		return 0;
	}
	gl.AttachShader(program, vs);
	gl.AttachShader(program, fragShader);
	gl.LinkProgram(program);
	gl.DeleteShader(vs);

	GLint linked = 0;
	gl.GetProgramiv(program, kGL_LINK_STATUS, &linked);
	if (!linked)
	{
		GLint logLength = 0;
		gl.GetProgramiv(program, kGL_INFO_LOG_LENGTH, &logLength);
		std::string log(static_cast<size_t>(logLength > 1 ? logLength : 1), '\0');
		gl.GetProgramInfoLog(program, static_cast<GLsizei>(log.size()), nullptr, log.data());
		outError = std::string("GLSL link error (") + vsLabel + "): " + log.c_str();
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
	const GLuint combinerBlock = gl.GetUniformBlockIndex(program, "CombinerUniforms");
	if (combinerBlock != kGL_INVALID_INDEX)
	{
		gl.UniformBlockBinding(program, combinerBlock, 1u);
	}
	const GLuint vertexBlock = gl.GetUniformBlockIndex(program, "VertexUniforms");
	if (vertexBlock != kGL_INVALID_INDEX)
	{
		gl.UniformBlockBinding(program, vertexBlock, 0u);
	}
	gl.UseProgram(0);
	return program;
}

} // namespace

GLVertexUniformBlock packVertexUniformBlock(const RHI::GfxVertexUniforms &src, uint32_t fvfFlags, bool flipY)
{
	GLVertexUniformBlock dst;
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
	dst.fogParams[3] = flipY ? -1.0f : 1.0f;

	for (size_t i = 0; i < 8; ++i)
	{
		const RHI::GfxLightData &lightSrc = src.lights[i];
		GLLightBlock &lightDst = dst.lights[i];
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

bool createGLShaderPrograms(const GLFunctionTable &gl, GLShaderPrograms &outPrograms, std::string &outError)
{
	destroyGLShaderPrograms(gl, outPrograms);

	const GLuint fragShader = compileShader(gl, kGL_FRAGMENT_SHADER, kSharedFragmentShader, "SharedFragment", outError);
	if (!fragShader)
	{
		return false;
	}

	outPrograms.canonicalProgram = linkProgram(gl, kCanonicalVertexShader, "CanonicalVertex", fragShader, outError);
	if (!outPrograms.canonicalProgram)
	{
		gl.DeleteShader(fragShader);
		return false;
	}
	outPrograms.canonicalFlipYLoc = gl.GetUniformLocation(outPrograms.canonicalProgram, "u_flipY");

	outPrograms.ffpProgram = linkProgram(gl, kFixedFunctionVertexShader, "FixedFunctionVertex", fragShader, outError);
	gl.DeleteShader(fragShader);
	if (!outPrograms.ffpProgram)
	{
		destroyGLShaderPrograms(gl, outPrograms);
		return false;
	}

	return true;
}

void destroyGLShaderPrograms(const GLFunctionTable &gl, GLShaderPrograms &programs)
{
	if (programs.canonicalProgram && gl.DeleteProgram)
	{
		gl.DeleteProgram(programs.canonicalProgram);
	}
	if (programs.ffpProgram && gl.DeleteProgram)
	{
		gl.DeleteProgram(programs.ffpProgram);
	}
	programs = {};
}

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
