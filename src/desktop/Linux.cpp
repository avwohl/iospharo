#include "Library.hpp"
#include "DisplaySurface.hpp"
#include "EventQueue.hpp"
#include "LinuxServices.hpp"
#include <curl/curl.h>
#include <gtk/gtk.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <iostream>
#include <mutex>
#include <thread>

using namespace pharo;
using namespace pharo::desktop;

namespace {
// GTK owns the main thread. Always queue work, even before the main loop starts.
void post(std::function<void()> fn) {
    using Task = std::function<void()>;
    g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer p) -> gboolean {
        (*static_cast<Task*>(p))();
        return G_SOURCE_REMOVE;
    }, new Task(std::move(fn)), [](gpointer p) { delete static_cast<Task*>(p); });
}

GdkClipboard* clipboard() { return gdk_display_get_clipboard(gdk_display_get_default()); }
const char* readClipboard() {
    using Text = std::shared_ptr<std::promise<std::string>>;
    auto value = std::make_shared<std::promise<std::string>>();
    auto result = value->get_future();
    post([value] {
        gdk_clipboard_read_text_async(clipboard(), nullptr, [](GObject* obj, GAsyncResult* res, gpointer p) {
            std::unique_ptr<Text> target(static_cast<Text*>(p));
            char* text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(obj), res, nullptr);
            (*target)->set_value(text ? text : "");
            g_free(text);
        }, new Text(value));
    });
    thread_local std::string text;
    text = result.wait_for(std::chrono::seconds(2)) == std::future_status::ready ? result.get() : "";
    return text.c_str();
}

int modifiers(GdkModifierType state) {
    return (state & GDK_SHIFT_MASK ? ShiftKey : 0) | (state & GDK_CONTROL_MASK ? CtrlKey : 0) |
           (state & GDK_ALT_MASK ? AltKey : 0) | (state & GDK_SUPER_MASK ? CmdKey : 0);
}

void send(EventType type, int a, int b, int c, int d = 0, int e = 0) {
    int ms = (g_get_monotonic_time() / 1000) & 0x7fffffff;
    gEventQueue.push({static_cast<int>(type), ms, a, b, c, d, e, 1});
}

// Physical scancodes for modifiers and navigation, logical values for text.
std::pair<int,int> key(guint value) {
    const auto ch = gdk_keyval_to_unicode(gdk_keyval_to_lower(value));
    if (ch >= 'a' && ch <= 'z') return {int(ch), int(ch - 'a' + 4)};
    if (ch >= '0' && ch <= '9') return {int(ch), ch == '0' ? 39 : int(ch - '1' + 30)};
    int scan = 0;
    switch (value) {
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: return {13,40};
        case GDK_KEY_Escape: return {27,41};
        case GDK_KEY_BackSpace: return {8,42};
        case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: return {9,43};
        case GDK_KEY_space: return {32,44};
        case GDK_KEY_Delete: return {127,76};
        case GDK_KEY_Insert: scan=73; break;
        case GDK_KEY_Home: scan=74; break;
        case GDK_KEY_Page_Up: scan=75; break;
        case GDK_KEY_End: scan=77; break;
        case GDK_KEY_Page_Down: scan=78; break;
        case GDK_KEY_Right: scan=79; break;
        case GDK_KEY_Left: scan=80; break;
        case GDK_KEY_Down: scan=81; break;
        case GDK_KEY_Up: scan=82; break;
        case GDK_KEY_Control_L: case GDK_KEY_Control_R: scan=224; break;
        case GDK_KEY_Shift_L: case GDK_KEY_Shift_R: scan=225; break;
        case GDK_KEY_Alt_L: case GDK_KEY_Alt_R: scan=226; break;
        default:
            if (value < GDK_KEY_F1 || value > GDK_KEY_F12) return {int(ch),0};
            scan = 58 + value - GDK_KEY_F1;
    }
    return {0x40000000 | scan, scan};
}

