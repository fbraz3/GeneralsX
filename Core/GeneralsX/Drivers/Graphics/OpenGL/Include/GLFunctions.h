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
//  GLFunctions.h
//  Self-contained OpenGL 3.3 Core types, constants, loader, and capability probes
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3A OpenGL 3.3 Core backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#ifdef _WIN32
#define GX_GLAPIENTRY __stdcall
#else
#define GX_GLAPIENTRY
#endif

namespace GeneralsX
{
namespace Graphics
{
namespace OpenGL
{

// Standard Khronos OpenGL 3.3 Core scalar types
using GLboolean   = unsigned char;
using GLbyte      = signed char;
using GLubyte     = unsigned char;
using GLshort     = short;
using GLushort    = unsigned short;
using GLint       = int;
using GLuint      = unsigned int;
using GLsizei     = int;
using GLenum      = unsigned int;
using GLbitfield  = unsigned int;
using GLfloat     = float;
using GLclampf    = float;
using GLdouble    = double;
using GLintptr    = std::ptrdiff_t;
using GLsizeiptr  = std::ptrdiff_t;
using GLchar      = char;
using GLsync      = struct __GLsync *;
using GLuint64    = uint64_t;

// OpenGL 3.3 Core constants + S3TC / Anisotropy extensions
inline constexpr GLboolean kGL_FALSE = 0;
inline constexpr GLboolean kGL_TRUE  = 1;

inline constexpr GLenum kGL_NO_ERROR = 0;

inline constexpr GLenum kGL_POINTS         = 0x0000;
inline constexpr GLenum kGL_LINES          = 0x0001;
inline constexpr GLenum kGL_LINE_STRIP     = 0x0003;
inline constexpr GLenum kGL_TRIANGLES      = 0x0004;
inline constexpr GLenum kGL_TRIANGLE_STRIP = 0x0005;

inline constexpr GLenum kGL_ZERO                = 0;
inline constexpr GLenum kGL_ONE                 = 1;
inline constexpr GLenum kGL_SRC_COLOR           = 0x0300;
inline constexpr GLenum kGL_ONE_MINUS_SRC_COLOR = 0x0301;
inline constexpr GLenum kGL_SRC_ALPHA           = 0x0302;
inline constexpr GLenum kGL_ONE_MINUS_SRC_ALPHA = 0x0303;
inline constexpr GLenum kGL_DST_ALPHA           = 0x0304;
inline constexpr GLenum kGL_ONE_MINUS_DST_ALPHA = 0x0305;
inline constexpr GLenum kGL_DST_COLOR           = 0x0306;
inline constexpr GLenum kGL_ONE_MINUS_DST_COLOR = 0x0307;

inline constexpr GLenum kGL_NEVER    = 0x0200;
inline constexpr GLenum kGL_LESS     = 0x0201;
inline constexpr GLenum kGL_EQUAL    = 0x0202;
inline constexpr GLenum kGL_LEQUAL   = 0x0203;
inline constexpr GLenum kGL_GREATER  = 0x0204;
inline constexpr GLenum kGL_NOTEQUAL = 0x0205;
inline constexpr GLenum kGL_GEQUAL   = 0x0206;
inline constexpr GLenum kGL_ALWAYS   = 0x0207;

inline constexpr GLenum kGL_FRONT          = 0x0404;
inline constexpr GLenum kGL_BACK           = 0x0405;
inline constexpr GLenum kGL_FRONT_AND_BACK = 0x0408;

inline constexpr GLenum kGL_CW  = 0x0900;
inline constexpr GLenum kGL_CCW = 0x0901;

inline constexpr GLenum kGL_CULL_FACE           = 0x0B44;
inline constexpr GLenum kGL_DEPTH_TEST          = 0x0B71;
inline constexpr GLenum kGL_STENCIL_TEST        = 0x0B90;
inline constexpr GLenum kGL_BLEND               = 0x0BE2;
inline constexpr GLenum kGL_SCISSOR_TEST        = 0x0C11;
inline constexpr GLenum kGL_POLYGON_OFFSET_FILL = 0x8037;
inline constexpr GLenum kGL_PROGRAM_POINT_SIZE  = 0x8642;
inline constexpr GLenum kGL_MULTISAMPLE         = 0x809D;

inline constexpr GLenum kGL_POINT = 0x1B00;
inline constexpr GLenum kGL_LINE  = 0x1B01;
inline constexpr GLenum kGL_FILL  = 0x1B02;

inline constexpr GLenum kGL_FUNC_ADD              = 0x8006;
inline constexpr GLenum kGL_MIN                   = 0x8007;
inline constexpr GLenum kGL_MAX                   = 0x8008;
inline constexpr GLenum kGL_FUNC_SUBTRACT         = 0x800A;
inline constexpr GLenum kGL_FUNC_REVERSE_SUBTRACT = 0x800B;

inline constexpr GLenum kGL_CLIP_DISTANCE0 = 0x3000;

inline constexpr GLenum kGL_UNPACK_ALIGNMENT = 0x0CF5;
inline constexpr GLenum kGL_UNPACK_ROW_LENGTH = 0x0CF2;
inline constexpr GLenum kGL_PACK_ALIGNMENT   = 0x0D05;
inline constexpr GLenum kGL_PACK_ROW_LENGTH  = 0x0D02;
inline constexpr GLenum kGL_MAX_TEXTURE_SIZE = 0x0D33;
inline constexpr GLenum kGL_MAX_SAMPLES      = 0x8D57;
inline constexpr GLenum kGL_TEXTURE_2D       = 0x0DE1;
inline constexpr GLenum kGL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX = 0x9049;
inline constexpr GLenum kGL_TEXTURE_FREE_MEMORY_ATI = 0x87FC;

inline constexpr GLenum kGL_BYTE           = 0x1400;
inline constexpr GLenum kGL_UNSIGNED_BYTE  = 0x1401;
inline constexpr GLenum kGL_SHORT          = 0x1402;
inline constexpr GLenum kGL_UNSIGNED_SHORT = 0x1403;
inline constexpr GLenum kGL_UNSIGNED_INT   = 0x1405;
inline constexpr GLenum kGL_FLOAT          = 0x1406;

inline constexpr GLenum kGL_INVERT    = 0x150A;
inline constexpr GLenum kGL_RGB8      = 0x8051;
inline constexpr GLenum kGL_RGBA      = 0x1908;
inline constexpr GLenum kGL_BGRA      = 0x80E1;
inline constexpr GLenum kGL_RGBA8     = 0x8058;

inline constexpr GLenum kGL_KEEP      = 0x1E00;
inline constexpr GLenum kGL_REPLACE   = 0x1E01;
inline constexpr GLenum kGL_INCR      = 0x1E02;
inline constexpr GLenum kGL_DECR      = 0x1E03;
inline constexpr GLenum kGL_INCR_WRAP = 0x8507;
inline constexpr GLenum kGL_DECR_WRAP = 0x8508;

inline constexpr GLenum kGL_VENDOR         = 0x1F00;
inline constexpr GLenum kGL_RENDERER       = 0x1F01;
inline constexpr GLenum kGL_VERSION        = 0x1F02;
inline constexpr GLenum kGL_EXTENSIONS     = 0x1F03;
inline constexpr GLenum kGL_MAJOR_VERSION  = 0x821B;
inline constexpr GLenum kGL_MINOR_VERSION  = 0x821C;
inline constexpr GLenum kGL_NUM_EXTENSIONS = 0x821D;

inline constexpr GLenum kGL_NEAREST                = 0x2600;
inline constexpr GLenum kGL_LINEAR                 = 0x2601;
inline constexpr GLenum kGL_NEAREST_MIPMAP_NEAREST = 0x2700;
inline constexpr GLenum kGL_LINEAR_MIPMAP_NEAREST  = 0x2701;
inline constexpr GLenum kGL_NEAREST_MIPMAP_LINEAR  = 0x2702;
inline constexpr GLenum kGL_LINEAR_MIPMAP_LINEAR   = 0x2703;
inline constexpr GLenum kGL_TEXTURE_MAG_FILTER     = 0x2800;
inline constexpr GLenum kGL_TEXTURE_MIN_FILTER     = 0x2801;
inline constexpr GLenum kGL_TEXTURE_WRAP_S         = 0x2802;
inline constexpr GLenum kGL_TEXTURE_WRAP_T         = 0x2803;
inline constexpr GLenum kGL_REPEAT                 = 0x2901;
inline constexpr GLenum kGL_CLAMP_TO_EDGE          = 0x812F;
inline constexpr GLenum kGL_CLAMP_TO_BORDER        = 0x812D;
inline constexpr GLenum kGL_MIRRORED_REPEAT        = 0x8370;
inline constexpr GLenum kGL_TEXTURE_BORDER_COLOR   = 0x1004;
inline constexpr GLenum kGL_TEXTURE_MIN_LOD        = 0x813A;
inline constexpr GLenum kGL_TEXTURE_MAX_LOD        = 0x813B;
inline constexpr GLenum kGL_TEXTURE_BASE_LEVEL     = 0x813C;
inline constexpr GLenum kGL_TEXTURE_MAX_LEVEL      = 0x813D;
inline constexpr GLenum kGL_TEXTURE_LOD_BIAS       = 0x8501;

inline constexpr GLenum kGL_COMPRESSED_RGBA_S3TC_DXT1_EXT = 0x83F1;
inline constexpr GLenum kGL_COMPRESSED_RGBA_S3TC_DXT3_EXT = 0x83F2;
inline constexpr GLenum kGL_COMPRESSED_RGBA_S3TC_DXT5_EXT = 0x83F3;

inline constexpr GLenum kGL_TEXTURE_MAX_ANISOTROPY_EXT     = 0x84FE;
inline constexpr GLenum kGL_MAX_TEXTURE_MAX_ANISOTROPY_EXT = 0x84FF;

inline constexpr GLenum kGL_TEXTURE0 = 0x84C0;

inline constexpr GLenum kGL_DEPTH_STENCIL             = 0x84F9;
inline constexpr GLenum kGL_UNSIGNED_INT_24_8         = 0x84FA;
inline constexpr GLenum kGL_DEPTH24_STENCIL8          = 0x88F0;
inline constexpr GLenum kGL_DEPTH_STENCIL_ATTACHMENT  = 0x821A;
inline constexpr GLenum kGL_COLOR_ATTACHMENT0         = 0x8CE0;
inline constexpr GLenum kGL_FRAMEBUFFER_COMPLETE      = 0x8CD5;
inline constexpr GLenum kGL_READ_FRAMEBUFFER          = 0x8CA8;
inline constexpr GLenum kGL_DRAW_FRAMEBUFFER          = 0x8CA9;
inline constexpr GLenum kGL_FRAMEBUFFER               = 0x8D40;
inline constexpr GLenum kGL_RENDERBUFFER              = 0x8D41;

inline constexpr GLenum kGL_ARRAY_BUFFER                  = 0x8892;
inline constexpr GLenum kGL_ELEMENT_ARRAY_BUFFER          = 0x8893;
inline constexpr GLenum kGL_UNIFORM_BUFFER                = 0x8A11;
inline constexpr GLenum kGL_UNIFORM_BUFFER_OFFSET_ALIGNMENT = 0x8A34;
inline constexpr GLenum kGL_STREAM_DRAW                   = 0x88E0;
inline constexpr GLenum kGL_STATIC_DRAW                   = 0x88E4;

inline constexpr GLbitfield kGL_MAP_WRITE_BIT             = 0x0002u;
inline constexpr GLbitfield kGL_MAP_INVALIDATE_RANGE_BIT  = 0x0004u;
inline constexpr GLbitfield kGL_MAP_INVALIDATE_BUFFER_BIT = 0x0008u;
inline constexpr GLbitfield kGL_MAP_UNSYNCHRONIZED_BIT    = 0x0020u;
// GeneralsX @performance Mr. Meeseeks 25/12/2026 Persistent coherent buffer storage and sync constants (GL_ARB_buffer_storage / GL 4.4+)
inline constexpr GLbitfield kGL_MAP_PERSISTENT_BIT        = 0x0040u;
inline constexpr GLbitfield kGL_MAP_COHERENT_BIT          = 0x0080u;
inline constexpr GLenum kGL_SYNC_GPU_COMMANDS_COMPLETE    = 0x9117u;
inline constexpr GLbitfield kGL_SYNC_FLUSH_COMMANDS_BIT   = 0x00000001u;
inline constexpr GLenum kGL_ALREADY_SIGNALED              = 0x911Au;
inline constexpr GLenum kGL_CONDITION_SATISFIED           = 0x911Cu;
inline constexpr GLenum kGL_WAIT_FAILED                   = 0x911Du;
inline constexpr GLuint64 kGL_TIMEOUT_IGNORED             = 0xFFFFFFFFFFFFFFFFull;
// GeneralsX @feature Mr. Meeseeks 29/12/2026 Optional GL_TIME_ELAPSED query constants for DRS
inline constexpr GLenum kGL_TIME_ELAPSED                  = 0x88BFu;
inline constexpr GLenum kGL_QUERY_RESULT                  = 0x8866u;
inline constexpr GLenum kGL_QUERY_RESULT_AVAILABLE        = 0x8867u;

inline constexpr GLenum kGL_FRAGMENT_SHADER  = 0x8B30;
inline constexpr GLenum kGL_VERTEX_SHADER    = 0x8B31;
inline constexpr GLenum kGL_COMPILE_STATUS   = 0x8B81;
inline constexpr GLenum kGL_LINK_STATUS      = 0x8B82;
inline constexpr GLenum kGL_INFO_LOG_LENGTH  = 0x8B84;
inline constexpr GLuint kGL_INVALID_INDEX    = 0xFFFFFFFFu;

inline constexpr GLbitfield kGL_DEPTH_BUFFER_BIT   = 0x00000100u;
inline constexpr GLbitfield kGL_STENCIL_BUFFER_BIT = 0x00000400u;
inline constexpr GLbitfield kGL_COLOR_BUFFER_BIT   = 0x00004000u;

struct GLFunctionTable
{
	// State, viewport, and clear
	void (GX_GLAPIENTRY *Enable)(GLenum cap) = nullptr;
	void (GX_GLAPIENTRY *Disable)(GLenum cap) = nullptr;
	void (GX_GLAPIENTRY *Viewport)(GLint x, GLint y, GLsizei width, GLsizei height) = nullptr;
	void (GX_GLAPIENTRY *Scissor)(GLint x, GLint y, GLsizei width, GLsizei height) = nullptr;
	void (GX_GLAPIENTRY *DepthRange)(GLdouble nearVal, GLdouble farVal) = nullptr;
	void (GX_GLAPIENTRY *ClearColor)(GLclampf r, GLclampf g, GLclampf b, GLclampf a) = nullptr;
	void (GX_GLAPIENTRY *ClearDepth)(GLdouble depth) = nullptr;
	void (GX_GLAPIENTRY *ClearStencil)(GLint s) = nullptr;
	void (GX_GLAPIENTRY *Clear)(GLbitfield mask) = nullptr;
	void (GX_GLAPIENTRY *ColorMask)(GLboolean r, GLboolean g, GLboolean b, GLboolean a) = nullptr;
	void (GX_GLAPIENTRY *DepthMask)(GLboolean flag) = nullptr;
	void (GX_GLAPIENTRY *DepthFunc)(GLenum func) = nullptr;
	void (GX_GLAPIENTRY *CullFace)(GLenum mode) = nullptr;
	void (GX_GLAPIENTRY *FrontFace)(GLenum mode) = nullptr;
	void (GX_GLAPIENTRY *PolygonMode)(GLenum face, GLenum mode) = nullptr;
	void (GX_GLAPIENTRY *PolygonOffset)(GLfloat factor, GLfloat units) = nullptr;
	void (GX_GLAPIENTRY *BlendFunc)(GLenum sfactor, GLenum dfactor) = nullptr;
	void (GX_GLAPIENTRY *BlendFuncSeparate)(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha) = nullptr;
	void (GX_GLAPIENTRY *BlendEquation)(GLenum mode) = nullptr;
	void (GX_GLAPIENTRY *StencilFunc)(GLenum func, GLint ref, GLuint mask) = nullptr;
	void (GX_GLAPIENTRY *StencilOp)(GLenum sfail, GLenum dpfail, GLenum dppass) = nullptr;
	void (GX_GLAPIENTRY *StencilMask)(GLuint mask) = nullptr;
	void (GX_GLAPIENTRY *PixelStorei)(GLenum pname, GLint param) = nullptr;
	void (GX_GLAPIENTRY *ReadBuffer)(GLenum src) = nullptr;
	void (GX_GLAPIENTRY *DrawBuffer)(GLenum buf) = nullptr;
	void (GX_GLAPIENTRY *ReadPixels)(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels) = nullptr;

