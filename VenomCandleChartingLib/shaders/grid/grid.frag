#version 450

layout(push_constant) uniform PushConstants {
    vec4  plot;              // x, y, width, height (pixels)
    vec2  viewport;
    float leftIndex;
    float pixelsPerCandle;
    float priceMin;
    float priceMax;
    float priceStep;
    float timeStep;          // candles per vertical grid line
    float lineWidth;         // pixels
    float pad0;
    float pad1;
    float pad2;
    vec4  background;
    vec4  gridColor;
} pc;

layout(location = 0) out vec4 outColor;

void main()
{
    const vec2 pixel = gl_FragCoord.xy;
    vec4 color = pc.background;

    const bool inside = pixel.x >= pc.plot.x && pixel.x <= pc.plot.x + pc.plot.z
                     && pixel.y >= pc.plot.y && pixel.y <= pc.plot.y + pc.plot.w;

    if (inside) {
        const float priceRange = max(pc.priceMax - pc.priceMin, 1e-9);
        const float price = pc.priceMax - (pixel.y - pc.plot.y) / max(pc.plot.w, 1.0) * priceRange;
        const float halfWidth = max(pc.lineWidth * 0.5, 0.5);

        float priceAlpha = 0.0;
        if (pc.priceStep > 0.0) {
            const float priceDistance = abs(fract(price / pc.priceStep + 0.5) - 0.5) * pc.priceStep;
            const float pricePixels = priceDistance / priceRange * pc.plot.w;
            priceAlpha = 1.0 - smoothstep(halfWidth - 0.5, halfWidth + 0.5, pricePixels);
        }

        const float timeStep = max(pc.timeStep, 1.0);
        const float index = pc.leftIndex + (pixel.x - pc.plot.x) / max(pc.pixelsPerCandle, 1e-9);
        const float timeDistance = abs(fract(index / timeStep + 0.5) - 0.5) * timeStep;
        const float timePixels = timeDistance * pc.pixelsPerCandle;
        const float timeAlpha = 1.0 - smoothstep(halfWidth - 0.5, halfWidth + 0.5, timePixels);
        const float alpha = max(priceAlpha, timeAlpha);

        color = mix(color, pc.gridColor, alpha * pc.gridColor.a);
    }

    outColor = color;
}
