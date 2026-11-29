#include "ipc.h"

#include <glib-unix.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <sys/file.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace cm {
namespace {

std::string runtimeDir() {
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    if (xdg && *xdg) {
        return xdg;
    }
    return "/tmp";
}

std::string trimLine(std::string line) {
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
        line.pop_back();
    }
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
        line.erase(line.begin());
    }
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
        line.pop_back();
    }
    return line;
}

bool makeAddress(sockaddr_un* addr, const std::string& path) {
    if (path.size() >= sizeof(addr->sun_path)) {
        return false;
    }
    std::memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    std::memcpy(addr->sun_path, path.c_str(), path.size() + 1);
    return true;
}

} // namespace

std::string ipcSocketPath() {
    return runtimeDir() + "/catmascot-" + std::to_string(::getuid()) + ".sock";
}

bool ipcAvailable() {
    std::error_code ec;
    return std::filesystem::exists(ipcSocketPath(), ec);
}

bool ipcSend(const std::string& command, std::string* reply, std::string* error) {
    if (reply) {
        reply->clear();
    }
    if (error) {
        error->clear();
    }
    const std::string path = ipcSocketPath();
    sockaddr_un addr{};
    if (!makeAddress(&addr, path)) {
        if (error) {
            *error = "socket path too long";
        }
        return false;
    }

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        if (error) {
            *error = std::string("socket: ") + std::strerror(errno);
        }
        return false;
    }
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        if (error) {
            *error = "no running instance";
        }
        ::close(fd);
        return false;
    }

    std::string line = command;
    line.push_back('\n');
    const ssize_t sent = ::send(fd, line.data(), line.size(), MSG_NOSIGNAL);
    if (sent < 0) {
        if (error) {
            *error = std::string("send: ") + std::strerror(errno);
        }
        ::close(fd);
        return false;
    }
    ::shutdown(fd, SHUT_WR);

    pollfd pfd{fd, POLLIN, 0};
    const int ready = ::poll(&pfd, 1, 600);
    if (ready > 0) {
        char buffer[4096];
        const ssize_t got = ::recv(fd, buffer, sizeof(buffer) - 1, 0);
        if (got > 0) {
            buffer[got] = '\0';
            if (reply) {
                *reply = trimLine(buffer);
            }
        }
    } else if (ready == 0 && reply) {
        *reply = "ok";
    }
    ::close(fd);
    return true;
}

struct IpcServer::Impl {
    int fd = -1;
    int lockFd = -1;
    guint source = 0;
    Handler handler;
    std::string path;
    std::string lockPath;

    static gboolean onReadable(gint fd, GIOCondition condition, gpointer data) {
        auto* self = static_cast<Impl*>(data);
        (void)condition;
        for (;;) {
            const int client =
                ::accept4(fd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
            if (client < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }

            // One small command per connection; wait briefly for the newline.
            pollfd pfd{client, POLLIN, 0};
            std::string line;
            if (::poll(&pfd, 1, 25) > 0) {
                char buffer[4096];
                for (;;) {
                    const ssize_t got = ::recv(client, buffer, sizeof(buffer) - 1, 0);
                    if (got <= 0) {
                        break;
                    }
                    buffer[got] = '\0';
                    line.append(buffer, static_cast<std::size_t>(got));
                    if (line.find('\n') != std::string::npos ||
                        line.size() >= sizeof(buffer) - 1) {
                        break;
                    }
                }
            }
            line = trimLine(line);
            std::string reply = self->handler ? self->handler(line) : "err no-handler";
            reply.push_back('\n');
            (void)::send(client, reply.data(), reply.size(), MSG_NOSIGNAL);
            ::close(client);
        }
        return G_SOURCE_CONTINUE;
    }
};

IpcServer::IpcServer() : impl_(std::make_unique<Impl>()) {}

IpcServer::~IpcServer() {
    stop();
}

bool IpcServer::start(Handler handler, std::string* error) {
    if (error) {
        error->clear();
    }
    if (impl_->fd >= 0) {
        return true;
    }

    const std::string path = ipcSocketPath();
    sockaddr_un addr{};
    if (!makeAddress(&addr, path)) {
        if (error) {
            *error = "socket path too long";
        }
        return false;
    }

    // Atomic single-instance guard: probe-then-bind has a race where two
    // simultaneous launches both unlink and bind, stealing each other's path.
    const std::string lockPath = path + ".lock";
    const int lockFd = ::open(lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lockFd < 0) {
        if (error) {
            *error = std::string("lock: ") + std::strerror(errno);
        }
        return false;
    }
    if (::flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
        const int saved = errno;
        ::close(lockFd);
        if (error) {
            *error = (saved == EWOULDBLOCK || saved == EAGAIN)
                         ? "another CatMascot instance is already running"
                         : std::string("flock: ") + std::strerror(saved);
        }
        return false;
    }
    impl_->lockFd = lockFd;
    impl_->lockPath = lockPath;

    // Refuse to steal a live instance's socket.
    {
        const int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (probe >= 0) {
            const bool live =
                ::connect(probe, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
            ::close(probe);
            if (live) {
                if (error) {
                    *error = "another CatMascot instance is already running";
                }
                ::close(lockFd);
                impl_->lockFd = -1;
                impl_->lockPath.clear();
                return false;
            }
        }
    }

    ::unlink(path.c_str());
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        if (error) {
            *error = std::string("socket: ") + std::strerror(errno);
        }
        return false;
    }
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        if (error) {
            *error = std::string("bind: ") + std::strerror(errno);
        }
        ::close(fd);
        ::close(lockFd);
        impl_->lockFd = -1;
        impl_->lockPath.clear();
        return false;
    }
    ::chmod(path.c_str(), 0600);
    if (::listen(fd, 8) != 0) {
        if (error) {
            *error = std::string("listen: ") + std::strerror(errno);
        }
        ::close(fd);
        ::unlink(path.c_str());
        ::close(lockFd);
        impl_->lockFd = -1;
        impl_->lockPath.clear();
        return false;
    }

    impl_->fd = fd;
    impl_->path = path;
    impl_->handler = std::move(handler);
    impl_->source = g_unix_fd_add(fd, G_IO_IN, &Impl::onReadable, impl_.get());
    return true;
}

void IpcServer::stop() {
    if (impl_->source) {
        g_source_remove(impl_->source);
        impl_->source = 0;
    }
    if (impl_->fd >= 0) {
        ::close(impl_->fd);
        impl_->fd = -1;
    }
    if (!impl_->path.empty()) {
        ::unlink(impl_->path.c_str());
        impl_->path.clear();
    }
    if (impl_->lockFd >= 0) {
        ::close(impl_->lockFd);
        impl_->lockFd = -1;
    }
    impl_->handler = nullptr;
}

bool IpcServer::running() const {
    return impl_->fd >= 0;
}

} // namespace cm
