#include "linux_dialogs.h"
#include "cairo_theme.h"
#include "linux_integration.h"
#include "../media/media_source.h"
#include "../platform/platform.h"
#include "../streaming/credential_store.h"
#include "../utilities/logger.h"
#include "../utilities/media_tasks.h"
#include "../utilities/string_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

namespace aurora::linux_ui {
namespace {

GtkCssProvider* g_dialogCssProvider = nullptr;

struct ScopedGtkWindow {
    GtkWindow* win = nullptr;
    ~ScopedGtkWindow() {
        if (win) {
            gtk_window_destroy(win);
            win = nullptr;
        }
    }
};

GtkWindow* createThemedDialogWindow(GtkWindow* parent, const std::string& title, int width, int height) {
    GtkWidget* win = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(win), title.c_str());
    gtk_window_set_default_size(GTK_WINDOW(win), width, height);
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(win), parent);
    gtk_widget_add_css_class(win, "aurora-dialog");
    return GTK_WINDOW(win);
}

struct ModalLoopState {
    GMainLoop* loop = nullptr;
    bool accepted = false;
    int resultCode = 0;
};

gboolean onModalCloseRequest(GtkWindow*, gpointer userData) {
    auto* st = static_cast<ModalLoopState*>(userData);
    if (st && st->loop && g_main_loop_is_running(st->loop)) {
        g_main_loop_quit(st->loop);
    }
    return TRUE;
}

void runModalLoop(GtkWindow* dlg, ModalLoopState& st) {
    st.loop = g_main_loop_new(nullptr, FALSE);
    g_signal_connect(dlg, "close-request", G_CALLBACK(onModalCloseRequest), &st);
    gtk_window_present(dlg);
    g_main_loop_run(st.loop);
    g_main_loop_unref(st.loop);
    st.loop = nullptr;
}

GtkWidget* makeRow(const char* labelText, GtkWidget* control) {
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget* lbl = gtk_label_new(labelText);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 165, -1);
    gtk_widget_set_hexpand(control, TRUE);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), control);
    return row;
}

std::string fmtSec(double s) {
    if (s < 0.0 || !std::isfinite(s)) s = 0.0;
    const int total = static_cast<int>(s);
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int sec = total % 60;
    char buf[32]{};
    if (h > 0) std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, sec);
    else std::snprintf(buf, sizeof(buf), "%02d:%02d", m, sec);
    return buf;
}

const std::array<const char*, 8> kBrowserCookieChoices = {
    "(None)", "firefox", "chrome", "chromium", "brave", "edge", "vivaldi", "opera"
};

int findBrowserChoiceIndex(const std::wstring& val) {
    const std::string low = toUtf8(toLower(val));
    for (size_t i = 1; i < kBrowserCookieChoices.size(); ++i) {
        if (low == kBrowserCookieChoices[i]) return static_cast<int>(i);
    }
    return 0;
}

std::string dropdownSelectedText(GtkDropDown* dd) {
    if (!dd) return {};
    GtkStringObject* obj = GTK_STRING_OBJECT(gtk_drop_down_get_selected_item(dd));
    if (!obj) return {};
    const char* s = gtk_string_object_get_string(obj);
    return s ? std::string(s) : std::string();
}

int findStringIndex(const std::vector<std::string>& items, const std::string& val, int fallback = 0) {
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i] == val) return static_cast<int>(i);
    }
    return fallback;
}

GtkWidget* makeDropdownFromVector(const std::vector<std::string>& items, int selectedIdx = 0) {
    std::vector<const char*> ptrs;
    ptrs.reserve(items.size() + 1);
    for (const auto& s : items) ptrs.push_back(s.c_str());
    ptrs.push_back(nullptr);
    GtkWidget* dd = gtk_drop_down_new_from_strings(ptrs.data());
    if (!items.empty()) {
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd),
            static_cast<guint>(std::clamp(selectedIdx, 0, static_cast<int>(items.size()) - 1)));
    }
    return dd;
}

std::vector<std::wstring> parsePickerFiles(GtkWindow* parent, bool folder, bool multiple,
                                           bool saveMode, const std::string& title,
                                           const std::string& suggestedName,
                                           const std::vector<std::string>& patterns) {
    std::vector<std::wstring> result;
    GMainLoop* loop = g_main_loop_new(nullptr, FALSE);

#if GTK_CHECK_VERSION(4, 10, 0)
    GtkFileDialog* fd = gtk_file_dialog_new();
    gtk_file_dialog_set_title(fd, title.c_str());
    gtk_file_dialog_set_modal(fd, TRUE);
    if (!patterns.empty()) {
        GtkFileFilter* filter = gtk_file_filter_new();
        gtk_file_filter_set_name(filter, "Supported Files");
        for (const auto& p : patterns) gtk_file_filter_add_pattern(filter, p.c_str());
        GListStore* store = g_list_store_new(GTK_TYPE_FILE_FILTER);
        g_list_store_append(store, filter);
        g_object_unref(filter);
        GtkFileFilter* allFilter = gtk_file_filter_new();
        gtk_file_filter_set_name(allFilter, "All Files");
        gtk_file_filter_add_pattern(allFilter, "*");
        g_list_store_append(store, allFilter);
        g_object_unref(allFilter);
        gtk_file_dialog_set_filters(fd, G_LIST_MODEL(store));
        g_object_unref(store);
    }

    struct Ctx { GMainLoop* loop; std::vector<std::wstring>* out; };
    Ctx ctx{loop, &result};

    if (folder) {
        gtk_file_dialog_select_folder(fd, parent, nullptr,
            [](GObject* src, GAsyncResult* res, gpointer data) {
                auto* c = static_cast<Ctx*>(data);
                GFile* f = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(src), res, nullptr);
                if (f) {
                    if (char* path = g_file_get_path(f)) {
                        c->out->push_back(fromUtf8(path));
                        g_free(path);
                    }
                    g_object_unref(f);
                }
                g_main_loop_quit(c->loop);
            }, &ctx);
    } else if (saveMode) {
        if (!suggestedName.empty()) gtk_file_dialog_set_initial_name(fd, suggestedName.c_str());
        gtk_file_dialog_save(fd, parent, nullptr,
            [](GObject* src, GAsyncResult* res, gpointer data) {
                auto* c = static_cast<Ctx*>(data);
                GFile* f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, nullptr);
                if (f) {
                    if (char* path = g_file_get_path(f)) {
                        c->out->push_back(fromUtf8(path));
                        g_free(path);
                    }
                    g_object_unref(f);
                }
                g_main_loop_quit(c->loop);
            }, &ctx);
    } else if (multiple) {
        gtk_file_dialog_open_multiple(fd, parent, nullptr,
            [](GObject* src, GAsyncResult* res, gpointer data) {
                auto* c = static_cast<Ctx*>(data);
                GListModel* files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(src), res, nullptr);
                if (files) {
                    const guint n = g_list_model_get_n_items(files);
                    for (guint i = 0; i < n; ++i) {
                        GFile* f = G_FILE(g_list_model_get_item(files, i));
                        if (f) {
                            if (char* path = g_file_get_path(f)) {
                                c->out->push_back(fromUtf8(path));
                                g_free(path);
                            }
                            g_object_unref(f);
                        }
                    }
                    g_object_unref(files);
                }
                g_main_loop_quit(c->loop);
            }, &ctx);
    } else {
        gtk_file_dialog_open(fd, parent, nullptr,
            [](GObject* src, GAsyncResult* res, gpointer data) {
                auto* c = static_cast<Ctx*>(data);
                GFile* f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr);
                if (f) {
                    if (char* path = g_file_get_path(f)) {
                        c->out->push_back(fromUtf8(path));
                        g_free(path);
                    }
                    g_object_unref(f);
                }
                g_main_loop_quit(c->loop);
            }, &ctx);
    }
    g_main_loop_run(loop);
    g_object_unref(fd);
#else
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    const GtkFileChooserAction act = folder ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER
                                   : saveMode ? GTK_FILE_CHOOSER_ACTION_SAVE
                                   : GTK_FILE_CHOOSER_ACTION_OPEN;
    GtkFileChooserNative* fc = gtk_file_chooser_native_new(
        title.c_str(), parent, act, saveMode ? "_Save" : "_Open", "_Cancel");
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(fc), multiple ? TRUE : FALSE);
    if (saveMode && !suggestedName.empty()) {
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(fc), suggestedName.c_str());
    }
    struct Ctx { GMainLoop* loop; std::vector<std::wstring>* out; };
    Ctx ctx{loop, &result};
    g_signal_connect(fc, "response", G_CALLBACK(+[](GtkNativeDialog* dlg, gint responseId, gpointer data) {
        auto* c = static_cast<Ctx*>(data);
        if (responseId == GTK_RESPONSE_ACCEPT) {
            GListModel* files = gtk_file_chooser_get_files(GTK_FILE_CHOOSER(dlg));
            if (files) {
                const guint n = g_list_model_get_n_items(files);
                for (guint i = 0; i < n; ++i) {
                    GFile* f = G_FILE(g_list_model_get_item(files, i));
                    if (f) {
                        if (char* path = g_file_get_path(f)) {
                            c->out->push_back(fromUtf8(path));
                            g_free(path);
                        }
                        g_object_unref(f);
                    }
                }
                g_object_unref(files);
            }
        }
        g_main_loop_quit(c->loop);
    }), &ctx);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(fc));
    g_main_loop_run(loop);
    g_object_unref(fc);
    G_GNUC_END_IGNORE_DEPRECATIONS
#endif
    g_main_loop_unref(loop);
    return result;
}

bool isValidShortcutToken(const std::wstring& keyText) {
    std::wstring rem = trim(keyText);
    if (rem.empty()) return false;
    auto stripMod = [&](const std::wstring& pref) {
        if (toLower(rem).rfind(pref, 0) == 0) {
            rem = trim(rem.substr(pref.size()));
            return true;
        }
        return false;
    };
    for (int i = 0; i < 3; ++i) {
        if (!stripMod(L"ctrl+") && !stripMod(L"shift+") && !stripMod(L"alt+")) break;
    }
    const std::wstring low = toLower(rem);
    if (low == L"space" || low == L"left" || low == L"right" || low == L"up" || low == L"down" ||
        low == L"esc" || low == L"escape" || low == L"pgup" || low == L"pageup" ||
        low == L"pgdn" || low == L"pagedown" || low == L"enter" || low == L"return" ||
        low == L"[" || low == L"]" || low == L"." || low == L",") {
        return true;
    }
    if (low.size() >= 2 && low[0] == L'f') {
        try {
            const int fn = std::stoi(low.substr(1));
            return fn >= 1 && fn <= 12;
        } catch (...) { return false; }
    }
    return low.size() == 1 && ((low[0] >= L'a' && low[0] <= L'z') || (low[0] >= L'0' && low[0] <= L'9'));
}

}  // namespace

void syncDialogThemeCss(ThemeMode mode, bool darkMode) {
    GdkDisplay* display = gdk_display_get_default();
    if (!display) return;
    if (!g_dialogCssProvider) {
        g_dialogCssProvider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            display, GTK_STYLE_PROVIDER(g_dialogCssProvider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    const ThemeTokenPalette& pal = getThemeTokenPalette(mode, darkMode);
    const std::string css = buildGtkDialogCss(pal);
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(g_dialogCssProvider, css.c_str());
#else
    gtk_css_provider_load_from_data(g_dialogCssProvider, css.c_str(), static_cast<gssize>(css.size()));
#endif
}

std::vector<std::wstring> pickOpenMediaFiles(GtkWindow* parent) {
    return parsePickerFiles(parent, false, true, false, "Open Media Files", "",
        {"*.mp4", "*.mkv", "*.webm", "*.avi", "*.mov", "*.wmv", "*.flv", "*.ts",
         "*.mp3", "*.flac", "*.aac", "*.ogg", "*.opus", "*.wav", "*.m4a", "*.m3u", "*.m3u8", "*.pls"});
}

std::wstring pickFolder(GtkWindow* parent, const std::string& title) {
    auto res = parsePickerFiles(parent, true, false, false, title, "", {});
    return res.empty() ? L"" : res.front();
}

std::wstring pickSingleFile(GtkWindow* parent, const std::string& title, const std::vector<std::string>& patterns) {
    auto res = parsePickerFiles(parent, false, false, false, title, "", patterns);
    return res.empty() ? L"" : res.front();
}

std::wstring pickSaveFile(GtkWindow* parent, const std::string& title, const std::string& suggestedName) {
    auto res = parsePickerFiles(parent, false, false, true, title, suggestedName, {});
    return res.empty() ? L"" : res.front();
}

bool showErrorDialog(GtkWindow* parent, const MediaError& err, bool offerCookieRetry) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Aurora — Playback Notice", 540, 320)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 14);
    gtk_widget_set_margin_bottom(root, 14);
    gtk_widget_set_margin_start(root, 14);
    gtk_widget_set_margin_end(root, 14);

    GtkWidget* headLbl = gtk_label_new(toUtf8(err.userMessage).c_str());
    gtk_label_set_wrap(GTK_LABEL(headLbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(headLbl), 0.0f);
    gtk_box_append(GTK_BOX(root), headLbl);

    if (!err.suggestedAction.empty()) {
        GtkWidget* remLbl = gtk_label_new(toUtf8(err.suggestedAction).c_str());
        gtk_label_set_wrap(GTK_LABEL(remLbl), TRUE);
        gtk_label_set_xalign(GTK_LABEL(remLbl), 0.0f);
        gtk_widget_add_css_class(remLbl, "dim-label");
        gtk_box_append(GTK_BOX(root), remLbl);
    }

    std::ostringstream tech;
    tech << "Error ID: " << toUtf8(err.correlationId) << "\n";
    if (!err.technicalDetails.empty()) tech << toUtf8(err.technicalDetails);
    const std::string techStr = tech.str();

    GtkWidget* sw = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw, TRUE);
    GtkWidget* tv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), techStr.c_str(), -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), tv);
    gtk_box_append(GTK_BOX(root), sw);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);

    GtkWidget* copyBtn = gtk_button_new_with_label("Copy Details");
    struct CopyCtx { std::string text; GtkWidget* widget; };
    auto* copyCtx = new CopyCtx{techStr, copyBtn};
    g_signal_connect_data(copyBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto* cc = static_cast<CopyCtx*>(data);
        if (GdkClipboard* cb = gtk_widget_get_clipboard(cc->widget)) {
            gdk_clipboard_set_text(cb, cc->text.c_str());
        }
    }), copyCtx, [](gpointer d, GClosure*) { delete static_cast<CopyCtx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(bar), copyBtn);

    if (offerCookieRetry) {
        GtkWidget* cookieBtn = gtk_button_new_with_label("Configure Cookies & Retry...");
        gtk_widget_add_css_class(cookieBtn, "suggested-action");
        g_signal_connect(cookieBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
            auto* s = static_cast<ModalLoopState*>(data);
            s->accepted = true;
            if (s->loop) g_main_loop_quit(s->loop);
        }), &st);
        gtk_box_append(GTK_BOX(bar), cookieBtn);
    }

    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto* s = static_cast<ModalLoopState*>(data);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), closeBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    return st.accepted;
}

