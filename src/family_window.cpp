#include "family_window.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include <epoxy/gl.h>
#include <gtk/gtk.h>

#include "family.h"

namespace cm {

struct FamilyWindow::Impl {
    struct Pane {
        Impl* owner = nullptr;
        int who = 0;
        GtkWidget* window = nullptr;
        GtkWidget* area = nullptr;
        FamilyRect placed;
        FamilyRect shape;
        double lastDraw = 0.0;
        enum class Drag { None, Move, Resize } drag = Drag::None;
        bool moved = false;
        double pressX = 0.0;
        double pressY = 0.0;
        float startX = 0.0f;
        float startLift = 0.0f;
        float startZoom = 1.0f;
    };

    std::unique_ptr<Family> family;
    std::array<Pane, 2> panes;
    FamilyLayout wanted;
    std::function<void()> changed;
    GdkRectangle work{0, 0, 1280, 720};
    int scale = 1;
    bool clickable = true;
    bool onTop = true;
    bool paused = false;
    std::string glError;
    double lastTick = 0.0;
    double lastWork = -10.0;

    static double clock() { return static_cast<double>(g_get_monotonic_time()) / 1.0e6; }

    void readWorkArea() {
        GdkDisplay* display = gdk_display_get_default();
        GdkMonitor* monitor = display ? gdk_display_get_primary_monitor(display) : nullptr;
        if (!monitor && display) monitor = gdk_display_get_monitor(display, 0);
        if (monitor) gdk_monitor_get_workarea(monitor, &work);
        family->setDesktop(static_cast<float>(work.width * scale), static_cast<float>(work.height * scale));
    }

    void applyLayout() {
        const auto width = static_cast<float>(work.width * scale);
        const auto height = static_cast<float>(work.height * scale);
        family->setZoom(kMother, wanted.motherZoom);
        family->setZoom(kDaughter, wanted.daughterZoom);
        family->place(kMother, wanted.motherX * width, wanted.motherLift * height);
    }

    void remember() {
        if (family->present(kMother)) {
            wanted.motherX = family->x(kMother) / static_cast<float>(work.width * scale);
            wanted.motherLift = family->lift(kMother) / static_cast<float>(work.height * scale);
        }
        wanted.motherZoom = family->zoom(kMother);
        wanted.daughterZoom = family->zoom(kDaughter);
        if (changed) changed();
    }

    // Moves, resizes and reshapes the window to follow her.
    void follow(Pane& pane, bool force = false) {
        const FamilyRect r = family->window(pane.who);
        GtkWindow* window = GTK_WINDOW(pane.window);
        if (force || r.width != pane.placed.width || r.height != pane.placed.height) {
            gtk_widget_set_size_request(pane.area, r.width / scale, r.height / scale);
            gtk_window_resize(window, r.width / scale, r.height / scale);
        }
        if (force || !(r == pane.placed)) {
            gtk_window_move(window, work.x + r.x / scale, work.y + r.y / scale);
            pane.placed = r;
        }
        FamilyRect shape = clickable ? family->body(pane.who) : FamilyRect{};
        if (!force && shape == pane.shape) return;
        pane.shape = shape;
        const cairo_rectangle_int_t rect{shape.x / scale, shape.y / scale, shape.width / scale,
                                         shape.height / scale};
        cairo_region_t* region = clickable ? cairo_region_create_rectangle(&rect) : cairo_region_create();
        gtk_widget_input_shape_combine_region(pane.window, region);
        cairo_region_destroy(region);
    }

    static void onRealize(GtkGLArea* area, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        Impl& s = *pane.owner;
        gtk_gl_area_make_current(area);
        std::string problem;
        if (const GError* failure = gtk_gl_area_get_error(area)) {
            s.glError = failure->message;
        } else if (!s.family->initGl(pane.who, &problem)) {
            s.glError = problem.empty() ? "OpenGL setup failed" : problem;
        } else if (!problem.empty()) { // only a warning, e.g. a fallback font
            std::fprintf(stderr, "catmascot: family: %s\n", problem.c_str());
        }
    }

