#pragma once

#include "liquidity_history.hpp"

#include <cstdint>
#include <vector>
#include <GL/glew.h>
#include <imgui.h>

namespace liquidity {

class HeatmapRenderer {
public:
    HeatmapRenderer() = default;
    ~HeatmapRenderer();

    HeatmapRenderer(const HeatmapRenderer&) = delete;
    HeatmapRenderer& operator=(const HeatmapRenderer&) = delete;

    bool init(uint32_t columns, uint32_t priceLevels);

    // Pulls all newly published columns from lock-free LiquidityHistory and
    // uploads raw uint16 mini-float cells + ColumnInfo directly to GPU textures.
    // Returns number of columns uploaded this frame.
    uint32_t sync(const LiquidityHistory& history);

    void setScaleMax(uint32_t maxQuantity);
    void setAutoScale(bool enabled) { autoScale_ = enabled; }
    void setOpacity(float opacity);
    void setAutoCenter(bool enabled) { autoCenter_ = enabled; }
    void resetView();
    uint32_t effectiveScaleMax() const { return autoScale_ ? static_cast<uint32_t>(autoScaleMax_) : scaleMax_; }

    void draw(
        const char* title,
        int64_t priceOriginTick,
        int32_t tickSizePaise,
        float height = 600.0f
    );

    uint32_t columnCount() const { return count_; }
    uint32_t capacity() const { return columns_; }
    uint32_t priceLevels() const { return levels_; }
    uint64_t lastSeq() const { return nextSeq_; }

private:
    bool createShaderProgram();
    bool createQuadGeometry();
    bool ensureFboSize(int width, int height);
    void renderToFbo(int width, int height, float rowStart, float rowEnd);

    GLuint qtyTexture_ = 0;      // GL_R16UI  (columns_ x levels_)
    GLuint colInfoTexture_ = 0;  // GL_RG32I  (columns_ x 1) -> (bestBidRow, bestAskRow)

    GLuint fbo_ = 0;
    GLuint colorTexture_ = 0;    // GL_RGBA8  (fboWidth_ x fboHeight_)
    int fboWidth_ = 0;
    int fboHeight_ = 0;

    GLuint program_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;

    // Cached uniform locations
    GLint uQtyTexLoc_ = -1;
    GLint uColInfoTexLoc_ = -1;
    GLint uColumnsLoc_ = -1;
    GLint uLevelsLoc_ = -1;
    GLint uOldestLoc_ = -1;
    GLint uCountLoc_ = -1;
    GLint uRowStartLoc_ = -1;
    GLint uRowEndLoc_ = -1;
    GLint uScaleMaxLoc_ = -1;
    GLint uOpacityLoc_ = -1;

    uint32_t columns_ = 0;
    uint32_t levels_ = 0;

    uint32_t writeIndex_ = 0;
    uint32_t count_ = 0;
    uint64_t nextSeq_ = 0;

    uint32_t scaleMax_ = 1000;
    bool autoScale_ = true;
    float autoScaleMax_ = 1000.0f;
    float opacity_ = 1.0f;

    // Interactive vertical viewport in [0, levels_]
    bool autoCenter_ = true;
    float viewCenterRow_ = 0.0f;
    float viewSpanRows_ = 256.0f;

    std::vector<uint16_t> colBuffer_;
    std::vector<ColumnInfo> colMeta_;

    bool initialized_ = false;
};

} // namespace liquidity