bool showOpenUrlDialog(GtkWindow* parent, AppSettings& settings, std::wstring& outUrl) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Open Network Stream / URL", 580, 520)};
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    GtkWidget* urlRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* urlEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(urlEntry), "https://... or rtsp://...");
    if (!outUrl.empty()) gtk_editable_set_text(GTK_EDITABLE(urlEntry), toUtf8(outUrl).c_str());
    gtk_widget_set_hexpand(urlEntry, TRUE);
    GtkWidget* pasteBtn = gtk_button_new_with_label("Paste");
    g_signal_connect(pasteBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        GtkWidget* entry = static_cast<GtkWidget*>(d);
        if (GdkDisplay* disp = gdk_display_get_default()) {
            if (GdkClipboard* cb = gdk_display_get_clipboard(disp)) {
                gdk_clipboard_read_text_async(cb, nullptr, +[](GObject* src, GAsyncResult* res, gpointer ed) {
                    GError* err = nullptr;
                    if (char* txt = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(src), res, &err)) {
                        gtk_editable_set_text(GTK_EDITABLE(ed), toUtf8(trim(fromUtf8(txt))).c_str());
                        g_free(txt);
                    }
                    if (err) g_error_free(err);
                }, entry);
            }
        }
    }), urlEntry);
    gtk_box_append(GTK_BOX(urlRow), urlEntry);
    gtk_box_append(GTK_BOX(urlRow), pasteBtn);
    gtk_box_append(GTK_BOX(box), makeRow("Media / Stream URL:", urlRow));

    GtkWidget* cacheSpin = gtk_spin_button_new_with_range(500, 60000, 250);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(cacheSpin), settings.networkCacheMs);
    gtk_box_append(GTK_BOX(box), makeRow("Network Cache (ms):", cacheSpin));

    GtkWidget* timeoutSpin = gtk_spin_button_new_with_range(2, 120, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(timeoutSpin), settings.networkTimeoutSec);
    gtk_box_append(GTK_BOX(box), makeRow("Timeout (seconds):", timeoutSpin));

    GtkWidget* proxyEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(proxyEntry), toUtf8(settings.proxyUrl).c_str());
    gtk_box_append(GTK_BOX(box), makeRow("HTTP Proxy (optional):", proxyEntry));

    GtkWidget* uaEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(uaEntry), toUtf8(settings.userAgent).c_str());
    gtk_box_append(GTK_BOX(box), makeRow("User-Agent (optional):", uaEntry));

    GtkWidget* refEntry = gtk_entry_new();
    gtk_box_append(GTK_BOX(box), makeRow("Referer (optional):", refEntry));

    GtkWidget* userEntry = gtk_entry_new();
    gtk_box_append(GTK_BOX(box), makeRow("Username (optional):", userEntry));

    GtkWidget* passEntry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(passEntry), FALSE);
    gtk_box_append(GTK_BOX(box), makeRow("Password (optional):", passEntry));

    const char* browsers[] = {"(None)", "firefox", "chrome", "chromium", "brave", "edge", "vivaldi", "opera", nullptr};
    GtkWidget* browserDd = gtk_drop_down_new_from_strings(browsers);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(browserDd), static_cast<guint>(findBrowserChoiceIndex(settings.ytdlpCookiesBrowser)));
    gtk_box_append(GTK_BOX(box), makeRow("Browser cookies:", browserDd));

    GtkWidget* cookieRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* cookieEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(cookieEntry), toUtf8(settings.ytdlpCookiesFile).c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(cookieEntry), "Optional Netscape cookies.txt");
    gtk_widget_set_hexpand(cookieEntry, TRUE);
    GtkWidget* browseBtn = gtk_button_new_with_label("Browse...");
    struct BrowseCtx { GtkWindow* win; GtkWidget* entry; };
    auto* bctx = new BrowseCtx{scoped.win, cookieEntry};
    g_signal_connect_data(browseBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* bc = static_cast<BrowseCtx*>(d);
        const std::wstring f = pickSingleFile(bc->win, "Select Netscape cookies.txt File", {"*.txt"});
        if (!f.empty()) gtk_editable_set_text(GTK_EDITABLE(bc->entry), toUtf8(f).c_str());
    }), bctx, [](gpointer d, GClosure*) { delete static_cast<BrowseCtx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(cookieRow), cookieEntry);
    gtk_box_append(GTK_BOX(cookieRow), browseBtn);
    gtk_box_append(GTK_BOX(box), makeRow("Cookies file (optional):", cookieRow));

    GtkWidget* saveCredChk = gtk_check_button_new_with_label("Save credentials securely (System Keyring / libsecret)");
    gtk_box_append(GTK_BOX(box), saveCredChk);

    GtkWidget* resolveChk = gtk_check_button_new_with_label("Auto-resolve web pages (YouTube, Twitch, Vimeo, etc.)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(resolveChk), TRUE);
    gtk_box_append(GTK_BOX(box), resolveChk);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* cancelBtn = gtk_button_new_with_label("Cancel");
    GtkWidget* openBtn = gtk_button_new_with_label("Open");
    gtk_widget_add_css_class(openBtn, "suggested-action");
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    g_signal_connect(openBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        s->accepted = true;
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    g_signal_connect(urlEntry, "activate", G_CALLBACK(+[](GtkEntry*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        s->accepted = true;
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), cancelBtn);
    gtk_box_append(GTK_BOX(bar), openBtn);
    gtk_box_append(GTK_BOX(box), bar);

    gtk_window_set_child(scoped.win, box);
    runModalLoop(scoped.win, st);
    if (!st.accepted) return false;

    outUrl = MediaSource::normalizeUrlInput(trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(urlEntry)))));
    if (outUrl.empty()) return false;

    settings.networkCacheMs = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(cacheSpin));
    settings.networkTimeoutSec = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(timeoutSpin));
    settings.proxyUrl = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(proxyEntry))));
    settings.userAgent = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(uaEntry))));
    const guint bIdx = gtk_drop_down_get_selected(GTK_DROP_DOWN(browserDd));
    settings.ytdlpCookiesBrowser = (bIdx > 0 && bIdx < kBrowserCookieChoices.size())
        ? fromUtf8(kBrowserCookieChoices[bIdx]) : L"";
    settings.ytdlpCookiesFile = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(cookieEntry))));

    std::wstring credUser = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(userEntry))));
    std::wstring credPass = fromUtf8(gtk_editable_get_text(GTK_EDITABLE(passEntry)));
    const std::wstring targetKey = CredentialStore::targetKeyForUrl(outUrl);
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(saveCredChk)) && !credUser.empty()) {
        CredentialStore::save(targetKey, {credUser, credPass});
    } else if (credUser.empty()) {
        const auto savedCred = CredentialStore::load(targetKey);
        if (savedCred.succeeded()) {
            credUser = savedCred.value.username;
            credPass = savedCred.value.password;
        }
    }
    if (!credUser.empty()) {
        const size_t schemePos = outUrl.find(L"://");
        if (schemePos != std::wstring::npos && outUrl.find(L'@', schemePos + 3) == std::wstring::npos) {
            const std::wstring auth = credPass.empty() ? (credUser + L"@") : (credUser + L":" + credPass + L"@");
            outUrl.insert(schemePos + 3, auth);
        }
    }
    return true;
}

