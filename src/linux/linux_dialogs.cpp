#include "linux_dialogs.h"
#include "cairo_theme.h"
#include "linux_integration.h"
#include "../platform/platform.h"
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
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Open Network Stream or Media URL", 530, 270)};
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    GtkWidget* urlEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(urlEntry), "https://... or rtsp://...");
    if (!outUrl.empty()) gtk_editable_set_text(GTK_EDITABLE(urlEntry), toUtf8(outUrl).c_str());
    gtk_box_append(GTK_BOX(box), makeRow("Media / YouTube URL:", urlEntry));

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
        const std::wstring f = pickSingleFile(bc->win, "Select cookies.txt", {"*.txt"});
        if (!f.empty()) gtk_editable_set_text(GTK_EDITABLE(bc->entry), toUtf8(f).c_str());
    }), bctx, [](gpointer d, GClosure*) { delete static_cast<BrowseCtx*>(d); }, static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(cookieRow), cookieEntry);
    gtk_box_append(GTK_BOX(cookieRow), browseBtn);
    gtk_box_append(GTK_BOX(box), makeRow("Cookies file:", cookieRow));

    GtkWidget* hint = gtk_label_new("Tip: Firefox works while open on Linux; Chrome/Chromium/Brave may require closing or an exported cookies.txt.");
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(box), hint);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* cancelBtn = gtk_button_new_with_label("Cancel");
    GtkWidget* openBtn = gtk_button_new_with_label("Open URL");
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

    outUrl = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(urlEntry))));
    const guint bIdx = gtk_drop_down_get_selected(GTK_DROP_DOWN(browserDd));
    settings.ytdlpCookiesBrowser = (bIdx > 0 && bIdx < kBrowserCookieChoices.size())
        ? fromUtf8(kBrowserCookieChoices[bIdx]) : L"";
    settings.ytdlpCookiesFile = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(cookieEntry))));
    return !outUrl.empty();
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

    GtkWidget* resumeChk = gtk_check_button_new_with_label("Resume last playback position");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(resumeChk), settings.resumeLastPlayback);
    gtk_box_append(GTK_BOX(p1), resumeChk);

    GtkWidget* subAutoChk = gtk_check_button_new_with_label("Auto-discover local matching subtitle files");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(subAutoChk), settings.autoDiscoverSubtitles);
    gtk_box_append(GTK_BOX(p1), subAutoChk);

    GtkWidget* singleChk = gtk_check_button_new_with_label("Single-instance window reuse");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(singleChk), settings.singleInstance);
    gtk_box_append(GTK_BOX(p1), singleChk);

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

    GtkWidget* cookiesFileEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(cookiesFileEntry), toUtf8(settings.ytdlpCookiesFile).c_str());
    gtk_box_append(GTK_BOX(p2), makeRow("Cookies file (.txt):", cookiesFileEntry));

    GtkWidget* shotDirEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(shotDirEntry), toUtf8(settings.screenshotDir).c_str());
    gtk_box_append(GTK_BOX(p2), makeRow("Screenshots folder:", shotDirEntry));
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), p2, gtk_label_new("Network & Tools"));

    // Tab 3: Keyboard Shortcuts reference
    GtkWidget* sw3 = gtk_scrolled_window_new();
    std::ostringstream scText;
    for (const auto& b : mergeShortcutBindings(settings.customShortcuts)) {
        scText << toUtf8(b.commandId) << " :  " << toUtf8(b.keyText) << "\n";
    }
    GtkWidget* scTv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(scTv), FALSE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(scTv)), scText.str().c_str(), -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw3), scTv);
    gtk_notebook_append_page(GTK_NOTEBOOK(nb), sw3, gtk_label_new("Shortcuts"));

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
    settings.resumeLastPlayback = gtk_check_button_get_active(GTK_CHECK_BUTTON(resumeChk)) != FALSE;
    settings.autoDiscoverSubtitles = gtk_check_button_get_active(GTK_CHECK_BUTTON(subAutoChk)) != FALSE;
    settings.singleInstance = gtk_check_button_get_active(GTK_CHECK_BUTTON(singleChk)) != FALSE;
    settings.networkCacheMs = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(cacheSpin));
    settings.networkTimeoutSec = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(timeoutSpin));
    settings.proxyUrl = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(proxyEntry))));
    settings.ytdlpPath = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(ytdlpEntry))));
    const guint bIdx = gtk_drop_down_get_selected(GTK_DROP_DOWN(browserDd));
    settings.ytdlpCookiesBrowser = (bIdx > 0 && bIdx < kBrowserCookieChoices.size())
        ? fromUtf8(kBrowserCookieChoices[bIdx]) : L"";
    settings.ytdlpCookiesFile = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(cookiesFileEntry))));
    settings.screenshotDir = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(shotDirEntry))));
    return true;
}

