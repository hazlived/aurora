#include "linux_window.h"
#include "../settings/settings_store.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <gtk/gtk.h>
#include <algorithm>
#include <clocale>
#include <cstdio>
#include <locale>
#include <memory>
#include <string>
#include <vector>

namespace {

struct AppContext {
    std::unique_ptr<aurora::linux_ui::LinuxWindow> mainWindow;
};

void ensureMpvLocale() {
    // Use UTF-8 ctype so std::filesystem::path supports non-ASCII filenames even when LANG=C,
    // while keeping LC_NUMERIC="C" required by libmpv.
    if (!std::setlocale(LC_CTYPE, "C.UTF-8")) {
        if (!std::setlocale(LC_CTYPE, "en_US.UTF-8")) {
            std::setlocale(LC_CTYPE, "");
        }
    }
    try {
        std::locale::global(std::locale(std::locale::classic(), "C.UTF-8", std::locale::ctype));
    } catch (...) {
        try {
            std::locale::global(std::locale(std::locale::classic(), "", std::locale::ctype));
        } catch (...) {}
    }
    std::setlocale(LC_NUMERIC, "C");
}

aurora::linux_ui::LinuxWindow* ensureMainWindow(GtkApplication* app, AppContext* ctx) {
    ensureMpvLocale();
    if (!ctx->mainWindow) {
        ctx->mainWindow = std::make_unique<aurora::linux_ui::LinuxWindow>(app);
        if (!ctx->mainWindow->create()) {
            ctx->mainWindow.reset();
            return nullptr;
        }
    }
    ctx->mainWindow->present();
    return ctx->mainWindow.get();
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--version" || std::string(argv[i]) == "-v") {
            std::printf("Aurora Player %s (Linux GTK4)\n", aurora::toUtf8(AURORA_VERSION_STRING).c_str());
            return 0;
        }
    }
    ensureMpvLocale();
    aurora::Logger::initialize();
    const aurora::AppSettings bootSettings = aurora::SettingsStore().load();
    aurora::Logger::setLevel(bootSettings.logLevel);
    aurora::Logger::info(L"Starting Aurora Player (Linux GTK4)");

    GApplicationFlags flags = G_APPLICATION_HANDLES_OPEN;
    if (!bootSettings.singleInstance) {
        flags = static_cast<GApplicationFlags>(flags | G_APPLICATION_NON_UNIQUE);
    }

    GtkApplication* app = gtk_application_new("io.github.hazlived.AuroraPlayer", flags);
    const GOptionEntry cliOptions[] = {
        {"version", 'v', 0, G_OPTION_ARG_NONE, nullptr, "Show Aurora Player version and exit", nullptr},
        {nullptr, 0, 0, G_OPTION_ARG_NONE, nullptr, nullptr, nullptr}
    };
    g_application_add_main_option_entries(G_APPLICATION(app), cliOptions);

    g_signal_connect(app, "handle-local-options", G_CALLBACK(+[](GApplication*, GVariantDict* opts, gpointer) -> gint {
        if (opts && g_variant_dict_contains(opts, "version")) {
            std::printf("Aurora Player %s (Linux GTK4)\n", aurora::toUtf8(AURORA_VERSION_STRING).c_str());
            return 0;
        }
        return -1;
    }), nullptr);

    AppContext ctx;
    g_signal_connect(app, "activate", G_CALLBACK(+[](GtkApplication* a, gpointer userData) {
        ensureMainWindow(a, static_cast<AppContext*>(userData));
    }), &ctx);

    g_signal_connect(app, "open", G_CALLBACK(+[](GtkApplication* a, GFile** files, gint nFiles, const gchar*, gpointer userData) {
        auto* win = ensureMainWindow(a, static_cast<AppContext*>(userData));
        if (!win) return;
        std::vector<std::wstring> sources;
        sources.reserve(static_cast<size_t>(std::max(0, nFiles)));
        for (gint i = 0; i < nFiles; ++i) {
            if (!files[i]) continue;
            if (char* p = g_file_get_path(files[i])) {
                sources.push_back(aurora::fromUtf8(p));
                g_free(p);
            } else if (char* uri = g_file_get_uri(files[i])) {
                sources.push_back(aurora::fromUtf8(uri));
                g_free(uri);
            }
        }
        if (!sources.empty()) win->openSources(sources);
    }), &ctx);

    g_signal_connect(app, "shutdown", G_CALLBACK(+[](GtkApplication*, gpointer userData) {
        static_cast<AppContext*>(userData)->mainWindow.reset();
    }), &ctx);

    const int status = g_application_run(G_APPLICATION(app), argc, argv);
    ctx.mainWindow.reset();
    g_object_unref(app);
    return status;
}