bool showPreferencesDialog(GtkWindow* parent, AppSettings& settings,
                           const std::function<void()>& onLiveThemeChanged) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Aurora Preferences", 620, 560)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    GtkWidget* nb = gtk_notebook_new();
    gtk_widget_set_vexpand(nb, TRUE);

    // Tab 1: Appearance & Playback
    GtkWidget* p1 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(p1, 10);
    const std::vector<std::string> themeNames = {
        "Neo-Brutalist (Default)", "Restrained Skeuomorphic", "Liquid Glass", "Minimal Studio"
    };
    GtkWidget* themeDd = makeDropdownFromVector(themeNames, static_cast<int>(settings.theme));
    gtk_box_append(GTK_BOX(p1), makeRow("Visual Theme:", themeDd));

    GtkWidget* darkSw = gtk_switch_new();
    gtk_widget_set_halign(darkSw, GTK_ALIGN_START);
    gtk_switch_set_active(GTK_SWITCH(darkSw), settings.darkMode ? TRUE : FALSE);
    gtk_box_append(GTK_BOX(p1), makeRow("Dark Mode:", darkSw));

    struct LiveThemeCtx { AppSettings* settings; GtkWidget* dd; GtkWidget* sw; std::function<void()> cb; };
    auto* ltCtx = new LiveThemeCtx{&settings, themeDd, darkSw, onLiveThemeChanged};
    g_signal_connect_data(themeDd, "notify::selected", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) {
        auto* c = static_cast<LiveThemeCtx*>(d);
        c->settings->theme = static_cast<ThemeMode>(gtk_drop_down_get_selected(GTK_DROP_DOWN(c->dd)));
        if (c->cb) c->cb();
    }), ltCtx, [](gpointer d, GClosure*) { delete static_cast<LiveThemeCtx*>(d); }, static_cast<GConnectFlags>(0));
    g_signal_connect(darkSw, "notify::active", G_CALLBACK(+[](GObject* obj, GParamSpec*, gpointer d) {
        auto* c = static_cast<LiveThemeCtx*>(d);
        c->settings->darkMode = gtk_switch_get_active(GTK_SWITCH(obj)) != FALSE;
        if (c->cb) c->cb();
    }), ltCtx);

    GtkWidget* logDd = makeDropdownFromVector({"Error", "Warning", "Info", "Debug"}, std::clamp(settings.logLevel, 0, 3));
    gtk_box_append(GTK_BOX(p1), makeRow("Log Level:", logDd));

    GtkWidget* resumeChk = gtk_check_button_new_with_label("Resume playback from last position");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(resumeChk), settings.resumeLastPlayback);
    gtk_box_append(GTK_BOX(p1), resumeChk);

    GtkWidget* subAutoChk = gtk_check_button_new_with_label("Auto-discover local subtitle files");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(subAutoChk), settings.autoDiscoverSubtitles);
    gtk_box_append(GTK_BOX(p1), subAutoChk);

    GtkWidget* singleChk = gtk_check_button_new_with_label("Single-instance mode (handoff CLI files)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(singleChk), settings.singleInstance);
    gtk_box_append(GTK_BOX(p1), singleChk);

    GtkWidget* trayChk = gtk_check_button_new_with_label("Show system tray icon (where supported)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(trayChk), settings.showTrayIcon);
    gtk_box_append(GTK_BOX(p1), trayChk);

    GtkWidget* minTrayChk = gtk_check_button_new_with_label("Minimize to system tray");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(minTrayChk), settings.minimizeToTray);
    gtk_box_append(GTK_BOX(p1), minTrayChk);

    GtkWidget* crashChk = gtk_check_button_new_with_label("Opt-in local crash dumps");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(crashChk), settings.optInCrashDumps);
    gtk_box_append(GTK_BOX(p1), crashChk);

    GtkWidget* updChk = gtk_check_button_new_with_label("Allow manual update checks (never automatic)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(updChk), settings.optInUpdateCheck);
    gtk_box_append(GTK_BOX(p1), updChk);

    GtkWidget* desktopBtn = gtk_button_new_with_label(
        LinuxIntegration::isUserDesktopEntryInstalled() ? "Remove User .desktop Entry" : "Install User .desktop Entry");
    g_signal_connect(desktopBtn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer) {
        if (LinuxIntegration::isUserDesktopEntryInstalled()) {
            LinuxIntegration::removeUserDesktopEntry();
            gtk_button_set_label(b, "Install User .desktop Entry");
        } else {
            LinuxIntegration::installUserDesktopEntry();
            gtk_button_set_label(b, "Remove User .desktop Entry");
        }
    }), nullptr);
    gtk_box_append(GTK_BOX(p1), makeRow("Desktop Integration:", desktopBtn));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), p1, gtk_label_new("General & Theme"));

    // Tab 2: Network & yt-dlp
    GtkWidget* p2 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(p2, 10);
    GtkWidget* cacheSpin = gtk_spin_button_new_with_range(500, 60000, 250);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(cacheSpin), settings.networkCacheMs);
    gtk_box_append(GTK_BOX(p2), makeRow("Network cache (ms):", cacheSpin));

    GtkWidget* timeoutSpin = gtk_spin_button_new_with_range(3, 120, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(timeoutSpin), settings.networkTimeoutSec);
    gtk_box_append(GTK_BOX(p2), makeRow("Stream timeout (s):", timeoutSpin));

    GtkWidget* proxyEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(proxyEntry), toUtf8(settings.proxyUrl).c_str());
    gtk_box_append(GTK_BOX(p2), makeRow("HTTP Proxy URL:", proxyEntry));

    GtkWidget* ytdlpEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(ytdlpEntry), toUtf8(settings.ytdlpPath).c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(ytdlpEntry), "Auto-detect yt-dlp on PATH or ~/.local/share");
    gtk_box_append(GTK_BOX(p2), makeRow("yt-dlp executable:", ytdlpEntry));

    const char* browsers[] = {"(None)", "firefox", "chrome", "chromium", "brave", "edge", "vivaldi", "opera", nullptr};
    GtkWidget* browserDd = gtk_drop_down_new_from_strings(browsers);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(browserDd), static_cast<guint>(findBrowserChoiceIndex(settings.ytdlpCookiesBrowser)));
    gtk_box_append(GTK_BOX(p2), makeRow("Default cookies browser:", browserDd));

    GtkWidget* cookiesFileRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* cookiesFileEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(cookiesFileEntry), toUtf8(settings.ytdlpCookiesFile).c_str());
    gtk_widget_set_hexpand(cookiesFileEntry, TRUE);
    GtkWidget* cookieBrowseBtn = gtk_button_new_with_label("Browse...");
    struct PrefCookieCtx { GtkWindow* win; GtkWidget* entry; };
    auto* pcCtx = new PrefCookieCtx{scoped.win, cookiesFileEntry};
    g_signal_connect_data(cookieBrowseBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<PrefCookieCtx*>(d);
        const std::wstring f = pickSingleFile(c->win, "Select Netscape cookies.txt File", {"*.txt"});
        if (!f.empty()) gtk_editable_set_text(GTK_EDITABLE(c->entry), toUtf8(f).c_str());
    }), pcCtx, [](gpointer d, GClosure*) { delete static_cast<PrefCookieCtx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(cookiesFileRow), cookiesFileEntry);
    gtk_box_append(GTK_BOX(cookiesFileRow), cookieBrowseBtn);
    gtk_box_append(GTK_BOX(p2), makeRow("Cookies file (.txt):", cookiesFileRow));

    GtkWidget* shotDirEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(shotDirEntry), toUtf8(settings.screenshotDir).c_str());
    gtk_box_append(GTK_BOX(p2), makeRow("Screenshots folder:", shotDirEntry));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), p2, gtk_label_new("Network & Tools"));

    // Tab 3: Interactive Keyboard Shortcuts Editor (Windows parity)
    std::vector<ShortcutBinding> editedShortcuts = mergeShortcutBindings(settings.customShortcuts);
    GtkWidget* p3 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(p3, 10);
    GtkWidget* sw3 = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw3, TRUE);
    GtkWidget* scList = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(scList), GTK_SELECTION_SINGLE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw3), scList);
    gtk_box_append(GTK_BOX(p3), sw3);

    GtkWidget* scEditRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* scKeyEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(scKeyEntry), "e.g. Space, Ctrl+O, Shift+Left, F11, [");
    gtk_widget_set_hexpand(scKeyEntry, TRUE);
    GtkWidget* setKeyBtn = gtk_button_new_with_label("Set Key");
    GtkWidget* resetKeysBtn = gtk_button_new_with_label("Reset Defaults");
    GtkWidget* scStatusLbl = gtk_label_new("Select a command above to rebind.");
    gtk_label_set_xalign(GTK_LABEL(scStatusLbl), 0.0f);
    gtk_widget_add_css_class(scStatusLbl, "dim-label");
    gtk_box_append(GTK_BOX(scEditRow), scKeyEntry);
    gtk_box_append(GTK_BOX(scEditRow), setKeyBtn);
    gtk_box_append(GTK_BOX(scEditRow), resetKeysBtn);
    gtk_box_append(GTK_BOX(p3), scEditRow);
    gtk_box_append(GTK_BOX(p3), scStatusLbl);

    struct ScCtx {
        std::vector<ShortcutBinding>* list;
        GtkWidget* listBox;
        GtkWidget* entry;
        GtkWidget* status;
    };
    ScCtx scCtx{&editedShortcuts, scList, scKeyEntry, scStatusLbl};
    auto rebuildScList = +[](ScCtx* c, int selectIdx) {
        while (GtkWidget* child = gtk_widget_get_first_child(c->listBox)) {
            gtk_list_box_remove(GTK_LIST_BOX(c->listBox), child);
        }
        for (const auto& b : *c->list) {
            const std::string rowTxt = toUtf8(b.commandId) + "  ->  " + toUtf8(b.keyText);
            GtkWidget* lbl = gtk_label_new(rowTxt.c_str());
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
            gtk_widget_set_margin_start(lbl, 6);
            gtk_widget_set_margin_end(lbl, 6);
            gtk_widget_set_margin_top(lbl, 4);
            gtk_widget_set_margin_bottom(lbl, 4);
            gtk_list_box_append(GTK_LIST_BOX(c->listBox), lbl);
        }
        if (selectIdx >= 0 && selectIdx < static_cast<int>(c->list->size())) {
            if (GtkListBoxRow* r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(c->listBox), selectIdx)) {
                gtk_list_box_select_row(GTK_LIST_BOX(c->listBox), r);
            }
        }
    };
    rebuildScList(&scCtx, 0);
    g_signal_connect(scList, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer d) {
        auto* c = static_cast<ScCtx*>(d);
        if (!row) return;
        const int idx = gtk_list_box_row_get_index(row);
        if (idx >= 0 && idx < static_cast<int>(c->list->size())) {
            gtk_editable_set_text(GTK_EDITABLE(c->entry), toUtf8((*c->list)[static_cast<size_t>(idx)].keyText).c_str());
        }
    }), &scCtx);
    g_signal_connect(setKeyBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ScCtx*>(d);
        GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(c->listBox));
        if (!row) return;
        const int idx = gtk_list_box_row_get_index(row);
        if (idx < 0 || idx >= static_cast<int>(c->list->size())) return;
        const std::wstring candidate = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(c->entry))));
        if (!isValidShortcutToken(candidate)) {
            gtk_label_set_text(GTK_LABEL(c->status), "Invalid shortcut. Use e.g. Space, F11, Ctrl+O, Shift+Left, [, ., ,");
            return;
        }
        (*c->list)[static_cast<size_t>(idx)].keyText = candidate;
        gtk_label_set_text(GTK_LABEL(c->status), ("Updated: " + toUtf8((*c->list)[static_cast<size_t>(idx)].commandId) + " -> " + toUtf8(candidate)).c_str());
        while (GtkWidget* ch = gtk_widget_get_first_child(c->listBox)) gtk_list_box_remove(GTK_LIST_BOX(c->listBox), ch);
        for (const auto& b : *c->list) {
            GtkWidget* lbl = gtk_label_new((toUtf8(b.commandId) + "  ->  " + toUtf8(b.keyText)).c_str());
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
            gtk_widget_set_margin_start(lbl, 6);
            gtk_widget_set_margin_top(lbl, 4);
            gtk_widget_set_margin_bottom(lbl, 4);
            gtk_list_box_append(GTK_LIST_BOX(c->listBox), lbl);
        }
        if (GtkListBoxRow* nr = gtk_list_box_get_row_at_index(GTK_LIST_BOX(c->listBox), idx)) {
            gtk_list_box_select_row(GTK_LIST_BOX(c->listBox), nr);
        }
    }), &scCtx);
    g_signal_connect(resetKeysBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ScCtx*>(d);
        *c->list = defaultPlayerShortcutBindings();
        gtk_label_set_text(GTK_LABEL(c->status), "Shortcuts reset to defaults.");
        while (GtkWidget* ch = gtk_widget_get_first_child(c->listBox)) gtk_list_box_remove(GTK_LIST_BOX(c->listBox), ch);
        for (const auto& b : *c->list) {
            GtkWidget* lbl = gtk_label_new((toUtf8(b.commandId) + "  ->  " + toUtf8(b.keyText)).c_str());
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
            gtk_widget_set_margin_start(lbl, 6);
            gtk_widget_set_margin_top(lbl, 4);
            gtk_widget_set_margin_bottom(lbl, 4);
            gtk_list_box_append(GTK_LIST_BOX(c->listBox), lbl);
        }
    }), &scCtx);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), p3, gtk_label_new("Shortcuts"));

    gtk_box_append(GTK_BOX(root), nb);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* cancelBtn = gtk_button_new_with_label("Cancel");
    GtkWidget* saveBtn = gtk_button_new_with_label("Save Preferences");
    gtk_widget_add_css_class(saveBtn, "suggested-action");
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    g_signal_connect(saveBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        s->accepted = true;
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), cancelBtn);
    gtk_box_append(GTK_BOX(bar), saveBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    if (!st.accepted) return false;

    settings.theme = static_cast<ThemeMode>(gtk_drop_down_get_selected(GTK_DROP_DOWN(themeDd)));
    settings.darkMode = gtk_switch_get_active(GTK_SWITCH(darkSw)) != FALSE;
    settings.logLevel = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(logDd)));
    Logger::setLevel(settings.logLevel);
    settings.resumeLastPlayback = gtk_check_button_get_active(GTK_CHECK_BUTTON(resumeChk)) != FALSE;
    settings.autoDiscoverSubtitles = gtk_check_button_get_active(GTK_CHECK_BUTTON(subAutoChk)) != FALSE;
    settings.singleInstance = gtk_check_button_get_active(GTK_CHECK_BUTTON(singleChk)) != FALSE;
    settings.showTrayIcon = gtk_check_button_get_active(GTK_CHECK_BUTTON(trayChk)) != FALSE;
    settings.minimizeToTray = gtk_check_button_get_active(GTK_CHECK_BUTTON(minTrayChk)) != FALSE;
    settings.optInCrashDumps = gtk_check_button_get_active(GTK_CHECK_BUTTON(crashChk)) != FALSE;
    settings.optInUpdateCheck = gtk_check_button_get_active(GTK_CHECK_BUTTON(updChk)) != FALSE;
    settings.networkCacheMs = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(cacheSpin));
    settings.networkTimeoutSec = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(timeoutSpin));
    settings.proxyUrl = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(proxyEntry))));
    settings.ytdlpPath = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(ytdlpEntry))));
    const guint bIdx = gtk_drop_down_get_selected(GTK_DROP_DOWN(browserDd));
    settings.ytdlpCookiesBrowser = (bIdx > 0 && bIdx < kBrowserCookieChoices.size())
        ? fromUtf8(kBrowserCookieChoices[bIdx]) : L"";
    settings.ytdlpCookiesFile = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(cookiesFileEntry))));
    settings.screenshotDir = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(shotDirEntry))));
    settings.customShortcuts = editedShortcuts;
    return true;
}