void showAudioDialog(GtkWindow* parent, PlaybackController& engine, AppSettings& settings,
                     const std::function<void()>& onApplied) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Audio Tracks, Device & Equalizer", 580, 520)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    // Track selector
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
    GtkWidget* trackDd = makeDropdownFromVector(trackLabels, activeTrackIdx);
    gtk_box_append(GTK_BOX(root), makeRow("Audio Track:", trackDd));

    // Device selector
    const auto devs = engine.audioDevices();
    std::vector<std::string> devNames, devLabels;
    for (const auto& d : devs) {
        devNames.push_back(toUtf8(d.name));
        devLabels.push_back(toUtf8(d.description.empty() ? d.name : d.description));
    }
    if (devLabels.empty()) { devNames.push_back("auto"); devLabels.push_back("Auto"); }
    GtkWidget* devDd = makeDropdownFromVector(devLabels, findStringIndex(devNames, toUtf8(settings.audioDevice), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Audio Output Device:", devDd));

    GtkWidget* delaySpin = gtk_spin_button_new_with_range(-10.0, 10.0, 0.05);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(delaySpin), 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(delaySpin), settings.audioDelaySeconds);
    gtk_box_append(GTK_BOX(root), makeRow("Audio Delay (sec):", delaySpin));

    GtkWidget* balScale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -1.0, 1.0, 0.05);
    gtk_range_set_value(GTK_RANGE(balScale), settings.audioBalance);
    gtk_box_append(GTK_BOX(root), makeRow("L/R Stereo Balance:", balScale));

    const std::vector<std::string> chLayouts = {"auto", "stereo", "5.1", "7.1", "mono"};
    GtkWidget* chDd = makeDropdownFromVector(chLayouts, findStringIndex(chLayouts, toUtf8(settings.audioChannelLayout), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Channel Layout:", chDd));

    const std::vector<std::string> rgModes = {"no", "track", "album"};
    GtkWidget* rgDd = makeDropdownFromVector(rgModes, findStringIndex(rgModes, toUtf8(settings.replayGain), 0));
    gtk_box_append(GTK_BOX(root), makeRow("ReplayGain:", rgDd));

    GtkWidget* eqEnable = gtk_check_button_new_with_label("Enable 10-Band Graphic Equalizer");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(eqEnable), settings.equalizerEnabled);
    gtk_box_append(GTK_BOX(root), eqEnable);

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
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Subtitles & Appearance", 520, 420)};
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

    GtkWidget* delaySpin = gtk_spin_button_new_with_range(-30.0, 30.0, 0.1);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(delaySpin), 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(delaySpin), settings.subtitleDelaySeconds);
    gtk_box_append(GTK_BOX(root), makeRow("Subtitle Delay (sec):", delaySpin));

    GtkWidget* fontSpin = gtk_spin_button_new_with_range(16, 96, 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(fontSpin), settings.subtitleStyle.fontSize);
    gtk_box_append(GTK_BOX(root), makeRow("Font Size:", fontSpin));

    GtkWidget* outlineSpin = gtk_spin_button_new_with_range(0, 8, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(outlineSpin), settings.subtitleStyle.borderSize);
    gtk_box_append(GTK_BOX(root), makeRow("Outline Thickness:", outlineSpin));

    const std::vector<std::string> subColors = {"#FFFFD23F", "#FFFFFFFF", "#FFC6F91F", "#FF00E5FF"};
    GtkWidget* colorDd = makeDropdownFromVector(subColors, findStringIndex(subColors, toUtf8(settings.subtitleStyle.colorHex), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Primary Color:", colorDd));

    ModalLoopState st{};
    GtkWidget* loadBtn = gtk_button_new_with_label("Load External Subtitle File...");
    struct ExtCtx { GtkWindow* win; PlaybackController* engine; std::function<void()> cb; };
    auto* ectx = new ExtCtx{scoped.win, &engine, onApplied};
    g_signal_connect_data(loadBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ExtCtx*>(d);
        const std::wstring f = pickSingleFile(c->win, "Select Subtitle File", {"*.srt", "*.ass", "*.ssa", "*.vtt", "*.sub"});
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

    const guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(subDd));
    if (idx == 0) engine.disableSubtitles();
    else if (idx - 1 < subTracks.size()) engine.setSubtitleTrack(subTracks[idx - 1].id);

    settings.subtitleDelaySeconds = gtk_spin_button_get_value(GTK_SPIN_BUTTON(delaySpin));
    engine.setSubtitleDelay(settings.subtitleDelaySeconds);
    settings.subtitleStyle.fontSize = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(fontSpin));
    settings.subtitleStyle.borderSize = gtk_spin_button_get_value(GTK_SPIN_BUTTON(outlineSpin));
    settings.subtitleStyle.colorHex = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(colorDd)));
    engine.setSubtitleStyle(settings.subtitleStyle);
    if (onApplied) onApplied();
}

