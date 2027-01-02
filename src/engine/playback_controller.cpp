#include "playback_controller.h"

namespace aurora {

PlaybackController::PlaybackController(std::unique_ptr<IPlaybackEngine> engine) : engine_(std::move(engine)) {}

PlaybackResult PlaybackController::initialize(void* videoWindow, void* eventWindow) {
    return engine_->initialize(videoWindow, eventWindow);
}
PlaybackResult PlaybackController::initializeHost(const EngineRenderHost& host) {
    return engine_->initializeHost(host);
}
PlaybackResult PlaybackController::initializeOpenGl(const std::function<void*(const char*)>& getProcAddress) {
    return engine_->initializeOpenGl(getProcAddress);
}
void PlaybackController::releaseOpenGl() { engine_->releaseOpenGl(); }
PlaybackResult PlaybackController::renderOpenGlFrame(int fboId, int width, int height, bool flipY) {
    return engine_->renderOpenGlFrame(fboId, width, height, flipY);
}
PlaybackResult PlaybackController::openMedia(const MediaSource& source) { return engine_->openMedia(source); }
void PlaybackController::closeMedia() { engine_->closeMedia(); }
PlaybackResult PlaybackController::play() { return engine_->play(); }
PlaybackResult PlaybackController::pause() { return engine_->pause(); }
PlaybackResult PlaybackController::stop() { return engine_->stop(); }
PlaybackResult PlaybackController::seek(double seconds) { return engine_->seek(seconds); }
PlaybackResult PlaybackController::frameStepForward() { return engine_->frameStepForward(); }
PlaybackResult PlaybackController::frameStepBackward() { return engine_->frameStepBackward(); }
PlaybackResult PlaybackController::setVolume(double volume) { return engine_->setVolume(volume); }
PlaybackResult PlaybackController::setPlaybackRate(double rate) { return engine_->setPlaybackRate(rate); }
PlaybackState PlaybackController::state() const { return engine_->state(); }
MediaInfo PlaybackController::mediaInfo() const { return engine_->mediaInfo(); }
MediaError PlaybackController::lastError() const { return engine_->lastError(); }
PlaybackStats PlaybackController::playbackStats() const { return engine_->playbackStats(); }
void PlaybackController::handleEvent(PlaybackEvent event, PlatformStatus result) { engine_->handleEvent(event, result); }
void PlaybackController::updateVideo(bool forceRedraw) { engine_->updateVideo(forceRedraw); }
void PlaybackController::shutdown() { if (engine_) engine_->shutdown(); }

std::vector<TrackInfo> PlaybackController::tracks() const { return engine_->tracks(); }
std::vector<ChapterInfo> PlaybackController::chapters() const { return engine_->chapters(); }
PlaybackResult PlaybackController::setAudioTrack(std::int64_t trackId) { return engine_->setAudioTrack(trackId); }
PlaybackResult PlaybackController::setSubtitleTrack(std::int64_t trackId) { return engine_->setSubtitleTrack(trackId); }
PlaybackResult PlaybackController::disableSubtitles() { return engine_->disableSubtitles(); }
PlaybackResult PlaybackController::addExternalAudio(const std::wstring& path) { return engine_->addExternalAudio(path); }
PlaybackResult PlaybackController::addExternalSubtitle(const std::wstring& path) { return engine_->addExternalSubtitle(path); }
PlaybackResult PlaybackController::jumpToChapter(int chapterIndex) { return engine_->jumpToChapter(chapterIndex); }

std::vector<AudioDeviceInfo> PlaybackController::audioDevices() const { return engine_->audioDevices(); }
PlaybackResult PlaybackController::setAudioDevice(const std::wstring& deviceName) { return engine_->setAudioDevice(deviceName); }
PlaybackResult PlaybackController::setAudioDelay(double seconds) { return engine_->setAudioDelay(seconds); }
PlaybackResult PlaybackController::setAudioBalance(double balance) { return engine_->setAudioBalance(balance); }
PlaybackResult PlaybackController::setEqualizer(const std::array<double, 10>& bandGainsDb, bool enabled) {
    return engine_->setEqualizer(bandGainsDb, enabled);
}
PlaybackResult PlaybackController::setAudioChannelLayout(const std::wstring& layout) { return engine_->setAudioChannelLayout(layout); }
PlaybackResult PlaybackController::setAudioPassthrough(const std::wstring& codecs) { return engine_->setAudioPassthrough(codecs); }
PlaybackResult PlaybackController::setReplayGain(const std::wstring& mode) { return engine_->setReplayGain(mode); }

PlaybackResult PlaybackController::setSubtitleDelay(double seconds) { return engine_->setSubtitleDelay(seconds); }
PlaybackResult PlaybackController::setSubtitleStyle(const SubtitleStyle& style) { return engine_->setSubtitleStyle(style); }

PlaybackResult PlaybackController::applyVideoAdjustments(const VideoAdjustments& adj) { return engine_->applyVideoAdjustments(adj); }
std::wstring PlaybackController::currentHardwareDecoder() const { return engine_->currentHardwareDecoder(); }
PlaybackResult PlaybackController::setShaders(const std::vector<std::wstring>& shaderPaths) { return engine_->setShaders(shaderPaths); }
PlaybackResult PlaybackController::takeScreenshot(const std::wstring& outputFilePath) { return engine_->takeScreenshot(outputFilePath); }
PlaybackResult PlaybackController::showOsdMessage(const std::wstring& text, int durationMs) { return engine_->showOsdMessage(text, durationMs); }

PlaybackResult PlaybackController::configureNetwork(int cacheMs, int timeoutSeconds, const std::wstring& proxy,
                                                  const std::wstring& userAgent, const std::wstring& referrer) {
    return engine_->configureNetwork(cacheMs, timeoutSeconds, proxy, userAgent, referrer);
}

PlaybackResult PlaybackController::setSafeProperty(const std::wstring& name, const std::wstring& value) {
    return engine_->setSafeProperty(name, value);
}
std::wstring PlaybackController::getSafeProperty(const std::wstring& name) const {
    return engine_->getSafeProperty(name);
}

}  // namespace aurora
