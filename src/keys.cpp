// Global keyboard listener backed by /dev/input/event* (libevdev + xkbcommon).
// Degrades gracefully to running()==false when the devices are not readable.
#include "keys.h"

#include <fcntl.h>
#include <glob.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include <libevdev/libevdev.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace cm {
namespace {

double monoSeconds() {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
}

bool isModifierCode(unsigned code) {
    switch (code) {
    case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT:
    case KEY_LEFTCTRL: case KEY_RIGHTCTRL:
    case KEY_LEFTALT: case KEY_RIGHTALT:
    case KEY_LEFTMETA: case KEY_RIGHTMETA:
        return true;
    default:
        return false;
    }
}

bool hasAnyNonPrintable(const char* buf, int n) {
    for (int i = 0; i < n; ++i) {
        unsigned char c = static_cast<unsigned char>(buf[i]);
        if (c < 0x20 || c == 0x7f) return true;
    }
    return false;
}

} // namespace

struct KeyListener::Impl {
    struct Dev {
        int fd = -1;
        libevdev* ev = nullptr;
        std::string name;
        bool closed = false;
    };

    std::vector<Dev> devs;      // owned by the reader thread once started
    std::thread th;
    std::atomic<bool> stopReq {false};
    std::atomic<bool> isRunning {false};
    int wakeFd = -1;

    mutable std::mutex mu;
    std::vector<KeyEvent> queue;
    std::string statusText;
    int count = 0;

    ~Impl() {
        for (auto& d : devs) {
            if (d.ev) libevdev_free(d.ev);
            if (d.fd >= 0) close(d.fd);
        }
        if (wakeFd >= 0) close(wakeFd);
    }

    void dropDevices() {
        for (auto& d : devs) {
            if (d.ev) libevdev_free(d.ev);
            if (d.fd >= 0) close(d.fd);
            d.ev = nullptr;
            d.fd = -1;
        }
        devs.clear();
    }
};

namespace {

struct Xkb {
    xkb_context* ctx = nullptr;
    xkb_keymap* km = nullptr;
    xkb_state* st = nullptr;
    xkb_mod_index_t shift = XKB_MOD_INVALID;
    xkb_mod_index_t ctrl = XKB_MOD_INVALID;
    xkb_mod_index_t alt = XKB_MOD_INVALID;
    xkb_mod_index_t super = XKB_MOD_INVALID;

