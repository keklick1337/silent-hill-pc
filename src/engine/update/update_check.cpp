// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/update/update_check.h"

#include <charconv>
#include <utility>

#include "engine/log/sh_log.h"
#include "formats/common/json.h"

namespace sh::update {

namespace {

// A component of at most 9 digits, so the number fits an int.
bool take_number(std::string_view& text, int& out) {
    std::size_t n = 0;
    while (n < text.size() && n < 10 && text[n] >= '0' && text[n] <= '9') {
        ++n;
    }
    if (n == 0 || n > 9) {
        return false;
    }
    std::from_chars(text.data(), text.data() + n, out);
    text.remove_prefix(n);
    return true;
}

}  // namespace

std::optional<Version> parse_version(std::string_view text) {
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) {
        text.remove_prefix(1);
    }
    Version v;
    int* parts[] = {&v.major, &v.minor, &v.patch};
    for (int i = 0; i < 3; ++i) {
        if (i > 0) {
            if (text.empty() || text.front() != '.') {
                return std::nullopt;
            }
            text.remove_prefix(1);
        }
        if (!take_number(text, *parts[i])) {
            return std::nullopt;
        }
    }
    if (!text.empty()) {
        return std::nullopt;
    }
    return v;
}

bool is_newer(const Version& candidate, const Version& current) {
    if (candidate.major != current.major) return candidate.major > current.major;
    if (candidate.minor != current.minor) return candidate.minor > current.minor;
    return candidate.patch > current.patch;
}

std::string to_string(const Version& version) {
    return std::to_string(version.major) + "." + std::to_string(version.minor) + "." + std::to_string(version.patch);
}

Result<Release> parse_release(std::string_view json) {
    using R = Result<Release>;
    Result<sh::json::Value> parsed = sh::json::parse(json);
    if (!parsed) {
        return R::fail("not JSON: " + parsed.error());
    }
    const sh::json::Value& root = parsed.value();
    if (!root.is_object()) {
        return R::fail("not a JSON object");
    }
    const sh::json::Value* tag = root.find("tag_name");
    const sh::json::Value* url = root.find("html_url");
    if (tag == nullptr || !tag->is_string()) {
        return R::fail("no tag_name");
    }
    if (url == nullptr || !url->is_string()) {
        return R::fail("no html_url");
    }
    const std::optional<Version> version = parse_version(tag->string());
    if (!version) {
        return R::fail("tag_name \"" + tag->string() + "\" is not a version");
    }
    // The page is opened in the player's browser: only a release page of the project itself.
    if (url->string().size() <= kReleasePagePrefix.size() || url->string().rfind(kReleasePagePrefix, 0) != 0) {
        return R::fail("html_url \"" + url->string() + "\" is not a release page of the project");
    }
    return R::ok(Release{tag->string(), url->string(), *version});
}

std::string user_agent(std::string_view version) { return "SilentHillPC/" + std::string(version); }

Outcome evaluate(const Fetched& fetched, const Version& current) {
    Outcome out;
    if (!fetched.ok) {
        out.line = "no answer (" + (fetched.error.empty() ? std::string("unknown error") : fetched.error) + ")";
        return out;
    }
    if (fetched.status != 200) {
        out.line = "HTTP status " + std::to_string(fetched.status);
        return out;
    }
    Result<Release> release = parse_release(fetched.body);
    if (!release) {
        out.line = "unexpected answer: " + release.error();
        return out;
    }
    out.release = std::move(release.value());
    if (is_newer(out.release.version, current)) {
        out.kind = Outcome::Kind::Newer;
        out.line = "version " + to_string(out.release.version) + " (" + out.release.tag + ") is available, this is " +
                   to_string(current) + ": " + out.release.url;
    } else {
        out.kind = Outcome::Kind::NotNewer;
        out.line = "the latest release is " + out.release.tag + ", this is " + to_string(current) + ": up to date";
    }
    return out;
}

bool UpdateCheck::start(std::unique_ptr<Fetcher> fetcher, Version current, std::string url) {
    if (started_ || fetcher == nullptr) {
        return false;
    }
    started_ = true;
    fetcher_ = std::move(fetcher);
    thread_ = std::thread([this, current, url = std::move(url)]() { run(current, url); });
    return true;
}

void UpdateCheck::run(Version current, std::string url) {
    const Fetched fetched = fetcher_->get(url, user_agent(to_string(current)), kTimeoutMs);
    if (stopping_.load(std::memory_order_acquire)) {
        return;
    }
    Outcome outcome = evaluate(fetched, current);
    SH_LOG_INFO(GAME, "[UPDATE] %s", outcome.line.c_str());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        line_ = std::move(outcome.line);
        if (outcome.kind == Outcome::Kind::Newer) {
            newer_ = std::move(outcome.release);
        }
    }
    finished_.store(true, std::memory_order_release);
}

std::optional<Release> UpdateCheck::take_newer() {
    if (!finished()) {
        return std::nullopt;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::optional<Release> out = std::move(newer_);
    newer_.reset();
    return out;
}

std::string UpdateCheck::line() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return line_;
}

void UpdateCheck::stop() {
    if (!thread_.joinable()) {
        return;
    }
    stopping_.store(true, std::memory_order_release);
    fetcher_->cancel();
    thread_.join();
}

UpdateCheck& update_check() {
    static UpdateCheck check;
    return check;
}

}  // namespace sh::update