class Surface final : public DisplaySurface {
    int w = 1024, h = 768;
    std::vector<uint32_t> buffer = std::vector<uint32_t>(w*h);
    std::atomic<uint64_t> pending{0};
    // Keep only the newest complete frame while GTK is busy. A final
    // update (e.g. caret or menu) must arrive even if the VM goes idle.
    struct Frame {
        std::shared_ptr<GBytes> bytes;
        int width, height;
    };
    std::mutex frameMutex;
    Frame latest{};
    int widgetWidth = 0, widgetHeight = 0;
    GtkWidget* picture = gtk_picture_new();
    GtkIMContext* im = gtk_im_multicontext_new();
    int x = 0, y = 0, buttons = 0;
    bool textEnabled = true;
    static inline Surface* instance = nullptr;

    static gboolean input(GtkEventControllerLegacy*, GdkEvent* event, gpointer data) {
        auto& s = *static_cast<Surface*>(data);
        const int mods = modifiers(gdk_event_get_modifier_state(event));
        auto type = gdk_event_get_event_type(event);
        switch (type) {
            case GDK_BUTTON_PRESS: case GDK_BUTTON_RELEASE: case GDK_MOTION_NOTIFY: {
                double x,y;
                if (!gdk_event_get_position(event, &x, &y)) return FALSE;
                auto native = gtk_widget_get_native(s.picture);
                double tx, ty;
                gtk_native_get_surface_transform(native, &tx, &ty);
                graphene_point_t point{float(x + tx), float(y + ty)}, local;
                if (!gtk_widget_compute_point(GTK_WIDGET(native), s.picture, &point, &local)) return FALSE;
                s.x = int(local.x);
                s.y = int(local.y);
                int sub = s.buttons ? 3 : 0;
                if (type != GDK_MOTION_NOTIFY) {
                    auto btn = gdk_button_event_get_button(event);
                    if (btn < 1 || btn > 3) return FALSE;
                    int mask = btn == 1 ? 4 : btn == 2 ? 1 : 2;
                    sub = type == GDK_BUTTON_PRESS ? 1 : 2;
                    if (sub == 1) s.buttons |= mask;
                    else s.buttons &= ~mask;
                }
                send(EventType::Mouse, s.x, s.y, s.buttons, mods, sub);
                return TRUE;
            }
            case GDK_KEY_PRESS: case GDK_KEY_RELEASE: {
                auto [sym,scan] = key(gdk_key_event_get_keyval(event));
                send(EventType::Keyboard, sym, type == GDK_KEY_PRESS ? 0 : 1, mods, scan);
                if (s.textEnabled) gtk_im_context_filter_keypress(s.im, event);
                return TRUE;
            }
            case GDK_FOCUS_CHANGE:
                if (gdk_focus_event_get_in(event)) gtk_im_context_focus_in(s.im);
                else { gtk_im_context_focus_out(s.im); s.buttons = 0; }
                break;
            default: break;
        }
        return FALSE;
    }

public:
    explicit Surface(GtkWindow* window) {
        instance = this;
        gtk_window_set_default_size(window, w, h);
        gtk_window_set_child(window, picture);
        gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
        gtk_widget_set_focusable(picture, TRUE);
        gtk_im_context_set_client_widget(im, picture);
        g_signal_connect(im, "commit", G_CALLBACK(+[](GtkIMContext*, const char* text, gpointer) {
            for (auto p = text; *p; p = g_utf8_next_char(p))
                send(EventType::Keyboard, g_utf8_get_char(p), 2, 0);
        }), nullptr);
        auto events = gtk_event_controller_legacy_new();
        gtk_event_controller_set_propagation_phase(events, GTK_PHASE_CAPTURE);
        g_signal_connect(events, "event", G_CALLBACK(input), this);
        gtk_widget_add_controller(picture, events);
        auto scroll = gtk_event_controller_scroll_new(GtkEventControllerScrollFlags(
            GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES | GTK_EVENT_CONTROLLER_SCROLL_DISCRETE));
        g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll* c, double dx, double dy, Surface* s) -> gboolean {
            auto mods = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c));
            send(EventType::MouseWheel, s->x, s->y, int(dx), -int(dy), modifiers(mods));
            return TRUE;
        }), this);
        gtk_widget_add_controller(picture, scroll);
        g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow*, gpointer) -> gboolean {
            requestClose();
            return TRUE;
        }), nullptr);
        gtk_widget_add_tick_callback(picture, [](GtkWidget* widget, GdkFrameClock*, gpointer p) -> gboolean {
            auto& s = *static_cast<Surface*>(p);
            int w = gtk_widget_get_width(widget), h = gtk_widget_get_height(widget);
            if (w > 0 && h > 0 && (w != s.widgetWidth || h != s.widgetHeight)) {
                s.widgetWidth = w;
                s.widgetHeight = h;
                s.pending.store((uint64_t(w) << 32) | unsigned(h));
            }
            return G_SOURCE_CONTINUE;
        }, this, nullptr);
        linuxServices = {readClipboard, [](const char* text) {
            post([value = std::string(text ? text : "")] { gdk_clipboard_set_text(clipboard(), value.c_str()); });
        }, [](bool active) {
            post([active] { if (instance) instance->textEnabled = active; });
        }};
        gtk_window_present(window);
        gtk_widget_grab_focus(picture);
        gtk_im_context_focus_in(im);
    }
    ~Surface() override {
        instance = nullptr;
        linuxServices = {};
        g_object_unref(im);
    }
    int width() const override { return w; }
    int height() const override { return h; }
    int depth() const override { return 32; }
    size_t pitch() const override { return size_t(w) * 4; }
    uint32_t* pixels() override { return buffer.data(); }
    void invalidateRect(int,int,int,int) override { update(); }
    bool applyPendingResize(int& width, int& height) override {
        auto dims = pending.exchange(0);
        if (!dims) return false;
        int nw = dims >> 32, nh = uint32_t(dims);
        if ((w == nw && h == nh) || nw > 16384 || nh > 16384) return false;
        // Morphic keeps a locked pointer until it handles SIZE_CHANGED.
        // Reserve virtual backing once, keeping that address stable on grow.
        if (size_t(nw)*nh > buffer.capacity()) return false;
        width = w = nw;
        height = h = nh;
        if (buffer.size() < size_t(w)*h) buffer.resize(size_t(w)*h);
        return true;
    }
    void reserve() { buffer.reserve(8192ULL * 4320); }
    void update() override {
        auto copy = static_cast<uint32_t*>(g_malloc_n(size_t(w)*h, 4));
        for (size_t i = 0; i < size_t(w)*h; ++i) copy[i] = buffer[i] | 0xff000000u;
        {
            std::lock_guard<std::mutex> guard(frameMutex);
            bool scheduled = bool(latest.bytes);
            latest = {{g_bytes_new_take(copy, pitch()*h), g_bytes_unref}, w, h};
            if (scheduled) return;
        }
        post([this] {
            if (instance != this) return;
            Frame frame;
            {
                std::lock_guard<std::mutex> guard(frameMutex);
                frame = std::move(latest);
            }
            auto texture = gdk_memory_texture_new(frame.width, frame.height,
                GDK_MEMORY_B8G8R8A8_PREMULTIPLIED, frame.bytes.get(), frame.width * 4);
            gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(texture));
            g_object_unref(texture);
        });
    }
};

