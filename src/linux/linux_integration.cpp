#include "linux_integration.h"
#include "../platform/platform.h"
#include "../utilities/logger.h"
#include "../utilities/string_utils.h"

#include <gio/gio.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace aurora::linux_ui {
namespace {

constexpr const char* kMprisBusName = "org.mpris.MediaPlayer2.aurora_player";
constexpr const char* kMprisObjectPath = "/org/mpris/MediaPlayer2";

constexpr const char* kMprisIntrospectionXml = R"XML(
<node>
  <interface name='org.mpris.MediaPlayer2'>
    <method name='Raise'/>
    <method name='Quit'/>
    <property name='CanQuit' type='b' access='read'/>
    <property name='CanRaise' type='b' access='read'/>
    <property name='HasTrackList' type='b' access='read'/>
    <property name='Identity' type='s' access='read'/>
    <property name='DesktopEntry' type='s' access='read'/>
    <property name='SupportedUriSchemes' type='as' access='read'/>
    <property name='SupportedMimeTypes' type='as' access='read'/>
  </interface>
  <interface name='org.mpris.MediaPlayer2.Player'>
    <method name='Next'/>
    <method name='Previous'/>
    <method name='Pause'/>
    <method name='PlayPause'/>
    <method name='Stop'/>
    <method name='Play'/>
    <method name='Seek'>
      <arg type='x' name='Offset' direction='in'/>
    </method>
    <method name='SetPosition'>
      <arg type='o' name='TrackId' direction='in'/>
      <arg type='x' name='Position' direction='in'/>
    </method>
    <signal name='Seeked'>
      <arg type='x' name='Position' direction='out'/>
    </signal>
    <property name='PlaybackStatus' type='s' access='read'/>
    <property name='Rate' type='d' access='read'/>
    <property name='Metadata' type='a{sv}' access='read'/>
    <property name='Volume' type='d' access='readwrite'/>
    <property name='Position' type='x' access='read'/>
    <property name='MinimumRate' type='d' access='read'/>
    <property name='MaximumRate' type='d' access='read'/>
    <property name='CanGoNext' type='b' access='read'/>
    <property name='CanGoPrevious' type='b' access='read'/>
    <property name='CanPlay' type='b' access='read'/>
    <property name='CanPause' type='b' access='read'/>
    <property name='CanSeek' type='b' access='read'/>
    <property name='CanControl' type='b' access='read'/>
  </interface>
</node>
)XML";

std::filesystem::path desktopEntryPath() {
    const char* xdgData = std::getenv("XDG_DATA_HOME");
    std::filesystem::path dataHome;
    if (xdgData && *xdgData) {
        dataHome = xdgData;
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        dataHome = std::filesystem::path(home) / ".local" / "share";
    }
    return dataHome / "applications" / "io.github.hazlived.AuroraPlayer.desktop";
}

}  // namespace

struct LinuxIntegration::Impl {
    MprisCallbacks callbacks;
    guint busOwnerId = 0;
    GDBusConnection* conn = nullptr;
    GDBusNodeInfo* nodeInfo = nullptr;
    guint regRootId = 0;
    guint regPlayerId = 0;

    PlaybackState state = PlaybackState::Stopped;
    std::string title = "Aurora";
    std::string artist;
    std::string album;
    std::int64_t durationUs = 0;
    std::int64_t positionUs = 0;
    double volume = 0.8;
    bool canGoNext = false;
    bool canGoPrevious = false;
    bool canSeek = false;

    guint inhibitCookie = 0;
    GtkApplication* inhibitApp = nullptr;
};

namespace {

const char* mprisPlaybackStatus(PlaybackState st) {
    switch (st) {
    case PlaybackState::Playing: return "Playing";
    case PlaybackState::Paused: return "Paused";
    default: return "Stopped";
    }
}

GVariant* buildMetadataVariant(const LinuxIntegration::Impl* impl) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&b, "{sv}", "mpris:trackid",
                          g_variant_new_object_path("/io/github/hazlived/AuroraPlayer/track/0"));
    if (impl->durationUs > 0) {
        g_variant_builder_add(&b, "{sv}", "mpris:length", g_variant_new_int64(impl->durationUs));
    }
    g_variant_builder_add(&b, "{sv}", "xesam:title",
                          g_variant_new_string(impl->title.empty() ? "Aurora" : impl->title.c_str()));
    if (!impl->artist.empty()) {
        const char* arr[] = {impl->artist.c_str(), nullptr};
        g_variant_builder_add(&b, "{sv}", "xesam:artist", g_variant_new_strv(arr, 1));
    }
    if (!impl->album.empty()) {
        g_variant_builder_add(&b, "{sv}", "xesam:album", g_variant_new_string(impl->album.c_str()));
    }
    return g_variant_builder_end(&b);
}

