#version 450

layout(push_constant) uniform PushConstants {
    vec4  plot;              // x, y, width, height (pixels)
    vec2  viewport;          // framebuffer size (pixels)
    float leftIndex;         // fractional candle index at the plot's left edge
    float pixelsPerCandle;
    float bodyWidthRatio;
    float wickWidthPixels;
    float minBodyHeightPixels;
    float pad0;
    vec4  upColor;
    vec4  downColor;
} pc;

layout(location = 0) in vec4  iOhlc;   // normalized 0..1: open, high, low, close
layout(location = 1) in float iIndex;  // candle index in base candle space (may be fractional for LOD groups)

layout(location = 0) out flat vec4 vColor;

// Two counter-clockwise triangles forming a quad.
const vec2 kCorners[6] = vec2[6](
    vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0),
    vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0)
);

void main()
{
    const int  part   = gl_VertexIndex / 6;      // 0 = candle body, 1 = wick
    const vec2 corner = kCorners[gl_VertexIndex % 6];

    // iIndex is the fractional base-space index of the candle's centre.
    const float centerX = pc.plot.x + (iIndex - pc.leftIndex + 0.5) * pc.pixelsPerCandle;

    // plot.z = plotWidth, plot.w = plotHeight.  Prices are pre-normalised to [0,1].
    const float plotH  = pc.plot.w;
    const float yOpen  = pc.plot.y + (1.0 - iOhlc.x) * plotH;
    const float yHigh  = pc.plot.y + (1.0 - iOhlc.y) * plotH;
    const float yLow   = pc.plot.y + (1.0 - iOhlc.z) * plotH;
    const float yClose = pc.plot.y + (1.0 - iOhlc.w) * plotH;

    // Body: enforce a minimum visible height so a doji is always rendered.
    float bodyTop    = min(yOpen, yClose);
    float bodyBottom = max(yOpen, yClose);
    const float rawBodyH   = bodyBottom - bodyTop;
    const float clampedH   = max(rawBodyH, pc.minBodyHeightPixels);
    const float bodyCenter = (bodyTop + bodyBottom) * 0.5;
    bodyTop    = bodyCenter - clampedH * 0.5;
    bodyBottom = bodyCenter + clampedH * 0.5;

    const float halfBody = max(pc.pixelsPerCandle * pc.bodyWidthRatio * 0.5, 0.5);
    const float halfWick = max(pc.wickWidthPixels * 0.5, 0.5);

    float x0, x1, y0, y1;
    if (part == 0) {
        // Candle body
        x0 = centerX - halfBody;
        x1 = centerX + halfBody;
        y0 = bodyTop;
        y1 = bodyBottom;
    } else {
        // Full wick (high to low)
        x0 = centerX - halfWick;
        x1 = centerX + halfWick;
        y0 = yHigh;
        y1 = yLow;
    }

    const vec2 pixel = vec2(mix(x0, x1, corner.x), mix(y0, y1, corner.y));
    // Flip Y: Vulkan NDC has +Y down, screen pixels have +Y down too.
    const vec2 ndc = vec2(pixel.x / pc.viewport.x * 2.0 - 1.0,
                          pixel.y / pc.viewport.y * 2.0 - 1.0);

    gl_Position = vec4(ndc, 0.0, 1.0);
    vColor = (iOhlc.w >= iOhlc.x) ? pc.upColor : pc.downColor;
}