    static void onUnrealize(GtkGLArea* area, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        gtk_gl_area_make_current(area);
        if (!gtk_gl_area_get_error(area)) pane.owner->family->shutdownGl(pane.who);
    }

    static gboolean onRender(GtkGLArea* area, GdkGLContext*, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        GtkWidget* widget = GTK_WIDGET(area);
        const int scale = std::max(1, gtk_widget_get_scale_factor(widget));
        pane.owner->family->draw(pane.who, gtk_widget_get_allocated_width(widget) * scale,
                                 gtk_widget_get_allocated_height(widget) * scale, static_cast<float>(scale));
        return TRUE;
    }

    static gboolean onMap(GtkWidget*, GdkEvent*, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        pane.owner->follow(pane, true);
        return FALSE;
    }

    void setCursor(const Pane& pane, const char* name) const {
        GdkWindow* window = gtk_widget_get_window(pane.window);
        if (!window) return;
        GdkCursor* cursor = name ? gdk_cursor_new_from_name(gdk_window_get_display(window), name) : nullptr;
        gdk_window_set_cursor(window, cursor);
        if (cursor) g_object_unref(cursor);
    }

    static gboolean onPress(GtkWidget*, GdkEventButton* event, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        if (event->type != GDK_BUTTON_PRESS || (event->button != 1 && event->button != 3)) return FALSE;
        if (pane.drag != Pane::Drag::None) return TRUE;
        const Family& family = *pane.owner->family;
        pane.drag = event->button == 1 ? Pane::Drag::Move : Pane::Drag::Resize;
        pane.moved = false;
        pane.pressX = event->x_root;
        pane.pressY = event->y_root;
        pane.startX = family.x(pane.who);
        pane.startLift = family.lift(pane.who);
        pane.startZoom = family.zoom(pane.who);
        // She holds still under the hand, or she would run out from under it.
        pane.owner->family->setHeld(pane.who, true);
        pane.owner->setCursor(pane, pane.drag == Pane::Drag::Move ? "grabbing" : "ns-resize");
        return TRUE;
    }

    static gboolean onMotion(GtkWidget*, GdkEventMotion* event, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        if (pane.drag == Pane::Drag::None) return FALSE;
        Impl& s = *pane.owner;
        const double dx = event->x_root - pane.pressX;
        const double dy = event->y_root - pane.pressY;
        if (!pane.moved && std::hypot(dx, dy) < 4.0) return TRUE;
        pane.moved = true;
        if (pane.drag == Pane::Drag::Move) {
            s.family->place(pane.who, pane.startX + static_cast<float>(dx * s.scale),
                            pane.startLift - static_cast<float>(dy * s.scale));
        } else {
            s.family->setZoom(pane.who, pane.startZoom * std::exp(static_cast<float>(-dy) / 220.0f));
        }
        s.follow(pane);
        return TRUE;
    }

    void drop(Pane& pane) {
        if (pane.drag == Pane::Drag::None) return;
        pane.drag = Pane::Drag::None;
        family->setHeld(pane.who, false);
        setCursor(pane, nullptr);
        if (pane.moved) remember();
    }

    static gboolean onRelease(GtkWidget*, GdkEventButton* event, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        const unsigned button = pane.drag == Pane::Drag::Move ? 1 : 3;
        if (pane.drag == Pane::Drag::None || event->button != button) return FALSE;
        pane.owner->drop(pane);
        return TRUE;
    }

    static gboolean onGrabBroken(GtkWidget*, GdkEvent*, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        pane.owner->drop(pane); // the release went elsewhere
        return FALSE;
    }

    static gboolean onScroll(GtkWidget*, GdkEventScroll* event, gpointer data) {
        Pane& pane = *static_cast<Pane*>(data);
        Impl& s = *pane.owner;
        double steps = 0.0;
        if (event->direction == GDK_SCROLL_UP) steps = 1.0;
        else if (event->direction == GDK_SCROLL_DOWN) steps = -1.0;
        else if (event->direction == GDK_SCROLL_SMOOTH) steps = -event->delta_y;
        if (steps == 0.0) return FALSE;
        s.family->setZoom(pane.who, s.family->zoom(pane.who) + static_cast<float>(steps) * 0.05f);
        s.follow(pane);
        s.remember();
        return TRUE;
    }