void showVideoDialog(GtkWindow* parent, PlaybackController& engine, AppSettings& settings,
                     const std::function<void()>& onApplied) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Video Adjustments & Shaders", 540, 520)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    const std::vector<std::string> aspects = {"-1", "16:9", "4:3", "21:9", "1:1"};
    GtkWidget* aspectDd = makeDropdownFromVector(aspects, findStringIndex(aspects, toUtf8(settings.video.aspectOverride), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Aspect Ratio (-1=Auto):", aspectDd));

    auto makeSlider = [&](const char* lbl, int curVal) {
        GtkWidget* s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -100, 100, 1);
        gtk_range_set_value(GTK_RANGE(s), curVal);
        gtk_box_append(GTK_BOX(root), makeRow(lbl, s));
        return s;
    };
    GtkWidget* brS = makeSlider("Brightness:", settings.video.brightness);
    GtkWidget* coS = makeSlider("Contrast:", settings.video.contrast);
    GtkWidget* saS = makeSlider("Saturation:", settings.video.saturation);
    GtkWidget* gaS = makeSlider("Gamma:", settings.video.gamma);
    GtkWidget* huS = makeSlider("Hue:", settings.video.hue);

    const std::vector<std::string> hwModes = {"auto-safe", "vaapi", "nvdec", "vdpau", "no"};
    GtkWidget* hwDd = makeDropdownFromVector(hwModes, findStringIndex(hwModes, toUtf8(settings.video.hwdecMode), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Hardware Decode:", hwDd));

    const std::vector<std::string> scalers = {"spline36", "bilinear", "lanczos", "ewa_lanczos"};
    GtkWidget* scDd = makeDropdownFromVector(scalers, findStringIndex(scalers, toUtf8(settings.video.scaleAlgorithm), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Scaler Filter:", scDd));

    const std::vector<std::string> tones = {"auto", "bt.2390", "reinhard", "mobius", "hable"};
    GtkWidget* tmDd = makeDropdownFromVector(tones, findStringIndex(tones, toUtf8(settings.video.toneMapping), 0));
    gtk_box_append(GTK_BOX(root), makeRow("HDR Tone Mapping:", tmDd));

    GtkWidget* deintChk = gtk_check_button_new_with_label("Enable Deinterlacing");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(deintChk), settings.video.deinterlace);
    gtk_box_append(GTK_BOX(root), deintChk);

    GtkWidget* shaderRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* shaderBtn = gtk_button_new_with_label("Load GLSL Shader...");
    GtkWidget* clearShaderBtn = gtk_button_new_with_label("Clear Shaders");
    GtkWidget* shaderLbl = gtk_label_new(settings.activeShaders.empty() ? "No shaders active" : "Shader active");
    gtk_label_set_xalign(GTK_LABEL(shaderLbl), 0.0f);
    gtk_widget_set_hexpand(shaderLbl, TRUE);
    struct ShaderCtx { GtkWindow* win; AppSettings* settings; PlaybackController* engine; GtkWidget* lbl; };
    auto* sctx = new ShaderCtx{scoped.win, &settings, &engine, shaderLbl};
    g_signal_connect_data(shaderBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ShaderCtx*>(d);
        const std::wstring f = pickSingleFile(c->win, "Select mpv GLSL Hook Shader", {"*.glsl", "*.hook"});
        if (!f.empty()) {
            c->settings->activeShaders = {f};
            c->engine->setShaders(c->settings->activeShaders);
            gtk_label_set_text(GTK_LABEL(c->lbl), toUtf8(std::filesystem::path(f).filename().wstring()).c_str());
        }
    }), sctx, [](gpointer d, GClosure*) { delete static_cast<ShaderCtx*>(d); }, static_cast<GConnectFlags>(0));
    g_signal_connect(clearShaderBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* c = static_cast<ShaderCtx*>(d);
        c->settings->activeShaders.clear();
        c->engine->setShaders({});
        gtk_label_set_text(GTK_LABEL(c->lbl), "No shaders active");
    }), sctx);
    gtk_box_append(GTK_BOX(shaderRow), shaderBtn);
    gtk_box_append(GTK_BOX(shaderRow), clearShaderBtn);
    gtk_box_append(GTK_BOX(shaderRow), shaderLbl);
    gtk_box_append(GTK_BOX(root), shaderRow);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* cancelBtn = gtk_button_new_with_label("Cancel");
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

    settings.video.aspectOverride = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(aspectDd)));
    settings.video.brightness = static_cast<int>(gtk_range_get_value(GTK_RANGE(brS)));
    settings.video.contrast = static_cast<int>(gtk_range_get_value(GTK_RANGE(coS)));
    settings.video.saturation = static_cast<int>(gtk_range_get_value(GTK_RANGE(saS)));
    settings.video.gamma = static_cast<int>(gtk_range_get_value(GTK_RANGE(gaS)));
    settings.video.hue = static_cast<int>(gtk_range_get_value(GTK_RANGE(huS)));
    settings.video.hwdecMode = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(hwDd)));
    settings.video.scaleAlgorithm = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(scDd)));
    settings.video.toneMapping = fromUtf8(dropdownSelectedText(GTK_DROP_DOWN(tmDd)));
    settings.video.deinterlace = gtk_check_button_get_active(GTK_CHECK_BUTTON(deintChk)) != FALSE;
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
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Aurora Media Utilities (FFmpeg)", 560, 340)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 14);
    gtk_widget_set_margin_bottom(root, 14);
    gtk_widget_set_margin_start(root, 14);
    gtk_widget_set_margin_end(root, 14);

    GtkWidget* inEntry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(inEntry), toUtf8(currentSource).c_str());
    gtk_box_append(GTK_BOX(root), makeRow("Input Media:", inEntry));

    const std::vector<std::string> tasks = {
        "Convert to MP4 (H.264 / AAC)",
        "Lossless Remux to MKV",
        "Extract Audio (FLAC)",
        "Extract Audio (AAC .m4a)",
        "Extract Audio (MP3)",
        "Generate 3x3 Contact Sheet (.png)"
    };
    GtkWidget* taskDd = makeDropdownFromVector(tasks, 0);
    gtk_box_append(GTK_BOX(root), makeRow("Task:", taskDd));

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
    struct UtilCtx { GtkWindow* win; GtkWidget* in; GtkWidget* dd; GtkWidget* prog; GtkWidget* lbl; MediaTaskRunner* runner; double dur; };
    UtilCtx uctx{scoped.win, inEntry, taskDd, progress, statusLbl, &runner, durationSec};

    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* runBtn = gtk_button_new_with_label("Start Task");
    gtk_widget_add_css_class(runBtn, "suggested-action");
    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    const auto onRunClicked = +[](GtkButton*, gpointer d) {
        auto* c = static_cast<UtilCtx*>(d);
        if (c->runner->isRunning()) return;
        const guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(c->dd));
        const char* defaultNames[6] = {"output.mp4", "output.mkv", "audio.flac", "audio.m4a", "audio.mp3", "contact_sheet.png"};
        const std::wstring out = pickSaveFile(c->win, "Save Output File", defaultNames[std::min<guint>(idx, 5)]);
        if (out.empty()) return;
        const std::wstring src = trim(fromUtf8(gtk_editable_get_text(GTK_EDITABLE(c->in))));
        if (idx == 5) {
            const VoidResult vr = MediaTaskRunner::generateContactSheet(src, out, 3, 3, 320, true);
            gtk_label_set_text(GTK_LABEL(c->lbl), vr.succeeded() ? "Contact sheet created." : toUtf8(vr.error.userMessage).c_str());
            if (vr.succeeded()) gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(c->prog), 1.0);
            return;
        }
        MediaTaskRequest req;
        req.kind = static_cast<MediaTaskKind>(idx);
        req.inputSource = src;
        req.outputPath = out;
        req.allowOverwrite = true;
        req.expectedDurationSec = c->dur;
        gtk_label_set_text(GTK_LABEL(c->lbl), "Running ffmpeg...");
        c->runner->start(req, [c](const MediaTaskProgress& p) {
            struct Update { UtilCtx* c; MediaTaskProgress p; };
            auto onIdle = +[](gpointer ud) -> gboolean {
                auto* u = static_cast<Update*>(ud);
                gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(u->c->prog), std::clamp(u->p.progressPercent / 100.0, 0.0, 1.0));
                if (u->p.finished) {
                    gtk_label_set_text(GTK_LABEL(u->c->lbl),
                        u->p.error.ok() ? "Completed!" : toUtf8(u->p.error.userMessage).c_str());
                }
                delete u;
                return G_SOURCE_REMOVE;
            };
            g_idle_add(onIdle, new Update{c, p});
        });
    };
    g_signal_connect(runBtn, "clicked", G_CALLBACK(onRunClicked), &uctx);
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), runBtn);
    gtk_box_append(GTK_BOX(bar), closeBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    runner.cancel();
}

