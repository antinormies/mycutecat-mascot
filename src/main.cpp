// CatMascot desktop application. Owns the GTK/GL overlay window, the frame
// loop and the wiring between the typing/audio senses, the animator, the
// bubble overlay and the single-instance IPC socket. Main thread only.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include <epoxy/gl.h>
#include <gtk/gtk.h>

#include <glm/gtc/matrix_transform.hpp>

#include "anim.h"
#include "audio.h"
#include "chat.h"
#include "config.h"
#include "director.h"
#include "family_window.h"
#include "ipc.h"
#include "keys.h"
#include "model.h"
#include "overlay.h"
#include "react.h"
#include "render.h"
#include "reply.h"
#include "view.h"

namespace {

using cm::kMaxZoom;
using cm::kMinZoom;

constexpr double kDoubleClick = 0.45; // seconds
constexpr double kNapAfter = 180.0;   // seconds without the person
constexpr float kPetSpeed = 0.6f;     // head strokes, in head widths per second

struct CliOptions {
    bool background = false;
    bool debug = false;
    bool help = false;
    bool bad = false;
    std::string command;  // one IPC command line, empty when none
};

struct App {
    // The animator keeps a pointer to the model, so keep the model above it.
    cm::Config config;
    cm::Model model;
    cm::Renderer renderer;
    cm::Animator animator;
    cm::Overlay overlay;
    cm::Director director{animator, overlay, config};
    std::unique_ptr<cm::ChatBox> chat;
    cm::KeyListener keys;
    cm::AudioMonitor audio;
    cm::Reactor reactor;
    cm::IpcServer ipc;
    cm::FamilyWindow family;

    std::string modelPath;
    std::string initialCommand;

    GtkWidget* window = nullptr;
    GtkWidget* area = nullptr;
    GtkWidget* menu = nullptr;
    GtkWidget* pauseItem = nullptr;
    GtkWidget* typingItem = nullptr;
    GtkWidget* musicItem = nullptr;
    GtkWidget* chatItem = nullptr;
    GtkWidget* chatterItem = nullptr;
    GtkWidget* familyItem = nullptr;
    GtkWidget* statusItem = nullptr;
    GtkWidget* autostartItem = nullptr;
    GtkWidget* onTopItem = nullptr;
    GtkWidget* sizeItems[3] = {nullptr, nullptr, nullptr};

    int logicalWidth = cm::kWindowWidth / 2;
    int logicalHeight = cm::kWindowHeight / 2;

    bool debug = false;
    bool paused = false;
    bool hidden = false;
    bool quitting = false;
    bool shutDown = false;
    bool glReady = false;
    bool glFailed = false;
    bool glShutdownDone = false;
    bool updatingMenu = false;
    bool typingWarningShown = false;
    bool typingFailed = false;
    bool musicWasPlaying = false;
    std::string glError;

    bool dragging = false;
    bool dragMoved = false;
    double dragPressRootX = 0.0;
    int dragWindowX = 0;
    double lastClick = -1.0;

    // Where she stands: the drag position, plus how far she has walked off.
    float walkedPx = 0.0f; // physical pixels
    double homeAt = 0.0;   // when to walk back, 0 = at home

    // Stroking her head with the mouse, without clicking, is petting.
    float stroke = 0.0f;
    double lastStroke = -1.0;
    glm::vec2 lastHover{0.0f};
    glm::vec2 headPx{0.0f};
    bool shapeAsleep = false;

    guint tickId = 0;
    guint firstBubbleSource = 0;
    guint typingWarnSource = 0;
    guint configSaveId = 0;

    // The daughter's games with her.
    double friendPetUntil = 0.0; // the daughter strokes her head, not the person
    double lastPerson = -1.0;    // last sign of the person at the computer
    int lastPointerX = 0;
    int lastPointerY = 0;

    double lastTick = 0.0;
    double lastDraw = 0.0;
    double lastNote = 0.0;
    double lastZzz = 0.0;
    double lastDebug = 0.0;
    double lastPointerSample = -1.0;
    glm::vec2 pointerNdc{0.0f};
    bool pointerValid = false;
    std::uint64_t renderedFrames = 0;
    std::uint64_t debugFrames = 0;
    std::uint64_t ticks = 0;
    std::uint64_t debugTicks = 0;

    std::uint64_t keyCount = 0;
    std::uint64_t lastBeats = 0;
    cm::AudioStatus audioStatus;
};

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

double nowSeconds() { return g_get_monotonic_time() / 1.0e6; }

std::string trim(std::string text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' ||
                             text.front() == '\n' || text.front() == '\r')) {
        text.erase(text.begin());
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' ||
                             text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
    }
    return text;
}