    static gboolean onTick(GtkWidget*, GdkFrameClock*, gpointer data) {
        Impl& s = *static_cast<Impl*>(data);
        const double now = clock();
        if (now - s.lastWork > 2.0) { // panels and monitors come and go
            s.lastWork = now;
            s.readWorkArea();
        }
        if (s.paused) {
            s.lastTick = now;
            return G_SOURCE_CONTINUE;
        }
        if (now - s.lastTick < 1.0 / 60.0 - 0.004) return G_SOURCE_CONTINUE;
        s.family->update(now, std::clamp(now - s.lastTick, 0.0, 0.07));
        s.lastTick = now;
        for (Pane& pane : s.panes) {
            if (!pane.window) continue;
            s.follow(pane);
            // 60 fps while something happens, 30 while she just sits there.
            const double interval = s.family->lively(pane.who) ? 1.0 / 60.0 : 1.0 / 30.0;
            if (now - pane.lastDraw < interval - 0.004) continue;
            pane.lastDraw = now;
            gtk_gl_area_queue_render(GTK_GL_AREA(pane.area));
        }
        return G_SOURCE_CONTINUE;
    }

    void create(int who) {
        Pane& pane = panes[static_cast<std::size_t>(who)];
        pane = Pane{};
        pane.owner = this;
        pane.who = who;
        pane.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        GtkWindow* window = GTK_WINDOW(pane.window);
        gtk_window_set_title(window, who == kMother ? "CatMascot mother" : "CatMascot daughter");
        gtk_window_set_resizable(window, FALSE);
        gtk_window_set_decorated(window, FALSE);
        gtk_window_set_type_hint(window, GDK_WINDOW_TYPE_HINT_UTILITY);
        gtk_window_set_skip_taskbar_hint(window, TRUE);
        gtk_window_set_skip_pager_hint(window, TRUE);
        gtk_window_set_accept_focus(window, FALSE);
        gtk_window_set_keep_above(window, onTop);
        gtk_window_stick(window);
        if (GdkVisual* visual = gdk_screen_get_rgba_visual(gtk_widget_get_screen(pane.window))) {
            gtk_widget_set_visual(pane.window, visual);
        }
        gtk_widget_set_app_paintable(pane.window, TRUE);
        gtk_widget_add_events(pane.window, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                               GDK_BUTTON_MOTION_MASK | GDK_SCROLL_MASK |
                                               GDK_SMOOTH_SCROLL_MASK);

        pane.area = gtk_gl_area_new();
        GtkGLArea* area = GTK_GL_AREA(pane.area);
        gtk_gl_area_set_required_version(area, 3, 3);
        gtk_gl_area_set_has_alpha(area, TRUE);
        gtk_gl_area_set_has_depth_buffer(area, TRUE);
        gtk_gl_area_set_auto_render(area, FALSE);
        const FamilyRect r = family->window(who);
        gtk_widget_set_size_request(pane.area, r.width / scale, r.height / scale);
        gtk_container_add(GTK_CONTAINER(pane.window), pane.area);

        g_signal_connect(pane.area, "realize", G_CALLBACK(onRealize), &pane);
        g_signal_connect(pane.area, "unrealize", G_CALLBACK(onUnrealize), &pane);
        g_signal_connect(pane.area, "render", G_CALLBACK(onRender), &pane);
        g_signal_connect(pane.window, "map-event", G_CALLBACK(onMap), &pane);
        g_signal_connect(pane.window, "button-press-event", G_CALLBACK(onPress), &pane);
        g_signal_connect(pane.window, "button-release-event", G_CALLBACK(onRelease), &pane);
        g_signal_connect(pane.window, "motion-notify-event", G_CALLBACK(onMotion), &pane);
        g_signal_connect(pane.window, "scroll-event", G_CALLBACK(onScroll), &pane);
        g_signal_connect(pane.window, "grab-broken-event", G_CALLBACK(onGrabBroken), &pane);
        // A window manager must not destroy it behind our back.
        g_signal_connect(pane.window, "delete-event", G_CALLBACK(gtk_true), nullptr);

        gtk_widget_realize(pane.window);
        if (!gtk_widget_get_realized(pane.area)) gtk_widget_realize(pane.area);
    }
};

FamilyWindow::FamilyWindow() : impl_(std::make_unique<Impl>()) {}
FamilyWindow::~FamilyWindow() { close(); }

bool FamilyWindow::open(const std::string& motherPath, const std::string& daughterPath,
                        std::string* error) {
    Impl& s = *impl_;
    if (error) error->clear();
    if (isOpen()) return true;
    s.family = std::make_unique<Family>();
    if (!s.family->load(motherPath, daughterPath, error)) {
        if (error && error->empty()) *error = "no family models found";
        s.family.reset();
        return false;
    }
    GdkDisplay* display = gdk_display_get_default();
    GdkMonitor* monitor = display ? gdk_display_get_primary_monitor(display) : nullptr;
    if (!monitor && display) monitor = gdk_display_get_monitor(display, 0);
    s.scale = monitor ? std::max(1, gdk_monitor_get_scale_factor(monitor)) : 1;
    s.readWorkArea();
    s.applyLayout();
    // She starts beside her mother.
    const float beside = s.family->x(kMother) < 0.5f * static_cast<float>(s.work.width * s.scale) ? 1.0f : -1.0f;
    s.family->place(kDaughter, s.family->x(kMother) + beside * 0.95f * 258.0f * s.wanted.motherZoom, 0.0f);

    s.glError.clear();
    for (int who : {kMother, kDaughter}) {
        if (s.family->present(who) && s.glError.empty()) s.create(who);
    }
    if (!s.glError.empty()) {
        if (error) *error = s.glError;
        close();
        return false;
    }
    s.lastTick = Impl::clock();
    bool ticking = false;
    for (int who : {kDaughter, kMother}) {
        Impl::Pane& pane = s.panes[static_cast<std::size_t>(who)];
        if (!pane.window) continue;
        s.follow(pane, true);
        if (!ticking) gtk_widget_add_tick_callback(pane.area, Impl::onTick, &s, nullptr);
        ticking = true;
        gtk_widget_show_all(pane.window);
    }
    return true;
}

void FamilyWindow::close() {
    Impl& s = *impl_;
    for (Impl::Pane& pane : s.panes) {
        if (pane.window) gtk_widget_destroy(pane.window); // unrealize frees the GL side first
        pane = Impl::Pane{};
    }
    s.family.reset();
}

bool FamilyWindow::isOpen() const { return impl_->family != nullptr; }

void FamilyWindow::setLayout(const FamilyLayout& layout) {
    impl_->wanted = layout;
    if (impl_->family) impl_->applyLayout();
}

FamilyLayout FamilyWindow::layout() const { return impl_->wanted; }

void FamilyWindow::onLayoutChanged(std::function<void()> callback) { impl_->changed = std::move(callback); }

void FamilyWindow::setClickable(bool clickable) { impl_->clickable = clickable; }

void FamilyWindow::setOnTop(bool onTop) {
    impl_->onTop = onTop;
    for (const Impl::Pane& pane : impl_->panes) {
        if (pane.window) gtk_window_set_keep_above(GTK_WINDOW(pane.window), onTop);
    }
}

void FamilyWindow::setPaused(bool paused) { impl_->paused = paused; }

void FamilyWindow::setCat(const CatView& cat) {
    if (impl_->family) impl_->family->setCat(cat);
}

std::vector<CatRequest> FamilyWindow::takeCatRequests() {
    return impl_->family ? impl_->family->takeCatRequests() : std::vector<CatRequest>{};
}

bool FamilyWindow::talk() {
    if (!impl_->family) return false;
    impl_->family->talk(Impl::clock());
    return true;
}

bool FamilyWindow::play(const std::string& activity) {
    return impl_->family && impl_->family->play(activity);
}

std::string FamilyWindow::status() const {
    return impl_->family ? impl_->family->debugState(Impl::clock()) : "off";
}

} // namespace cm
