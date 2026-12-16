#include "indicators/api/Indicator.h"

#include <algorithm>
#include <utility>

#include <imgui.h>

namespace vc {
namespace {

bool editColor(const char* label, Color* color)
{
    float rgba[4] = {color->r, color->g, color->b, color->a};
    const bool changed = ImGui::ColorEdit4(
        label, rgba,
        ImGuiColorEditFlags_NoInputs     |
        ImGuiColorEditFlags_AlphaPreview |
        ImGuiColorEditFlags_PickerHueWheel);
    if (changed) {
        *color = Color{rgba[0], rgba[1], rgba[2], rgba[3]};
    }
    return changed;
}

} // namespace

void Indicator::addIntParam(std::string label, int* value,
                            int minValue, int maxValue,
                            bool showInSettings)
{
    if (value == nullptr) return;
    m_params.push_back(IndicatorParam{std::move(label),
                                      IndicatorParamType::Int,
                                      value,
                                      static_cast<double>(minValue),
                                      static_cast<double>(maxValue),
                                      "%d",
                                      showInSettings});
}

void Indicator::addFloatParam(std::string label, float* value,
                              float minValue, float maxValue,
                              const char* format,
                              bool showInSettings)
{
    if (value == nullptr) return;
    m_params.push_back(IndicatorParam{std::move(label),
                                      IndicatorParamType::Float,
                                      value,
                                      static_cast<double>(minValue),
                                      static_cast<double>(maxValue),
                                      format != nullptr ? format : "%.2f",
                                      showInSettings});
}

void Indicator::addDoubleParam(std::string label, double* value,
                               double minValue, double maxValue,
                               const char* format,
                               bool showInSettings)
{
    if (value == nullptr) return;
    m_params.push_back(IndicatorParam{std::move(label),
                                      IndicatorParamType::Double,
                                      value,
                                      minValue,
                                      maxValue,
                                      format != nullptr ? format : "%.3f",
                                      showInSettings});
}

void Indicator::addBoolParam(std::string label, bool* value,
                             bool showInSettings)
{
    if (value == nullptr) return;
    m_params.push_back(IndicatorParam{std::move(label),
                                      IndicatorParamType::Bool,
                                      value,
                                      0.0,
                                      1.0,
                                      "%d",
                                      showInSettings});
}

void Indicator::addColorParam(std::string label, Color* value,
                              bool showInSettings)
{
    if (value == nullptr) return;
    m_params.push_back(IndicatorParam{std::move(label),
                                      IndicatorParamType::Color,
                                      value,
                                      0.0,
                                      1.0,
                                      "%.2f",
                                      showInSettings});
}

bool Indicator::hasSettings() const noexcept
{
    for (const auto& param : m_params) {
        if (param.showInSettings && param.value != nullptr) {
            return true;
        }
    }
    return false;
}

void Indicator::initializeSettingsDraft()
{
    m_settingsDraft.clear();
    m_settingsDraft.reserve(m_params.size());
    for (const IndicatorParam& param : m_params) {
        if (param.value == nullptr) {
            m_settingsDraft.emplace_back(0);
            continue;
        }
        switch (param.type) {
        case IndicatorParamType::Int:
            m_settingsDraft.emplace_back(*static_cast<int*>(param.value)); break;
        case IndicatorParamType::Float:
            m_settingsDraft.emplace_back(*static_cast<float*>(param.value)); break;
        case IndicatorParamType::Double:
            m_settingsDraft.emplace_back(*static_cast<double*>(param.value)); break;
        case IndicatorParamType::Bool:
            m_settingsDraft.emplace_back(*static_cast<bool*>(param.value)); break;
        case IndicatorParamType::Color:
            m_settingsDraft.emplace_back(*static_cast<Color*>(param.value)); break;
        }
    }
    m_settingsDraftInitialized = true;
}

void Indicator::applySettings()
{
    if (!m_hasPendingSettings) return;
    for (std::size_t i = 0; i < m_params.size() && i < m_settingsDraft.size(); ++i) {
        const IndicatorParam& param = m_params[i];
        if (param.value == nullptr) continue;
        switch (param.type) {
        case IndicatorParamType::Int:
            *static_cast<int*>(param.value) = std::get<int>(m_settingsDraft[i]); break;
        case IndicatorParamType::Float:
            *static_cast<float*>(param.value) = std::get<float>(m_settingsDraft[i]); break;
        case IndicatorParamType::Double:
            *static_cast<double*>(param.value) = std::get<double>(m_settingsDraft[i]); break;
        case IndicatorParamType::Bool:
            *static_cast<bool*>(param.value) = std::get<bool>(m_settingsDraft[i]); break;
        case IndicatorParamType::Color:
            *static_cast<Color*>(param.value) = std::get<Color>(m_settingsDraft[i]); break;
        }
    }
    m_hasPendingSettings = false;
    onSettingsChanged();
    initializeSettingsDraft();
    invalidate();
}

void Indicator::resetSettingsDraft() noexcept
{
    m_settingsDraft.clear();
    m_settingsDraftInitialized = false;
    m_hasPendingSettings = false;
}

bool Indicator::drawSettingsUi()
{
    if (!m_settingsDraftInitialized || m_settingsDraft.size() != m_params.size())
        initializeSettingsDraft();
    bool changed = false;
    for (std::size_t index = 0; index < m_params.size(); ++index) {
        auto& param = m_params[index];
        if (!param.showInSettings || param.value == nullptr) {
            continue;
        }

        switch (param.type) {
        case IndicatorParamType::Int: {
            auto* value = &std::get<int>(m_settingsDraft[index]);
            const int minValue = static_cast<int>(param.minValue);
            const int maxValue = static_cast<int>(param.maxValue);
            ImGui::SetNextItemWidth(76.0f);
            if (ImGui::InputInt(param.label.c_str(), value, 0, 0)) {
                *value = std::clamp(*value, minValue, maxValue);
                changed = true;
            }
            break;
        }
        case IndicatorParamType::Float: {
            auto* value = &std::get<float>(m_settingsDraft[index]);
            ImGui::SetNextItemWidth(76.0f);
            if (ImGui::InputFloat(param.label.c_str(), value, 0.0f, 0.0f, param.format)) {
                *value = std::clamp(*value,
                    static_cast<float>(param.minValue),
                    static_cast<float>(param.maxValue));
                changed = true;
            }
            break;
        }
        case IndicatorParamType::Double: {
            auto* value = &std::get<double>(m_settingsDraft[index]);
            ImGui::SetNextItemWidth(76.0f);
            if (ImGui::InputDouble(param.label.c_str(), value, 0.0, 0.0, param.format)) {
                *value = std::clamp(*value, param.minValue, param.maxValue);
                changed = true;
            }
            break;
        }
        case IndicatorParamType::Bool: {
            auto* value = &std::get<bool>(m_settingsDraft[index]);
            changed |= ImGui::Checkbox(param.label.c_str(), value);
            break;
        }
        case IndicatorParamType::Color: {
            changed |= editColor(param.label.c_str(),
                                 &std::get<Color>(m_settingsDraft[index]));
            break;
        }
        }
    }

    if (changed) m_hasPendingSettings = true;
    return changed;
}

} // namespace vc
