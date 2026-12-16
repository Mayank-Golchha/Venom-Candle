#include "heatmap_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace liquidity {

namespace {

constexpr const char* kVertexShaderSrc = R"GLSL(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;
out vec2 vUv;
void main() {
    vUv = aUv;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)GLSL";

constexpr const char* kFragmentShaderSrc = R"GLSL(
#version 330 core
in vec2 vUv;
out vec4 fragColor;

uniform usampler2D uQtyTex;
uniform isampler2D uColInfoTex;

uniform int uColumns;
uniform int uLevels;
uniform int uOldest;
uniform int uCount;
uniform float uRowStart;
uniform float uRowEnd;
uniform float uScaleMax;
uniform float uOpacity;

float decodeQuantity(uint v) {
    if (v < 2048u) return float(v);
    uint b = ((v - 2048u) + (138u << 11)) << 12;
    return uintBitsToFloat(b);
}

vec3 bidPalette(float t) {
    // Deep navy -> cobalt -> cyan -> bright ice
    vec3 c0 = vec3(0.03, 0.06, 0.16);
    vec3 c1 = vec3(0.06, 0.30, 0.72);
    vec3 c2 = vec3(0.08, 0.76, 0.92);
    vec3 c3 = vec3(0.85, 0.98, 1.00);
    if (t < 0.33) return mix(c0, c1, t / 0.33);
    if (t < 0.72) return mix(c1, c2, (t - 0.33) / 0.39);
    return mix(c2, c3, (t - 0.72) / 0.28);
}

vec3 askPalette(float t) {
    // Deep maroon -> crimson -> amber/orange -> bright gold-white
    vec3 c0 = vec3(0.18, 0.03, 0.05);
    vec3 c1 = vec3(0.75, 0.12, 0.12);
    vec3 c2 = vec3(0.98, 0.58, 0.10);
    vec3 c3 = vec3(1.00, 0.96, 0.75);
    if (t < 0.33) return mix(c0, c1, t / 0.33);
    if (t < 0.72) return mix(c1, c2, (t - 0.33) / 0.39);
    return mix(c2, c3, (t - 0.72) / 0.28);
}

void main() {
    vec4 bg = vec4(0.035, 0.043, 0.062, 1.0);
    if (uCount <= 0) {
        fragColor = bg;
        return;
    }

    int slot = clamp(int(floor(vUv.x * float(uColumns))), 0, uColumns - 1);
    int emptyCols = uColumns - uCount;
    if (slot < emptyCols) {
        fragColor = bg;
        return;
    }

    int logicalCol = slot - emptyCols;
    int texCol = (uOldest + logicalCol) % uColumns;

    float rowF = mix(uRowStart, uRowEnd, vUv.y);
    int row = int(floor(rowF));
    if (row < 0 || row >= uLevels) {
        fragColor = bg;
        return;
    }

    ivec2 bbo = texelFetch(uColInfoTex, ivec2(texCol, 0), 0).rg;
    int bestBidRow = bbo.r;
    int bestAskRow = bbo.g;

    vec3 color = bg.rgb;

    // Only draw liquidity outside the inside spread
    bool inSpread = (bestBidRow >= 0 && bestAskRow >= 0 && row > bestBidRow && row < bestAskRow);
    if (!inSpread) {
        uint rawQty = texelFetch(uQtyTex, ivec2(texCol, row), 0).r;
        if (rawQty > 0u) {
            float qty = decodeQuantity(rawQty);
            float denom = log(1.0 + max(1.0, uScaleMax));
            float norm = clamp(log(1.0 + qty) / denom, 0.0, 1.0);
            norm = pow(norm, 1.45);

            bool isBid = false;
            if (bestBidRow >= 0 && bestAskRow >= 0) {
                isBid = (row <= bestBidRow);
            } else if (bestBidRow >= 0) {
                isBid = true;
            }

            vec3 heat = isBid ? bidPalette(norm) : askPalette(norm);
            float alpha = clamp((0.12 + 0.88 * norm) * uOpacity, 0.0, 1.0);
            color = mix(bg.rgb, heat, alpha);
        }
    }

    // Crisp 1-row best bid / best ask lines
    if (row == bestBidRow) {
        color = mix(color, vec3(0.12, 0.94, 0.55), 0.90);
    } else if (row == bestAskRow) {
        color = mix(color, vec3(1.00, 0.24, 0.30), 0.90);
    }

    fragColor = vec4(color, 1.0);
}
)GLSL";