std::string lower(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

bool startsWith(const std::string& text, const char* prefix) {
    const std::size_t n = std::strlen(prefix);
    return text.size() >= n && std::memcmp(text.data(), prefix, n) == 0;
}

const char* modeName(cm::MascotMode mode) {
    switch (mode) {
    case cm::MascotMode::Idle: return "idle";
    case cm::MascotMode::Typing: return "typing";
    case cm::MascotMode::Dance: return "dance";
    case cm::MascotMode::Sing: return "sing";
    case cm::MascotMode::Sleep: return "sleep";
    case cm::MascotMode::Walk: return "walk";
    case cm::MascotMode::Run: return "run";
    case cm::MascotMode::Jump: return "jump";
    case cm::MascotMode::Act: return "act";
    case cm::MascotMode::Listen: return "listen";
    case cm::MascotMode::Think: return "think";
    case cm::MascotMode::Talk: return "talk";
    case cm::MascotMode::Petted: return "petted";
    case cm::MascotMode::Held: return "held";
    }
    return "idle";
}

float bubbleHoldFor(const std::string& text) {
    return std::clamp(2.5f + 0.05f * static_cast<float>(text.size()), 2.5f, 6.0f);
}

int showFatalDialog(const std::string& message) {
    std::fprintf(stderr, "catmascot: %s\n", message.c_str());
    if (gtk_init_check(nullptr, nullptr)) {
        GtkWidget* dialog = gtk_message_dialog_new(
            nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s",
            message.c_str());
        gtk_window_set_title(GTK_WINDOW(dialog), "CatMascot");
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
    }
    return 1;
}

GdkRectangle primaryWorkArea() {
    GdkRectangle work{0, 0, 1280, 720};
    GdkDisplay* display = gdk_display_get_default();
    if (!display) {
        return work;
    }
    GdkMonitor* monitor = gdk_display_get_primary_monitor(display);
    if (!monitor) {
        monitor = gdk_display_get_monitor(display, 0);
    }
    if (monitor) {
        gdk_monitor_get_workarea(monitor, &work);
    }
    return work;
}

// ---------------------------------------------------------------------------
// App-wide actions (forward declared; menu + IPC share them)
// ---------------------------------------------------------------------------

void saveConfig(App& app) {
    std::string error;
    if (!app.config.save(&error)) {
        std::fprintf(stderr, "catmascot: %s\n", error.c_str());
    }
}

gboolean onConfigSaveTimeout(gpointer data) {
    App& app = *static_cast<App*>(data);
    app.configSaveId = 0;
    saveConfig(app);
    return G_SOURCE_REMOVE;
}

// Wheel/scroll events arrive in bursts; coalesce the tiny ini write.
void scheduleConfigSave(App& app) {
    if (app.configSaveId != 0) {
        g_source_remove(app.configSaveId);
    }
    app.configSaveId = g_timeout_add(300, onConfigSaveTimeout, &app);
}

void shutdownApp(App& app);
std::string handleCommand(App& app, const std::string& raw);
void updateMenuState(App& app);

void applyInputShape(App& app) {
    if (!app.window) {
        return;
    }
    GdkWindow* gdkWindow = gtk_widget_get_window(app.window);
    if (!gdkWindow) {
        return;
    }

    cairo_region_t* region = nullptr;
    if (app.config.clickable) {
        int width = gtk_widget_get_allocated_width(app.window);
        int height = gtk_widget_get_allocated_height(app.window);
        if (width <= 0 || height <= 0) {
            width = app.logicalWidth;
            height = app.logicalHeight;
        }
        // Lying down she is wide and low; standing, narrow and tall.
        const float metre = cm::pixelsPerMetre(app.config.zoom) / 2.0f;
        const bool asleep = app.shapeAsleep;
        const int shapeWidth =
            std::min(static_cast<int>(metre * (asleep ? 1.5f : 0.80f)), width);
        const int shapeHeight =
            std::min(static_cast<int>(metre * (asleep ? 0.60f : 1.78f)), height);
        cairo_rectangle_int_t rect{};
        rect.x = (width - shapeWidth) / 2;
        rect.y = height - shapeHeight;
        rect.width = shapeWidth;
        rect.height = shapeHeight;
        region = cairo_region_create_rectangle(&rect);
    } else {
        region = cairo_region_create();  // fully click-through
    }
    gdk_window_input_shape_combine_region(gdkWindow, region, 0, 0);
    cairo_region_destroy(region);
}

void placeWindow(App& app) {
    if (!app.window) {
        return;
    }
    const GdkRectangle work = primaryWorkArea();
    int width = 0;
    int height = 0;
    gtk_window_get_size(GTK_WINDOW(app.window), &width, &height);
    if (width <= 0 || height <= 0) {
        width = app.logicalWidth;
        height = app.logicalHeight;
    }
    int x = work.x + static_cast<int>(std::lround(work.width * app.config.xFrac -
                                                  width * 0.5 + app.walkedPx / 2.0f));
    x = std::clamp(x, work.x, std::max(work.x, work.x + work.width - width));
    const int y = work.y + work.height - height;
    gtk_window_move(GTK_WINDOW(app.window), x, y);
}

void openChat(App& app, guint32 eventTime) {
    if (!app.chat || !app.window || app.hidden) {
        return;
    }
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    gtk_window_get_position(GTK_WINDOW(app.window), &x, &y);
    gtk_window_get_size(GTK_WINDOW(app.window), &width, &height);
    // Over her knees: near her, but clear of her face and the bubble.
    app.chat->open(x + width / 2, y + height - 12, eventTime);
}

void persistXFrac(App& app) {
    if (!app.window) {
        return;
    }
    const GdkRectangle work = primaryWorkArea();
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    gtk_window_get_position(GTK_WINDOW(app.window), &x, &y);
    gtk_window_get_size(GTK_WINDOW(app.window), &width, &height);
    if (width <= 0) {
        width = app.logicalWidth;
    }
    if (work.width > 0) {
        app.walkedPx = 0.0f; // dropping her somewhere makes that her home
        app.homeAt = 0.0;
        const float centre = static_cast<float>(x) + width * 0.5f;
        app.config.xFrac = std::clamp((centre - static_cast<float>(work.x)) /
                                          static_cast<float>(work.width),
                                      0.08f, 0.92f);
    }
    saveConfig(app);
}

void setZoom(App& app, float zoom) {
    app.config.zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    applyInputShape(app);
    scheduleConfigSave(app);
    if (app.area) {
        gtk_gl_area_queue_render(GTK_GL_AREA(app.area));
    }
}

void toggleVisibility(App& app) {
    if (!app.window) {
        return;
    }
    if (!app.hidden) {
        gtk_widget_hide(app.window);
        app.hidden = true;
        return;
    }
    gtk_widget_show_all(app.window);
    app.hidden = false;
    app.lastTick = nowSeconds();
    app.lastDraw = 0.0;
    placeWindow(app);
    applyInputShape(app);
    if (app.area) {
        gtk_gl_area_queue_render(GTK_GL_AREA(app.area));
    }
}

// ---------------------------------------------------------------------------
// Senses
// ---------------------------------------------------------------------------

void scheduleTypingWarning(App& app, guint delaySeconds);

gboolean onTypingWarn(gpointer data) {
    App& app = *static_cast<App*>(data);
    app.typingWarnSource = 0;
    // Log only: the setup notice used to cover the idle/click bubble. The
    // right-click menu and README still explain the one-time permission.
    std::fprintf(stderr,
                 "catmascot: typing sense needs one-time setup "
                 "(sudo scripts/enable-typing-sense.sh)\n");
    return G_SOURCE_REMOVE;
}

void scheduleTypingWarning(App& app, guint delaySeconds) {
    if (app.typingWarningShown || app.typingWarnSource != 0) {
        return;
    }
    app.typingWarningShown = true;
    app.typingWarnSource = g_timeout_add_seconds(std::max(1u, delaySeconds),
                                                 onTypingWarn, &app);
}

void startTyping(App& app, bool announce) {
    if (app.keys.running()) {
        return;
    }
    std::string error;
    if (app.keys.start(&error)) {
        std::fprintf(stderr, "catmascot: typing sense: %s\n", app.keys.status().c_str());
        app.typingFailed = false;
        return;
    }
    app.typingFailed = true;
    std::fprintf(stderr,
                 "catmascot: typing sense unavailable (%s)\n"
                 "catmascot:   run scripts/enable-typing-sense.sh once (needs sudo)\n",
                 error.c_str());
    if (announce) {
        scheduleTypingWarning(app, 5);
    }
}

void stopTyping(App& app) {
    app.keys.stop();
    app.typingFailed = false;
}

void startMusic(App& app) {
    if (app.audio.running()) {
        return;
    }
    std::string error;
    if (!app.audio.start(&error)) {
        std::fprintf(stderr, "catmascot: audio monitor unavailable: %s\n", error.c_str());
    } else {
        std::fprintf(stderr, "catmascot: audio monitor: %s\n",
                     app.audio.status().device.c_str());
    }
}

void stopMusic(App& app) {
    app.audio.stop();
    app.musicWasPlaying = false;
    app.reactor.notifyMusic(false);
    app.audioStatus = cm::AudioStatus{};
}

void setTypingEnabled(App& app, bool enabled) {
    if (app.config.typingEnabled == enabled) {
        return;
    }
    app.config.typingEnabled = enabled;
    if (enabled) {
        startTyping(app, true);
    } else {
        stopTyping(app);
    }
    saveConfig(app);
}

void setMusicEnabled(App& app, bool enabled) {
    if (app.config.musicEnabled == enabled) {
        return;
    }
    app.config.musicEnabled = enabled;
    if (enabled) {
        startMusic(app);
    } else {
        stopMusic(app);
    }
    saveConfig(app);
}

// ---------------------------------------------------------------------------
// The mother and daughter
// ---------------------------------------------------------------------------

// Shows or hides them. False when they were wanted but no model is usable.
bool showFamily(App& app, bool show) {
    if (!show) {
        app.family.close();
        return true;
    }
    cm::Config& c = app.config;
    if (c.motherZoom <= 0.0f) c.motherZoom = c.zoom;
    if (c.daughterZoom <= 0.0f) c.daughterZoom = c.zoom;
    app.family.setLayout({c.motherX, c.motherLift, c.motherZoom, c.daughterZoom});
    app.family.onLayoutChanged([&app] {
        const cm::FamilyLayout now = app.family.layout();
        app.config.motherX = now.motherX;
        app.config.motherLift = now.motherLift;
        app.config.motherZoom = now.motherZoom;
        app.config.daughterZoom = now.daughterZoom;
        scheduleConfigSave(app);
    });
    app.family.setClickable(c.clickable);
    app.family.setOnTop(c.alwaysOnTop);
    std::string error;
    const bool shown = app.family.open(app.config.resolveMotherPath(),
                                       app.config.resolveDaughterPath(), &error);
    if (!error.empty()) {
        std::fprintf(stderr, "catmascot: family: %s\n", error.c_str());
    }
    return shown;
}

bool setFamilyEnabled(App& app, bool enabled) {
    const bool ok = showFamily(app, enabled);
    app.config.familyEnabled = enabled && ok;
    saveConfig(app);
    updateMenuState(app);
    return ok;
}

// ---------------------------------------------------------------------------
// Window construction
// ---------------------------------------------------------------------------

void onMenuPause(GtkMenuItem*, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.updatingMenu) {
        return;
    }
    app.paused = !app.paused;
    updateMenuState(app);
}