void showAudioDialog(GtkWindow* parent, PlaybackController& engine, AppSettings& settings,
                     const std::function<void()>& onApplied) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Audio Tracks, Device & Equalizer", 620, 600)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    // Track selector + Load External Audio...
    std::vector<TrackInfo> audioTracks;
    std::vector<std::string> trackLabels;
    int activeTrackIdx = 0;
    for (const auto& t : engine.tracks()) {
        if (t.type == TrackType::Audio) {
            if (t.selected) activeTrackIdx = static_cast<int>(audioTracks.size());
            audioTracks.push_back(t);
            std::string lbl = "#" + std::to_string(t.id) + " " + toUtf8(t.title.empty() ? t.language : t.title);
            if (!t.codec.empty()) lbl += " [" + toUtf8(t.codec) + "]";
            trackLabels.push_back(lbl);
        }
    }
    if (trackLabels.empty()) trackLabels.push_back("(No audio tracks)");
    GtkWidget* trackRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* trackDd = makeDropdownFromVector(trackLabels, activeTrackIdx);
    gtk_widget_set_hexpand(trackDd, TRUE);
    GtkWidget* extAudBtn = gtk_button_new_with_label("Load External Audio...");
    struct ExtAudCtx { GtkWindow* win; PlaybackController* engine; };
    auto* eaCtx = new ExtAudCtx{scoped.win, &engine};
    g_signal_connect_data(extAudBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ExtAudCtx*>(d);
        const std::wstring f = pickSingleFile(c->win, "Load External Audio", {"*.mp3", "*.aac", "*.m4a", "*.flac", "*.ogg", "*.opus", "*.wav", "*.ac3", "*.dts"});
        if (!f.empty()) c->engine->addExternalAudio(f);
    }), eaCtx, [](gpointer d, GClosure*) { delete static_cast<ExtAudCtx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(trackRow), trackDd);
    gtk_box_append(GTK_BOX(trackRow), extAudBtn);
    gtk_box_append(GTK_BOX(root), makeRow("Audio Track:", trackRow));

    // Device selector
    const auto devs = engine.audioDevices();
    std::vector<std::string> devNames, devLabels;
    for (const auto& d : devs) {
        devNames.push_back(toUtf8(d.name));
        devLabels.push_back(toUtf8(d.description.empty() ? d.name : d.description));
    }
    if (devLabels.empty()) { devNames.push_back("auto"); devLabels.push_back("Default Audio"); }
    GtkWidget* devDd = makeDropdownFromVector(devLabels, findStringIndex(devNames, toUtf8(settings.audioDevice), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Output Device:", devDd));

    GtkWidget* delaySpin = gtk_spin_button_new_with_range(-30.0, 30.0, 0.05);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(delaySpin), 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(delaySpin), settings.audioDelaySeconds);
    gtk_box_append(GTK_BOX(root), makeRow("Audio Delay (sec):", delaySpin));

    GtkWidget* balScale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -1.0, 1.0, 0.05);
    gtk_range_set_value(GTK_RANGE(balScale), settings.audioBalance);
    gtk_box_append(GTK_BOX(root), makeRow("L/R Stereo Balance:", balScale));

    const std::vector<std::string> chLayouts = {"auto", "stereo", "5.1", "7.1", "mono"};
    GtkWidget* chDd = makeDropdownFromVector(chLayouts, findStringIndex(chLayouts, toUtf8(settings.audioChannelLayout), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Channel Layout:", chDd));

    const std::vector<std::string> ptLabels = {"Off (PCM)", "AC3 / E-AC3", "AC3 / E-AC3 / DTS / TrueHD"};
    const std::vector<std::string> ptValues = {"", "ac3,eac3", "ac3,eac3,dts,truehd,dts-hd"};
    GtkWidget* ptDd = makeDropdownFromVector(ptLabels, findStringIndex(ptValues, toUtf8(settings.audioPassthrough), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Passthrough:", ptDd));

    const std::vector<std::string> rgModes = {"no", "track", "album"};
    GtkWidget* rgDd = makeDropdownFromVector(rgModes, findStringIndex(rgModes, toUtf8(settings.replayGain), 0));
    gtk_box_append(GTK_BOX(root), makeRow("ReplayGain:", rgDd));

    GtkWidget* eqTopRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* eqEnable = gtk_check_button_new_with_label("Enable Equalizer");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(eqEnable), settings.equalizerEnabled);
    const std::vector<std::string> eqPresets = {"Flat", "Bass Boost", "Vocal", "Treble", "Cinema"};
    GtkWidget* eqPresetDd = makeDropdownFromVector(eqPresets, 0);
    GtkWidget* eqResetBtn = gtk_button_new_with_label("Reset EQ");
    gtk_box_append(GTK_BOX(eqTopRow), eqEnable);
    gtk_box_append(GTK_BOX(eqTopRow), gtk_label_new("Preset:"));
    gtk_box_append(GTK_BOX(eqTopRow), eqPresetDd);
    gtk_box_append(GTK_BOX(eqTopRow), eqResetBtn);
    gtk_box_append(GTK_BOX(root), eqTopRow);

    const char* freqs[10] = {"31", "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"};
    GtkWidget* eqBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_vexpand(eqBox, TRUE);
    std::array<GtkWidget*, 10> eqSliders{};
    for (int i = 0; i < 10; ++i) {
        GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_hexpand(col, TRUE);
        GtkWidget* s = gtk_scale_new_with_range(GTK_ORIENTATION_VERTICAL, -12.0, 12.0, 0.5);
        gtk_range_set_inverted(GTK_RANGE(s), TRUE);
        gtk_widget_set_vexpand(s, TRUE);
        gtk_range_set_value(GTK_RANGE(s), settings.equalizerBands[static_cast<size_t>(i)]);
        eqSliders[static_cast<size_t>(i)] = s;
        gtk_box_append(GTK_BOX(col), s);
        gtk_box_append(GTK_BOX(col), gtk_label_new(freqs[i]));
        gtk_box_append(GTK_BOX(eqBox), col);
    }
    gtk_box_append(GTK_BOX(root), eqBox);

    struct EqCtx { GtkWidget* enable; GtkWidget* presetDd; std::array<GtkWidget*, 10> sliders; };
    EqCtx eqCtx{eqEnable, eqPresetDd, eqSliders};
    const auto onEqPreset = +[](GObject* obj, GParamSpec*, gpointer d) {
        auto* c = static_cast<EqCtx*>(d);
        static constexpr double kBands[5][10] = {
            { 0,  0,  0, 0,  0, 0, 0, 0, 0,  0},
            { 6,  5,  4, 2,  0, 0, 0, 0, 1,  2},
            {-2, -1,  0, 2,  4, 5, 4, 2, 0, -1},
            { 0,  0,  0, 0,  0, 1, 3, 5, 6,  6},
            { 4,  3,  1, 0, -1, 0, 2, 3, 4,  3}
        };
        const guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(obj));
        if (idx >= 5) return;
        gtk_check_button_set_active(GTK_CHECK_BUTTON(c->enable), idx != 0 ? TRUE : FALSE);
        for (int i = 0; i < 10; ++i) gtk_range_set_value(GTK_RANGE(c->sliders[static_cast<size_t>(i)]), kBands[idx][i]);
    };
    g_signal_connect(eqPresetDd, "notify::selected", G_CALLBACK(onEqPreset), &eqCtx);
    g_signal_connect(eqResetBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<EqCtx*>(d);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->presetDd), 0);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(c->enable), FALSE);
        for (int i = 0; i < 10; ++i) gtk_range_set_value(GTK_RANGE(c->sliders[static_cast<size_t>(i)]), 0.0);
    }), &eqCtx);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* cancelBtn = gtk_button_new_with_label("Close");
    GtkWidget* applyBtn = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(applyBtn, "suggested-action");
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    g_signal_connect(applyBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        s->accepted = true;
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), cancelBtn);
    gtk_box_append(GTK_BOX(bar), applyBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    if (!st.accepted) return;

    if (!audioTracks.empty()) {
        const guint tIdx = gtk_drop_down_get_selected(GTK_DROP_DOWN(trackDd));
        if (tIdx < audioTracks.size()) engine.setAudioTrack(audioTracks[tIdx].id);
    }
    const guint dIdx = gtk_drop_down_get_selected(GTK_DROP_DOWN(devDd));
    if (dIdx < devNames.size()) {
        settings.audioDevice = fromUtf8(devNames[dIdx]);
        engine.setAudioDevice(settings.audioDevice);
    }
    settings.audioDelaySeconds = gtk_spin_button_get_value(GTK_SPIN_BUTTON(delaySpin));
    engine.setAudioDelay(settings.audioDelaySeconds);
    settings.audioBalance = gtk_range_get_value(GTK_RANGE(balScale));
    engine.setAudioBalance(settings.audioBalance);
    settings.audioChannelLayout = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(chDd)));
    engine.setAudioChannelLayout(settings.audioChannelLayout);
    const guint ptIdx = gtk_drop_down_get_selected(GTK_DROP_DOWN(ptDd));
    settings.audioPassthrough = (ptIdx < ptValues.size()) ? fromUtf8(ptValues[ptIdx]) : L"";
    engine.setAudioPassthrough(settings.audioPassthrough);
    settings.replayGain = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(rgDd)));
    engine.setReplayGain(settings.replayGain);
    settings.equalizerEnabled = gtk_check_button_get_active(GTK_CHECK_BUTTON(eqEnable)) != FALSE;
    for (int i = 0; i < 10; ++i) {
        settings.equalizerBands[static_cast<size_t>(i)] = gtk_range_get_value(GTK_RANGE(eqSliders[static_cast<size_t>(i)]));
    }
    engine.setEqualizer(settings.equalizerBands, settings.equalizerEnabled);
    if (onApplied) onApplied();
}

void showSubtitleDialog(GtkWindow* parent, PlaybackController& engine, AppSettings& settings,
                        const std::function<void()>& onApplied) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Subtitles & Styling", 540, 480)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    std::vector<TrackInfo> subTracks;
    std::vector<std::string> subLabels = {"Off / Disable Subtitles"};
    int selectedIdx = 0;
    for (const auto& t : engine.tracks()) {
        if (t.type == TrackType::Subtitle) {
            subTracks.push_back(t);
            if (t.selected) selectedIdx = static_cast<int>(subTracks.size());
            subLabels.push_back("#" + std::to_string(t.id) + " " + toUtf8(t.title.empty() ? t.language : t.title));
        }
    }
    GtkWidget* subDd = makeDropdownFromVector(subLabels, selectedIdx);
    gtk_box_append(GTK_BOX(root), makeRow("Subtitle Track:", subDd));

    GtkWidget* delaySpin = gtk_spin_button_new_with_range(-60.0, 60.0, 0.1);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(delaySpin), 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(delaySpin), settings.subtitleDelaySeconds);
    gtk_box_append(GTK_BOX(root), makeRow("Subtitle Delay (sec):", delaySpin));

    GtkWidget* fontSpin = gtk_spin_button_new_with_range(12, 120, 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fontSpin), settings.subtitleStyle.fontSize);
    gtk_box_append(GTK_BOX(root), makeRow("Font Size (pt):", fontSpin));

    GtkWidget* outlineSpin = gtk_spin_button_new_with_range(0.0, 8.0, 0.5);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(outlineSpin), 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(outlineSpin), settings.subtitleStyle.borderSize);
    gtk_box_append(GTK_BOX(root), makeRow("Border Outline (px):", outlineSpin));

    GtkWidget* posSpin = gtk_spin_button_new_with_range(5, 98, 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(posSpin), settings.subtitleStyle.positionY);
    gtk_box_append(GTK_BOX(root), makeRow("Vertical Position (%):", posSpin));

    const std::vector<std::string> fonts = {"Bahnschrift SemiBold", "Arial Black", "Cascadia Mono", "Segoe UI"};
    GtkWidget* fontDd = makeDropdownFromVector(fonts, findStringIndex(fonts, toUtf8(settings.subtitleStyle.fontName), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Font Family:", fontDd));

    const std::vector<std::string> encodings = {"auto", "utf-8", "windows-1252", "shift_jis"};
    GtkWidget* encDd = makeDropdownFromVector(encodings, findStringIndex(encodings, toUtf8(settings.subtitleStyle.codepage), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Encoding (Codepage):", encDd));

    const std::vector<std::string> subColors = {"#FFFFD23F", "#FFFFFFFF", "#FFC6F91F", "#FF00E5FF"};
    GtkWidget* colorDd = makeDropdownFromVector(subColors, findStringIndex(subColors, toUtf8(settings.subtitleStyle.colorHex), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Primary Color:", colorDd));

    ModalLoopState st{};
    GtkWidget* loadBtn = gtk_button_new_with_label("Load External Subtitle File...");
    struct ExtCtx { GtkWindow* win; PlaybackController* engine; std::function<void()> cb; };
    auto* ectx = new ExtCtx{scoped.win, &engine, onApplied};
    g_signal_connect_data(loadBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ExtCtx*>(d);
        const std::wstring f = pickSingleFile(c->win, "Select Subtitle File", {"*.srt", "*.ass", "*.ssa", "*.vtt", "*.sub", "*.idx"});
        if (!f.empty()) {
            c->engine->addExternalSubtitle(f);
            if (c->cb) c->cb();
        }
    }), ectx, [](gpointer d, GClosure*) { delete static_cast<ExtCtx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(root), loadBtn);

    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    gtk_widget_set_vexpand(bar, TRUE);
    gtk_widget_set_valign(bar, GTK_ALIGN_END);
    GtkWidget* resetBtn = gtk_button_new_with_label("Reset Defaults");
    GtkWidget* cancelBtn = gtk_button_new_with_label("Close");
    GtkWidget* applyBtn = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(applyBtn, "suggested-action");

    struct SubResetCtx { GtkWidget* d; GtkWidget* fs; GtkWidget* ol; GtkWidget* pos; GtkWidget* fn; GtkWidget* enc; GtkWidget* col; };
    SubResetCtx rCtx{delaySpin, fontSpin, outlineSpin, posSpin, fontDd, encDd, colorDd};
    g_signal_connect(resetBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<SubResetCtx*>(d);
        const SubtitleStyle def{};
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->d), 0.0);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->fs), def.fontSize);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->ol), def.borderSize);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->pos), def.positionY);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->fn), 0);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->enc), 0);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->col), 0);
    }), &rCtx);
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    g_signal_connect(applyBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        s->accepted = true;
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), resetBtn);
    gtk_box_append(GTK_BOX(bar), cancelBtn);
    gtk_box_append(GTK_BOX(bar), applyBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    if (!st.accepted) return;

    const guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(subDd));
    if (idx == 0) engine.disableSubtitles();
    else if (idx - 1 < subTracks.size()) engine.setSubtitleTrack(subTracks[idx - 1].id);

    settings.subtitleDelaySeconds = gtk_spin_button_get_value(GTK_SPIN_BUTTON(delaySpin));
    engine.setSubtitleDelay(settings.subtitleDelaySeconds);
    settings.subtitleStyle.fontSize = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(fontSpin));
    settings.subtitleStyle.borderSize = gtk_spin_button_get_value(GTK_SPIN_BUTTON(outlineSpin));
    settings.subtitleStyle.positionY = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(posSpin));
    settings.subtitleStyle.fontName = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(fontDd)));
    settings.subtitleStyle.codepage = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(encDd)));
    settings.subtitleStyle.colorHex = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(colorDd)));
    engine.setSubtitleStyle(settings.subtitleStyle);
    if (onApplied) onApplied();
}