GLuint compileShader(GLenum type, const char* src) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);

    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Heatmap shader compile error: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

HeatmapRenderer::~HeatmapRenderer() {
    if (colorTexture_) glDeleteTextures(1, &colorTexture_);
    if (fbo_) glDeleteFramebuffers(1, &fbo_);
    if (qtyTexture_) glDeleteTextures(1, &qtyTexture_);
    if (colInfoTexture_) glDeleteTextures(1, &colInfoTexture_);
    if (program_) glDeleteProgram(program_);
    if (vbo_) glDeleteBuffers(1, &vbo_);
    if (vao_) glDeleteVertexArrays(1, &vao_);
}

bool HeatmapRenderer::createShaderProgram() {
    GLuint vs = compileShader(GL_VERTEX_SHADER, kVertexShaderSrc);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, kFragmentShaderSrc);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return false;
    }

    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(program_, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Heatmap shader link error: %s\n", log);
        glDeleteProgram(program_);
        program_ = 0;
        return false;
    }

    uQtyTexLoc_ = glGetUniformLocation(program_, "uQtyTex");
    uColInfoTexLoc_ = glGetUniformLocation(program_, "uColInfoTex");
    uColumnsLoc_ = glGetUniformLocation(program_, "uColumns");
    uLevelsLoc_ = glGetUniformLocation(program_, "uLevels");
    uOldestLoc_ = glGetUniformLocation(program_, "uOldest");
    uCountLoc_ = glGetUniformLocation(program_, "uCount");
    uRowStartLoc_ = glGetUniformLocation(program_, "uRowStart");
    uRowEndLoc_ = glGetUniformLocation(program_, "uRowEnd");
    uScaleMaxLoc_ = glGetUniformLocation(program_, "uScaleMax");
    uOpacityLoc_ = glGetUniformLocation(program_, "uOpacity");

    return true;
}

bool HeatmapRenderer::createQuadGeometry() {
    // Fullscreen quad in NDC with UV (0,0) bottom-left to (1,1) top-right
    static constexpr float kQuadVertices[] = {
        -1.0f, -1.0f, 0.0f, 0.0f,
         1.0f, -1.0f, 1.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 1.0f,
        -1.0f, -1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 1.0f,
    };

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuadVertices), kQuadVertices, GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    return vao_ != 0 && vbo_ != 0;
}

bool HeatmapRenderer::ensureFboSize(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (fbo_ && fboWidth_ == width && fboHeight_ == height) return true;

    if (!fbo_) glGenFramebuffers(1, &fbo_);
    if (!colorTexture_) glGenTextures(1, &colorTexture_);

    glBindTexture(GL_TEXTURE_2D, colorTexture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorTexture_, 0);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        std::fprintf(stderr, "Heatmap FBO incomplete: 0x%x\n", status);
        return false;
    }

    fboWidth_ = width;
    fboHeight_ = height;
    return true;
}

