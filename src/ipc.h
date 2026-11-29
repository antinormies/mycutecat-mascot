#pragma once
// Single-instance control socket. The server runs on the GTK main thread;
// clients are tiny blocking local connects (no network exposure).

#include <functional>
#include <memory>
#include <string>

namespace cm {

class IpcServer {
public:
    // Handler runs on the main thread and returns the one-line reply.
    using Handler = std::function<std::string(const std::string& command)>;

    IpcServer();
    ~IpcServer();
    IpcServer(const IpcServer&) = delete;
    IpcServer& operator=(const IpcServer&) = delete;

    bool start(Handler handler, std::string* error);
    void stop();
    bool running() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Sends one command to a running instance. Returns false when no instance is
// listening; *reply receives the one-line response on success.
bool ipcSend(const std::string& command, std::string* reply, std::string* error);

bool ipcAvailable();
std::string ipcSocketPath();

} // namespace cm
