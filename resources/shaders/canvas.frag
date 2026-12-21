#version 440
// mode 0: solid colour (premultiplied)
// mode 1: document tile over the transparency checkerboard
// mode 2: overlay picture (premultiplied), drawn over everything
layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) in float vMode;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    vec4 light;   // checker colours
    vec4 dark;
    vec4 params;  // x = checker cell size in device pixels
} ubuf;
layout(binding = 1) uniform sampler2D tex;
void main()
{
    if (vMode < 0.5) {
        fragColor = vColor;
        return;
    }
    vec4 t = texture(tex, vUv);
    if (vMode < 1.5) {
        vec2 cell = floor(gl_FragCoord.xy / ubuf.params.x);
        vec4 chk = mod(cell.x + cell.y, 2.0) < 0.5 ? ubuf.light : ubuf.dark;
        fragColor = t + chk * (1.0 - t.a);
    } else {
        fragColor = t;
    }
}