void showProfilesPluginsDialog(GtkWindow* parent, AppSettings& settings, PlaybackController& engine,
                               const std::function<void()>& onApplied) {
    ScopedGtkWindow scoped{createThemedDialogWindow(parent, "Playback Profiles & Local Plugins", 540, 420)};
    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);

    ProfileManager pm;
    const auto profiles = pm.listProfiles();
    std::vector<std::string> pNames;
    for (const auto& p : profiles) pNames.push_back(toUtf8(p.name));
    GtkWidget* profDd = makeDropdownFromVector(pNames, findStringIndex(pNames, toUtf8(settings.activeProfile), 0));
    gtk_box_append(GTK_BOX(root), makeRow("Active Profile:", profDd));

    PluginManager plugMgr;
    const auto plugins = plugMgr.discoverPlugins();
    GtkWidget* sw = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sw, TRUE);
    std::ostringstream ss;
    if (plugins.empty()) {
        ss << "No local plugins discovered in ~/.config/AuroraPlayer/plugins.\n";
    } else {
        for (const auto& pl : plugins) {
            ss << toUtf8(pl.name) << " (" << toUtf8(pl.version) << ") - "
               << (pl.enabled ? "Enabled" : "Disabled") << "\n";
        }
    }
    GtkWidget* tv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), ss.str().c_str(), -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), tv);
    gtk_box_append(GTK_BOX(root), sw);

    ModalLoopState st{};
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget* closeBtn = gtk_button_new_with_label("Close");
    GtkWidget* applyBtn = gtk_button_new_with_label("Apply Profile");
    gtk_widget_add_css_class(applyBtn, "suggested-action");
    g_signal_connect(closeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    g_signal_connect(applyBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ModalLoopState*>(d);
        s->accepted = true;
        if (s->loop) g_main_loop_quit(s->loop);
    }), &st);
    gtk_box_append(GTK_BOX(bar), closeBtn);
    gtk_box_append(GTK_BOX(bar), applyBtn);
    gtk_box_append(GTK_BOX(root), bar);

    gtk_window_set_child(scoped.win, root);
    runModalLoop(scoped.win, st);
    if (st.accepted) {
        const guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(profDd));
        if (idx < profiles.size()) {
            pm.applyProfileToSettings(profiles[idx], settings);
            engine.applyVideoAdjustments(settings.video);
            engine.setEqualizer(settings.equalizerBands, settings.equalizerEnabled);
            if (onApplied) onApplied();
        }
    }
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

    const std::filesystem::path logFile = platform::stateDir() / L"aurora.log";
    std::string text = "Log file: " + toUtf8(logFile.wstring()) + "\n\n";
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

}  // namespace aurora::linux_ui