void onMenuTyping(GtkCheckMenuItem* item, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.updatingMenu) {
        return;
    }
    setTypingEnabled(app, gtk_check_menu_item_get_active(item) != FALSE);
    updateMenuState(app);
}

void onMenuMusic(GtkCheckMenuItem* item, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.updatingMenu) {
        return;
    }
    setMusicEnabled(app, gtk_check_menu_item_get_active(item) != FALSE);
    updateMenuState(app);
}

void onMenuTalk(GtkMenuItem*, gpointer data) {
    openChat(*static_cast<App*>(data), gtk_get_current_event_time());
}

void onMenuChat(GtkCheckMenuItem* item, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.updatingMenu) {
        return;
    }
    app.config.chatEnabled = gtk_check_menu_item_get_active(item) != FALSE;
    app.director.applyConfig();
    saveConfig(app);
    updateMenuState(app);
}

void onMenuChatter(GtkCheckMenuItem* item, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.updatingMenu) {
        return;
    }
    app.config.chatterEnabled = gtk_check_menu_item_get_active(item) != FALSE;
    saveConfig(app);
}

void onMenuFamily(GtkCheckMenuItem* item, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (!app.updatingMenu) {
        setFamilyEnabled(app, gtk_check_menu_item_get_active(item) != FALSE);
    }
}

void onMenuAutostart(GtkCheckMenuItem* item, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.updatingMenu) {
        return;
    }
    const bool enabled = gtk_check_menu_item_get_active(item) != FALSE;
    std::string error;
    if (!app.config.setAutostart(enabled, &error)) {
        std::fprintf(stderr, "catmascot: autostart: %s\n", error.c_str());
        app.updatingMenu = true;  // revert the check silently
        gtk_check_menu_item_set_active(item, !enabled);
        app.updatingMenu = false;
    }
}

void onMenuOnTop(GtkCheckMenuItem* item, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.updatingMenu) {
        return;
    }
    app.config.alwaysOnTop = gtk_check_menu_item_get_active(item) != FALSE;
    if (app.window) {
        gtk_window_set_keep_above(GTK_WINDOW(app.window), app.config.alwaysOnTop);
    }
    app.family.setOnTop(app.config.alwaysOnTop);
    saveConfig(app);
}

void onMenuSize(GtkCheckMenuItem* item, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.updatingMenu || gtk_check_menu_item_get_active(item) == FALSE) {
        return;
    }
    float zoom = 1.0f;
    if (GTK_WIDGET(item) == app.sizeItems[0]) {
        zoom = 0.85f;
    } else if (GTK_WIDGET(item) == app.sizeItems[2]) {
        zoom = 1.15f;
    }
    setZoom(app, zoom);
}

gboolean onQuitIdle(gpointer data) {
    App& app = *static_cast<App*>(data);
    shutdownApp(app);
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}

void requestQuit(App& app) { g_idle_add(onQuitIdle, &app); }

void onMenuQuit(GtkMenuItem*, gpointer data) {
    requestQuit(*static_cast<App*>(data));
}

void updateMenuState(App& app) {
    app.family.setPaused(app.paused);
    if (!app.menu) {
        return;
    }
    app.updatingMenu = true;
    if (app.pauseItem) {
        gtk_menu_item_set_label(GTK_MENU_ITEM(app.pauseItem),
                                app.paused ? "Resume" : "Pause");
    }
    if (app.typingItem) {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app.typingItem),
                                       app.config.typingEnabled);
    }
    if (app.musicItem) {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app.musicItem),
                                       app.config.musicEnabled);
    }
    if (app.chatItem) {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app.chatItem), app.config.chatEnabled);
    }
    if (app.chatterItem) {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app.chatterItem),
                                       app.config.chatterEnabled);
        gtk_widget_set_sensitive(app.chatterItem, app.config.chatEnabled);
    }
    if (app.familyItem) {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app.familyItem), app.family.isOpen());
    }
    if (app.statusItem) {
        const std::string label = "Chat: " + app.director.status();
        gtk_menu_item_set_label(GTK_MENU_ITEM(app.statusItem), label.c_str());
    }
    if (app.autostartItem) {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app.autostartItem),
                                       app.config.autostartEnabled());
    }
    if (app.onTopItem) {
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app.onTopItem),
                                       app.config.alwaysOnTop);
    }
    int activeSize = 1;
    float bestDelta = std::abs(app.config.zoom - 1.0f);
    const float sizes[3] = {0.85f, 1.0f, 1.15f};
    for (int i = 0; i < 3; ++i) {
        const float delta = std::abs(app.config.zoom - sizes[i]);
        if (delta < bestDelta) {
            bestDelta = delta;
            activeSize = i;
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (app.sizeItems[i]) {
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(app.sizeItems[i]),
                                           i == activeSize);
        }
    }
    app.updatingMenu = false;
}

GtkWidget* makeMenu(App& app) {
    GtkWidget* menu = gtk_menu_new();

    GtkWidget* talkItem = gtk_menu_item_new_with_label("Talk to her\u2026");
    g_signal_connect(talkItem, "activate", G_CALLBACK(onMenuTalk), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), talkItem);

    app.pauseItem = gtk_menu_item_new_with_label("Pause");
    g_signal_connect(app.pauseItem, "activate", G_CALLBACK(onMenuPause), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.pauseItem);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    app.typingItem = gtk_check_menu_item_new_with_label("Typing reactions");
    g_signal_connect(app.typingItem, "toggled", G_CALLBACK(onMenuTyping), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.typingItem);

    app.musicItem = gtk_check_menu_item_new_with_label("Music reactions");
    g_signal_connect(app.musicItem, "toggled", G_CALLBACK(onMenuMusic), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.musicItem);

    app.chatItem = gtk_check_menu_item_new_with_label("Chat through the gateway");
    g_signal_connect(app.chatItem, "toggled", G_CALLBACK(onMenuChat), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.chatItem);

    app.chatterItem = gtk_check_menu_item_new_with_label("Let her start talking");
    g_signal_connect(app.chatterItem, "toggled", G_CALLBACK(onMenuChatter), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.chatterItem);

    app.statusItem = gtk_menu_item_new_with_label("Chat: off");
    gtk_widget_set_sensitive(app.statusItem, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.statusItem);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    app.familyItem = gtk_check_menu_item_new_with_label("Mother and daughter");
    g_signal_connect(app.familyItem, "toggled", G_CALLBACK(onMenuFamily), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.familyItem);

    app.autostartItem = gtk_check_menu_item_new_with_label("Start at login");
    g_signal_connect(app.autostartItem, "toggled", G_CALLBACK(onMenuAutostart), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.autostartItem);

    app.onTopItem = gtk_check_menu_item_new_with_label("Always on top");
    g_signal_connect(app.onTopItem, "toggled", G_CALLBACK(onMenuOnTop), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.onTopItem);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    app.sizeItems[0] = gtk_radio_menu_item_new_with_label(nullptr, "Size small");
    app.sizeItems[1] =
        gtk_radio_menu_item_new_with_label_from_widget(
            GTK_RADIO_MENU_ITEM(app.sizeItems[0]), "Size medium");
    app.sizeItems[2] =
        gtk_radio_menu_item_new_with_label_from_widget(
            GTK_RADIO_MENU_ITEM(app.sizeItems[0]), "Size large");
    for (int i = 0; i < 3; ++i) {
        g_signal_connect(app.sizeItems[i], "toggled", G_CALLBACK(onMenuSize), &app);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), app.sizeItems[i]);
    }

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());

    GtkWidget* quitItem = gtk_menu_item_new_with_label("Quit");
    g_signal_connect(quitItem, "activate", G_CALLBACK(onMenuQuit), &app);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), quitItem);

    gtk_widget_show_all(menu);
    return menu;
}

