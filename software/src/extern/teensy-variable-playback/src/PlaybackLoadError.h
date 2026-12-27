#pragma once

#include <cstdint>

namespace newdigate {

enum class PlaybackLoadError : uint8_t {
    None, NoRam, NoFile, FileIO, BadWav
};

inline const char* playbackLoadErrorLabel(PlaybackLoadError error) {
    switch (error) {
        case PlaybackLoadError::NoRam: return "No RAM";
        case PlaybackLoadError::NoFile: return "No File";
        case PlaybackLoadError::FileIO: return "SD Err";
        case PlaybackLoadError::BadWav: return "Bad WAV";
        default: return nullptr;
    }
}

} // namespace newdigate