	// Queries
	GLenum (GX_GLAPIENTRY *GetError)() = nullptr;
	const GLubyte *(GX_GLAPIENTRY *GetString)(GLenum name) = nullptr;
	const GLubyte *(GX_GLAPIENTRY *GetStringi)(GLenum name, GLuint index) = nullptr;
	void (GX_GLAPIENTRY *GetIntegerv)(GLenum pname, GLint *params) = nullptr;
	void (GX_GLAPIENTRY *GetFloatv)(GLenum pname, GLfloat *params) = nullptr;

	// Buffers
	void (GX_GLAPIENTRY *GenBuffers)(GLsizei n, GLuint *buffers) = nullptr;
	void (GX_GLAPIENTRY *DeleteBuffers)(GLsizei n, const GLuint *buffers) = nullptr;
	void (GX_GLAPIENTRY *BindBuffer)(GLenum target, GLuint buffer) = nullptr;
	void (GX_GLAPIENTRY *BufferData)(GLenum target, GLsizeiptr size, const void *data, GLenum usage) = nullptr;
	void (GX_GLAPIENTRY *BufferSubData)(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) = nullptr;
	void (GX_GLAPIENTRY *BindBufferBase)(GLenum target, GLuint index, GLuint buffer) = nullptr;
	void (GX_GLAPIENTRY *BindBufferRange)(GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size) = nullptr;
	void *(GX_GLAPIENTRY *MapBufferRange)(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access) = nullptr;
	GLboolean (GX_GLAPIENTRY *UnmapBuffer)(GLenum target) = nullptr;
	// Optional GL_ARB_buffer_storage / GL 4.4+ persistent mapping and sync primitives
	void (GX_GLAPIENTRY *BufferStorage)(GLenum target, GLsizeiptr size, const void *data, GLbitfield flags) = nullptr;
	GLsync (GX_GLAPIENTRY *FenceSync)(GLenum condition, GLbitfield flags) = nullptr;
	GLenum (GX_GLAPIENTRY *ClientWaitSync)(GLsync sync, GLbitfield flags, GLuint64 timeout) = nullptr;
	void (GX_GLAPIENTRY *DeleteSync)(GLsync sync) = nullptr;
	// Optional timer queries for Dynamic Resolution Scaling
	void (GX_GLAPIENTRY *GenQueries)(GLsizei n, GLuint *ids) = nullptr;
	void (GX_GLAPIENTRY *DeleteQueries)(GLsizei n, const GLuint *ids) = nullptr;
	void (GX_GLAPIENTRY *BeginQuery)(GLenum target, GLuint id) = nullptr;
	void (GX_GLAPIENTRY *EndQuery)(GLenum target) = nullptr;
	void (GX_GLAPIENTRY *GetQueryObjectuiv)(GLuint id, GLenum pname, GLuint *params) = nullptr;
	void (GX_GLAPIENTRY *GetQueryObjectui64v)(GLuint id, GLenum pname, GLuint64 *params) = nullptr;