void handleMethodCall(GDBusConnection*, const gchar*, const gchar*, const gchar* ifaceName,
                      const gchar* methodName, GVariant* params, GDBusMethodInvocation* invocation,
                      gpointer userData) {
    auto* impl = static_cast<LinuxIntegration::Impl*>(userData);
    if (!impl) {
        g_dbus_method_invocation_return_value(invocation, nullptr);
        return;
    }

    if (std::string(ifaceName) == "org.mpris.MediaPlayer2") {
        if (std::string(methodName) == "Raise" && impl->callbacks.onRaise) impl->callbacks.onRaise();
        else if (std::string(methodName) == "Quit" && impl->callbacks.onQuit) impl->callbacks.onQuit();
    } else if (std::string(ifaceName) == "org.mpris.MediaPlayer2.Player") {
        const std::string m(methodName);
        if (m == "Play" && impl->callbacks.onPlay) impl->callbacks.onPlay();
        else if (m == "Pause" && impl->callbacks.onPause) impl->callbacks.onPause();
        else if (m == "PlayPause" && impl->callbacks.onPlayPause) impl->callbacks.onPlayPause();
        else if (m == "Stop" && impl->callbacks.onStop) impl->callbacks.onStop();
        else if (m == "Next" && impl->callbacks.onNext) impl->callbacks.onNext();
        else if (m == "Previous" && impl->callbacks.onPrevious) impl->callbacks.onPrevious();
        else if (m == "Seek" && params && impl->callbacks.onSeekRelativeSeconds) {
            gint64 offsetUs = 0;
            g_variant_get(params, "(x)", &offsetUs);
            impl->callbacks.onSeekRelativeSeconds(static_cast<double>(offsetUs) / 1000000.0);
        } else if (m == "SetPosition" && params && impl->callbacks.onSeekAbsoluteSeconds) {
            const gchar* objPath = nullptr;
            gint64 posUs = 0;
            g_variant_get(params, "(&ox)", &objPath, &posUs);
            impl->callbacks.onSeekAbsoluteSeconds(static_cast<double>(posUs) / 1000000.0);
        }
    }
    g_dbus_method_invocation_return_value(invocation, nullptr);
}

GVariant* handleGetProperty(GDBusConnection*, const gchar*, const gchar*, const gchar* ifaceName,
                            const gchar* propName, GError**, gpointer userData) {
    auto* impl = static_cast<LinuxIntegration::Impl*>(userData);
    const std::string iface(ifaceName);
    const std::string prop(propName);

    if (iface == "org.mpris.MediaPlayer2") {
        if (prop == "CanQuit") return g_variant_new_boolean(TRUE);
        if (prop == "CanRaise") return g_variant_new_boolean(TRUE);
        if (prop == "HasTrackList") return g_variant_new_boolean(FALSE);
        if (prop == "Identity") return g_variant_new_string("Aurora");
        if (prop == "DesktopEntry") return g_variant_new_string("io.github.hazlived.AuroraPlayer");
        if (prop == "SupportedUriSchemes") {
            const char* schemes[] = {"file", "http", "https", "rtsp", "rtmp", "udp", nullptr};
            return g_variant_new_strv(schemes, -1);
        }
        if (prop == "SupportedMimeTypes") {
            const char* mimes[] = {
                "video/mp4", "video/x-matroska", "video/webm", "video/avi",
                "audio/mpeg", "audio/flac", "audio/ogg", "audio/opus", "audio/wav", nullptr
            };
            return g_variant_new_strv(mimes, -1);
        }
    } else if (iface == "org.mpris.MediaPlayer2.Player") {
        if (prop == "PlaybackStatus") return g_variant_new_string(mprisPlaybackStatus(impl->state));
        if (prop == "Rate" || prop == "MinimumRate" || prop == "MaximumRate") return g_variant_new_double(1.0);
        if (prop == "Metadata") return buildMetadataVariant(impl);
        if (prop == "Volume") return g_variant_new_double(impl->volume);
        if (prop == "Position") {
            const double posSec = impl->callbacks.getPositionSeconds
                ? impl->callbacks.getPositionSeconds()
                : (static_cast<double>(impl->positionUs) / 1000000.0);
            return g_variant_new_int64(static_cast<gint64>(std::llround(std::max(0.0, posSec) * 1000000.0)));
        }
        if (prop == "CanGoNext") return g_variant_new_boolean(impl->canGoNext ? TRUE : FALSE);
        if (prop == "CanGoPrevious") return g_variant_new_boolean(impl->canGoPrevious ? TRUE : FALSE);
        if (prop == "CanPlay" || prop == "CanPause" || prop == "CanControl") return g_variant_new_boolean(TRUE);
        if (prop == "CanSeek") return g_variant_new_boolean(impl->canSeek ? TRUE : FALSE);
    }
    return nullptr;
}

