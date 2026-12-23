#include "chat.h"

#include <algorithm>

namespace cm {
namespace {

constexpr int kWidth = 270;
constexpr int kMaxCharacters = 600;

const char* const kStyle = R"CSS(
window.catmascot-chat { background: transparent; }
window.catmascot-chat box {
    background: #211f2b;
    border: 1px solid #4a4660;
    border-radius: 14px;
    padding: 5px 6px 5px 12px;
}
window.catmascot-chat entry {
    background: transparent;
    border: none;
    box-shadow: none;
    outline: none;
    color: #f4f1fa;
    caret-color: #45c4a8;
    min-height: 26px;
}
window.catmascot-chat button {
    background: #1f7a68;
    border: none;
    box-shadow: none;
    border-radius: 10px;
    color: #ffffff;
    padding: 2px 10px;
    min-height: 24px;
    min-width: 0;
}
window.catmascot-chat button:hover { background: #26937d; }
)CSS";

} // namespace

ChatBox::ChatBox(Send send, Composing composing)
    : send_(std::move(send)), composing_(std::move(composing)) {}

ChatBox::~ChatBox() {
    if (window_) gtk_widget_destroy(window_);
}

void ChatBox::build() {
    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWindow* window = GTK_WINDOW(window_);
    gtk_window_set_title(window, "Talk to CatMascot");
    gtk_window_set_decorated(window, FALSE);
    gtk_window_set_resizable(window, FALSE);
    gtk_window_set_type_hint(window, GDK_WINDOW_TYPE_HINT_DIALOG);
    gtk_window_set_skip_taskbar_hint(window, TRUE);
    gtk_window_set_skip_pager_hint(window, TRUE);
    gtk_window_set_keep_above(window, TRUE);
    gtk_window_stick(window);
    gtk_widget_set_app_paintable(window_, TRUE);
    GdkScreen* screen = gtk_widget_get_screen(window_);
    if (GdkVisual* visual = gdk_screen_get_rgba_visual(screen)) {
        gtk_widget_set_visual(window_, visual);
    }
    gtk_style_context_add_class(gtk_widget_get_style_context(window_), "catmascot-chat");

    GtkCssProvider* css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, kStyle, -1, nullptr);
    gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    entry_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry_), "Say something to her\u2026");
    gtk_entry_set_max_length(GTK_ENTRY(entry_), kMaxCharacters);
    gtk_entry_set_has_frame(GTK_ENTRY(entry_), FALSE);
    GtkWidget* button = gtk_button_new_with_label("Send");
    gtk_widget_set_can_focus(button, FALSE);
    gtk_box_pack_start(GTK_BOX(box), entry_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), button, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(window_), box);
    gtk_widget_set_size_request(window_, kWidth, -1);
    gtk_widget_show_all(box);

    g_signal_connect(entry_, "activate", G_CALLBACK(onActivate), this);
    g_signal_connect(entry_, "changed", G_CALLBACK(onChanged), this);
    g_signal_connect_swapped(button, "clicked", G_CALLBACK(gtk_widget_activate), entry_);
    g_signal_connect(window_, "key-press-event", G_CALLBACK(onKey), this);
    g_signal_connect(window_, "delete-event", G_CALLBACK(onDelete), this);
}

void ChatBox::open(int centreX, int bottomY, guint32 eventTime) {
    if (!window_) build();
    moveTo(centreX, bottomY);
    gtk_window_present_with_time(GTK_WINDOW(window_), eventTime);
    moveTo(centreX, bottomY);
    gtk_widget_grab_focus(entry_);
}

void ChatBox::moveTo(int centreX, int bottomY) {
    if (!window_) return;
    int height = 0;
    gtk_widget_get_preferred_height(window_, nullptr, &height);
    gtk_window_move(GTK_WINDOW(window_), std::max(0, centreX - kWidth / 2),
                    std::max(0, bottomY - height));
}

void ChatBox::close() {
    if (!isOpen()) return;
    gtk_widget_hide(window_);
    composing_(false);
}

bool ChatBox::isOpen() const { return window_ && gtk_widget_get_visible(window_); }

void ChatBox::onActivate(GtkEntry* entry, gpointer data) {
    auto& self = *static_cast<ChatBox*>(data);
    std::string text = gtk_entry_get_text(entry);
    const std::size_t first = text.find_first_not_of(" \t");
    if (first == std::string::npos) return;
    text = text.substr(first, text.find_last_not_of(" \t") - first + 1);
    gtk_entry_set_text(entry, "");
    self.send_(text);
}

void ChatBox::onChanged(GtkEditable* editable, gpointer data) {
    static_cast<ChatBox*>(data)->composing_(
        gtk_entry_get_text_length(GTK_ENTRY(editable)) > 0);
}

gboolean ChatBox::onKey(GtkWidget*, GdkEventKey* event, gpointer data) {
    if (event->keyval != GDK_KEY_Escape) return FALSE;
    static_cast<ChatBox*>(data)->close();
    return TRUE;
}

gboolean ChatBox::onDelete(GtkWidget*, GdkEvent*, gpointer data) {
    static_cast<ChatBox*>(data)->close();
    return TRUE;
}

} // namespace cm