    void init() {
        ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        if (!ctx) return;
        km = xkb_keymap_new_from_names(ctx, nullptr, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (!km) return;
        st = xkb_state_new(km);
        if (!st) return;
        shift = xkb_keymap_mod_get_index(km, XKB_MOD_NAME_SHIFT);
        ctrl = xkb_keymap_mod_get_index(km, XKB_MOD_NAME_CTRL);
        alt = xkb_keymap_mod_get_index(km, XKB_MOD_NAME_ALT);
        super = xkb_keymap_mod_get_index(km, XKB_MOD_NAME_LOGO);
    }

    bool active(xkb_mod_index_t idx) const {
        if (!st || idx == XKB_MOD_INVALID) return false;
        return xkb_state_mod_index_is_active(st, idx, XKB_STATE_MODS_EFFECTIVE) > 0;
    }

    void destroy() {
        if (st) xkb_state_unref(st);
        if (km) xkb_keymap_unref(km);
        if (ctx) xkb_context_unref(ctx);
        st = nullptr;
        km = nullptr;
        ctx = nullptr;
    }
};

} // namespace

KeyListener::KeyListener() : impl_(std::make_unique<Impl>()) {}
KeyListener::~KeyListener() { stop(); }

bool KeyListener::start(std::string* error) {
    stop();
    Impl& d = *impl_;
    d.stopReq = false;
    {
        std::lock_guard<std::mutex> lk(d.mu);
        d.queue.clear();
        d.statusText.clear();
        d.count = 0;
    }

    std::vector<std::string> paths;
    glob_t g {};
    if (glob("/dev/input/event*", 0, nullptr, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc; ++i) paths.emplace_back(g.gl_pathv[i]);
    }
    globfree(&g);
    std::sort(paths.begin(), paths.end());

    for (const std::string& p : paths) {
        int fd = open(p.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        libevdev* ev = nullptr;
        if (libevdev_new_from_fd(fd, &ev) != 0 || !ev) {
            if (ev) libevdev_free(ev);
            close(fd);
            continue;
        }
        bool keyboard = libevdev_has_event_type(ev, EV_KEY) &&
                        libevdev_has_event_code(ev, EV_KEY, KEY_A) &&
                        libevdev_has_event_code(ev, EV_KEY, KEY_Z) &&
                        libevdev_has_event_code(ev, EV_KEY, KEY_SPACE);
        // Skip pointers and everthing that reports relative motion.
        if (libevdev_has_event_code(ev, EV_REL, REL_X) ||
            libevdev_has_event_code(ev, EV_REL, REL_Y)) {
            keyboard = false;
        }
        if (!keyboard) {
            libevdev_free(ev);
            close(fd);
            continue;
        }
        Impl::Dev dev;
        dev.fd = fd;
        dev.ev = ev;
        const char* nm = libevdev_get_name(ev);
        dev.name = (nm && *nm) ? nm : p;
        d.devs.push_back(std::move(dev));
    }

    if (d.devs.empty()) {
        if (error) {
            *error = "no readable keyboards (needs udev uaccess rule; "
                     "run scripts/enable-typing-sense.sh)";
        }
        return false;
    }

    std::string text = std::to_string(d.devs.size());
    text += d.devs.size() == 1 ? " keyboard: " : " keyboards: ";
    for (size_t i = 0; i < d.devs.size(); ++i) {
        if (i) text += ", ";
        text += d.devs[i].name;
    }
    {
        std::lock_guard<std::mutex> lk(d.mu);
        d.statusText = text;
        d.count = int(d.devs.size());
    }

    d.wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (d.wakeFd < 0) {
        d.dropDevices();
        if (error) *error = std::string("eventfd failed: ") + std::strerror(errno);
        return false;
    }

    d.isRunning = true;
    d.th = std::thread([this] {
        Impl& impl = *impl_;
        std::vector<Impl::Dev> devs = std::move(impl.devs);
        impl.devs.clear();

        Xkb xkb;
        xkb.init();

        std::vector<struct pollfd> pfds;
        while (!impl.stopReq.load(std::memory_order_relaxed)) {
            pfds.clear();
            pfds.push_back({impl.wakeFd, POLLIN, 0});
            for (auto& dev : devs) pfds.push_back({dev.fd, POLLIN, 0});

            int r = poll(pfds.data(), pfds.size(), 200);
            if (impl.stopReq.load(std::memory_order_relaxed)) break;
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) continue;

            if (pfds[0].revents & POLLIN) {
                std::uint64_t v = 0;
                (void)!read(impl.wakeFd, &v, sizeof v);
            }

            std::vector<KeyEvent> batch;
            bool dropped = false;
            for (size_t i = 0; i < devs.size(); ++i) {
                short re = pfds[i + 1].revents;
                if (!re) continue;
                if (re & (POLLERR | POLLHUP | POLLNVAL)) {
                    devs[i].closed = true;
                    dropped = true;
                    continue;
                }
                if (!(re & POLLIN)) continue;

                for (;;) {
                    struct input_event ie {};
                    int rc = libevdev_next_event(devs[i].ev, LIBEVDEV_READ_FLAG_NORMAL, &ie);
                    if (rc == -EAGAIN) break;
                    if (rc == LIBEVDEV_READ_STATUS_SYNC) continue;
                    if (rc < 0) {
                        devs[i].closed = true;
                        dropped = true;
                        break;
                    }
                    if (rc != LIBEVDEV_READ_STATUS_SUCCESS) continue;
                    if (ie.type != EV_KEY) continue;

                    KeyEvent ev;
                    ev.key = int(ie.code);
                    ev.time = monoSeconds();
                    unsigned keycode = ie.code + 8;

                    if (ie.value == 0) {
                        ev.pressed = false;
                        if (xkb.st) xkb_state_update_key(xkb.st, keycode, XKB_KEY_UP);
                    } else {
                        ev.pressed = true;
                        ev.repeat = (ie.value == 2);
                        if (xkb.st && !ev.repeat) {
                            xkb_state_update_key(xkb.st, keycode, XKB_KEY_DOWN);
                        }
                    }

                    if (xkb.st) {
                        ev.shift = xkb.active(xkb.shift);
                        ev.ctrl = xkb.active(xkb.ctrl);
                        ev.alt = xkb.active(xkb.alt);
                        ev.super = xkb.active(xkb.super);
                        if (ev.pressed && !isModifierCode(ie.code) &&
                            !ev.ctrl && !ev.alt && !ev.super) {
                            char buf[64] = {0};
                            int n = xkb_state_key_get_utf8(xkb.st, keycode, buf, sizeof(buf) - 1);
                            if (n > 0 && !hasAnyNonPrintable(buf, n)) ev.text.assign(buf, size_t(n));
                        }
                    }
                    batch.push_back(std::move(ev));
                }
            }

            if (dropped) {
                for (auto& dev : devs) {
                    if (!dev.closed) continue;
                    if (dev.ev) libevdev_free(dev.ev);
                    if (dev.fd >= 0) close(dev.fd);
                    dev.ev = nullptr;
                    dev.fd = -1;
                }
                devs.erase(std::remove_if(devs.begin(), devs.end(),
                                          [](const Impl::Dev& dv) { return dv.closed; }),
                           devs.end());
                devs.shrink_to_fit();
                // Negative/absent fds are skipped by poll; nothing else to do.
                std::lock_guard<std::mutex> lk(impl.mu);
                impl.count = int(devs.size());
            }

            if (!batch.empty()) {
                std::lock_guard<std::mutex> lk(impl.mu);
                if (impl.queue.size() > 512) impl.queue.erase(impl.queue.begin(),
                                                              impl.queue.begin() + 256);
                for (auto& e : batch) impl.queue.push_back(std::move(e));
            }
        }

        for (auto& dev : devs) {
            if (dev.ev) libevdev_free(dev.ev);
            if (dev.fd >= 0) close(dev.fd);
        }
        xkb.destroy();
    });
    return true;
}

void KeyListener::stop() {
    Impl& d = *impl_;
    if (!d.th.joinable() && d.wakeFd < 0) {
        d.dropDevices();
        d.isRunning = false;
        return;
    }
    d.stopReq = true;
    if (d.wakeFd >= 0) {
        std::uint64_t one = 1;
        (void)!write(d.wakeFd, &one, sizeof one);
    }
    if (d.th.joinable()) d.th.join();
    if (d.wakeFd >= 0) {
        close(d.wakeFd);
        d.wakeFd = -1;
    }
    d.dropDevices();
    d.isRunning = false;
}

bool KeyListener::running() const {
    return impl_->isRunning.load(std::memory_order_relaxed);
}

int KeyListener::deviceCount() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->count;
}

std::string KeyListener::status() const {
    std::lock_guard<std::mutex> lk(impl_->mu);
    return impl_->statusText;
}

std::vector<KeyEvent> KeyListener::drain() {
    std::vector<KeyEvent> out;
    std::lock_guard<std::mutex> lk(impl_->mu);
    out.swap(impl_->queue);
    return out;
}

} // namespace cm