bool HeatmapRenderer::init(uint32_t columns, uint32_t priceLevels) {
    if (!columns || !priceLevels)
        return false;

    columns_ = columns;
    levels_ = priceLevels;

    writeIndex_ = 0;
    count_ = 0;
    nextSeq_ = 0;

    viewCenterRow_ = static_cast<float>(levels_) * 0.5f;
    viewSpanRows_ = std::min(static_cast<float>(levels_), 256.0f);

    colBuffer_.resize(levels_);
    colMeta_.resize(columns_);

    glGenTextures(1, &qtyTexture_);
    glBindTexture(GL_TEXTURE_2D, qtyTexture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(
        GL_TEXTURE_2D, 0, GL_R16UI,
        static_cast<GLsizei>(columns_), static_cast<GLsizei>(levels_),
        0, GL_RED_INTEGER, GL_UNSIGNED_SHORT, nullptr
    );

    glGenTextures(1, &colInfoTexture_);
    glBindTexture(GL_TEXTURE_2D, colInfoTexture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(
        GL_TEXTURE_2D, 0, GL_RG32I,
        static_cast<GLsizei>(columns_), 1,
        0, GL_RG_INTEGER, GL_INT, nullptr
    );
    glBindTexture(GL_TEXTURE_2D, 0);

    if (!createShaderProgram() || !createQuadGeometry())
        return false;

    initialized_ = qtyTexture_ != 0 && colInfoTexture_ != 0 && program_ != 0;
    return initialized_;
}

uint32_t HeatmapRenderer::sync(const LiquidityHistory& history) {
    if (!initialized_)
        return 0;

    const uint64_t pub = history.published();
    if (pub <= nextSeq_)
        return 0;

    // If producer lapped us, jump forward to the oldest intact column.
    if (pub - nextSeq_ > columns_) {
        nextSeq_ = pub - columns_;
    }

    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    uint32_t uploaded = 0;
    ColumnInfo info{};

    while (nextSeq_ < pub) {
        if (!history.readColumn(nextSeq_, colBuffer_, info)) {
            // Overwritten mid-read; skip to newest window.
            const uint64_t newPub = history.published();
            if (newPub > columns_) {
                nextSeq_ = newPub - columns_;
                continue;
            }
            ++nextSeq_;
            continue;
        }

        glBindTexture(GL_TEXTURE_2D, qtyTexture_);
        glTexSubImage2D(
            GL_TEXTURE_2D, 0,
            static_cast<GLint>(writeIndex_), 0,
            1, static_cast<GLsizei>(levels_),
            GL_RED_INTEGER, GL_UNSIGNED_SHORT, colBuffer_.data()
        );

        const int32_t bbo[2] = { info.bestBidRow, info.bestAskRow };
        glBindTexture(GL_TEXTURE_2D, colInfoTexture_);
        glTexSubImage2D(
            GL_TEXTURE_2D, 0,
            static_cast<GLint>(writeIndex_), 0,
            1, 1,
            GL_RG_INTEGER, GL_INT, bbo
        );

        colMeta_[writeIndex_] = info;

        // Track visible book peak for smooth auto-contrast scaling
        uint32_t colPeak = 0;
        const int32_t loRow = std::max<int32_t>(0, (info.bestBidRow >= 0 ? info.bestBidRow - 128 : 0));
        const int32_t hiRow = std::min<int32_t>(static_cast<int32_t>(levels_), (info.bestAskRow >= 0 ? info.bestAskRow + 128 : static_cast<int32_t>(levels_)));
        for (int32_t r = loRow; r < hiRow; ++r) {
            if (colBuffer_[r] > 0) {
                colPeak = std::max(colPeak, decodeQuantity(colBuffer_[r]));
            }
        }
        if (colPeak > 0) {
            const float peakF = static_cast<float>(colPeak);
            if (peakF > autoScaleMax_) {
                autoScaleMax_ = autoScaleMax_ * 0.7f + peakF * 0.3f;
            } else {
                autoScaleMax_ = std::max(250.0f, autoScaleMax_ * 0.985f + peakF * 0.015f);
            }
        }

        writeIndex_ = (writeIndex_ + 1) % columns_;
        count_ = std::min(count_ + 1, columns_);
        ++nextSeq_;
        ++uploaded;
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    return uploaded;
}

void HeatmapRenderer::setScaleMax(uint32_t maxQuantity) {
    scaleMax_ = std::max(1u, maxQuantity);
}

void HeatmapRenderer::setOpacity(float opacity) {
    opacity_ = std::clamp(opacity, 0.0f, 1.0f);
}

void HeatmapRenderer::resetView() {
    autoCenter_ = true;
    viewSpanRows_ = std::min(static_cast<float>(levels_), 256.0f);
}

void HeatmapRenderer::renderToFbo(int width, int height, float rowStart, float rowEnd) {
    if (!ensureFboSize(width, height))
        return;

    GLint prevFbo = 0;
    GLint prevViewport[4] = {0, 0, 0, 0};
    GLint prevProgram = 0;
    GLint prevVao = 0;
    GLboolean prevBlend = glIsEnabled(GL_BLEND);
    GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);

    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, width, height);
    if (prevBlend) glDisable(GL_BLEND);
    if (prevScissor) glDisable(GL_SCISSOR_TEST);

    glUseProgram(program_);

    const int oldest = (count_ == columns_) ? static_cast<int>(writeIndex_) : 0;

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, qtyTexture_);
    glUniform1i(uQtyTexLoc_, 0);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, colInfoTexture_);
    glUniform1i(uColInfoTexLoc_, 1);

    glUniform1i(uColumnsLoc_, static_cast<int>(columns_));
    glUniform1i(uLevelsLoc_, static_cast<int>(levels_));
    glUniform1i(uOldestLoc_, oldest);
    glUniform1i(uCountLoc_, static_cast<int>(count_));
    glUniform1f(uRowStartLoc_, rowStart);
    glUniform1f(uRowEndLoc_, rowEnd);
    glUniform1f(uScaleMaxLoc_, static_cast<float>(effectiveScaleMax()));
    glUniform1f(uOpacityLoc_, opacity_);

    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    glBindVertexArray(static_cast<GLuint>(prevVao));
    glUseProgram(static_cast<GLuint>(prevProgram));
    glActiveTexture(GL_TEXTURE0);
    if (prevBlend) glEnable(GL_BLEND);
    if (prevScissor) glEnable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
}