	// Vertex Arrays
	void (GX_GLAPIENTRY *GenVertexArrays)(GLsizei n, GLuint *arrays) = nullptr;
	void (GX_GLAPIENTRY *DeleteVertexArrays)(GLsizei n, const GLuint *arrays) = nullptr;
	void (GX_GLAPIENTRY *BindVertexArray)(GLuint array) = nullptr;
	void (GX_GLAPIENTRY *EnableVertexAttribArray)(GLuint index) = nullptr;
	void (GX_GLAPIENTRY *DisableVertexAttribArray)(GLuint index) = nullptr;
	void (GX_GLAPIENTRY *VertexAttribPointer)(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer) = nullptr;
	void (GX_GLAPIENTRY *VertexAttribIPointer)(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer) = nullptr;
	void (GX_GLAPIENTRY *VertexAttribDivisor)(GLuint index, GLuint divisor) = nullptr;
	void (GX_GLAPIENTRY *VertexAttrib4f)(GLuint index, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) = nullptr;

	// Shaders & Programs
	GLuint (GX_GLAPIENTRY *CreateShader)(GLenum shaderType) = nullptr;
	void (GX_GLAPIENTRY *DeleteShader)(GLuint shader) = nullptr;
	void (GX_GLAPIENTRY *ShaderSource)(GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length) = nullptr;
	void (GX_GLAPIENTRY *CompileShader)(GLuint shader) = nullptr;
	void (GX_GLAPIENTRY *GetShaderiv)(GLuint shader, GLenum pname, GLint *params) = nullptr;
	void (GX_GLAPIENTRY *GetShaderInfoLog)(GLuint shader, GLsizei maxLength, GLsizei *length, GLchar *infoLog) = nullptr;
	GLuint (GX_GLAPIENTRY *CreateProgram)() = nullptr;
	void (GX_GLAPIENTRY *DeleteProgram)(GLuint program) = nullptr;
	void (GX_GLAPIENTRY *AttachShader)(GLuint program, GLuint shader) = nullptr;
	void (GX_GLAPIENTRY *LinkProgram)(GLuint program) = nullptr;
	void (GX_GLAPIENTRY *GetProgramiv)(GLuint program, GLenum pname, GLint *params) = nullptr;
	void (GX_GLAPIENTRY *GetProgramInfoLog)(GLuint program, GLsizei maxLength, GLsizei *length, GLchar *infoLog) = nullptr;
	void (GX_GLAPIENTRY *UseProgram)(GLuint program) = nullptr;
	GLint (GX_GLAPIENTRY *GetUniformLocation)(GLuint program, const GLchar *name) = nullptr;
	void (GX_GLAPIENTRY *Uniform1i)(GLint location, GLint v0) = nullptr;
	void (GX_GLAPIENTRY *Uniform1f)(GLint location, GLfloat v0) = nullptr;
	GLuint (GX_GLAPIENTRY *GetUniformBlockIndex)(GLuint program, const GLchar *uniformBlockName) = nullptr;
	void (GX_GLAPIENTRY *UniformBlockBinding)(GLuint program, GLuint uniformBlockIndex, GLuint uniformBlockBinding) = nullptr;

