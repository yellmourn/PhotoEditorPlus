#version 440
// Canvas quads: position already in clip space (x, y) plus texture position (z, w).
layout(location = 0) in vec4 posUv;
layout(location = 1) in vec4 color;
layout(location = 2) in float mode;
layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) out float vMode;
void main()
{
    vUv = posUv.zw;
    vColor = color;
    vMode = mode;
    gl_Position = vec4(posUv.xy, 0.0, 1.0);
}
