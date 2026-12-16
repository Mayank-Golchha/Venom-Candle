#pragma once

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace vc::ml::lc {

constexpr double NaN = std::numeric_limits<double>::quiet_NaN();
inline bool isnan_(double x) { return std::isnan(x); }

struct Bar {
    std::string time;
    double open{}, high{}, low{}, close{};
};

enum Direction { SHORT = -1, NEUTRAL = 0, LONG = 1 };

struct Settings {
    int neighborsCount = 8;
    int maxBarsBack = 2000;
    int labelHorizon = 4;
    enum FType { RSI, WT, CCI, ADX };
    struct Feature { FType type; int a; int b; };
    std::vector<Feature> features = {
        {RSI, 14, 1}, {WT, 10, 11}, {CCI, 20, 1}, {ADX, 20, 2}, {RSI, 9, 1}};
    bool useVolatilityFilter = true;
    bool useRegimeFilter = true;
    bool useAdxFilter = false;
    double regimeThreshold = -0.1;
    double adxThreshold = 20.0;
    bool useKernelFilter = true;
    int kernelLookback = 8;
    double kernelRelWeight = 8.0;
    int kernelStartAtBar = 25;
};

struct Result {
    double prediction = 0;
    int signal = NEUTRAL;
    bool filterPass = false;
    double kernel = NaN;
    bool startLong = false;
    bool startShort = false;
};

std::vector<Result> run(const std::vector<Bar>& bars, const Settings& settings = Settings{});

// Stateful form of the supplied classifier. reset() performs the historical
// warm-up once; append() evaluates only the newly closed candle afterwards.
class Incremental {
public:
    explicit Incremental(Settings settings = Settings{});
    ~Incremental();
    Incremental(const Incremental&) = delete;
    Incremental& operator=(const Incremental&) = delete;
    void reset(const std::vector<Bar>& bars);
    void reset(const std::vector<Bar>& bars, Settings settings);
    Result append(const Bar& bar);
    [[nodiscard]] const std::vector<Bar>& bars() const noexcept;
    [[nodiscard]] const std::vector<Result>& results() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vc::ml::lc
