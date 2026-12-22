#pragma once

#include <array>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "pine/ast.hpp"

namespace vc {

class TradingBuddy {
public:
    struct GeneratedIndicator {
        std::string name;
        std::string source;
        std::string replaceName;
        std::shared_ptr<pine::Program> program;
    };

    TradingBuddy();
    void draw(float x, float y, float width, float height, bool& open);
    std::optional<GeneratedIndicator> takeGeneratedIndicator();
    void indicatorAdded(GeneratedIndicator indicator);

private:
    struct Message { std::string role; std::string text; };
    struct Response {
        std::string text;
        std::optional<GeneratedIndicator> indicator;
    };
    void loadSettings();
    void saveSettings() const;
    void sendMessage();

    int m_tab = 0;
    int m_provider = 0;
    std::array<char, 512> m_model{};
    std::array<char, 1024> m_baseUrl{};
    std::array<char, 2048> m_apiKey{};
    std::array<char, 8192> m_input{};
    std::vector<Message> m_messages;
    std::future<Response> m_pending;
    std::optional<GeneratedIndicator> m_readyIndicator;
    std::optional<GeneratedIndicator> m_currentIndicator;
    std::string m_status;
};

} // namespace vc