	// Textures & Samplers
	void (GX_GLAPIENTRY *GenTextures)(GLsizei n, GLuint *textures) = nullptr;
	void (GX_GLAPIENTRY *DeleteTextures)(GLsizei n, const GLuint *textures) = nullptr;
	void (GX_GLAPIENTRY *BindTexture)(GLenum target, GLuint texture) = nullptr;
	void (GX_GLAPIENTRY *ActiveTexture)(GLenum texture) = nullptr;
	void (GX_GLAPIENTRY *TexImage2D)(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void *data) = nullptr;
	void (GX_GLAPIENTRY *TexSubImage2D)(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *data) = nullptr;
	void (GX_GLAPIENTRY *CompressedTexImage2D)(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const void *data) = nullptr;
	void (GX_GLAPIENTRY *CompressedTexSubImage2D)(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const void *data) = nullptr;
	void (GX_GLAPIENTRY *TexParameteri)(GLenum target, GLenum pname, GLint param) = nullptr;
	void (GX_GLAPIENTRY *GenSamplers)(GLsizei n, GLuint *samplers) = nullptr;
	void (GX_GLAPIENTRY *DeleteSamplers)(GLsizei n, const GLuint *samplers) = nullptr;
	void (GX_GLAPIENTRY *BindSampler)(GLuint unit, GLuint sampler) = nullptr;
	void (GX_GLAPIENTRY *SamplerParameteri)(GLuint sampler, GLenum pname, GLint param) = nullptr;
	void (GX_GLAPIENTRY *SamplerParameterf)(GLuint sampler, GLenum pname, GLfloat param) = nullptr;
	void (GX_GLAPIENTRY *SamplerParameterfv)(GLuint sampler, GLenum pname, const GLfloat *param) = nullptr;