void showVideoDialog(GtkWindow* parent, PlaybackController& engine, AppSettings& settings,
                     const std::function<void()>& onApplied) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Video Rendering, Color & Shaders", 640, 660)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    auto makeSlider = [&](const char* lbl, double minV, double maxV, int curVal) {
        GtkWidget* s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, minV, maxV, 1);
        gtk_range_set_value(GTK_RANGE(s), curVal);
        gtk_box_append(GTK_BOX(root), makeRow(lbl, s));
        return s;
    };
    GtkWidget* brS  = makeSlider("Brightness:", -100, 100, settings.video.brightness);
    GtkWidget* coS  = makeSlider("Contrast:",   -100, 100, settings.video.contrast);
    GtkWidget* saS  = makeSlider("Saturation:", -100, 100, settings.video.saturation);
    GtkWidget* gaS  = makeSlider("Gamma:",      -100, 100, settings.video.gamma);
    GtkWidget* huS  = makeSlider("Hue:",        -100, 100, settings.video.hue);
    GtkWidget* shS  = makeSlider("Sharpen:",       0, 100, settings.video.sharpen);
    GtkWidget* dnS  = makeSlider("Denoise:",       0, 100, settings.video.denoise);

    const std::vector<std::string> hwModes = {"auto-safe", "vaapi", "nvdec", "vdpau", "no"};
    GtkWidget* hwDd = makeDropdownFromVector(hwModes, findStringIndex(hwModes, toUtf8(settings.video.hwdecMode), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Hardware Dec:", hwDd));

    const std::vector<std::string> scalers = {"bilinear", "bicubic", "spline36", "lanczos", "ewa_lanczos"};
    GtkWidget* scDd = makeDropdownFromVector(scalers, findStringIndex(scalers, toUtf8(settings.video.scaleAlgorithm), 2));
    gtk_box_append(GTK_BOX(root), makeRow("Scaling Filter:", scDd));

    const std::vector<std::string> aspects = {"-1", "16:9", "4:3", "21:9", "1:1"};
    GtkWidget* aspectDd = makeDropdownFromVector(aspects, findStringIndex(aspects, toUtf8(settings.video.aspectOverride), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Aspect Ratio (-1=Auto):", aspectDd));

    const std::vector<std::string> rots = {"0 deg", "90 deg", "180 deg", "270 deg"};
    const int rotIdx = std::clamp(settings.video.rotateDegrees / 90, 0, 3);
    GtkWidget* rotDd = makeDropdownFromVector(rots, rotIdx);
    gtk_box_append(GTK_BOX(root), makeRow("Rotation:", rotDd));

    const std::vector<std::string> tones = {"auto", "clip", "mobius", "reinhard", "hable", "bt.2390", "spline"};
    GtkWidget* tmDd = makeDropdownFromVector(tones, findStringIndex(tones, toUtf8(settings.video.toneMapping), 0));
    gtk_box_append(GTK_BOX(root), makeRow("HDR Tone Map:", tmDd));

    GtkWidget* cropEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(cropEntry), "e.g. 1920:800:0:140");
    gtk_editable_set_text(GTK_EDITABLE(cropEntry), toUtf8(settings.video.cropRect).c_str());
    gtk_box_append(GTK_BOX(root), makeRow("Crop (W:H:X:Y):", cropEntry));

    GtkWidget* chkRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget* deintChk = gtk_check_button_new_with_label("Deinterlace");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(deintChk), settings.video.deinterlace);
    GtkWidget* hflipChk = gtk_check_button_new_with_label("H-Flip");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(hflipChk), settings.video.hflip);
    GtkWidget* vflipChk = gtk_check_button_new_with_label("V-Flip");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(vflipChk), settings.video.vflip);
    gtk_box_append(GTK_BOX(chkRow), deintChk);
    gtk_box_append(GTK_BOX(chkRow), hflipChk);
    gtk_box_append(GTK_BOX(chkRow), vflipChk);
    gtk_box_append(GTK_BOX(root), chkRow);

    const std::string curHw = toUtf8(engine.currentHardwareDecoder());
    GtkWidget* hwStatus = gtk_label_new(("Active hwdec: " + (curHw.empty() ? "none/software" : curHw)).c_str());
    gtk_label_set_xalign(GTK_LABEL(hwStatus), 0.0f);
    gtk_widget_add_css_class(hwStatus, "dim-label");
    gtk_box_append(GTK_BOX(root), hwStatus);

    // Stacked GLSL User Shaders List
    GtkWidget* shaderBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(shaderBox), gtk_label_new("GLSL User Shaders (mpv hook format):"));
    GtkWidget* shScroll = gtk_scrolled_window_new();
    gtk_widget_set_size_request(shScroll, -1, 74);
    GtkWidget* shList = gtk_list_box_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(shScroll), shList);
    gtk_box_append(GTK_BOX(shaderBox), shScroll);

    auto rebuildShadersList = +[](GtkWidget* lb, const std::vector<std::wstring>& shaders) {
        while (GtkWidget* ch = gtk_widget_get_first_child(lb)) gtk_list_box_remove(GTK_LIST_BOX(lb), ch);
        for (const auto& sp : shaders) {
            GtkWidget* l = gtk_label_new(toUtf8(sp).c_str());
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_widget_set_margin_start(l, 6);
            gtk_list_box_append(GTK_LIST_BOX(lb), l);
        }
    };
    rebuildShadersList(shList, settings.activeShaders);

    GtkWidget* shaderBtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* addShBtn = gtk_button_new_with_label("Add Shader...");
    GtkWidget* remShBtn = gtk_button_new_with_label("Remove Shader");
    gtk_box_append(GTK_BOX(shaderBtns), addShBtn);
    gtk_box_append(GTK_BOX(shaderBtns), remShBtn);
    gtk_box_append(GTK_BOX(shaderBox), shaderBtns);
    gtk_box_append(GTK_BOX(root), shaderBox);

    struct ShaderCtx { GtkWindow* win; AppSettings* settings; PlaybackController* engine; GtkWidget* list; };
    auto* sctx = new ShaderCtx{scoped.win, &settings, &engine, shList};
    g_signal_connect_data(addShBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ShaderCtx*>(d);
        const std::wstring f = pickSingleFile(c->win, "Select mpv GLSL Hook Shader", {"*.glsl", "*.hook"});
        if (!f.empty()) {
            c->settings->activeShaders.push_back(f);
            const auto sr = c->engine->setShaders(c->settings->activeShaders);
            if (!sr.succeeded()) {
                c->settings->activeShaders.clear();
                c->engine->setShaders({});
            }
            while (GtkWidget* ch = gtk_widget_get_first_child(c->list)) gtk_list_box_remove(GTK_LIST_BOX(c->list), ch);
            for (const auto& sp : c->settings->activeShaders) {
                GtkWidget* l = gtk_label_new(toUtf8(sp).c_str());
                gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
                gtk_widget_set_margin_start(l, 6);
                gtk_list_box_append(GTK_LIST_BOX(c->list), l);
            }
        }
    }), sctx, [](gpointer d, GClosure*) { delete static_cast<ShaderCtx*>(d); }, static_cast<GConnectFlags>(0));
    g_signal_connect(remShBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ShaderCtx*>(d);
        if (GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(c->list))) {
            const int idx = gtk_list_box_row_get_index(row);
            if (idx >= 0 && idx < static_cast<int>(c->settings->activeShaders.size())) {
                c->settings->activeShaders.erase(c->settings->activeShaders.begin() + idx);
                c->engine->setShaders(c->settings->activeShaders);
                while (GtkWidget* ch = gtk_widget_get_first_child(c->list)) gtk_list_box_remove(GTK_LIST_BOX(c->list), ch);
                for (const auto& sp : c->settings->activeShaders) {
                    GtkWidget* l = gtk_label_new(toUtf8(sp).c_str());
                    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
                    gtk_widget_set_margin_start(l, 6);
                    gtk_list_box_append(GTK_LIST_BOX(c->list), l);
                }
            }
        }
    }), sctx);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* resetBtn = gtk_button_new_with_label("Reset Defaults");
    GtkWidget* cancelBtn = gtk_button_new_with_label("Cancel");
    GtkWidget* applyBtn = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(applyBtn, "suggested-action");

    struct ResetVidCtx {
        GtkWidget* br; GtkWidget* co; GtkWidget* sa; GtkWidget* ga; GtkWidget* hu; GtkWidget* sh; GtkWidget* dn;
        GtkWidget* hw; GtkWidget* sc; GtkWidget* ar; GtkWidget* rot; GtkWidget* tm; GtkWidget* crop;
        GtkWidget* deint; GtkWidget* hf; GtkWidget* vf; GtkWidget* shList; AppSettings* settings; PlaybackController* engine;
    };
    ResetVidCtx rvCtx{brS, coS, saS, gaS, huS, shS, dnS, hwDd, scDd, aspectDd, rotDd, tmDd, cropEntry, deintChk, hflipChk, vflipChk, shList, &settings, &engine};
    g_signal_connect(resetBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ResetVidCtx*>(d);
        gtk_range_set_value(GTK_RANGE(c->br), 0);
        gtk_range_set_value(GTK_RANGE(c->co), 0);
        gtk_range_set_value(GTK_RANGE(c->sa), 0);
        gtk_range_set_value(GTK_RANGE(c->ga), 0);
        gtk_range_set_value(GTK_RANGE(c->hu), 0);
        gtk_range_set_value(GTK_RANGE(c->sh), 0);
        gtk_range_set_value(GTK_RANGE(c->dn), 0);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->hw), 0);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->sc), 2);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->ar), 0);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->rot), 0);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(c->tm), 0);
        gtk_editable_set_text(GTK_EDITABLE(c->crop), "");
        gtk_check_button_set_active(GTK_CHECK_BUTTON(c->deint), FALSE);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(c->hf), FALSE);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(c->vf), FALSE);
        c->settings->activeShaders.clear();
        c->engine->setShaders({});
        while (GtkWidget* ch = gtk_widget_get_first_child(c->shList)) gtk_list_box_remove(GTK_LIST_BOX(c->shList), ch);
    }), &rvCtx);
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    g_signal_connect(applyBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        s->accepted = true;
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), resetBtn);
    gtk_box_append(GTK_BOX(bar), cancelBtn);
    gtk_box_append(GTK_BOX(bar), applyBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    if (!st.accepted) return;

    settings.video.brightness = static_cast<int>(gtk_range_get_value(GTK_RANGE(brS)));
    settings.video.contrast   = static_cast<int>(gtk_range_get_value(GTK_RANGE(coS)));
    settings.video.saturation = static_cast<int>(gtk_range_get_value(GTK_RANGE(saS)));
    settings.video.gamma      = static_cast<int>(gtk_range_get_value(GTK_RANGE(gaS)));
    settings.video.hue        = static_cast<int>(gtk_range_get_value(GTK_RANGE(huS)));
    settings.video.sharpen    = static_cast<int>(gtk_range_get_value(GTK_RANGE(shS)));
    settings.video.denoise    = static_cast<int>(gtk_range_get_value(GTK_RANGE(dnS)));
    settings.video.hwdecMode      = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(hwDd)));
    settings.video.scaleAlgorithm = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(scDd)));
    settings.video.aspectOverride = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(aspectDd)));
    settings.video.rotateDegrees  = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(rotDd))) * 90;
    settings.video.toneMapping    = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(tmDd)));
    settings.video.cropRect       = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(cropEntry))));
    settings.video.deinterlace    = gtk_check_button_get_active(GTK_CHECK_BUTTON(deintChk)) != FALSE;
    settings.video.hflip          = gtk_check_button_get_active(GTK_CHECK_BUTTON(hflipChk)) != FALSE;
    settings.video.vflip          = gtk_check_button_get_active(GTK_CHECK_BUTTON(vflipChk)) != FALSE;
    engine.applyVideoAdjustments(settings.video);
    if (onApplied) onApplied();
}

void showMediaInfoDialog(GtkWindow* parent, const MediaInfo& info, const MediaSource& source) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Media Information", 560, 440)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    std::ostringstream ss;
    ss << "Source: " << toUtf8(source.location) << "\n"
       << "Title: " << toUtf8(info.title.empty() ? source.title : info.title) << "\n"
       << "Container: " << toUtf8(info.container) << "\n"
       << "Resolution: " << info.videoWidth << " x " << info.videoHeight << " @ " << info.frameRate << " FPS\n"
       << "Video Codec: " << toUtf8(info.videoCodec) << (info.isHdr ? " (HDR)" : "") << "\n"
       << "Audio Codec: " << toUtf8(info.audioCodec) << " | " << info.audioSampleRate << " Hz | "
       << info.audioChannels << " ch\n"
       << "Duration: " << fmtSec(static_cast<double>(info.duration100ns) / 1e7) << "\n";
    if (!info.artist.empty()) ss << "Artist: " << toUtf8(info.artist) << "\n";
    if (!info.album.empty()) ss << "Album: " << toUtf8(info.album) << "\n";
    for (const auto& s : info.streams) {
        ss << "\nStream #" << s.index << " [" << (s.type == TrackType::Video ? "Video" : s.type == TrackType::Audio ? "Audio" : "Sub")
           << "] " << toUtf8(s.codec) << " " << toUtf8(s.language) << " " << toUtf8(s.title);
    }

    GtkWidget* sw = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw, TRUE);
    GtkWidget* tv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), ss.str().c_str(), -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), tv);
    gtk_box_append(GTK_BOX(root), sw);

    ModalLoopState st{};
    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(closeBtn, GTK_ALIGN_END);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(root), closeBtn);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
}