void popupMenu(App& app, GdkEventButton* event) {
    if (!app.menu) {
        return;
    }
    updateMenuState(app);
    gtk_menu_popup_at_pointer(GTK_MENU(app.menu), reinterpret_cast<GdkEvent*>(event));
}

gboolean onButtonPress(GtkWidget*, GdkEventButton* event, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (event->type != GDK_BUTTON_PRESS) {
        return FALSE;
    }
    if (event->button == 1) {
        app.dragging = true;
        app.dragMoved = false;
        app.dragPressRootX = event->x_root;
        int x = 0;
        int y = 0;
        if (app.window) {
            gtk_window_get_position(GTK_WINDOW(app.window), &x, &y);
        }
        app.dragWindowX = x;
        return TRUE;
    }
    if (event->button == 3) {
        app.dragging = false;
        popupMenu(app, event);
        return TRUE;
    }
    return FALSE;
}

gboolean onButtonRelease(GtkWidget*, GdkEventButton* event, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (event->button != 1 || !app.dragging) {
        return FALSE;
    }
    app.dragging = false;
    if (app.dragMoved) {
        app.director.setHeld(false, nowSeconds());
        persistXFrac(app);
        return TRUE;
    }
    // A plain click: always answer visibly. Touching a paused mascot resumes
    // her; a double click opens the chat box.
    const double now = nowSeconds();
    if (app.paused) {
        app.paused = false;
        updateMenuState(app);
    }
    if (now - app.lastClick < kDoubleClick) {
        app.lastClick = -1.0;
        openChat(app, event->time);
        return TRUE;
    }
    app.lastClick = now;
    app.director.poke(now);
    return TRUE;
}

// Hovering strokes over her head add up; a still or passing pointer does not.
void trackStroke(App& app, float x, float y) {
    const double now = nowSeconds();
    const float head = 0.42f * cm::pixelsPerMetre(app.config.zoom); // physical px
    const glm::vec2 at(x * 2.0f, y * 2.0f);
    const bool onHead = std::abs(at.x - app.headPx.x) < head * 0.62f &&
                        at.y > app.headPx.y - head * 0.15f && at.y < app.headPx.y + head * 1.0f;
    if (onHead && now - app.lastStroke < 0.25) {
        app.stroke += std::min(glm::distance(at, app.lastHover) / head, 0.4f);
    }
    if (onHead) {
        app.lastStroke = now;
    }
    app.lastHover = at;
}

gboolean onMotion(GtkWidget*, GdkEventMotion* event, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (!app.dragging || !app.window) {
        trackStroke(app, static_cast<float>(event->x), static_cast<float>(event->y));
        return FALSE;
    }
    const double dx = event->x_root - app.dragPressRootX;
    if (!app.dragMoved && std::abs(dx) > 3.0) {
        app.dragMoved = true;
        app.director.setHeld(true, nowSeconds());
    }
    if (!app.dragMoved) {
        return TRUE;
    }
    const GdkRectangle work = primaryWorkArea();
    int width = 0;
    int height = 0;
    gtk_window_get_size(GTK_WINDOW(app.window), &width, &height);
    if (width <= 0) {
        width = app.logicalWidth;
    }
    if (height <= 0) {
        height = app.logicalHeight;
    }
    int x = app.dragWindowX + static_cast<int>(std::lround(dx));
    x = std::clamp(x, work.x, std::max(work.x, work.x + work.width - width));
    const int y = work.y + work.height - height;
    gtk_window_move(GTK_WINDOW(app.window), x, y);
    return TRUE;
}

gboolean onScroll(GtkWidget*, GdkEventScroll* event, gpointer data) {
    App& app = *static_cast<App*>(data);
    double steps = 0.0;
    if (event->direction == GDK_SCROLL_UP) {
        steps = 1.0;
    } else if (event->direction == GDK_SCROLL_DOWN) {
        steps = -1.0;
    } else if (event->direction == GDK_SCROLL_SMOOTH) {
        steps = -event->delta_y;
    } else {
        return FALSE;
    }
    if (steps == 0.0) {
        return FALSE;
    }
    setZoom(app, app.config.zoom + static_cast<float>(steps) * 0.05f);
    return TRUE;
}

gboolean onMap(GtkWidget*, GdkEvent*, gpointer data) {
    App& app = *static_cast<App*>(data);
    placeWindow(app);
    applyInputShape(app);
    app.lastTick = nowSeconds();
    app.lastDraw = 0.0;
    return FALSE;
}

gboolean onDeleteEvent(GtkWidget*, GdkEvent*, gpointer data) {
    requestQuit(*static_cast<App*>(data));
    return TRUE;  // we tear the window down ourselves
}

void onWindowDestroy(GtkWidget*, gpointer data) {
    App& app = *static_cast<App*>(data);
    app.window = nullptr;
    app.area = nullptr;
    app.tickId = 0;
    if (!app.quitting) {
        app.quitting = true;
        gtk_main_quit();
    }
}

// ---------------------------------------------------------------------------
// GL
// ---------------------------------------------------------------------------

void onAreaRealize(GtkGLArea* area, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.glReady || app.glFailed) {
        return;
    }
    gtk_gl_area_make_current(area);
    if (gtk_gl_area_get_error(area)) {
        app.glFailed = true;
        app.glError = std::string("OpenGL context unavailable: ") +
                      gtk_gl_area_get_error(area)->message;
        return;
    }

    std::string error;
    if (!app.renderer.init(&error)) {
        app.glFailed = true;
        app.glError = "renderer init failed: " + error;
        return;
    }
    if (!app.renderer.uploadModel(app.model, &error)) {
        app.glFailed = true;
        app.glError = "model upload failed: " + error;
        return;
    }
    app.model.releaseTextureData();

    if (!app.animator.init(app.model, &error)) {
        app.glFailed = true;
        app.glError = "animator init failed: " + error;
        return;
    }
    // The animator's idle timers start at t=0; seed them with the real clock so
    // the cat does not instantly "sleep" from 180 s of apparent inactivity.
    app.animator.command(cm::AnimCommand::Wake, nowSeconds());
    if (!app.overlay.init(&error)) {
        app.glFailed = true;
        app.glError = "overlay init failed: " + error;
        return;
    }
    if (!error.empty()) {
        std::fprintf(stderr, "catmascot: overlay: %s\n", error.c_str());
    }

    app.glReady = true;
    std::fprintf(stderr, "catmascot: %s\n", app.renderer.glInfo().c_str());
    std::fprintf(stderr, "catmascot: %s\n", app.model.stats().c_str());
}

void onAreaUnrealize(GtkGLArea* area, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (app.glShutdownDone) {
        return;
    }
    app.glShutdownDone = true;
    if (!app.glReady) {
        app.glReady = false;
        return;
    }
    gtk_gl_area_make_current(area);
    if (!gtk_gl_area_get_error(area)) {
        app.overlay.shutdown();
        app.renderer.shutdown();
    }
    app.glReady = false;
}

gboolean onRender(GtkGLArea* area, GdkGLContext*, gpointer data) {
    App& app = *static_cast<App*>(data);
    if (!app.glReady || gtk_gl_area_get_error(area)) {
        return TRUE;
    }
    const int width = gtk_widget_get_allocated_width(GTK_WIDGET(area));
    const int height = gtk_widget_get_allocated_height(GTK_WIDGET(area));
    const int scale = std::max(1, gtk_widget_get_scale_factor(GTK_WIDGET(area)));
    const int fbWidth = width * scale;
    const int fbHeight = height * scale;
    if (fbWidth <= 0 || fbHeight <= 0) {
        return TRUE;
    }

    const cm::CameraSettings camera = cm::makeCamera(app.config.zoom);
    app.renderer.setViewport(fbWidth, fbHeight);
    app.renderer.beginFrame(true);
    app.renderer.drawShadow(glm::vec3(0.0f, 0.001f, 0.0f), 0.28f, 0.20f,
                            camera, 0.35f);
    app.renderer.setMorphWeights(app.animator.faceWeights());
    app.renderer.drawCat(app.animator.skinMatrices(), app.animator.modelMatrix(), camera);

    app.headPx = cm::projectToPixels(app.animator.headWorld(), camera, fbWidth, fbHeight);
    app.overlay.draw(fbWidth, fbHeight, static_cast<float>(scale), app.headPx);
    ++app.renderedFrames;
    return TRUE;
}

