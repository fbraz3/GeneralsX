#version 450

layout(location = 0) in vec4 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv0;
layout(location = 3) in vec2 a_uv1;
layout(location = 4) in vec2 a_uv2;
layout(location = 5) in vec2 a_uv3;
layout(location = 6) in float a_fog;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv0;
layout(location = 2) out vec2 v_uv1;
layout(location = 3) out vec2 v_uv2;
layout(location = 4) out vec2 v_uv3;
layout(location = 5) out float v_fog;

void main()
{
    gl_Position = vec4(a_position.x, -a_position.y, a_position.z, a_position.w);
    v_color = a_color;
    v_uv0 = a_uv0;
    v_uv1 = a_uv1;
    v_uv2 = a_uv2;
    v_uv3 = a_uv3;
    v_fog = a_fog;
}