	// Framebuffers & Renderbuffers
	void (GX_GLAPIENTRY *GenFramebuffers)(GLsizei n, GLuint *ids) = nullptr;
	void (GX_GLAPIENTRY *DeleteFramebuffers)(GLsizei n, const GLuint *framebuffers) = nullptr;
	void (GX_GLAPIENTRY *BindFramebuffer)(GLenum target, GLuint framebuffer) = nullptr;
	void (GX_GLAPIENTRY *BlitFramebuffer)(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter) = nullptr;
	void (GX_GLAPIENTRY *FramebufferTexture2D)(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) = nullptr;
	void (GX_GLAPIENTRY *GenRenderbuffers)(GLsizei n, GLuint *renderbuffers) = nullptr;
	void (GX_GLAPIENTRY *DeleteRenderbuffers)(GLsizei n, const GLuint *renderbuffers) = nullptr;
	void (GX_GLAPIENTRY *BindRenderbuffer)(GLenum target, GLuint renderbuffer) = nullptr;
	void (GX_GLAPIENTRY *RenderbufferStorage)(GLenum target, GLenum internalformat, GLsizei width, GLsizei height) = nullptr;
	void (GX_GLAPIENTRY *RenderbufferStorageMultisample)(GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height) = nullptr;
	void (GX_GLAPIENTRY *FramebufferRenderbuffer)(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer) = nullptr;
	GLenum (GX_GLAPIENTRY *CheckFramebufferStatus)(GLenum target) = nullptr;