void HeatmapRenderer::draw(
    const char* title,
    int64_t priceOriginTick,
    int32_t tickSizePaise,
    float height
) {
    if (!initialized_)
        return;

    ImGui::Begin(title);

    ImVec2 available = ImGui::GetContentRegionAvail();
    const float axisWidth = 90.0f;
    const float plotWidth = std::max(1.0f, available.x - axisWidth);
    const float plotHeight = std::max(100.0f, height);

    // Auto-center around latest BBO if enabled
    if (autoCenter_ && count_ > 0) {
        const uint32_t latestIdx = (writeIndex_ + columns_ - 1) % columns_;
        const ColumnInfo& latest = colMeta_[latestIdx];
        if (latest.bestBidRow >= 0 && latest.bestAskRow >= 0) {
            viewCenterRow_ = 0.5f * (latest.bestBidRow + latest.bestAskRow);
        } else if (latest.bestBidRow >= 0) {
            viewCenterRow_ = static_cast<float>(latest.bestBidRow);
        } else if (latest.bestAskRow >= 0) {
            viewCenterRow_ = static_cast<float>(latest.bestAskRow);
        }
    }

    const float halfSpan = std::clamp(viewSpanRows_ * 0.5f, 4.0f, static_cast<float>(levels_) * 0.5f);
    viewCenterRow_ = std::clamp(viewCenterRow_, halfSpan, static_cast<float>(levels_) - halfSpan);
    const float rowStart = viewCenterRow_ - halfSpan;
    const float rowEnd = viewCenterRow_ + halfSpan;

    // GPU shader pass into FBO
    renderToFbo(static_cast<int>(plotWidth), static_cast<int>(plotHeight), rowStart, rowEnd);

    const ImVec2 cursorStart = ImGui::GetCursorScreenPos();
    ImVec2 plotMin(cursorStart.x + axisWidth, cursorStart.y);
    ImVec2 plotMax(plotMin.x + plotWidth, plotMin.y + plotHeight);

    ImDrawList* drawList = ImGui::GetWindowDrawList();

    // Draw GPU-rendered heatmap texture (flip V because FBO UV y=0 is bottom)
    drawList->AddImage(
        (ImTextureID)(intptr_t)colorTexture_,
        plotMin,
        plotMax,
        ImVec2(0.0f, 1.0f),
        ImVec2(1.0f, 0.0f)
    );

    // Price axis & horizontal grid lines
    for (int i = 0; i <= 8; ++i) {
        const float fraction = static_cast<float>(i) / 8.0f;
        const float y = plotMin.y + fraction * plotHeight;
        const float row = rowEnd - fraction * (rowEnd - rowStart);
        const int64_t tick = priceOriginTick + static_cast<int64_t>(std::llround(row));
        const double price = static_cast<double>(tick) * tickSizePaise / 100.0;

        char label[32];
        std::snprintf(label, sizeof(label), "%.2f", price);

        drawList->AddText(
            ImVec2(cursorStart.x, y - 7.0f),
            IM_COL32(190, 195, 205, 255),
            label
        );
        drawList->AddLine(
            ImVec2(plotMin.x, y),
            ImVec2(plotMax.x, y),
            IM_COL32(60, 68, 82, 90)
        );
    }

    drawList->AddRect(plotMin, plotMax, IM_COL32(75, 82, 95, 255));

    // Interactive zoom, pan, and hover
    ImGui::SetCursorScreenPos(plotMin);
    ImGui::InvisibleButton("##heatmap_canvas", ImVec2(plotWidth, plotHeight));

    if (ImGui::IsItemHovered()) {
        const ImGuiIO& io = ImGui::GetIO();

        // Mouse wheel zooms vertical price span around cursor
        if (io.MouseWheel != 0.0f) {
            autoCenter_ = false;
            const float factor = (io.MouseWheel > 0.0f) ? 0.85f : 1.18f;
            viewSpanRows_ = std::clamp(viewSpanRows_ * factor, 16.0f, static_cast<float>(levels_));
        }

        // Left or middle drag pans price axis
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) ||
            ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            autoCenter_ = false;
            const float deltaRows = (io.MouseDelta.y / plotHeight) * (rowEnd - rowStart);
            viewCenterRow_ += deltaRows;
        }

        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            resetView();
        }

        if (count_ > 0) {
            const float xFrac = std::clamp((io.MousePos.x - plotMin.x) / plotWidth, 0.0f, 0.999999f);
            const float yFrac = std::clamp((io.MousePos.y - plotMin.y) / plotHeight, 0.0f, 0.999999f);

            const uint32_t slot = std::min(static_cast<uint32_t>(xFrac * columns_), columns_ - 1);
            const uint32_t emptyCols = columns_ - count_;
            const float hoverRow = rowEnd - yFrac * (rowEnd - rowStart);
            const int64_t tick = priceOriginTick + static_cast<int64_t>(std::llround(hoverRow));
            const double price = static_cast<double>(tick) * tickSizePaise / 100.0;

            ImGui::BeginTooltip();
            ImGui::Text("Price: %.2f (tick %lld)", price, static_cast<long long>(tick));
            if (slot >= emptyCols) {
                const uint32_t logicalCol = slot - emptyCols;
                const uint32_t oldest = (count_ == columns_) ? writeIndex_ : 0;
                const uint32_t ringCol = (oldest + logicalCol) % columns_;
                const ColumnInfo& ci = colMeta_[ringCol];
                if (ci.bestBidRow >= 0) {
                    const double bidPx = static_cast<double>(priceOriginTick + ci.bestBidRow) * tickSizePaise / 100.0;
                    ImGui::Text("Best Bid: %.2f", bidPx);
                }
                if (ci.bestAskRow >= 0) {
                    const double askPx = static_cast<double>(priceOriginTick + ci.bestAskRow) * tickSizePaise / 100.0;
                    ImGui::Text("Best Ask: %.2f", askPx);
                }
                ImGui::Text("Col: %u / %u", logicalCol + 1, count_);
            }
            ImGui::EndTooltip();
        }
    }

    ImGui::SetCursorScreenPos(ImVec2(cursorStart.x, cursorStart.y + plotHeight));
    ImGui::Dummy(ImVec2(available.x, 4.0f));
    ImGui::End();
}

} // namespace liquidity
