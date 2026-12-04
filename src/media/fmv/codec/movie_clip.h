// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A disc movie read as silent pictures at any time of it, for a screen that shows a part of a movie behind
// something else (the veil credits' backgrounds). The movie player itself plays a whole movie on the whole screen
// and blocks; this reads one frame when asked and plays no sound. Every frame of a disc movie is a picture of its
// own, so a part starts anywhere: the reader finds the frame's first sector near where 15 frames a second at ten
// sectors a frame put it.

#include "media/fmv/codec/mdec_decoder.h"
#include "media/fmv/codec/str_stream.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace sh::fmv {

inline constexpr float kMovieFramesPerSecond = 15.0f;

class MovieClip {
public:
    // `reader` gives sector `index` of the movie's `sector_count` sectors.
    MovieClip(std::uint32_t sector_count, StrStream::SectorReader reader);

    // Makes the frame shown `seconds` into the movie the current picture. Going on from the last one costs the
    // frames between; going back or far ahead looks the place up. False when the movie has no such frame (the
    // picture read last stays).
    bool seek(float seconds);

    // The current picture: packed RGB24, top row first. Empty before the first good seek.
    const std::vector<std::uint8_t>& rgb() const { return rgb_; }
    int width() const { return width_; }
    int height() const { return height_; }
    // The number of the current frame (from 1), 0 before the first.
    std::uint32_t frame() const { return number_; }

private:
    bool open_at(std::uint32_t target);

    std::uint32_t count_;
    StrStream::SectorReader read_;
    std::unique_ptr<StrStream> stream_;
    StrFrame frame_;
    MdecDecoder decoder_;
    std::vector<std::uint8_t> rgb_;
    int width_ = 0, height_ = 0;
    std::uint32_t number_ = 0;
    bool ended_ = false;
};

// The seconds a disc movie of `sectors` sectors lasts.
float movie_seconds(std::uint32_t sectors);

}  // namespace sh::fmv