gboolean handleSetProperty(GDBusConnection*, const gchar*, const gchar*, const gchar* ifaceName,
                           const gchar* propName, GVariant* value, GError**, gpointer userData) {
    auto* impl = static_cast<LinuxIntegration::Impl*>(userData);
    if (std::string(ifaceName) == "org.mpris.MediaPlayer2.Player" && std::string(propName) == "Volume") {
        const double v = std::clamp(g_variant_get_double(value), 0.0, 2.0);
        impl->volume = v;
        if (impl->callbacks.onSetVolumeNormalized) impl->callbacks.onSetVolumeNormalized(v);
        return TRUE;
    }
    return FALSE;
}

const GDBusInterfaceVTable kInterfaceVTable = {
    handleMethodCall,
    handleGetProperty,
    handleSetProperty,
    {nullptr}
};

void onBusAcquired(GDBusConnection* conn, const gchar*, gpointer userData) {
    auto* impl = static_cast<LinuxIntegration::Impl*>(userData);
    impl->conn = conn;
    if (!impl->nodeInfo || !impl->nodeInfo->interfaces || !impl->nodeInfo->interfaces[0] || !impl->nodeInfo->interfaces[1]) {
        return;
    }
    GError* err = nullptr;
    impl->regRootId = g_dbus_connection_register_object(
        conn, kMprisObjectPath, impl->nodeInfo->interfaces[0], &kInterfaceVTable, impl, nullptr, &err);
    if (err) {
        Logger::warn(L"MPRIS2 root object registration failed: " + fromUtf8(err->message));
        g_clear_error(&err);
    }
    impl->regPlayerId = g_dbus_connection_register_object(
        conn, kMprisObjectPath, impl->nodeInfo->interfaces[1], &kInterfaceVTable, impl, nullptr, &err);
    if (err) {
        Logger::warn(L"MPRIS2 player object registration failed: " + fromUtf8(err->message));
        g_clear_error(&err);
    }
}

}  // namespace

LinuxIntegration::~LinuxIntegration() {
    stopMpris();
    delete impl_;
    impl_ = nullptr;
}

void LinuxIntegration::startMpris(MprisCallbacks callbacks) {
    if (impl_) stopMpris();
    impl_ = new Impl();
    impl_->callbacks = std::move(callbacks);

    GError* err = nullptr;
    impl_->nodeInfo = g_dbus_node_info_new_for_xml(kMprisIntrospectionXml, &err);
    if (err) {
        Logger::warn(L"MPRIS2 XML parse error: " + fromUtf8(err->message));
        g_clear_error(&err);
        return;
    }

    impl_->busOwnerId = g_bus_own_name(
        G_BUS_TYPE_SESSION,
        kMprisBusName,
        G_BUS_NAME_OWNER_FLAGS_NONE,
        onBusAcquired,
        nullptr,
        nullptr,
        impl_,
        nullptr);
}

void LinuxIntegration::stopMpris() {
    if (!impl_) return;
    if (impl_->inhibitCookie != 0 && impl_->inhibitApp) {
        gtk_application_uninhibit(impl_->inhibitApp, impl_->inhibitCookie);
        impl_->inhibitCookie = 0;
        impl_->inhibitApp = nullptr;
    }
    if (impl_->conn) {
        if (impl_->regRootId) g_dbus_connection_unregister_object(impl_->conn, impl_->regRootId);
        if (impl_->regPlayerId) g_dbus_connection_unregister_object(impl_->conn, impl_->regPlayerId);
        impl_->regRootId = 0;
        impl_->regPlayerId = 0;
        impl_->conn = nullptr;
    }
    if (impl_->busOwnerId) {
        g_bus_unown_name(impl_->busOwnerId);
        impl_->busOwnerId = 0;
    }
    if (impl_->nodeInfo) {
        g_dbus_node_info_unref(impl_->nodeInfo);
        impl_->nodeInfo = nullptr;
    }
}

