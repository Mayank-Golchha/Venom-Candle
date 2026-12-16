#pragma once

#include <boost/json.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vc {

class DesktopHostBridge {
public:
    struct Command {
        std::string correlationId;
        std::string name;
        boost::json::object payload;
    };

    DesktopHostBridge();
    ~DesktopHostBridge();
    DesktopHostBridge(const DesktopHostBridge&) = delete;
    DesktopHostBridge& operator=(const DesktopHostBridge&) = delete;

    void start();
    void stop() noexcept;
    [[nodiscard]] std::vector<Command> takeCommands();
    void respond(std::string correlationId, boost::json::object response);
    void emitEvent(std::string name, boost::json::object payload);

private:
    void workerLoop();
    void writerLoop();
    bool connectPipe();
    bool writeMessage(const boost::json::object& message);

    std::atomic<bool> m_stopping{false};
    std::thread m_worker;
    std::thread m_writer;
    std::mutex m_pipeMutex;
    std::mutex m_queueMutex;
    std::deque<Command> m_commands;
    std::deque<boost::json::object> m_replies;
    std::condition_variable m_replyCv;
    std::uint64_t m_nextHostEvent = 1;
#if defined(_WIN32)
    void* m_pipe = reinterpret_cast<void*>(static_cast<std::intptr_t>(-1));
#endif
};

} // namespace vc
