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
//  GLFunctions.cpp
//  Dynamic OpenGL 3.3 Core loader via SDL_GL_GetProcAddress and capability queries
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3A OpenGL 3.3 Core backend
//
////////////////////////////////////////////////////////////////////////////////

#include "GLFunctions.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <cstdlib>
#include <cstring>

namespace GeneralsX
{
namespace Graphics
{
namespace OpenGL
{
namespace
{

template<typename Fn>
bool resolveProc(const char *name, Fn &outFn, std::string &outError)
{
#ifdef SAGE_USE_SDL3
	SDL_FunctionPointer proc = SDL_GL_GetProcAddress(name);
	if (!proc)
	{
		outError = std::string("Missing OpenGL procedure: ") + name;
		return false;
	}
	outFn = reinterpret_cast<Fn>(proc);
	return true;
#else
	(void)name;
	(void)outFn;
	outError = "OpenGL function loader requires SAGE_USE_SDL3=ON";
	return false;
#endif
}

} // namespace

bool loadGLFunctions(GLFunctionTable &table, std::string &outError)
{
	table = {};

#define GX_LOAD_GL_PROC(field) \
	do { \
		if (!resolveProc("gl" #field, table.field, outError)) { \
			return false; \
		} \
	} while (false)

	GX_LOAD_GL_PROC(Enable);
	GX_LOAD_GL_PROC(Disable);
	GX_LOAD_GL_PROC(Viewport);
	GX_LOAD_GL_PROC(Scissor);
	GX_LOAD_GL_PROC(DepthRange);
	GX_LOAD_GL_PROC(ClearColor);
	GX_LOAD_GL_PROC(ClearDepth);
	GX_LOAD_GL_PROC(ClearStencil);
	GX_LOAD_GL_PROC(Clear);
	GX_LOAD_GL_PROC(ColorMask);
	GX_LOAD_GL_PROC(DepthMask);
	GX_LOAD_GL_PROC(DepthFunc);
	GX_LOAD_GL_PROC(CullFace);
	GX_LOAD_GL_PROC(FrontFace);
	GX_LOAD_GL_PROC(PolygonMode);
	GX_LOAD_GL_PROC(PolygonOffset);
	GX_LOAD_GL_PROC(BlendFunc);
	GX_LOAD_GL_PROC(BlendFuncSeparate);
	GX_LOAD_GL_PROC(BlendEquation);
	GX_LOAD_GL_PROC(StencilFunc);
	GX_LOAD_GL_PROC(StencilOp);
	GX_LOAD_GL_PROC(StencilMask);
	GX_LOAD_GL_PROC(PixelStorei);
	GX_LOAD_GL_PROC(ReadBuffer);
	GX_LOAD_GL_PROC(DrawBuffer);
	GX_LOAD_GL_PROC(ReadPixels);

	GX_LOAD_GL_PROC(GetError);
	GX_LOAD_GL_PROC(GetString);
	GX_LOAD_GL_PROC(GetStringi);
	GX_LOAD_GL_PROC(GetIntegerv);
	GX_LOAD_GL_PROC(GetFloatv);

	GX_LOAD_GL_PROC(GenBuffers);
	GX_LOAD_GL_PROC(DeleteBuffers);
	GX_LOAD_GL_PROC(BindBuffer);
	GX_LOAD_GL_PROC(BufferData);
	GX_LOAD_GL_PROC(BufferSubData);
	GX_LOAD_GL_PROC(BindBufferBase);
	GX_LOAD_GL_PROC(BindBufferRange);
	GX_LOAD_GL_PROC(MapBufferRange);
	GX_LOAD_GL_PROC(UnmapBuffer);

	GX_LOAD_GL_PROC(GenVertexArrays);
	GX_LOAD_GL_PROC(DeleteVertexArrays);
	GX_LOAD_GL_PROC(BindVertexArray);
	GX_LOAD_GL_PROC(EnableVertexAttribArray);
	GX_LOAD_GL_PROC(DisableVertexAttribArray);
	GX_LOAD_GL_PROC(VertexAttribPointer);
	GX_LOAD_GL_PROC(VertexAttribIPointer);
	GX_LOAD_GL_PROC(VertexAttribDivisor);
	GX_LOAD_GL_PROC(VertexAttrib4f);

	GX_LOAD_GL_PROC(CreateShader);
	GX_LOAD_GL_PROC(DeleteShader);
	GX_LOAD_GL_PROC(ShaderSource);
	GX_LOAD_GL_PROC(CompileShader);
	GX_LOAD_GL_PROC(GetShaderiv);
	GX_LOAD_GL_PROC(GetShaderInfoLog);
	GX_LOAD_GL_PROC(CreateProgram);
	GX_LOAD_GL_PROC(DeleteProgram);
	GX_LOAD_GL_PROC(AttachShader);
	GX_LOAD_GL_PROC(LinkProgram);
	GX_LOAD_GL_PROC(GetProgramiv);
	GX_LOAD_GL_PROC(GetProgramInfoLog);
	GX_LOAD_GL_PROC(UseProgram);
	GX_LOAD_GL_PROC(GetUniformLocation);
	GX_LOAD_GL_PROC(Uniform1i);
	GX_LOAD_GL_PROC(Uniform1f);
	GX_LOAD_GL_PROC(GetUniformBlockIndex);
	GX_LOAD_GL_PROC(UniformBlockBinding);

	GX_LOAD_GL_PROC(GenTextures);
	GX_LOAD_GL_PROC(DeleteTextures);
	GX_LOAD_GL_PROC(BindTexture);
	GX_LOAD_GL_PROC(ActiveTexture);
	GX_LOAD_GL_PROC(TexImage2D);
	GX_LOAD_GL_PROC(TexSubImage2D);
	GX_LOAD_GL_PROC(CompressedTexImage2D);
	GX_LOAD_GL_PROC(CompressedTexSubImage2D);
	GX_LOAD_GL_PROC(TexParameteri);
	GX_LOAD_GL_PROC(GenSamplers);
	GX_LOAD_GL_PROC(DeleteSamplers);
	GX_LOAD_GL_PROC(BindSampler);
	GX_LOAD_GL_PROC(SamplerParameteri);
	GX_LOAD_GL_PROC(SamplerParameterf);
	GX_LOAD_GL_PROC(SamplerParameterfv);

	GX_LOAD_GL_PROC(GenFramebuffers);
	GX_LOAD_GL_PROC(DeleteFramebuffers);
	GX_LOAD_GL_PROC(BindFramebuffer);
	GX_LOAD_GL_PROC(BlitFramebuffer);
	GX_LOAD_GL_PROC(FramebufferTexture2D);
	GX_LOAD_GL_PROC(GenRenderbuffers);
	GX_LOAD_GL_PROC(DeleteRenderbuffers);
	GX_LOAD_GL_PROC(BindRenderbuffer);
	GX_LOAD_GL_PROC(RenderbufferStorage);
	GX_LOAD_GL_PROC(RenderbufferStorageMultisample);
	GX_LOAD_GL_PROC(FramebufferRenderbuffer);
	GX_LOAD_GL_PROC(CheckFramebufferStatus);

	GX_LOAD_GL_PROC(DrawArrays);
	GX_LOAD_GL_PROC(DrawArraysInstanced);
	GX_LOAD_GL_PROC(DrawElements);
	GX_LOAD_GL_PROC(DrawElementsInstanced);
	GX_LOAD_GL_PROC(DrawElementsBaseVertex);
	GX_LOAD_GL_PROC(DrawElementsInstancedBaseVertex);

#undef GX_LOAD_GL_PROC

	// Optional persistent coherent buffer storage & sync primitives (gracefully fall back to GL 3.3 Core when absent)
#ifdef SAGE_USE_SDL3
	auto tryLoadOptional = [](const char *name, auto &outFn) {
		if (SDL_FunctionPointer proc = SDL_GL_GetProcAddress(name))
		{
			outFn = reinterpret_cast<std::remove_reference_t<decltype(outFn)>>(proc);
		}
	};
	tryLoadOptional("glBufferStorage", table.BufferStorage);
	tryLoadOptional("glFenceSync", table.FenceSync);
	tryLoadOptional("glClientWaitSync", table.ClientWaitSync);
	tryLoadOptional("glDeleteSync", table.DeleteSync);
	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Optional GL_TIME_ELAPSED query procs for DRS GPU timing
	tryLoadOptional("glGenQueries", table.GenQueries);
	tryLoadOptional("glDeleteQueries", table.DeleteQueries);
	tryLoadOptional("glBeginQuery", table.BeginQuery);
	tryLoadOptional("glEndQuery", table.EndQuery);
	tryLoadOptional("glGetQueryObjectuiv", table.GetQueryObjectuiv);
	tryLoadOptional("glGetQueryObjectui64v", table.GetQueryObjectui64v);
#endif
	return true;
}

bool parseGLVersionString(const char *versionStr, int &outMajor, int &outMinor)
{
	if (!versionStr || versionStr[0] == '\0')
	{
		return false;
	}

	const char *p = versionStr;
	while (*p && (*p < '0' || *p > '9'))
	{
		++p;
	}
	if (!*p)
	{
		return false;
	}

	char *dot = nullptr;
	const long major = std::strtol(p, &dot, 10);
	if (!dot || *dot != '.')
	{
		return false;
	}
	char *afterMinor = nullptr;
	const long minor = std::strtol(dot + 1, &afterMinor, 10);
	if (afterMinor == dot + 1 || major < 0 || minor < 0)
	{
		return false;
	}

	outMajor = static_cast<int>(major);
	outMinor = static_cast<int>(minor);
	return true;
}

bool isGLVersionAtLeast(int major, int minor, int reqMajor, int reqMinor)
{
	return (major > reqMajor) || (major == reqMajor && minor >= reqMinor);
}

GLCapabilities queryGLCapabilities(const GLFunctionTable &gl)
{
	GLCapabilities caps;
	if (!gl.GetString || !gl.GetIntegerv)
	{
		return caps;
	}

	const auto toSafeStr = [](const GLubyte *s) -> std::string {
		return s ? reinterpret_cast<const char *>(s) : "";
	};
	caps.vendor = toSafeStr(gl.GetString(kGL_VENDOR));
	caps.renderer = toSafeStr(gl.GetString(kGL_RENDERER));
	caps.version = toSafeStr(gl.GetString(kGL_VERSION));

	if (gl.GetError)
	{
		while (gl.GetError() != kGL_NO_ERROR)
		{
		}
	}

	GLint major = 0;
	GLint minor = 0;
	gl.GetIntegerv(kGL_MAJOR_VERSION, &major);
	gl.GetIntegerv(kGL_MINOR_VERSION, &minor);
	if (gl.GetError && gl.GetError() == kGL_NO_ERROR && major > 0)
	{
		caps.majorVersion = major;
		caps.minorVersion = minor;
	}
	else
	{
		parseGLVersionString(caps.version.c_str(), caps.majorVersion, caps.minorVersion);
	}

	GLint maxTex = 0;
	gl.GetIntegerv(kGL_MAX_TEXTURE_SIZE, &maxTex);
	if (maxTex > 0)
	{
		caps.maxTextureSize = maxTex;
	}

	GLint maxSamples = 0;
	gl.GetIntegerv(kGL_MAX_SAMPLES, &maxSamples);
	if (maxSamples > 1)
	{
		caps.maxSamples = maxSamples;
	}

	GLint uboAlign = 0;
	gl.GetIntegerv(kGL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &uboAlign);
	if (uboAlign > 0)
	{
		caps.uniformBufferOffsetAlignment = uboAlign < 16 ? 16 : uboAlign;
	}

	bool hasBufferStorageExt = isGLVersionAtLeast(caps.majorVersion, caps.minorVersion, 4, 4);
	GLint numExtensions = 0;
	gl.GetIntegerv(kGL_NUM_EXTENSIONS, &numExtensions);
	if (gl.GetStringi && numExtensions > 0)
	{
		for (GLint i = 0; i < numExtensions; ++i)
		{
			const GLubyte *extBytes = gl.GetStringi(kGL_EXTENSIONS, static_cast<GLuint>(i));
			if (!extBytes)
			{
				continue;
			}
			const char *ext = reinterpret_cast<const char *>(extBytes);
			if (std::strcmp(ext, "GL_EXT_texture_compression_s3tc") == 0 ||
				std::strcmp(ext, "GL_ANGLE_texture_compression_dxt1") == 0 ||
				std::strcmp(ext, "GL_EXT_texture_compression_dxt1") == 0)
			{
				caps.hasS3TC = true;
			}
			else if (std::strcmp(ext, "GL_EXT_texture_filter_anisotropic") == 0 ||
				std::strcmp(ext, "GL_ARB_texture_filter_anisotropic") == 0)
			{
				caps.hasAnisotropy = true;
			}
			else if (std::strcmp(ext, "GL_ARB_buffer_storage") == 0)
			{
				hasBufferStorageExt = true;
			}
			else if (std::strcmp(ext, "GL_NVX_gpu_memory_info") == 0)
			{
				caps.hasNvxMemInfo = true;
			}
			else if (std::strcmp(ext, "GL_ATI_meminfo") == 0)
			{
				caps.hasAtiMemInfo = true;
			}
		}
	}
	caps.hasBufferStorage = hasBufferStorageExt && gl.BufferStorage && gl.FenceSync && gl.ClientWaitSync && gl.DeleteSync;

	if (caps.hasNvxMemInfo)
	{
		GLint kb = 0;
		gl.GetIntegerv(kGL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &kb);
		if (gl.GetError && gl.GetError() == kGL_NO_ERROR && kb > 0)
		{
			caps.availableTextureMemBytes = static_cast<uint64_t>(kb) * 1024ull;
		}
	}
	else if (caps.hasAtiMemInfo)
	{
		GLint vboFree[4] = {};
		gl.GetIntegerv(kGL_TEXTURE_FREE_MEMORY_ATI, vboFree);
		if (gl.GetError && gl.GetError() == kGL_NO_ERROR && vboFree[0] > 0)
		{
			caps.availableTextureMemBytes = static_cast<uint64_t>(vboFree[0]) * 1024ull;
		}
	}

	if (caps.hasAnisotropy && gl.GetFloatv)
	{
		GLfloat maxAniso = 1.0f;
		gl.GetFloatv(kGL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso);
		if (maxAniso >= 1.0f)
		{
			caps.maxAnisotropy = maxAniso;
		}
	}

	return caps;
}

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