// ---------------------------------------------------------------------------
// Per-frame update
// ---------------------------------------------------------------------------

void applyReaction(App& app, const cm::Reaction& reaction, double now) {
    if (app.director.conversing()) {
        return; // do not talk over herself
    }
    if (!reaction.text.empty()) {
        app.overlay.say(reaction.text, now, reaction.holdSeconds);
    }
    bool hasCommand = true;
    cm::AnimCommand command = cm::AnimCommand::Happy;
    switch (reaction.kind) {
    case cm::ReactionKind::Dance: command = cm::AnimCommand::Dance; break;
    case cm::ReactionKind::Sing: command = cm::AnimCommand::Sing; break;
    case cm::ReactionKind::Sleep: command = cm::AnimCommand::Sleep; break;
    case cm::ReactionKind::Wake: command = cm::AnimCommand::Wake; break;
    case cm::ReactionKind::Jump: command = cm::AnimCommand::Jump; break;
    case cm::ReactionKind::Walk: command = cm::AnimCommand::Walk; break;
    case cm::ReactionKind::Purr:
    case cm::ReactionKind::Laugh: command = cm::AnimCommand::Happy; break;
    case cm::ReactionKind::Oops: command = cm::AnimCommand::Surprised; break;
    case cm::ReactionKind::Quip:
    case cm::ReactionKind::None: hasCommand = false; break;
    }
    if (hasCommand) {
        app.animator.command(command, now);
    }
}

// Walks with the window, and strolls back home after a while.
void updateWalk(App& app, double now) {
    const float travel = app.animator.travel();
    if (travel != 0.0f && app.window) {
        app.walkedPx += travel * cm::pixelsPerMetre(app.config.zoom);
        const GdkRectangle work = primaryWorkArea();
        const float home = app.config.xFrac * static_cast<float>(work.width) * 2.0f;
        const float edge = static_cast<float>(cm::kWindowWidth) * 0.5f;
        const float low = edge - home;
        const float high = static_cast<float>(work.width) * 2.0f - edge - home;
        const bool blocked = app.walkedPx <= low || app.walkedPx >= high;
        app.walkedPx = std::clamp(app.walkedPx, std::min(low, 0.0f), std::max(high, 0.0f));
        const bool arrived = app.homeAt < 0.0 && std::abs(app.walkedPx) < 4.0f;
        placeWindow(app);
        if (blocked || arrived) {
            app.animator.act("idle", now);
        }
        if (arrived) {
            app.walkedPx = 0.0f;
            app.homeAt = 0.0;
        } else if (app.homeAt >= 0.0) {
            app.homeAt = now + 25.0;
        }
        return;
    }
    if (app.homeAt < 0.0 && !app.animator.busy()) {
        app.homeAt = now + 25.0; // interrupted on the way: try again later
    }
    const bool free = app.animator.mode() == cm::MascotMode::Idle && !app.director.conversing() &&
                      !app.dragging;
    if (app.homeAt > 0.0 && now > app.homeAt && free) {
        const float metres = std::abs(app.walkedPx) / cm::pixelsPerMetre(app.config.zoom);
        app.homeAt = -1.0; // on the way
        app.animator.walk(app.walkedPx > 0.0f ? -1.0f : 1.0f, false, now, metres / 0.34 + 1.0);
    }
}

void updateTouch(App& app, double now, double dt) {
    app.stroke = std::max(0.0f, app.stroke - static_cast<float>(dt) * kPetSpeed);
    app.stroke = std::min(app.stroke, 2.0f);
    const bool petted = app.animator.mode() == cm::MascotMode::Petted;
    const bool hovering = now - app.lastStroke < 0.7;
    app.director.setPetting(!app.dragging && hovering && app.stroke > (petted ? 0.05f : 0.9f), now);

    const bool asleep = app.animator.mode() == cm::MascotMode::Sleep;
    if (asleep != app.shapeAsleep) {
        app.shapeAsleep = asleep;
        applyInputShape(app);
    }
}

// The cat's side of the daughter's games. The person always comes first: while
// she types along, talks or is touched, the cat plays nobody else's game.
void updateFriends(App& app, double now) {
    if (app.friendPetUntil > 0.0 && now > app.friendPetUntil) {
        app.friendPetUntil = 0.0;
        app.animator.setPetted(false);
    }
    if (!app.family.isOpen()) {
        return;
    }
    const cm::MascotMode mode = app.animator.mode();
    const bool friendPets = app.friendPetUntil > 0.0;
    cm::CatView cat;
    cat.present = app.window && !app.hidden;
    if (cat.present) {
        const GdkRectangle work = primaryWorkArea();
        int x = 0;
        int y = 0;
        gtk_window_get_position(GTK_WINDOW(app.window), &x, &y);
        const int scale = std::max(1, gtk_widget_get_scale_factor(app.window));
        cat.x = (static_cast<float>(x - work.x) + static_cast<float>(app.logicalWidth) * 0.5f) *
                static_cast<float>(scale);
    }
    cat.metre = cm::pixelsPerMetre(app.config.zoom);
    cat.headY = app.animator.headWorld().y * cat.metre;
    cat.busy = app.dragging || app.director.conversing() || mode == cm::MascotMode::Typing ||
               mode == cm::MascotMode::Listen || mode == cm::MascotMode::Think ||
               mode == cm::MascotMode::Talk || mode == cm::MascotMode::Held ||
               (mode == cm::MascotMode::Petted && !friendPets);
    cat.asleep = mode == cm::MascotMode::Sleep;
    cat.dancing = mode == cm::MascotMode::Dance || mode == cm::MascotMode::Sing;
    app.family.setCat(cat);

    for (const cm::CatRequest& wish : app.family.takeCatRequests()) {
        if (!cat.present || cat.busy || cat.asleep) {
            continue;
        }
        const char* side = wish.side < 0.0f ? "left" : "right";
        app.animator.look(side, now, wish.seconds + 1.5);
        switch (wish.cue) {
        case cm::CatCue::Look: break;
        case cm::CatCue::Petted:
            app.friendPetUntil = now + wish.seconds;
            app.animator.setPetted(true);
            app.overlay.emit(cm::OverlayGlyph::Heart, now, 2);
            break;
        case cm::CatCue::Startled:
            app.animator.act("surprised", now, wish.seconds);
            app.animator.setEmotion("surprised", now, wish.seconds);
            app.overlay.emit(cm::OverlayGlyph::Bang, now, 1);
            break;
        case cm::CatCue::Cheer:
            app.animator.act("cheer", now, wish.seconds);
            app.animator.setEmotion("happy", now, wish.seconds + 1.0);
            break;
        case cm::CatCue::Laugh:
            app.animator.act("laugh", now, wish.seconds);
            app.animator.setEmotion("laughing", now, wish.seconds);
            break;
        case cm::CatCue::Dance:
            app.animator.act("dance", now, wish.seconds);
            app.animator.setEmotion("happy", now, wish.seconds);
            app.overlay.emit(cm::OverlayGlyph::Note, now, 3);
            break;
        case cm::CatCue::Flee:
            app.animator.walk(-wish.side, true, now, wish.seconds);
            app.animator.setEmotion("excited", now, wish.seconds);
            break;
        }
        if (!wish.say.empty()) {
            app.overlay.say(wish.say, now, 2.0f);
        }
    }

    // Her games keep the cat awake; left alone by the person she still naps.
    if (mode == cm::MascotMode::Idle && !app.dragging && now - app.lastPerson > kNapAfter) {
        app.animator.act("sleep", now);
    }
}

