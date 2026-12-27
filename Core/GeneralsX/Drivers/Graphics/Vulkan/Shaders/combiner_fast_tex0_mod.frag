#version 450

// GeneralsX @performance Mr. Meeseeks 27/12/2026 Specialized Vulkan fast-path combiner: tex0 * diffuse + fog, no discard.

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv0;
layout(location = 5) in float v_fog;

layout(set = 1, binding = 0) uniform sampler2D u_tex0;

layout(set = 0, binding = 1, std140) uniform CombinerUniforms
{
    uvec4 stages[6];
    vec4 texture_factor;
    vec4 fog_color;
    uvec4 alpha_params;
    uvec4 shader_params;
    uvec4 color_arg0;
    uvec4 alpha_arg0;
} u_ps;

layout(location = 0) out vec4 frag_color;

void main()
{
    vec4 color = clamp(texture(u_tex0, v_uv0) * v_color, vec4(0.0), vec4(1.0));
    frag_color = vec4(mix(u_ps.fog_color.rgb, color.rgb, v_fog), color.a);
}