void showStatsDialog(GtkWindow* parent, PlaybackController& engine) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Playback Performance Telemetry", 480, 340)};
    const PlaybackStats ps = engine.playbackStats();
    std::ostringstream ss;
    ss << "Video FPS: " << ps.videoFps << " (Display est: " << ps.estimatedDisplayFps << ")\n"
       << "Output Resolution: " << ps.outWidth << "x" << ps.outHeight << " (Source: " << ps.width << "x" << ps.height << ")\n"
       << "Hardware Decoder: " << toUtf8(ps.hwdecCurrent.empty() ? L"software" : ps.hwdecCurrent) << "\n"
       << "Video Codec: " << toUtf8(ps.videoCodec) << " | Pixel Format: " << toUtf8(ps.pixelFormat) << "\n"
       << "Audio Codec: " << toUtf8(ps.audioCodec) << " @ " << ps.audioSampleRate << " Hz (" << ps.audioChannels << " ch)\n"
       << "Dropped Frames (VO / Dec): " << ps.droppedFrames << " / " << ps.decoderDroppedFrames << "\n"
       << "A-V Sync Offset: " << ps.avSyncSeconds << " s\n"
       << "Demuxer Cache: " << ps.cacheDurationSeconds << " s (" << (ps.cacheUsedBytes / 1024) << " KiB)\n";

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);
    GtkWidget* lbl = gtk_label_new(ss.str().c_str());
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(lbl), TRUE);
    gtk_widget_set_vexpand(lbl, TRUE);
    gtk_box_append(GTK_BOX(root), lbl);

    ModalLoopState st{};
    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(closeBtn, GTK_ALIGN_END);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(root), closeBtn);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
}

void showBookmarksDialog(GtkWindow* parent, Database& db, const std::wstring& currentLocation,
                         const std::wstring& currentTitle, double currentPosSec,
                         const std::function<void(double)>& onJumpSeconds) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Bookmarks", 520, 420)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    GtkWidget* addRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* noteEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(noteEntry), ("Bookmark note at " + fmtSec(currentPosSec)).c_str());
    gtk_widget_set_hexpand(noteEntry, TRUE);
    GtkWidget* addBtn = gtk_button_new_with_label("Add Current Position");
    gtk_box_append(GTK_BOX(addRow), noteEntry);
    gtk_box_append(GTK_BOX(addRow), addBtn);
    gtk_box_append(GTK_BOX(root), addRow);

    GtkWidget* sw = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw, TRUE);
    GtkWidget* lb = gtk_list_box_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), lb);
    gtk_box_append(GTK_BOX(root), sw);

    ModalLoopState st{};
    struct BmCtx {
        Database* db;
        std::wstring loc;
        std::wstring title;
        double pos;
        GtkWidget* listBox;
        GtkWidget* entry;
        std::function<void(double)> jumpCb;
        ModalLoopState* st;
    };
    auto rebuildList = [](BmCtx* c) {
        while (GtkWidget* ch = gtk_widget_get_first_child(c->listBox)) {
            gtk_list_box_remove(GTK_LIST_BOX(c->listBox), ch);
        }
        for (const auto& bm : c->db->listBookmarks(c->loc)) {
            GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            std::string txt = fmtSec(bm.positionSeconds) + " — " + toUtf8(bm.note.empty() ? bm.title : bm.note);
            GtkWidget* l = gtk_label_new(txt.c_str());
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_widget_set_hexpand(l, TRUE);
            GtkWidget* go = gtk_button_new_with_label("Jump");
            GtkWidget* del = gtk_button_new_with_label("Delete");
            struct RowCtx { BmCtx* parent; std::int64_t id; double sec; };
            auto* rc = new RowCtx{c, bm.id, bm.positionSeconds};
            g_signal_connect_data(go, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* r = static_cast<RowCtx*>(d);
                if (r->parent->jumpCb) r->parent->jumpCb(r->sec);
                if (r->parent->st->loop) g_main_loop_quit(r->parent->st->loop);
            }), rc, [](gpointer d, GClosure*) { delete static_cast<RowCtx*>(d); }, static_cast<GConnectFlags>(0));
            auto* rc2 = new RowCtx{c, bm.id, bm.positionSeconds};
            g_signal_connect_data(del, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* r = static_cast<RowCtx*>(d);
                r->parent->db->removeBookmark(r->id);
                while (GtkWidget* ch = gtk_widget_get_first_child(r->parent->listBox)) {
                    gtk_list_box_remove(GTK_LIST_BOX(r->parent->listBox), ch);
                }
            }), rc2, [](gpointer d, GClosure*) { delete static_cast<RowCtx*>(d); }, static_cast<GConnectFlags>(0));
            gtk_box_append(GTK_BOX(row), l);
            gtk_box_append(GTK_BOX(row), go);
            gtk_box_append(GTK_BOX(row), del);
            gtk_list_box_append(GTK_LIST_BOX(c->listBox), row);
        }
    };

    BmCtx ctx{&db, currentLocation, currentTitle, currentPosSec, lb, noteEntry, onJumpSeconds, &st};
    rebuildList(&ctx);

    struct AddHandler { BmCtx* ctx; void (*fn)(BmCtx*); };
    AddHandler addH{&ctx, +[](BmCtx* c) {
        while (GtkWidget* ch = gtk_widget_get_first_child(c->listBox)) {
            gtk_list_box_remove(GTK_LIST_BOX(c->listBox), ch);
        }
        for (const auto& bm : c->db->listBookmarks(c->loc)) {
            GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            std::string txt = fmtSec(bm.positionSeconds) + " — " + toUtf8(bm.note.empty() ? bm.title : bm.note);
            GtkWidget* l = gtk_label_new(txt.c_str());
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_widget_set_hexpand(l, TRUE);
            GtkWidget* go = gtk_button_new_with_label("Jump");
            GtkWidget* del = gtk_button_new_with_label("Delete");
            struct RowCtx { BmCtx* parent; std::int64_t id; double sec; };
            auto* rc = new RowCtx{c, bm.id, bm.positionSeconds};
            g_signal_connect_data(go, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* r = static_cast<RowCtx*>(d);
                if (r->parent->jumpCb) r->parent->jumpCb(r->sec);
                if (r->parent->st->loop) g_main_loop_quit(r->parent->st->loop);
            }), rc, [](gpointer d, GClosure*) { delete static_cast<RowCtx*>(d); }, static_cast<GConnectFlags>(0));
            auto* rc2 = new RowCtx{c, bm.id, bm.positionSeconds};
            g_signal_connect_data(del, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* r = static_cast<RowCtx*>(d);
                r->parent->db->removeBookmark(r->id);
                while (GtkWidget* ch = gtk_widget_get_first_child(r->parent->listBox)) {
                    gtk_list_box_remove(GTK_LIST_BOX(r->parent->listBox), ch);
                }
            }), rc2, [](gpointer d, GClosure*) { delete static_cast<RowCtx*>(d); }, static_cast<GConnectFlags>(0));
            gtk_box_append(GTK_BOX(row), l);
            gtk_box_append(GTK_BOX(row), go);
            gtk_box_append(GTK_BOX(row), del);
            gtk_list_box_append(GTK_LIST_BOX(c->listBox), row);
        }
    }};
    g_signal_connect(addBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* h = static_cast<AddHandler*>(d);
        if (!h->ctx->loc.empty()) {
            const std::wstring note = fromUtf8(gtk_editable_get_text(GTK_EDITABLE(h->ctx->entry)));
            h->ctx->db->addBookmark(h->ctx->loc, h->ctx->title, h->ctx->pos, note);
            h->fn(h->ctx);
        }
    }), &addH);

    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(closeBtn, GTK_ALIGN_END);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(root), closeBtn);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
}

void showUtilitiesDialog(GtkWindow* parent, const std::wstring& currentSource, double durationSec) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Media Conversion, Recording & Utilities", 620, 400)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 14);
    gtk_widget_set_margin_bottom(root, 14);
    gtk_widget_set_margin_start(root, 14);
    gtk_widget_set_margin_end(root, 14);

    const std::vector<std::string> tasks = {
        "Convert to MP4 (H.264 + AAC)",
        "Remux to MKV (Stream Copy)",
        "Extract Audio (FLAC Lossless)",
        "Extract Audio (AAC)",
        "Extract Audio (MP3)",
        "Record Network Stream (Stream Copy)",
        "Capture Desktop Screen (x11grab)",
        "Generate 3x3 Video Contact Sheet (PNG)"
    };
    GtkWidget* taskDd = makeDropdownFromVector(tasks, 0);
    gtk_box_append(GTK_BOX(root), makeRow("Operation:", taskDd));

    GtkWidget* inRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* inEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(inEntry), toUtf8(currentSource).c_str());
    gtk_widget_set_hexpand(inEntry, TRUE);
    GtkWidget* inBrowse = gtk_button_new_with_label("Browse...");
    struct PathBrowseCtx { GtkWindow* win; GtkWidget* entry; bool save; };
    auto* ibCtx = new PathBrowseCtx{scoped.win, inEntry, false};
    g_signal_connect_data(inBrowse, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<PathBrowseCtx*>(d);
        const std::wstring f = pickSingleFile(c->win, "Select Input Media", {"*.*"});
        if (!f.empty()) gtk_editable_set_text(GTK_EDITABLE(c->entry), toUtf8(f).c_str());
    }), ibCtx, [](gpointer d, GClosure*) { delete static_cast<PathBrowseCtx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(inRow), inEntry);
    gtk_box_append(GTK_BOX(inRow), inBrowse);
    gtk_box_append(GTK_BOX(root), makeRow("Input Source:", inRow));

    GtkWidget* outRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* outEntry = gtk_entry_new();
    gtk_widget_set_hexpand(outEntry, TRUE);
    if (!currentSource.empty() && currentSource.find(L"://") == std::wstring::npos) {
        const auto stem = pathFromWide(currentSource).parent_path() / (pathFromWide(currentSource).stem().wstring() + L"-converted.mp4");
        gtk_editable_set_text(GTK_EDITABLE(outEntry), toUtf8(pathToWide(stem)).c_str());
    }
    GtkWidget* outBrowse = gtk_button_new_with_label("Save As...");
    auto* obCtx = new PathBrowseCtx{scoped.win, outEntry, true};
    g_signal_connect_data(outBrowse, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<PathBrowseCtx*>(d);
        const std::wstring f = pickSaveFile(c->win, "Save Output File", "output.mp4");
        if (!f.empty()) gtk_editable_set_text(GTK_EDITABLE(c->entry), toUtf8(f).c_str());
    }), obCtx, [](gpointer d, GClosure*) { delete static_cast<PathBrowseCtx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(outRow), outEntry);
    gtk_box_append(GTK_BOX(outRow), outBrowse);
    gtk_box_append(GTK_BOX(root), makeRow("Output File:", outRow));

    GtkWidget* overwriteChk = gtk_check_button_new_with_label("Allow overwriting existing output file");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(overwriteChk), TRUE);
    gtk_box_append(GTK_BOX(root), overwriteChk);

    GtkWidget* progress = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress), TRUE);
    gtk_box_append(GTK_BOX(root), progress);

    GtkWidget* statusLbl = gtk_label_new(MediaTaskRunner::findFfmpegExecutable().empty()
        ? "ffmpeg not detected on PATH. Install ffmpeg (sudo apt install ffmpeg)."
        : "Ready.");
    gtk_label_set_xalign(GTK_LABEL(statusLbl), 0.0f);
    gtk_box_append(GTK_BOX(root), statusLbl);

    MediaTaskRunner runner;
    ModalLoopState st{};
    GtkWidget* runBtn = gtk_button_new_with_label("Start");
    GtkWidget* stopBtn = gtk_button_new_with_label("Stop / Cancel");
    gtk_widget_set_sensitive(stopBtn, FALSE);
    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    gtk_widget_add_css_class(runBtn, "suggested-action");

    struct UtilCtx {
        GtkWindow* win; GtkWidget* in; GtkWidget* out; GtkWidget* dd; GtkWidget* ow;
        GtkWidget* prog; GtkWidget* lbl; GtkWidget* runB; GtkWidget* stopB; MediaTaskRunner* runner; double dur;
    };
    UtilCtx uctx{scoped.win, inEntry, outEntry, taskDd, overwriteChk, progress, statusLbl, runBtn, stopBtn, &runner, durationSec};

    const auto onRunUtil = +[](GtkButton*, gpointer d) {
        auto* c = static_cast<UtilCtx*>(d);
        if (c->runner->isRunning()) return;
        const guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(c->dd));
        const char* defaultNames[8] = {"output.mp4", "output.mkv", "audio.flac", "audio.m4a", "audio.mp3", "stream-record.mkv", "screen-capture.mp4", "contact-sheet.png"};
        std::wstring out = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(c->out))));
        if (out.empty()) {
            out = pickSaveFile(c->win, "Save Output File", defaultNames[std::min<guint>(idx, 7)]);
            if (out.empty()) return;
            gtk_editable_set_text(GTK_EDITABLE(c->out), toUtf8(out).c_str());
        }
        const std::wstring src = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(c->in))));
        const bool ow = gtk_check_button_get_active(GTK_CHECK_BUTTON(c->ow)) != FALSE;
        gtk_widget_set_sensitive(c->runB, FALSE);
        gtk_widget_set_sensitive(c->stopB, TRUE);
        gtk_label_set_text(GTK_LABEL(c->lbl), "Starting FFmpeg task...");

        if (idx == 7) {
            std::thread([c, src, out, ow]() {
                const VoidResult vr = MediaTaskRunner::generateContactSheet(src, out, 3, 3, 320, ow);
                struct SheetDone { UtilCtx* c; VoidResult vr; };
                g_idle_add(+[](gpointer ud) -> gboolean {
                    auto* u = static_cast<SheetDone*>(ud);
                    gtk_widget_set_sensitive(u->c->runB, TRUE);
                    gtk_widget_set_sensitive(u->c->stopB, FALSE);
                    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(u->c->prog), u->vr.succeeded() ? 1.0 : 0.0);
                    gtk_label_set_text(GTK_LABEL(u->c->lbl),
                        u->vr.succeeded() ? "Completed successfully!" : toUtf8(u->vr.error.userMessage).c_str());
                    delete u;
                    return G_SOURCE_REMOVE;
                }, new SheetDone{c, vr});
            }).detach();
            return;
        }
        MediaTaskRequest req;
        req.kind = static_cast<MediaTaskKind>(idx);
        req.inputSource = src;
        req.outputPath = out;
        req.allowOverwrite = ow;
        req.expectedDurationSec = c->dur;
        c->runner->start(req, [c](const MediaTaskProgress& p) {
            struct Update { UtilCtx* c; MediaTaskProgress p; };
            g_idle_add(+[](gpointer ud) -> gboolean {
                auto* u = static_cast<Update*>(ud);
                gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(u->c->prog), std::clamp(u->p.progressPercent / 100.0, 0.0, 1.0));
                if (u->p.finished) {
                    gtk_widget_set_sensitive(u->c->runB, TRUE);
                    gtk_widget_set_sensitive(u->c->stopB, FALSE);
                    gtk_label_set_text(GTK_LABEL(u->c->lbl),
                        u->p.cancelled ? "Cancelled." : (u->p.error.ok() ? "Completed successfully!" : toUtf8(u->p.error.userMessage).c_str()));
                } else {
                    char msg[64]{};
                    std::snprintf(msg, sizeof(msg), "Processing: %s (%.0f%%)", fmtSec(u->p.secondsProcessed).c_str(), u->p.progressPercent);
                    gtk_label_set_text(GTK_LABEL(u->c->lbl), msg);
                }
                delete u;
                return G_SOURCE_REMOVE;
            }, new Update{c, p});
        });
    };
    g_signal_connect(runBtn, "clicked", G_CALLBACK(onRunUtil), &uctx);
    g_signal_connect(stopBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        static_cast<UtilCtx*>(d)->runner->cancel();
    }), &uctx);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);

    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(bar), runBtn);
    gtk_box_append(GTK_BOX(bar), stopBtn);
    gtk_box_append(GTK_BOX(bar), closeBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    runner.cancel();
}