void updateFrame(App& app, double now, double dt) {
    if (app.lastPerson < 0.0) {
        app.lastPerson = now;
    }
    // Typing: drain the listener (thread-safe, never blocks).
    for (const cm::KeyEvent& event : app.keys.drain()) {
        if (event.pressed && !event.repeat) {
            ++app.keyCount;
            app.lastPerson = now;
        }
        app.reactor.feedKey(event, now);
    }

    // Audio.
    app.audioStatus = app.audio.status();
    if (app.config.musicEnabled && app.audioStatus.music != app.musicWasPlaying) {
        app.musicWasPlaying = app.audioStatus.music;
        app.reactor.notifyMusic(app.musicWasPlaying);
    }

    // At most one reaction per frame; the reactor throttles quips itself.
    if (const std::optional<cm::Reaction> reaction = app.reactor.poll(now)) {
        applyReaction(app, *reaction, now);
    }

    const bool typingOn = app.config.typingEnabled && app.keys.running();
    const bool musicOn = app.config.musicEnabled;
    const bool typingActive = typingOn && app.reactor.typingActive(now);

    cm::AnimInputs inputs;
    inputs.now = now;
    inputs.dt = static_cast<float>(dt);
    inputs.typing = typingActive;
    inputs.music = musicOn && app.audioStatus.music;
    inputs.level = musicOn ? app.audioStatus.level : 0.0f;
    inputs.beatPulse = musicOn ? app.audioStatus.beatPulse : 0.0f;
    inputs.bpm = app.audioStatus.bpm;
    inputs.bass = musicOn ? app.audioStatus.bass : 0.0f;
    inputs.brightness = app.audioStatus.brightness;
    inputs.paused = app.paused;

    // The head tracks the mouse; sample it at 10 Hz (XQueryPointer is a
    // synchronous round trip, and look-at is slow anyway).
    if (app.lastPointerSample < 0.0 || now - app.lastPointerSample >= 0.1) {
        app.lastPointerSample = now;
        app.pointerValid = false;
        if (GdkDisplay* display = gdk_display_get_default()) {
            GdkSeat* seat = gdk_display_get_default_seat(display);
            GdkDevice* pointer = seat ? gdk_seat_get_pointer(seat) : nullptr;
            int pointerX = 0;
            int pointerY = 0;
            if (pointer && app.window) {
                gdk_device_get_position(pointer, nullptr, &pointerX, &pointerY);
                if (pointerX != app.lastPointerX || pointerY != app.lastPointerY) {
                    app.lastPointerX = pointerX;
                    app.lastPointerY = pointerY;
                    app.lastPerson = now;
                }
                int windowX = 0;
                int windowY = 0;
                gtk_window_get_position(GTK_WINDOW(app.window), &windowX, &windowY);
                const int width = gtk_widget_get_allocated_width(app.window);
                const int height = gtk_widget_get_allocated_height(app.window);
                if (width > 0 && height > 0) {
                    app.pointerValid = true;
                    // Relative to her face, about one body height = full turn.
                    const float reach = static_cast<float>(height) * 0.75f;
                    const float faceY = (app.headPx.y + 60.0f) / 2.0f;
                    app.pointerNdc.x = std::clamp(
                        (static_cast<float>(pointerX - windowX) - width * 0.5f) / reach, -1.6f,
                        1.6f);
                    app.pointerNdc.y = std::clamp(
                        (faceY - static_cast<float>(pointerY - windowY)) / reach, -1.6f, 1.6f);
                }
            }
        }
    }
    inputs.pointerValid = app.pointerValid;
    inputs.pointerNdc = app.pointerNdc;

    if (!app.paused) {
        app.director.update(now, app.audioStatus, musicOn);
        updateTouch(app, now, dt);
        updateFriends(app, now);
    }
    app.animator.update(inputs);
    if (!app.paused) {
        updateWalk(app, now);
    }

    app.overlay.update(now);

    // Floating notes on the beat while music plays.
    if (!app.paused && inputs.music) {
        const std::uint64_t beats = app.audioStatus.beats;
        if (beats != app.lastBeats) {
            // Loud music throws a note on every beat, sometimes two.
            const bool loud = app.audioStatus.level > 0.72f;
            if (beats > app.lastBeats && (loud || beats % 2 == 0) &&
                now - app.lastNote > 0.3) {
                app.overlay.emit(cm::OverlayGlyph::Note, now, loud && beats % 4 == 0 ? 2 : 1);
                app.lastNote = now;
            }
            app.lastBeats = beats;
        }
    }

    // Zzz while asleep.
    if (!app.paused && app.animator.mode() == cm::MascotMode::Sleep &&
        now - app.lastZzz > 25.0) {
        app.overlay.emit(cm::OverlayGlyph::Zzz, now, 1);
        app.lastZzz = now;
    }

    if (app.debug && now - app.lastDebug >= 1.0) {
        const double elapsed = now - app.lastDebug;
        const unsigned long long frames = app.renderedFrames - app.debugFrames;
        const unsigned long long tickCount = app.ticks - app.debugTicks;
        app.debugFrames = app.renderedFrames;
        app.debugTicks = app.ticks;
        app.lastDebug = now;
        std::fprintf(stderr,
                     "catmascot: mode=%s paused=%d typing=%d music=%d level=%.2f "
                     "bright=%.2f bpm=%.0f beats=%llu keys=%llu fps=%.1f tick=%.1f type=%d bub=%d\n"
                     "catmascot:   %s\n",
                     modeName(app.animator.mode()), app.paused ? 1 : 0,
                     inputs.typing ? 1 : 0, inputs.music ? 1 : 0,
                     static_cast<double>(inputs.level), static_cast<double>(inputs.brightness),
                     static_cast<double>(inputs.bpm),
                     static_cast<unsigned long long>(app.audioStatus.beats),
                     static_cast<unsigned long long>(app.keyCount),
                     elapsed > 0.0 ? static_cast<double>(frames) / elapsed : 0.0,
                     elapsed > 0.0 ? static_cast<double>(tickCount) / elapsed : 0.0,
                     typingActive ? 1 : 0, app.overlay.bubbleActive() ? 1 : 0,
                     app.animator.debugState().c_str());
    }
}

gboolean onTick(GtkWidget*, GdkFrameClock*, gpointer data) {
    App& app = *static_cast<App*>(data);
    const double now = nowSeconds();
    if (!app.window || app.hidden || !gtk_widget_get_visible(app.window) || !app.glReady) {
        app.lastTick = now;
        return G_SOURCE_CONTINUE;
    }

    double dt = now - app.lastTick;
    if (dt < 0.0) {
        dt = 0.0;
    }
    if (dt > 0.05) {
        dt = 0.05;
    }
    app.lastTick = now;
    ++app.ticks;

    updateFrame(app, now, dt);

    // 60 fps while something is going on, 30 fps for quiet breathing.
    const cm::MascotMode mode = app.animator.mode();
    const bool fast = !app.paused && ((mode != cm::MascotMode::Idle &&
                                       mode != cm::MascotMode::Sleep) ||
                                      app.dragging || app.overlay.bubbleActive());
    const double interval = fast ? 1.0 / 60.0 : 1.0 / 30.0;
    if (app.lastDraw == 0.0 || now - app.lastDraw >= interval - 0.004) {
        gtk_gl_area_queue_render(GTK_GL_AREA(app.area));
        app.lastDraw = now;
    }
    return G_SOURCE_CONTINUE;
}

gboolean onFirstBubble(gpointer data) {
    App& app = *static_cast<App*>(data);
    app.firstBubbleSource = 0;
    app.overlay.say("mrrp! hiya", nowSeconds(), 3.2f);
    return G_SOURCE_REMOVE;
}

// ---------------------------------------------------------------------------
// IPC commands
// ---------------------------------------------------------------------------

