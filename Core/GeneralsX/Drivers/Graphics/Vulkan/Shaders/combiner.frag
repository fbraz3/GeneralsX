#version 450

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv0;
layout(location = 2) in vec2 v_uv1;
layout(location = 3) in vec2 v_uv2;
layout(location = 4) in vec2 v_uv3;
layout(location = 5) in float v_fog;

layout(set = 1, binding = 0) uniform sampler2D u_tex0;
layout(set = 1, binding = 1) uniform sampler2D u_tex1;
layout(set = 1, binding = 2) uniform sampler2D u_tex2;
layout(set = 1, binding = 3) uniform sampler2D u_tex3;

// Matches RHI::GfxCombinerUniforms (160 bytes) strictly in std140
layout(set = 0, binding = 1, std140) uniform CombinerUniforms
{
    uvec4 stages[6];
    vec4 texture_factor;
    vec4 fog_color;
    uvec4 alpha_params;     // x=uintBitsToFloat(alpha_ref), y=alpha_func, z=alpha_test_enable, w=padding
    uvec4 shader_params;    // x=pixel_shader_mode, y=pixel_shader_texture_count, z=specular_enable, w=padding
    uvec4 color_arg0;       // per-stage D3DTSS_COLORARG0
    uvec4 alpha_arg0;       // per-stage D3DTSS_ALPHAARG0
} u_ps;

layout(location = 0) out vec4 frag_color;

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

vec3 combine_color(uint op, vec4 first, vec4 second, vec4 third, vec4 texture_color, vec4 diffuse, vec4 current)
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
    if (op == 25u) return first.rgb * second.rgb + third.rgb;
    if (op == 26u) return mix(second.rgb, first.rgb, third.rgb);
    return first.rgb * second.rgb;
}

float combine_alpha(uint op, vec4 first, vec4 second, vec4 third, vec4 texture_color, vec4 diffuse, vec4 current)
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
    if (op == 25u) return first.a * second.a + third.a;
    if (op == 26u) return mix(second.a, first.a, third.a);
    return first.a * second.a;
}

vec4 apply_stage(vec4 current, vec4 diffuse, vec4 texture_color, uint color_op, uint color_arg1, uint color_arg2, uint color_arg0, uint alpha_op, uint alpha_arg1, uint alpha_arg2, uint alpha_arg0)
{
    if (color_op == 1u)
    {
        return current;
    }
    vec4 first = texture_argument(color_arg1, texture_color, diffuse, current);
    vec4 second = texture_argument(color_arg2, texture_color, diffuse, current);
    vec4 third = texture_argument(color_arg0, texture_color, diffuse, current);
    vec4 alpha_first = texture_argument(alpha_arg1, texture_color, diffuse, current);
    vec4 alpha_second = texture_argument(alpha_arg2, texture_color, diffuse, current);
    vec4 alpha_third = texture_argument(alpha_arg0, texture_color, diffuse, current);
    return vec4(
        clamp(combine_color(color_op, first, second, third, texture_color, diffuse, current), vec3(0.0), vec3(1.0)),
        clamp(combine_alpha(alpha_op, alpha_first, alpha_second, alpha_third, texture_color, diffuse, current), 0.0, 1.0)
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
    // GeneralsX @performance Mr. Meeseeks 27/12/2026 Sample texture stages lazily inside active branches.
    vec4 color = v_color;
    uint psMode = u_ps.shader_params.x;
    uint psTexCount = u_ps.shader_params.y;
    if (psMode == 1u)
    {
        vec4 tex0 = texture(u_tex0, v_uv0);
        vec4 tex1 = texture(u_tex1, v_uv1);
        color = ((tex1 - tex0) * v_color.a + tex0) * v_color;
        if (psTexCount > 2u) color *= texture(u_tex2, v_uv2);
        if (psTexCount > 3u) color *= texture(u_tex3, v_uv3);
    }
    else if (psMode == 2u)
    {
        vec4 tex0 = texture(u_tex0, v_uv0);
        vec4 tex1 = texture(u_tex1, v_uv1);
        color = tex0 * tex1 * v_color;
        if (psTexCount > 2u) color *= texture(u_tex2, v_uv2);
        if (psTexCount > 3u) color *= texture(u_tex3, v_uv3);
    }
    else if (psMode == 3u)
    {
        vec4 tex1 = texture(u_tex1, v_uv1);
        color = tex1 * v_color;
        if (psTexCount > 2u) color *= texture(u_tex2, v_uv2);
        if (psTexCount > 3u) color *= texture(u_tex3, v_uv3);
    }
    else if (psMode == 4u)
    {
        vec4 tex0 = texture(u_tex0, v_uv0);
        vec4 tex1 = texture(u_tex1, v_uv1);
        vec4 tex2 = texture(u_tex2, v_uv2);
        color = tex0 * tex1;
        color *= tex2;
        color *= v_color;
    }
    else
    {
        if (u_ps.stages[0].x != 1u)
        {
            vec4 tex0 = texture(u_tex0, v_uv0);
            color = apply_stage(color, v_color, tex0,
                u_ps.stages[0].x, u_ps.stages[0].y, u_ps.stages[0].z, u_ps.color_arg0.x,
                u_ps.stages[0].w, u_ps.stages[1].x, u_ps.stages[1].y, u_ps.alpha_arg0.x);
            if (u_ps.stages[1].z != 1u)
            {
                vec4 tex1 = texture(u_tex1, v_uv1);
                color = apply_stage(color, v_color, tex1,
                    u_ps.stages[1].z, u_ps.stages[1].w, u_ps.stages[2].x, u_ps.color_arg0.y,
                    u_ps.stages[2].y, u_ps.stages[2].z, u_ps.stages[2].w, u_ps.alpha_arg0.y);
                if (u_ps.stages[3].x != 1u)
                {
                    vec4 tex2 = texture(u_tex2, v_uv2);
                    color = apply_stage(color, v_color, tex2,
                        u_ps.stages[3].x, u_ps.stages[3].y, u_ps.stages[3].z, u_ps.color_arg0.z,
                        u_ps.stages[3].w, u_ps.stages[4].x, u_ps.stages[4].y, u_ps.alpha_arg0.z);
                    if (u_ps.stages[4].z != 1u)
                    {
                        vec4 tex3 = texture(u_tex3, v_uv3);
                        color = apply_stage(color, v_color, tex3,
                            u_ps.stages[4].z, u_ps.stages[4].w, u_ps.stages[5].x, u_ps.color_arg0.w,
                            u_ps.stages[5].y, u_ps.stages[5].z, u_ps.stages[5].w, u_ps.alpha_arg0.w);
                    }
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
