#pragma once

#include <string>
#include <utility>
#include <iosfwd>
#include <string_view>
#include <variant>
#include <vector>

#include "indicators/api/IndicatorTypes.h"
#include "data/Footprint.h"

namespace vc {

enum class IndicatorKind { Overlay, Annotation, Pane };

// Base for every indicator type. Lightweight — no data storage here.
class Indicator {
public:
    virtual ~Indicator() = default;
    [[nodiscard]] virtual std::string_view name()  const noexcept = 0;
    [[nodiscard]] virtual IndicatorKind    kind()  const noexcept = 0;
    // Return true when computed values depend on footprint rows. This causes
    // an update when historical or live footprint data changes independently
    // of the candle series.
    [[nodiscard]] virtual bool usesFootprints() const noexcept { return false; }
    [[nodiscard]] virtual bool usesMarketDepth() const noexcept { return false; }
    // Called on the chart thread when a chart changes symbol. Stateful
    // indicators can load/save per-symbol settings here.
    virtual void setActiveSymbol(std::string_view symbol) { (void)symbol; }

    // Generic, parameter-driven settings UI. Indicators register their
    // editable values with add*Param(); every parameter whose
    // `showInSettings` flag is true is rendered here automatically.
    // Returns true when any parameter changed.
    virtual bool drawSettingsUi();
    [[nodiscard]] bool hasPendingSettings() const noexcept { return m_hasPendingSettings; }
    void applySettings();
    void writeParameters(std::ostream& out) const;
    bool readParameters(std::istream& in);
    [[nodiscard]] std::string_view templateName() const noexcept { return m_templateName.empty() ? name() : std::string_view(m_templateName); }
    void setTemplateName(std::string name) { m_templateName = std::move(name); }
    [[nodiscard]] const std::string& templateScript() const noexcept { return m_templateScript; }
    void setTemplateScript(std::string source) { m_templateScript = std::move(source); }
    void resetSettingsDraft() noexcept;

    // True when at least one registered parameter is exposed in the popup.
    [[nodiscard]] bool hasSettings() const noexcept;

    // Mark computed data stale so the next update() recomputes from scratch.
    // Derived classes override this to hook into their compute pipeline.
    virtual void invalidate() noexcept {}

    bool visible = true;

protected:
    // ---- Parameter registration -----------------------------------------
    // `showInSettings` is the opt-in flag: pass false to register a value
    // without exposing it to the user.

    void addIntParam(std::string label, int* value,
                     int minValue, int maxValue,
                     bool showInSettings = true);
    void addIntChoiceParam(std::string label, int* value, std::vector<std::string> choices);

    void addFloatParam(std::string label, float* value,
                       float minValue, float maxValue,
                       const char* format = "%.2f",
                       bool showInSettings = true);

    void addDoubleParam(std::string label, double* value,
                        double minValue, double maxValue,
                        const char* format = "%.3f",
                        bool showInSettings = true);

    void addBoolParam(std::string label, bool* value,
                      bool showInSettings = true);

    void addColorParam(std::string label, Color* value,
                       bool showInSettings = true);

    // Called after the user edits a parameter, before invalidate().
    virtual void onSettingsChanged() {}

    std::vector<IndicatorParam> m_params;

private:
    std::string m_templateScript;
    std::string m_templateName;
    using ParamDraft = std::variant<int, float, double, bool, Color>;
    void initializeSettingsDraft();
    std::vector<ParamDraft> m_settingsDraft;
    bool m_settingsDraftInitialized = false;
    bool m_hasPendingSettings = false;
};

} // namespace vc