std::string statusLine(App& app) {
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer),
                  "status mode=%s emotion=%s paused=%d typing=%s music=%s zoom=%.2f keys=%llu "
                  "heard=%d chat=%s family=%s",
                  modeName(app.animator.mode()), app.animator.emotion().c_str(),
                  app.paused ? 1 : 0, app.config.typingEnabled ? "on" : "off",
                  app.config.musicEnabled ? "on" : "off",
                  static_cast<double>(app.config.zoom),
                  static_cast<unsigned long long>(app.keyCount),
                  (app.config.musicEnabled && app.audioStatus.music) ? 1 : 0,
                  app.director.status().c_str(), app.family.isOpen() ? "on" : "off");
    return buffer;
}

std::string handleCommand(App& app, const std::string& raw) {
    const std::string line = trim(raw);
    if (line.empty()) {
        return "err empty";
    }
    const std::size_t split = line.find_first_of(" \t");
    const std::string word =
        lower(split == std::string::npos ? line : line.substr(0, split));
    const std::string rest =
        split == std::string::npos ? std::string() : trim(line.substr(split + 1));
    const double now = nowSeconds();

    if (word == "quit") {
        requestQuit(app);
        return "bye";
    }
    if (word == "toggle") {
        toggleVisibility(app);
        return app.hidden ? "hidden" : "visible";
    }
    if (word == "pause") {
        app.paused = true;
        updateMenuState(app);
        return "paused";
    }
    if (word == "resume") {
        app.paused = false;
        updateMenuState(app);
        return "ok";
    }
    if (word == "say") {
        if (rest.empty()) {
            return "err empty-text";
        }
        app.overlay.say(rest, now, bubbleHoldFor(rest));
        return "ok";
    }
    if (word == "status") {
        return statusLine(app);
    }
    app.lastPerson = now;
    if (word == "poke") {
        app.director.poke(now);
        return "ok";
    }
    if (word == "ask") {
        if (rest.empty()) {
            return "err empty-text";
        }
        app.director.ask(rest, now);
        return "ok";
    }
    if (word == "chat") {
        openChat(app, GDK_CURRENT_TIME);
        return "ok";
    }
    if (word == "family") {
        const std::string what = lower(rest);
        if (what == "status") {
            return app.family.status();
        }
        if (what == "talk") {
            return app.family.talk() ? "ok" : "err family-is-off";
        }
        if (what.rfind("play ", 0) == 0) {
            if (app.family.play(trim(what.substr(5)))) {
                return "ok";
            }
            std::string names;
            for (const std::string& name : cm::Play::activities()) {
                names += " " + name;
            }
            return "err games:" + names;
        }
        if (!what.empty() && what != "on" && what != "off" && what != "toggle") {
            return "err use on, off, toggle, talk, play <game> or status";
        }
        const bool show = what == "on" || (what != "off" && !app.family.isOpen());
        if (!setFamilyEnabled(app, show)) {
            return "err no-family-model";
        }
        return show ? "shown" : "hidden";
    }
    if (word == "act") {
        const std::string action = cm::resolveAction(rest);
        return !action.empty() && app.animator.act(action, now) ? "ok" : "err unknown-action";
    }
    if (word == "emotion") {
        const std::string emotion = cm::resolveEmotion(rest);
        return !emotion.empty() && app.animator.setEmotion(emotion, now, 8.0)
                   ? "ok"
                   : "err unknown-emotion";
    }
    if (word == "dance") {
        app.animator.command(cm::AnimCommand::Dance, now);
        return "ok";
    }
    if (word == "sing") {
        app.animator.command(cm::AnimCommand::Sing, now);
        return "ok";
    }
    if (word == "sleep") {
        app.animator.command(cm::AnimCommand::Sleep, now);
        return "ok";
    }
    if (word == "wake") {
        app.animator.command(cm::AnimCommand::Wake, now);
        return "ok";
    }
    if (word == "jump") {
        app.animator.command(cm::AnimCommand::Jump, now);
        return "ok";
    }
    if (word == "walk") {
        app.animator.command(cm::AnimCommand::Walk, now);
        return "ok";
    }
    if (word == "run") {
        app.animator.command(cm::AnimCommand::Run, now);
        return "ok";
    }
    return "err unknown";
}

void shutdownApp(App& app) {
    if (app.shutDown) {
        return;
    }
    app.shutDown = true;
    app.quitting = true;

    if (app.firstBubbleSource != 0) {
        g_source_remove(app.firstBubbleSource);
        app.firstBubbleSource = 0;
    }
    if (app.typingWarnSource != 0) {
        g_source_remove(app.typingWarnSource);
        app.typingWarnSource = 0;
    }
    if (app.configSaveId != 0) {
        g_source_remove(app.configSaveId);
        app.configSaveId = 0;
    }
    if (app.tickId != 0 && app.area) {
        gtk_widget_remove_tick_callback(GTK_WIDGET(app.area), app.tickId);
    }
    app.tickId = 0;

    // Stop the producers before the GL context goes away.
    app.ipc.stop();
    app.family.close();
    app.director.stop();
    app.chat.reset();
    app.keys.stop();
    app.audio.stop();

    saveConfig(app);

    if (app.window) {
        GtkWidget* window = app.window;
        app.window = nullptr;
        gtk_widget_destroy(window);
    }
    if (app.menu) {
        GtkWidget* menu = app.menu;
        app.menu = nullptr;
        gtk_widget_destroy(menu);
    }
}

// ---------------------------------------------------------------------------
// CLI
// ---------------------------------------------------------------------------

void printUsage(FILE* out) {
    std::fprintf(out,
                 "usage: catmascot [option]\n"
                 "  (no option)     show the cat / poke a running instance\n"
                 "  --background    start from autostart without poking\n"
                 "  --chat          open the box for talking to her\n"
                 "  --ask <text>    talk to her; she answers in a bubble\n"
                 "  --act <name>    perform an action (wave, laugh, heart, bow, ...)\n"
                 "  --emotion <n>   show an emotion (happy, sad, shy, smug, ...)\n"
                 "  --say <text>    show a speech bubble\n"
                 "  --family [on|off|toggle|talk|play <game>]  the mother and daughter\n"
                 "  --dance --sing --jump --walk --run --sleep --wake\n"
                 "  --pause --resume --toggle --status --quit\n"
                 "  --debug         verbose diagnostics on stderr\n"
                 "  --help          this message\n");
}

