#pragma once
// The small text box for talking to the mascot. A separate window, because the
// mascot's own window never takes keyboard focus. Main-thread only.

#include <functional>
#include <string>

#include <gtk/gtk.h>

namespace cm {

class ChatBox {
public:
    using Send = std::function<void(const std::string& text)>;
    using Composing = std::function<void(bool composing)>;

    ChatBox(Send send, Composing composing);
    ~ChatBox();
    ChatBox(const ChatBox&) = delete;
    ChatBox& operator=(const ChatBox&) = delete;

    // Opens (or focuses) the box, centred on x with its bottom edge at y.
    void open(int centreX, int bottomY, guint32 eventTime);
    void close();
    bool isOpen() const;
    void moveTo(int centreX, int bottomY);

private:
    void build();
    static void onActivate(GtkEntry* entry, gpointer data);
    static void onChanged(GtkEditable* editable, gpointer data);
    static gboolean onKey(GtkWidget* widget, GdkEventKey* event, gpointer data);
    static gboolean onDelete(GtkWidget* widget, GdkEvent* event, gpointer data);

    Send send_;
    Composing composing_;
    GtkWidget* window_ = nullptr;
    GtkWidget* entry_ = nullptr;
};

} // namespace cm