void LinuxIntegration::updateMprisState(PlaybackState state, const std::wstring& title, const std::wstring& artist,
                                        const std::wstring& album, double durationSeconds, double positionSeconds,
                                        double volumeNormalized, bool canGoNext, bool canGoPrevious, bool canSeek) {
    if (!impl_) return;
    impl_->state = state;
    impl_->title = toUtf8(title.empty() ? L"Aurora" : title);
    impl_->artist = toUtf8(artist);
    impl_->album = toUtf8(album);
    impl_->durationUs = static_cast<std::int64_t>(std::llround(std::max(0.0, durationSeconds) * 1000000.0));
    impl_->positionUs = static_cast<std::int64_t>(std::llround(std::max(0.0, positionSeconds) * 1000000.0));
    impl_->volume = std::clamp(volumeNormalized, 0.0, 2.0);
    impl_->canGoNext = canGoNext;
    impl_->canGoPrevious = canGoPrevious;
    impl_->canSeek = canSeek;

    if (!impl_->conn) return;
    GVariantBuilder changed;
    g_variant_builder_init(&changed, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&changed, "{sv}", "PlaybackStatus", g_variant_new_string(mprisPlaybackStatus(state)));
    g_variant_builder_add(&changed, "{sv}", "Metadata", buildMetadataVariant(impl_));
    g_variant_builder_add(&changed, "{sv}", "Volume", g_variant_new_double(impl_->volume));
    g_variant_builder_add(&changed, "{sv}", "CanGoNext", g_variant_new_boolean(canGoNext ? TRUE : FALSE));
    g_variant_builder_add(&changed, "{sv}", "CanGoPrevious", g_variant_new_boolean(canGoPrevious ? TRUE : FALSE));
    g_variant_builder_add(&changed, "{sv}", "CanSeek", g_variant_new_boolean(canSeek ? TRUE : FALSE));

    GVariantBuilder invalidated;
    g_variant_builder_init(&invalidated, G_VARIANT_TYPE("as"));

    g_dbus_connection_emit_signal(
        impl_->conn, nullptr, kMprisObjectPath, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        g_variant_new("(sa{sv}as)", "org.mpris.MediaPlayer2.Player", &changed, &invalidated), nullptr);
}

void LinuxIntegration::notifySeeked(double positionSeconds) {
    if (!impl_ || !impl_->conn) return;
    const gint64 posUs = static_cast<gint64>(std::llround(std::max(0.0, positionSeconds) * 1000000.0));
    g_dbus_connection_emit_signal(
        impl_->conn, nullptr, kMprisObjectPath, "org.mpris.MediaPlayer2.Player", "Seeked",
        g_variant_new("(x)", posUs), nullptr);
}

void LinuxIntegration::updateSleepInhibit(GtkApplication* app, GtkWindow* window, bool inhibit) {
    if (!impl_) impl_ = new Impl();
    if (!app) return;
    if (inhibit && impl_->inhibitCookie == 0) {
        impl_->inhibitApp = app;
        impl_->inhibitCookie = gtk_application_inhibit(
            app, window, GTK_APPLICATION_INHIBIT_IDLE, "Playing media in Aurora");
    } else if (!inhibit && impl_->inhibitCookie != 0 && impl_->inhibitApp) {
        gtk_application_uninhibit(impl_->inhibitApp, impl_->inhibitCookie);
        impl_->inhibitCookie = 0;
        impl_->inhibitApp = nullptr;
    }
}

VoidResult LinuxIntegration::installUserDesktopEntry() {
    const std::filesystem::path p = desktopEntryPath();
    if (p.empty()) {
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Cannot determine XDG applications directory."));
    }
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    const std::string exeUtf8 = toUtf8(pathToWide(platform::executablePath()));

    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) {
        return VoidResult::failure(makeError(MediaErrorCode::AccessDenied, L"Could not write .desktop entry."));
    }
    out << "[Desktop Entry]\n"
        << "Type=Application\n"
        << "Name=Aurora\n"
        << "Comment=Fast, lightweight libmpv media player\n"
        << "Exec=" << exeUtf8 << " %U\n"
        << "Icon=aurora-player\n"
        << "Terminal=false\n"
        << "Categories=AudioVideo;Video;Player;\n"
        << "MimeType=video/mp4;video/x-matroska;video/webm;video/x-msvideo;audio/mpeg;audio/flac;audio/ogg;audio/opus;audio/x-wav;application/x-mpegURL;\n";
    out.close();
    return VoidResult::success();
}

VoidResult LinuxIntegration::removeUserDesktopEntry() {
    const std::filesystem::path p = desktopEntryPath();
    std::error_code ec;
    std::filesystem::remove(p, ec);
    return VoidResult::success();
}

bool LinuxIntegration::isUserDesktopEntryInstalled() {
    std::error_code ec;
    return std::filesystem::exists(desktopEntryPath(), ec);
}

}  // namespace aurora::linux_ui