bool parseCli(int argc, char** argv, CliOptions* options) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            options->help = true;
        } else if (arg == "--debug") {
            options->debug = true;
        } else if (arg == "--background") {
            options->background = true;
        } else if (arg == "--quit") {
            options->command = "quit";
        } else if (arg == "--status") {
            options->command = "status";
        } else if (arg == "--toggle") {
            options->command = "toggle";
        } else if (arg == "--pause") {
            options->command = "pause";
        } else if (arg == "--resume") {
            options->command = "resume";
        } else if (arg == "--dance") {
            options->command = "dance";
        } else if (arg == "--sing") {
            options->command = "sing";
        } else if (arg == "--sleep") {
            options->command = "sleep";
        } else if (arg == "--wake") {
            options->command = "wake";
        } else if (arg == "--jump") {
            options->command = "jump";
        } else if (arg == "--walk") {
            options->command = "walk";
        } else if (arg == "--run") {
            options->command = "run";
        } else if (arg == "--chat") {
            options->command = "chat";
        } else if (arg == "--family") {
            options->command = "family";
            for (; i + 1 < argc; ++i) {
                options->command += std::string(" ") + argv[i + 1];
            }
        } else if (arg == "--say" || arg == "--ask" || arg == "--act" || arg == "--emotion") {
            std::string text;
            for (int j = i + 1; j < argc; ++j) {
                if (!text.empty()) {
                    text.push_back(' ');
                }
                text.append(argv[j]);
            }
            i = argc;
            if (text.empty()) {
                std::fprintf(stderr, "catmascot: %s needs an argument\n", arg.c_str());
                return false;
            }
            options->command = arg.substr(2) + " " + text;
        } else {
            std::fprintf(stderr, "catmascot: unknown option '%s'\n", arg.c_str());
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Startup
// ---------------------------------------------------------------------------

bool setupWindow(App& app) {
    GdkDisplay* display = gdk_display_get_default();
    GdkMonitor* monitor =
        display ? gdk_display_get_primary_monitor(display) : nullptr;
    if (!monitor && display) {
        monitor = gdk_display_get_monitor(display, 0);
    }
    const int scale = monitor ? std::max(1, gdk_monitor_get_scale_factor(monitor)) : 2;
    app.logicalWidth = std::max(1, cm::kWindowWidth / scale);
    app.logicalHeight = std::max(1, cm::kWindowHeight / scale);

    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app.window), "CatMascot");
    gtk_window_set_default_size(GTK_WINDOW(app.window), app.logicalWidth,
                                app.logicalHeight);
    gtk_window_set_resizable(GTK_WINDOW(app.window), FALSE);
    gtk_window_set_decorated(GTK_WINDOW(app.window), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(app.window), GDK_WINDOW_TYPE_HINT_UTILITY);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(app.window), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(app.window), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(app.window), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(app.window), app.config.alwaysOnTop);
    gtk_window_stick(GTK_WINDOW(app.window));

    if (GdkScreen* screen = gdk_screen_get_default()) {
        if (gdk_screen_is_composited(screen)) {
            if (GdkVisual* visual = gdk_screen_get_rgba_visual(screen)) {
                gtk_widget_set_visual(app.window, visual);
            }
        }
    }
    gtk_widget_set_app_paintable(app.window, TRUE);

    app.area = gtk_gl_area_new();
    gtk_gl_area_set_required_version(GTK_GL_AREA(app.area), 3, 3);
    gtk_gl_area_set_has_alpha(GTK_GL_AREA(app.area), TRUE);
    gtk_gl_area_set_has_depth_buffer(GTK_GL_AREA(app.area), TRUE);
    gtk_gl_area_set_auto_render(GTK_GL_AREA(app.area), FALSE);
    gtk_widget_set_size_request(app.area, app.logicalWidth, app.logicalHeight);
    gtk_widget_set_can_focus(app.area, TRUE);
    gtk_container_add(GTK_CONTAINER(app.window), app.area);

    gtk_widget_add_events(app.window, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                          GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK |
                                          GDK_SMOOTH_SCROLL_MASK);

    g_signal_connect(app.area, "realize", G_CALLBACK(onAreaRealize), &app);
    g_signal_connect(app.area, "unrealize", G_CALLBACK(onAreaUnrealize), &app);
    g_signal_connect(app.area, "render", G_CALLBACK(onRender), &app);
    g_signal_connect(app.window, "map-event", G_CALLBACK(onMap), &app);
    g_signal_connect(app.window, "button-press-event", G_CALLBACK(onButtonPress), &app);
    g_signal_connect(app.window, "button-release-event", G_CALLBACK(onButtonRelease),
                     &app);
    g_signal_connect(app.window, "motion-notify-event", G_CALLBACK(onMotion), &app);
    g_signal_connect(app.window, "scroll-event", G_CALLBACK(onScroll), &app);
    g_signal_connect(app.window, "delete-event", G_CALLBACK(onDeleteEvent), &app);
    g_signal_connect(app.window, "destroy", G_CALLBACK(onWindowDestroy), &app);

    app.menu = makeMenu(app);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    CliOptions options;
    if (!parseCli(argc, argv, &options)) {
        printUsage(stderr);
        return 2;
    }
    if (options.help) {
        printUsage(stdout);
        return 0;
    }

    // Talk to a running instance first; no GTK (and no display) needed. A stale
    // socket file (crashed instance) must not swallow the launch: verify with a
    // real connect before believing it.
    if (cm::ipcAvailable()) {
        if (!options.command.empty()) {
            std::string reply;
            if (cm::ipcSend(options.command, &reply, nullptr)) {
                std::printf("%s\n", reply.c_str());
                return 0;
            }
        } else if (options.background) {
            std::string reply;
            if (cm::ipcSend("status", &reply, nullptr)) {
                return 0;  // autostart while already running
            }
        } else {
            std::string reply;
            if (cm::ipcSend("poke", &reply, nullptr)) {
                std::printf("%s\n", reply.c_str());
                return 0;
            }
        }
    }

    if (options.command == "quit" || options.command == "status") {
        std::printf("not running\n");
        return options.command == "status" ? 1 : 0;
    }

    setenv("GDK_SCALE", "2", 0);
    setenv("GDK_BACKEND", "x11", 1);

    App app;
    app.debug = options.debug;

    std::string error;
    app.config.load(&error);
    if (!error.empty()) {
        std::fprintf(stderr, "catmascot: config: %s\n", error.c_str());
    }

    app.modelPath = app.config.resolveModelPath();
    if (app.modelPath.empty()) {
        return showFatalDialog(
            "CatMascot could not find cat.glb.\n\n"
            "Place it at assets/cat.glb next to the binary, set CATMASCOT_MODEL, or "
            "set model= in $XDG_CONFIG_HOME/catmascot/config.ini.");
    }
    if (!app.model.load(app.modelPath, &error)) {
        return showFatalDialog("CatMascot could not load the model:\n" + error);
    }

    if (!gtk_init_check(nullptr, nullptr)) {
        const char* display = std::getenv("DISPLAY");
        std::fprintf(stderr,
                     "catmascot: cannot open an X11 display (DISPLAY=%s)\n"
                     "catmascot: CatMascot needs XWayland (GDK_BACKEND=x11)\n",
                     display ? display : "");
        return 1;
    }

    if (!setupWindow(app)) {
        return 1;
    }

    // Realize once so GL/resources are ready before we advertise the socket.
    gtk_widget_realize(app.window);
    if (!gtk_widget_get_realized(app.area)) {
        gtk_widget_realize(app.area);
    }
    if (app.glFailed) {
        shutdownApp(app);
        return showFatalDialog("CatMascot could not start OpenGL:\n" + app.glError);
    }

    if (app.config.typingEnabled) {
        startTyping(app, true);
    }
    if (app.config.musicEnabled) {
        startMusic(app);
    }

    if (!app.ipc.start([&app](const std::string& command) {
            return handleCommand(app, command);
        },
        &error)) {
        if (error.find("already running") != std::string::npos) {
            // Another instance won the race: forward and exit.
            std::string reply;
            const std::string command =
                !options.command.empty() ? options.command : std::string("poke");
            if (cm::ipcSend(command, &reply, nullptr)) {
                std::printf("%s\n", reply.c_str());
            } else {
                std::fprintf(stderr, "catmascot: %s\n", error.c_str());
            }
            // The window is already realized, so destroy it through the normal
            // teardown path; that makes the GL context current before freeing
            // overlay/renderer resources.
            shutdownApp(app);
            return 0;
        }
        std::fprintf(stderr, "catmascot: IPC disabled: %s\n", error.c_str());
    }

    app.chat = std::make_unique<cm::ChatBox>(
        [&app](const std::string& text) { app.director.ask(text, nowSeconds()); },
        [&app](bool composing) { app.director.setComposing(composing); });
    app.director.applyConfig();

    placeWindow(app);
    gtk_widget_show_all(app.window);
    applyInputShape(app);

    // Before a --family command runs, so that it acts on the saved state.
    if (app.config.familyEnabled) {
        showFamily(app, true);
    }

    app.lastTick = nowSeconds();
    app.lastDraw = 0.0;
    app.tickId = gtk_widget_add_tick_callback(GTK_WIDGET(app.area), onTick, &app, nullptr);

    if (!options.command.empty()) {
        (void)handleCommand(app, options.command);
    }
    if (!startsWith(options.command, "say ")) {
        app.firstBubbleSource = g_timeout_add(1200, onFirstBubble, &app);
    }

    saveConfig(app);
    std::fprintf(stderr, "catmascot: ready (%dx%d physical, x_frac=%.2f zoom=%.2f)\n",
                 app.logicalWidth * 2, app.logicalHeight * 2,
                 static_cast<double>(app.config.xFrac),
                 static_cast<double>(app.config.zoom));

    gtk_main();

    shutdownApp(app);
    return 0;
}