void error(const char* message) {
    std::cerr << "Pharo: " << message << '\n';
    auto dialog = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", message);
    auto loop = g_main_loop_new(nullptr, FALSE);
    g_signal_connect_swapped(dialog, "response", G_CALLBACK(g_main_loop_quit), loop);
    gtk_window_present(GTK_WINDOW(dialog));
    g_main_loop_run(loop);
    gtk_window_destroy(GTK_WINDOW(dialog));
    g_main_loop_unref(loop);
}

fs::path chooseImage() {
    auto last = recent();
    auto win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(win, "Pharo image library");
    auto box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 28);
    gtk_widget_set_margin_end(box, 28);
    gtk_widget_set_margin_top(box, 24);
    gtk_widget_set_margin_bottom(box, 24);
    gtk_window_set_child(win, box);
    auto title = gtk_label_new("Choose a Smalltalk image");
    gtk_widget_add_css_class(title, "title-2");
    gtk_box_append(GTK_BOX(box), title);
    auto note = gtk_label_new("Only open images you trust. They can run code on this computer.");
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(note), 42);
    gtk_box_append(GTK_BOX(box), note);
    auto loop = g_main_loop_new(nullptr, FALSE);
    int choice = 0;
    g_signal_connect(win, "close-request", G_CALLBACK(+[](GtkWindow*, GMainLoop* loop) -> gboolean {
        g_main_loop_quit(loop);
        return TRUE;
    }), loop);
    using Action = std::function<void()>;
    auto button = [&](const std::string& label, int id) {
        auto b = gtk_button_new_with_label(label.c_str());
        gtk_box_append(GTK_BOX(box), b);
        g_signal_connect_data(b, "clicked", G_CALLBACK(+[](GtkButton*, Action* f) { (*f)(); }),
            new Action([&,id] { choice = id; g_main_loop_quit(loop); }),
            [](gpointer p, GClosure*) { delete static_cast<Action*>(p); }, G_CONNECT_DEFAULT);
    };
    if (!last.empty()) button("Reopen " + last.filename().string(), 1);
    button("Open an image…", 2);
    button("Import an image ZIP…", 3);
    button("Download Pharo 14", 14);
    button("Download Pharo 15", 15);
    gtk_window_present(win);
    g_main_loop_run(loop);
    fs::path selected;
    if (choice == 1) selected = last;
    if (choice == 2 || choice == 3) {
        auto chooser = gtk_file_chooser_native_new("Open Pharo image", win, GTK_FILE_CHOOSER_ACTION_OPEN, "Open", "Cancel");
        auto filter = gtk_file_filter_new();
        gtk_file_filter_add_pattern(filter, choice == 2 ? "*.image" : "*.zip");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(chooser), filter);
        struct Result { GMainLoop* loop; fs::path* selected; } result{loop, &selected};
        g_signal_connect(chooser, "response", G_CALLBACK(+[](GtkNativeDialog* d, int id, Result* r) {
            if (id == GTK_RESPONSE_ACCEPT) {
                auto f = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(d));
                if (f) {
                    auto path = g_file_get_path(f);
                    if (path) *r->selected = path;
                    g_free(path);
                    g_object_unref(f);
                }
            }
            g_main_loop_quit(r->loop);
        }), &result);
        gtk_native_dialog_show(GTK_NATIVE_DIALOG(chooser));
        g_main_loop_run(loop);
        g_object_unref(chooser);
    }
    if (choice >= 14) {
        gtk_widget_set_sensitive(box, FALSE);
        gtk_label_set_text(GTK_LABEL(title), "Downloading Pharo…");
        auto task = std::async(std::launch::async, [choice, loop] {
            try {
                auto result = download(choice);
                post([loop] { g_main_loop_quit(loop); });
                return result;
            } catch (...) {
                post([loop] { g_main_loop_quit(loop); });
                throw;
            }
        });
        gtk_window_set_deletable(win, FALSE);
        g_main_loop_run(loop);
        selected = task.get();
    }
    gtk_window_destroy(win);
    g_main_loop_unref(loop);
    return choice == 3 && !selected.empty() ? importZip(selected) : selected;
}
} // namespace

int main(int argc, char** argv) try {
    gtk_init();
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        throw std::runtime_error("Cannot initialize the download service.");
    std::atexit(curl_global_cleanup);
    if (argc > 2) throw std::runtime_error("Use iospharo-cli for command-line arguments.");
    auto image = argc == 2 ? fs::path(argv[1]) : chooseImage();
    if (image.empty()) return 0;
    image = fs::canonical(image);
    remember(image);
    auto window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(window, (image.filename().string() + " — Pharo").c_str());
    Surface display(window);
    display.reserve();
    auto loop = g_main_loop_new(nullptr, FALSE);
    std::string failure;
    int status = 1;
    std::thread worker([&] {
        try { status = run(image, {}, &display); }
        catch (const std::exception& e) { failure = e.what(); }
        post([loop] { g_main_loop_quit(loop); });
    });
    g_main_loop_run(loop);
    worker.join();
    gtk_window_destroy(window);
    g_main_loop_unref(loop);
    if (!failure.empty()) error(failure.c_str());
    return status;
} catch (const std::exception& e) {
    error(e.what());
    return 1;
}
