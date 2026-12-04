// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/fmv/codec/movie_clip.h"

#include "media/fmv/codec/movie_sound.h"

#include <algorithm>
#include <utility>

namespace sh::fmv {

namespace {

constexpr std::uint32_t kSectorsPerFrame = 10;  // the console's drive: 150 sectors a second
constexpr std::uint32_t kSeekBack = 2 * kSectorsPerFrame;
// A frame this far ahead of the current one is looked up instead of read up to.
constexpr std::uint32_t kReadAheadFrames = 30;
constexpr std::uint8_t kSubmodeSound = 0x04;

std::uint32_t u16_at(const std::uint8_t* p) { return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8; }
std::uint32_t u32_at(const std::uint8_t* p) { return u16_at(p) | u16_at(p + 2) << 16; }

}  // namespace

MovieClip::MovieClip(std::uint32_t sector_count, StrStream::SectorReader reader)
    : count_(sector_count), read_(std::move(reader)) {}

// Starts the stream on the first sector of a frame at or before `target`.
bool MovieClip::open_at(std::uint32_t target) {
    stream_.reset();
    ended_ = false;
    if (!read_ || count_ == 0) {
        return false;
    }
    std::uint32_t guess = (target - 1) * kSectorsPerFrame;
    guess = guess > kSeekBack ? guess - kSeekBack : 0;
    guess = std::min(guess, count_ - 1);
    std::uint8_t sector[kMovieSectorBytes];
    for (int attempt = 0; attempt < 8; ++attempt) {
        bool found = false;
        std::uint32_t at = guess;
        for (; at < count_ && at < guess + 8 * kSectorsPerFrame; ++at) {
            if (!read_(at, sector)) {
                return false;
            }
            const std::uint8_t* header = sector + 8;
            if ((sector[2] & kSubmodeSound) != 0 || u16_at(header) != 0x0160 || u16_at(header + 2) != 0x8001 ||
                u16_at(header + 4) != 0) {
                continue;
            }
            found = true;
            break;
        }
        // Past the frame (a movie with fewer sectors a frame), or no frame start here: further back.
        if ((!found || u32_at(sector + 8 + 8) > target) && guess > 0) {
            guess = guess > 4 * kSectorsPerFrame ? guess - 4 * kSectorsPerFrame : 0;
            continue;
        }
        if (!found) {
            return false;
        }
        const std::uint32_t first = at;
        stream_ = std::make_unique<StrStream>(count_ - first, [this, first](std::uint32_t index, std::uint8_t* dst) {
            return read_(first + index, dst);
        });
        return true;
    }
    return false;
}

bool MovieClip::seek(float seconds) {
    const auto target = static_cast<std::uint32_t>(std::max(seconds, 0.0f) * kMovieFramesPerSecond) + 1;
    if (target == number_ && !rgb_.empty()) {
        return true;
    }
    if (stream_ == nullptr || ended_ || target < number_ || target > number_ + kReadAheadFrames) {
        if (!open_at(target)) {
            return false;
        }
    }
    for (;;) {
        const StrStream::Status status = stream_->next(frame_);
        if (status != StrStream::Status::Frame) {
            ended_ = true;
            return false;
        }
        if (frame_.number < target) {
            continue;
        }
        if (frame_.width <= 0 || frame_.height <= 0 || frame_.width > 1024 || frame_.height > 1024) {
            ended_ = true;
            return false;
        }
        const std::size_t bytes = static_cast<std::size_t>(frame_.width) * static_cast<std::size_t>(frame_.height) * 3;
        if (rgb_.size() != bytes) {
            rgb_.assign(bytes, 0);
        }
        width_ = frame_.width;
        height_ = frame_.height;
        number_ = frame_.number;
        // A frame the decoder refuses keeps the picture before it, as the player does.
        decoder_.decode(frame_.bitstream, frame_.width, frame_.height, rgb_.data());
        return true;
    }
}

float movie_seconds(std::uint32_t sectors) {
    return static_cast<float>(sectors / kSectorsPerFrame) / kMovieFramesPerSecond;
}

}  // namespace sh::fmv