	// Drawing
	void (GX_GLAPIENTRY *DrawArrays)(GLenum mode, GLint first, GLsizei count) = nullptr;
	void (GX_GLAPIENTRY *DrawArraysInstanced)(GLenum mode, GLint first, GLsizei count, GLsizei instancecount) = nullptr;
	void (GX_GLAPIENTRY *DrawElements)(GLenum mode, GLsizei count, GLenum type, const void *indices) = nullptr;
	void (GX_GLAPIENTRY *DrawElementsInstanced)(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount) = nullptr;
	void (GX_GLAPIENTRY *DrawElementsBaseVertex)(GLenum mode, GLsizei count, GLenum type, const void *indices, GLint basevertex) = nullptr;
	void (GX_GLAPIENTRY *DrawElementsInstancedBaseVertex)(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount, GLint basevertex) = nullptr;
};

struct GLCapabilities
{
	int majorVersion     = 0;
	int minorVersion     = 0;
	int maxTextureSize              = 4096;
	int maxSamples                  = 1;
	int uniformBufferOffsetAlignment = 256;
	float maxAnisotropy             = 1.0f;
	uint64_t availableTextureMemBytes = 512ull * 1024ull * 1024ull;
	bool hasS3TC         = false;
	bool hasAnisotropy   = false;
	bool hasBufferStorage = false;
	bool hasNvxMemInfo   = false;
	bool hasAtiMemInfo   = false;
	std::string renderer;
	std::string vendor;
	std::string version;
};

/**
 * Load all OpenGL 3.3 Core procedure pointers via SDL_GL_GetProcAddress.
 * Requires an active current SDL_GLContext.
 */
bool loadGLFunctions(GLFunctionTable &table, std::string &outError);

/**
 * Parse major.minor version numbers from a GL_VERSION string (e.g. "4.1 Metal - 89.4", "3.3.0 NVIDIA 550.54").
 */
bool parseGLVersionString(const char *versionStr, int &outMajor, int &outMinor);

/**
 * Compare a parsed (major, minor) OpenGL version against a required minimum.
 */
bool isGLVersionAtLeast(int major, int minor, int reqMajor, int reqMinor);

/**
 * Query OpenGL version, limits, and relevant extensions (S3TC / anisotropic filtering).
 */
GLCapabilities queryGLCapabilities(const GLFunctionTable &gl);

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
