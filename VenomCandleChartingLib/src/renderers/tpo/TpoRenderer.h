#pragma once

#include <memory>
#include <unordered_map>
#include "data/TpoProfile.h"

struct ImDrawList;

namespace vc {
class Chart;
class TpoMinuteStore;
struct ChartLayout;

class TpoRenderer {
public:
    void draw(ImDrawList* draw, const Chart& chart, const ChartLayout& layout);
private:
    struct Entry {
        double low, high;
        TpoProfile profile;
    };
    std::weak_ptr<TpoMinuteStore> m_store;
    std::uint64_t m_revision = 0;
    double m_step = 0;
    std::unordered_map<TimestampNs, Entry> m_cache;
};
}