void showProfilesPluginsDialog(GtkWindow* parent, AppSettings& settings, PlaybackController& engine,
                               const std::function<void()>& onApplied) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Playback Profiles, Config & Plugins", 620, 520)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    ProfileManager pm;
    std::vector<PlaybackProfile> profiles = pm.listProfiles();
    GtkWidget* profScroll = gtk_scrolled_window_new();
    gtk_widget_set_size_request(profScroll, -1, 130);
    GtkWidget* profList = gtk_list_box_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(profScroll), profList);
    gtk_box_append(GTK_BOX(root), gtk_label_new("Playback Profiles:"));
    gtk_box_append(GTK_BOX(root), profScroll);

    auto rebuildProfiles = +[](GtkWidget* lb, const std::vector<PlaybackProfile>& profs, const std::wstring& active) {
        while (GtkWidget* ch = gtk_widget_get_first_child(lb)) gtk_list_box_remove(GTK_LIST_BOX(lb), ch);
        for (const auto& p : profs) {
            std::string txt = toUtf8(p.name);
            if (p.name == active) txt += " [Active]";
            if (!p.description.empty()) txt += " — " + toUtf8(p.description);
            GtkWidget* l = gtk_label_new(txt.c_str());
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_widget_set_margin_start(l, 6);
            gtk_widget_set_margin_top(l, 4);
            gtk_widget_set_margin_bottom(l, 4);
            gtk_list_box_append(GTK_LIST_BOX(lb), l);
        }
    };
    rebuildProfiles(profList, profiles, settings.activeProfile);

    GtkWidget* profCtrlRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* applyProfBtn = gtk_button_new_with_label("Apply Profile");
    GtkWidget* customNameEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(customNameEntry), "Custom profile name...");
    gtk_widget_set_hexpand(customNameEntry, TRUE);
    GtkWidget* saveCustomBtn = gtk_button_new_with_label("Save Custom");
    GtkWidget* exportBtn = gtk_button_new_with_label("Export Config...");
    GtkWidget* importBtn = gtk_button_new_with_label("Import Config...");
    gtk_box_append(GTK_BOX(profCtrlRow), applyProfBtn);
    gtk_box_append(GTK_BOX(profCtrlRow), customNameEntry);
    gtk_box_append(GTK_BOX(profCtrlRow), saveCustomBtn);
    gtk_box_append(GTK_BOX(profCtrlRow), exportBtn);
    gtk_box_append(GTK_BOX(profCtrlRow), importBtn);
    gtk_box_append(GTK_BOX(root), profCtrlRow);

    PluginManager plugMgr;
    std::vector<PluginManifest> plugins = plugMgr.discoverPlugins();
    GtkWidget* plugScroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(plugScroll, TRUE);
    GtkWidget* plugList = gtk_list_box_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(plugScroll), plugList);
    gtk_box_append(GTK_BOX(root), gtk_label_new("Plugins (~/.config/AuroraPlayer/plugins, disabled by default):"));
    gtk_box_append(GTK_BOX(root), plugScroll);

    auto rebuildPlugins = +[](GtkWidget* lb, const std::vector<PluginManifest>& pls) {
        while (GtkWidget* ch = gtk_widget_get_first_child(lb)) gtk_list_box_remove(GTK_LIST_BOX(lb), ch);
        if (pls.empty()) {
            GtkWidget* l = gtk_label_new("No local plugins discovered.");
            gtk_widget_add_css_class(l, "dim-label");
            gtk_list_box_append(GTK_LIST_BOX(lb), l);
            return;
        }
        for (const auto& pl : pls) {
            std::string txt = pl.enabled ? "[Enabled] " : (pl.trusted ? "[Disabled] " : "[Untrusted] ");
            txt += toUtf8(pl.name) + " v" + toUtf8(pl.version) + " (API " + toUtf8(pl.apiVersion) + ")";
            GtkWidget* l = gtk_label_new(txt.c_str());
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_widget_set_margin_start(l, 6);
            gtk_widget_set_margin_top(l, 4);
            gtk_widget_set_margin_bottom(l, 4);
            gtk_list_box_append(GTK_LIST_BOX(lb), l);
        }
    };
    rebuildPlugins(plugList, plugins);

    GtkWidget* togglePlugBtn = gtk_button_new_with_label("Enable / Disable Plugin");
    gtk_widget_set_halign(togglePlugBtn, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(root), togglePlugBtn);

    struct ProfPlugCtx {
        GtkWindow* win; ProfileManager* pm; PluginManager* plugMgr;
        std::vector<PlaybackProfile>* profs; std::vector<PluginManifest>* pls;
        AppSettings* settings; PlaybackController* engine; std::function<void()> onApplied;
        GtkWidget* profList; GtkWidget* customEntry; GtkWidget* plugList;
    };
    ProfPlugCtx ppCtx{scoped.win, &pm, &plugMgr, &profiles, &plugins, &settings, &engine, onApplied, profList, customNameEntry, plugList};

    g_signal_connect(applyProfBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ProfPlugCtx*>(d);
        if (GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(c->profList))) {
            const int idx = gtk_list_box_row_get_index(row);
            if (idx >= 0 && idx < static_cast<int>(c->profs->size())) {
                c->pm->applyProfileToSettings((*c->profs)[static_cast<size_t>(idx)], *c->settings);
                c->engine->applyVideoAdjustments(c->settings->video);
                c->engine->setEqualizer(c->settings->equalizerBands, c->settings->equalizerEnabled);
                if (c->onApplied) c->onApplied();
                while (GtkWidget* ch = gtk_widget_get_first_child(c->profList)) gtk_list_box_remove(GTK_LIST_BOX(c->profList), ch);
                for (const auto& p : *c->profs) {
                    std::string txt = toUtf8(p.name) + (p.name == c->settings->activeProfile ? " [Active]" : "")
                                    + (p.description.empty() ? "" : (" — " + toUtf8(p.description)));
                    GtkWidget* l = gtk_label_new(txt.c_str());
                    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
                    gtk_widget_set_margin_start(l, 6);
                    gtk_list_box_append(GTK_LIST_BOX(c->profList), l);
                }
            }
        }
    }), &ppCtx);

    g_signal_connect(saveCustomBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ProfPlugCtx*>(d);
        const std::wstring name = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(c->customEntry))));
        if (name.empty()) return;
        PlaybackProfile cp;
        cp.name = name;
        cp.description = L"User custom profile";
        cp.video = c->settings->video;
        cp.equalizerEnabled = c->settings->equalizerEnabled;
        cp.equalizerBands = c->settings->equalizerBands;
        cp.networkCacheMs = c->settings->networkCacheMs;
        if (c->pm->saveCustomProfile(cp).succeeded()) {
            c->settings->activeProfile = name;
            *c->profs = c->pm->listProfiles();
            while (GtkWidget* ch = gtk_widget_get_first_child(c->profList)) gtk_list_box_remove(GTK_LIST_BOX(c->profList), ch);
            for (const auto& p : *c->profs) {
                std::string txt = toUtf8(p.name) + (p.name == c->settings->activeProfile ? " [Active]" : "")
                                + (p.description.empty() ? "" : (" — " + toUtf8(p.description)));
                GtkWidget* l = gtk_label_new(txt.c_str());
                gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
                gtk_widget_set_margin_start(l, 6);
                gtk_list_box_append(GTK_LIST_BOX(c->profList), l);
            }
            if (c->onApplied) c->onApplied();
        }
    }), &ppCtx);

    g_signal_connect(exportBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ProfPlugCtx*>(d);
        const std::wstring out = pickSaveFile(c->win, "Export Aurora Config INI", "aurora-config.ini");
        if (!out.empty()) SettingsStore().exportToFile(*c->settings, pathFromWide(out));
    }), &ppCtx);

    g_signal_connect(importBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ProfPlugCtx*>(d);
        const std::wstring in = pickSingleFile(c->win, "Import Aurora Config INI", {"*.ini"});
        if (!in.empty() && SettingsStore().importFromFile(pathFromWide(in), *c->settings).succeeded()) {
            c->engine->applyVideoAdjustments(c->settings->video);
            c->engine->setEqualizer(c->settings->equalizerBands, c->settings->equalizerEnabled);
            if (c->onApplied) c->onApplied();
        }
    }), &ppCtx);

    const auto onTogglePlug = +[](GtkButton*, gpointer d) {
        auto* c = static_cast<ProfPlugCtx*>(d);
        if (GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(c->plugList))) {
            const int idx = gtk_list_box_row_get_index(row);
            if (idx >= 0 && idx < static_cast<int>(c->pls->size())) {
                const auto& pl = (*c->pls)[static_cast<size_t>(idx)];
                const bool targetEnable = !pl.enabled;
                if (targetEnable) {
                    GtkWidget* warn = gtk_message_dialog_new(
                        c->win,
                        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
                        GTK_MESSAGE_WARNING, GTK_BUTTONS_YES_NO,
                        "Plugin Security Warning\n\nEnable plugin '%s'?\nPermissions: %s",
                        toUtf8(pl.name).c_str(), pl.permissions.empty() ? "unspecified" : toUtf8(pl.permissions).c_str());
                    gtk_window_set_title(GTK_WINDOW(warn), "Trust & Enable Plugin");
                    gtk_widget_add_css_class(warn, "aurora-dialog");
                    ModalLoopState wst{};
                    struct WarnCtx { ModalLoopState* wst; bool yes = false; };
                    WarnCtx wc{&wst, false};
                    g_signal_connect(warn, "response", G_CALLBACK(+[](GtkDialog* dlg, int resp, gpointer wd) {
                        auto* w = static_cast<WarnCtx*>(wd);
                        w->yes = (resp == GTK_RESPONSE_YES);
                        if (w->wst->loop && g_main_loop_is_running(w->wst->loop)) g_main_loop_quit(w->wst->loop);
                        gtk_window_destroy(GTK_WINDOW(dlg));
                    }), &wc);
                    wst.loop = g_main_loop_new(nullptr, FALSE);
                    gtk_window_present(GTK_WINDOW(warn));
                    g_main_loop_run(wst.loop);
                    g_main_loop_unref(wst.loop);
                    if (!wc.yes) return;
                    c->plugMgr->setPluginEnabled(pl.id, true, true);
                } else {
                    c->plugMgr->setPluginEnabled(pl.id, false, pl.trusted);
                }
                *c->pls = c->plugMgr->discoverPlugins();
                while (GtkWidget* ch = gtk_widget_get_first_child(c->plugList)) gtk_list_box_remove(GTK_LIST_BOX(c->plugList), ch);
                for (const auto& p2 : *c->pls) {
                    std::string txt = p2.enabled ? "[Enabled] " : (p2.trusted ? "[Disabled] " : "[Untrusted] ");
                    txt += toUtf8(p2.name) + " v" + toUtf8(p2.version) + " (API " + toUtf8(p2.apiVersion) + ")";
                    GtkWidget* l = gtk_label_new(txt.c_str());
                    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
                    gtk_widget_set_margin_start(l, 6);
                    gtk_list_box_append(GTK_LIST_BOX(c->plugList), l);
                }
            }
        }
    };
    g_signal_connect(togglePlugBtn, "clicked", G_CALLBACK(onTogglePlug), &ppCtx);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), closeBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
}

void showPropertyInspectorDialog(GtkWindow* parent, PlaybackController& engine) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "libmpv Safe Property Inspector", 500, 260)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 14);
    gtk_widget_set_margin_bottom(root, 14);
    gtk_widget_set_margin_start(root, 14);
    gtk_widget_set_margin_end(root, 14);

    GtkWidget* nameEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(nameEntry), "video-aspect-override");
    gtk_box_append(GTK_BOX(root), makeRow("Property Name:", nameEntry));

    GtkWidget* valEntry = gtk_entry_new();
    gtk_box_append(GTK_BOX(root), makeRow("Value:", valEntry));

    GtkWidget* outLbl = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(outLbl), 0.0f);
    gtk_box_append(GTK_BOX(root), outLbl);

    struct PropCtx { PlaybackController* engine; GtkWidget* n; GtkWidget* v; GtkWidget* lbl; };
    PropCtx pctx{&engine, nameEntry, valEntry, outLbl};

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* getBtn = gtk_button_new_with_label("Get");
    GtkWidget* setBtn = gtk_button_new_with_label("Set");
    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    g_signal_connect(getBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<PropCtx*>(d);
        const std::wstring val = c->engine->getSafeProperty(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(c->n))));
        gtk_editable_set_text(GTK_EDITABLE(c->v), toUtf8(val).c_str());
        gtk_label_set_text(GTK_LABEL(c->lbl), "Property read.");
    }), &pctx);
    g_signal_connect(setBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<PropCtx*>(d);
        const auto res = c->engine->setSafeProperty(
            fromUtf8(gtk_editable_get_text(GTK_EDITABLE(c->n))),
            fromUtf8(gtk_editable_get_text(GTK_EDITABLE(c->v))));
        gtk_label_set_text(GTK_LABEL(c->lbl), res.succeeded() ? "Updated." : toUtf8(res.error.userMessage).c_str());
    }), &pctx);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), getBtn);
    gtk_box_append(GTK_BOX(bar), setBtn);
    gtk_box_append(GTK_BOX(bar), closeBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
}

void showDiagnosticsDialog(GtkWindow* parent) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Diagnostics & Runtime Logs", 600, 440)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    const std::filesystem::path logFile = platform::stateDir() / "aurora.log";
    std::string text = "Log file: " + toUtf8(pathToWide(logFile)) + "\n\n";
    std::ifstream in(logFile, std::ios::binary);
    if (in) {
        std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (all.size() > 32768) all = all.substr(all.size() - 32768);
        text += all;
    }

    GtkWidget* sw = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw, TRUE);
    GtkWidget* tv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), text.c_str(), -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), tv);
    gtk_box_append(GTK_BOX(root), sw);

    ModalLoopState st{};
    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(closeBtn, GTK_ALIGN_END);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(root), closeBtn);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
}

void showSpeedDialog(GtkWindow* parent, double currentRate, const std::function<void(double)>& onRateChanged) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Playback Speed", 360, 220)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 14);
    gtk_widget_set_margin_bottom(root, 14);
    gtk_widget_set_margin_start(root, 14);
    gtk_widget_set_margin_end(root, 14);

    GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.25, 4.0, 0.05);
    gtk_range_set_value(GTK_RANGE(scale), std::clamp(currentRate, 0.25, 4.0));
    gtk_box_append(GTK_BOX(root), makeRow("Speed Slider:", scale));

    GtkWidget* spin = gtk_spin_button_new_with_range(0.10, 8.0, 0.05);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), currentRate);
    gtk_box_append(GTK_BOX(root), makeRow("Custom Rate:", spin));

    struct RateCtx { GtkWidget* scale; GtkWidget* spin; std::function<void(double)> cb; bool syncing = false; };
    RateCtx rctx{scale, spin, onRateChanged};
    g_signal_connect(scale, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
        auto* c = static_cast<RateCtx*>(d);
        if (c->syncing) return;
        c->syncing = true;
        const double v = gtk_range_get_value(r);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(c->spin), v);
        if (c->cb) c->cb(v);
        c->syncing = false;
    }), &rctx);
    g_signal_connect(spin, "value-changed", G_CALLBACK(+[](GtkSpinButton* sp, gpointer d) {
        auto* c = static_cast<RateCtx*>(d);
        if (c->syncing) return;
        c->syncing = true;
        const double v = gtk_spin_button_get_value(sp);
        gtk_range_set_value(GTK_RANGE(c->scale), std::clamp(v, 0.25, 4.0));
        if (c->cb) c->cb(v);
        c->syncing = false;
    }), &rctx);

    GtkWidget* presetRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    const double presets[5] = {0.5, 1.0, 1.25, 1.5, 2.0};
    for (double p : presets) {
        char buf[16]{};
        std::snprintf(buf, sizeof(buf), "%.2gx", p);
        GtkWidget* b = gtk_button_new_with_label(buf);
        gtk_widget_set_hexpand(b, TRUE);
        struct PBtn { RateCtx* rctx; double val; };
        auto* pb = new PBtn{&rctx, p};
        g_signal_connect_data(b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
            auto* pbPtr = static_cast<PBtn*>(d);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(pbPtr->rctx->spin), pbPtr->val);
        }), pb, [](gpointer d, GClosure*) { delete static_cast<PBtn*>(d); }, static_cast<GConnectFlags>(0));
        gtk_box_append(GTK_BOX(presetRow), b);
    }
    gtk_box_append(GTK_BOX(root), presetRow);

    ModalLoopState st{};
    GtkWidget* closeBtn = gtk_button_new_with_label("Done");
    gtk_widget_set_halign(closeBtn, GTK_ALIGN_END);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(root), closeBtn);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
}

int showCommandPaletteDialog(GtkWindow* parent, const AppSettings& settings) {
    (void)settings;
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Command Palette", 480, 420)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    struct CmdItem { const char* title; int cmd; };
    const std::vector<CmdItem> items = {
        {"Play / Pause  (Space)", CommandTogglePlayback},
        {"Open Media Files...  (Ctrl+O)", CommandOpen},
        {"Open Network / YouTube URL...  (Ctrl+U)", CommandOpenUrl},
        {"Toggle Fullscreen  (F / F11)", CommandFullscreen},
        {"Toggle Theater Mode  (T)", CommandToggleTheater},
        {"Toggle Floating PiP Mode  (P)", CommandTogglePip},
        {"Toggle Side Drawer  (H)", CommandToggleDrawer},
        {"Audio Tracks & Equalizer...", CommandAudioDialog},
        {"Subtitles & Appearance...", CommandSubtitleDialog},
        {"Video Adjustments & Shaders...", CommandVideoDialog},
        {"Cycle Aspect Ratio  (A)", CommandCycleAspectRatio},
        {"Media Information  (Ctrl+I)", CommandMediaInfo},
        {"Playback Statistics  (Shift+I)", CommandStatsDialog},
        {"Bookmarks...  (Ctrl+B)", CommandBookmarks},
        {"FFmpeg Media Utilities...", CommandUtilities},
        {"Playback Profiles & Plugins...", CommandProfilesPlugins},
        {"Preferences & Themes...", CommandPreferences},
        {"Diagnostics & Runtime Logs...", CommandDiagnosticsLogs}
    };

    GtkWidget* search = gtk_search_entry_new();
    gtk_box_append(GTK_BOX(root), search);

    GtkWidget* sw = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw, TRUE);
    GtkWidget* lb = gtk_list_box_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), lb);
    gtk_box_append(GTK_BOX(root), sw);

    ModalLoopState st{};
    struct PalCtx { const std::vector<CmdItem>* items; GtkWidget* lb; ModalLoopState* st; };
    auto populate = [](PalCtx* ctx, const std::string& filter) {
        while (GtkWidget* ch = gtk_widget_get_first_child(ctx->lb)) {
            gtk_list_box_remove(GTK_LIST_BOX(ctx->lb), ch);
        }
        const std::string lowFilter = toUtf8(toLower(fromUtf8(filter)));
        for (const auto& it : *ctx->items) {
            const std::string lowTitle = toUtf8(toLower(fromUtf8(it.title)));
            if (!lowFilter.empty() && lowTitle.find(lowFilter) == std::string::npos) continue;
            GtkWidget* btn = gtk_button_new_with_label(it.title);
            struct BData { ModalLoopState* st; int cmd; };
            auto* bd = new BData{ctx->st, it.cmd};
            g_signal_connect_data(btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* b = static_cast<BData*>(d);
                b->st->resultCode = b->cmd;
                b->st->accepted = true;
                if (b->st->loop) g_main_loop_quit(b->st->loop);
            }), bd, [](gpointer d, GClosure*) { delete static_cast<BData*>(d); }, static_cast<GConnectFlags>(0));
            gtk_list_box_append(GTK_LIST_BOX(ctx->lb), btn);
        }
    };

    PalCtx pctx{&items, lb, &st};
    populate(&pctx, "");

    struct SearchCtx { PalCtx* pctx; void (*fn)(PalCtx*, const std::string&); };
    SearchCtx sctx{&pctx, +[](PalCtx* ctx, const std::string& filter) {
        while (GtkWidget* ch = gtk_widget_get_first_child(ctx->lb)) {
            gtk_list_box_remove(GTK_LIST_BOX(ctx->lb), ch);
        }
        const std::string lowFilter = toUtf8(toLower(fromUtf8(filter)));
        for (const auto& it : *ctx->items) {
            const std::string lowTitle = toUtf8(toLower(fromUtf8(it.title)));
            if (!lowFilter.empty() && lowTitle.find(lowFilter) == std::string::npos) continue;
            GtkWidget* btn = gtk_button_new_with_label(it.title);
            struct BData { ModalLoopState* st; int cmd; };
            auto* bd = new BData{ctx->st, it.cmd};
            g_signal_connect_data(btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* b = static_cast<BData*>(d);
                b->st->resultCode = b->cmd;
                b->st->accepted = true;
                if (b->st->loop) g_main_loop_quit(b->st->loop);
            }), bd, [](gpointer d, GClosure*) { delete static_cast<BData*>(d); }, static_cast<GConnectFlags>(0));
            gtk_list_box_append(GTK_LIST_BOX(ctx->lb), btn);
        }
    }};
    g_signal_connect(search, "search-changed", G_CALLBACK(+[](GtkSearchEntry* e, gpointer d) {
        auto* sc = static_cast<SearchCtx*>(d);
        sc->fn(sc->pctx, gtk_editable_get_text(GTK_EDITABLE(e)));
    }), &sctx);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    return st.accepted ? st.resultCode : 0;
}

bool isValidShortcutToken(const std::wstring& keyText) {
    std::wstring rem = trim(keyText);
    if (rem.empty()) return false;
    auto stripMod = [&](const std::wstring& pref) {
        if (toLower(rem).rfind(pref, 0) == 0) {
            rem = trim(rem.substr(pref.size()));
            return true;
        }
        return false;
    };
    for (int i = 0; i < 3; ++i) {
        if (!stripMod(L"ctrl+") && !stripMod(L"shift+") && !stripMod(L"alt+")) break;
    }
    const std::wstring low = toLower(rem);
    if (low == L"space" || low == L"left" || low == L"right" || low == L"up" || low == L"down" ||
        low == L"esc" || low == L"escape" || low == L"pgup" || low == L"pageup" ||
        low == L"pgdn" || low == L"pagedown" || low == L"enter" || low == L"return" ||
        low == L"[" || low == L"]" || low == L"." || low == L",") {
        return true;
    }
    if (low.size() >= 2 && low[0] == L'f') {
        try {
            const int fn = std::stoi(low.substr(1));
            return fn >= 1 && fn <= 12;
        } catch (...) { return false; }
    }
    return low.size() == 1 && ((low[0] >= L'a' && low[0] <= L'z') || (low[0] >= L'0' && low[0] <= L'9'));
}

}  // namespace aurora::linux_ui
