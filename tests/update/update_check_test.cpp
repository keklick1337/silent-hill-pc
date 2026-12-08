// The update check (engine/update/update_check.h): the version order, the fields of a release answer, what each kind
// of answer comes to, and the thread: it reports once, and stopping it cancels a request under way.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "engine/update/update_check.h"

#include "framework/sh_test.h"

namespace up = sh::update;

namespace {

constexpr up::Version kCurrent{1, 4, 3};

std::string answer(const std::string& tag, const std::string& url) {
    return "{\"url\":\"https://api.github.com/x\",\"tag_name\":\"" + tag + "\",\"html_url\":\"" + url +
           "\",\"draft\":false,\"prerelease\":false,\"assets\":[]}";
}

const std::string kPage = "https://github.com/keklick1337/silent-hill-pc/releases/tag/";

up::Fetched ok(const std::string& body, int status = 200) {
    up::Fetched f;
    f.ok = true;
    f.status = status;
    f.body = body;
    return f;
}

// Answers with `fetched`, or, when `block` is set, waits until it is cancelled.
class FakeFetcher final : public up::Fetcher {
public:
    explicit FakeFetcher(up::Fetched fetched, bool block = false) : fetched_(std::move(fetched)), block_(block) {}
    up::Fetched get(const std::string& url, const std::string& user_agent, int timeout_ms) override {
        seen_url = url;
        seen_agent = user_agent;
        seen_timeout = timeout_ms;
        if (block_) {
            std::unique_lock<std::mutex> lock(mutex_);
            waiting = true;
            cv_.wait(lock, [this] { return cancelled_; });
            up::Fetched f;
            f.error = "cancelled";
            return f;
        }
        return fetched_;
    }
    void cancel() override {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelled_ = true;
        cv_.notify_all();
    }
    std::string seen_url, seen_agent;
    int seen_timeout = 0;
    std::atomic<bool> waiting{false};

private:
    up::Fetched fetched_;
    bool block_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool cancelled_ = false;
};

bool wait_finished(const up::UpdateCheck& check) {
    for (int i = 0; i < 500 && !check.finished(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return check.finished();
}

}  // namespace

SH_TEST(update_version_parses_three_numbers_with_an_optional_v) {
    SH_CHECK((up::parse_version("v1.4.3") == up::Version{1, 4, 3}));
    SH_CHECK((up::parse_version("1.4.10") == up::Version{1, 4, 10}));
    SH_CHECK((up::parse_version("V2.0.0") == up::Version{2, 0, 0}));
    SH_CHECK(!up::parse_version(""));
    SH_CHECK(!up::parse_version("v"));
    SH_CHECK(!up::parse_version("1.4"));
    SH_CHECK(!up::parse_version("1.4.3.1"));
    SH_CHECK(!up::parse_version("1.4.3-rc1"));
    SH_CHECK(!up::parse_version("1..3"));
    SH_CHECK(!up::parse_version(" 1.4.3"));
    SH_CHECK(!up::parse_version("1.4.x"));
    SH_CHECK(!up::parse_version("1.4.12345678901"));
}

SH_TEST(update_versions_compare_by_number) {
    SH_CHECK(up::is_newer({1, 4, 10}, {1, 4, 9}));
    SH_CHECK(!up::is_newer({1, 4, 9}, {1, 4, 10}));
    SH_CHECK(up::is_newer({1, 5, 0}, {1, 4, 99}));
    SH_CHECK(up::is_newer({2, 0, 0}, {1, 99, 99}));
    SH_CHECK(!up::is_newer({1, 4, 3}, {1, 4, 3}));
    SH_CHECK(!up::is_newer({1, 3, 9}, {1, 4, 0}));
    SH_CHECK(up::to_string({1, 4, 10}) == "1.4.10");
    SH_CHECK(up::user_agent("1.4.3") == "SilentHillPC/1.4.3");
}

SH_TEST(update_release_takes_the_tag_and_the_page) {
    const sh::Result<up::Release> r = up::parse_release(answer("v1.4.4", kPage + "v1.4.4"));
    SH_CHECK(static_cast<bool>(r));
    if (!r) return;
    SH_CHECK(r.value().tag == "v1.4.4");
    SH_CHECK(r.value().url == kPage + "v1.4.4");
    SH_CHECK((r.value().version == up::Version{1, 4, 4}));
}

SH_TEST(update_release_refuses_odd_answers) {
    SH_CHECK(!up::parse_release(""));
    SH_CHECK(!up::parse_release("<html>rate limited</html>"));
    SH_CHECK(!up::parse_release("[]"));
    SH_CHECK(!up::parse_release("{\"message\":\"Not Found\"}"));
    SH_CHECK(!up::parse_release("{\"tag_name\":\"v1.4.4\"}"));
    SH_CHECK(!up::parse_release("{\"tag_name\":7,\"html_url\":\"" + kPage + "v1\"}"));
    SH_CHECK(!up::parse_release(answer("nightly", kPage + "nightly")));
    // The page is opened in a browser: only the project's own release pages.
    SH_CHECK(!up::parse_release(answer("v1.4.4", "https://example.com/v1.4.4")));
    SH_CHECK(!up::parse_release(answer("v1.4.4", "javascript:alert(1)")));
    SH_CHECK(!up::parse_release(answer("v1.4.4", "https://github.com/keklick1337/silent-hill-pc/releases/")));
}

SH_TEST(update_outcome_of_each_answer) {
    up::Outcome o = up::evaluate(ok(answer("v1.4.10", kPage + "v1.4.10")), {1, 4, 9});
    SH_CHECK(o.kind == up::Outcome::Kind::Newer && o.release.tag == "v1.4.10");
    o = up::evaluate(ok(answer("v1.4.3", kPage + "v1.4.3")), kCurrent);
    SH_CHECK(o.kind == up::Outcome::Kind::NotNewer && !o.line.empty());
    o = up::evaluate(ok(answer("v1.4.2", kPage + "v1.4.2")), kCurrent);
    SH_CHECK(o.kind == up::Outcome::Kind::NotNewer);
    o = up::evaluate(ok("{\"message\":\"API rate limit exceeded\"}", 403), kCurrent);
    SH_CHECK(o.kind == up::Outcome::Kind::Failed && o.line.find("403") != std::string::npos);
    o = up::evaluate(ok("not json"), kCurrent);
    SH_CHECK(o.kind == up::Outcome::Kind::Failed);
    up::Fetched none;
    none.error = "curl exit code 6";
    o = up::evaluate(none, kCurrent);
    SH_CHECK(o.kind == up::Outcome::Kind::Failed && o.line.find("exit code 6") != std::string::npos);
}

SH_TEST(update_check_reports_a_newer_release_once) {
    up::UpdateCheck check;
    auto fetcher = std::make_unique<FakeFetcher>(ok(answer("v9.0.0", kPage + "v9.0.0")));
    FakeFetcher* seen = fetcher.get();
    SH_CHECK(check.start(std::move(fetcher), kCurrent));
    SH_CHECK(!check.start(std::make_unique<FakeFetcher>(up::Fetched{}), kCurrent));
    SH_CHECK(wait_finished(check));
    SH_CHECK(seen->seen_url == up::kLatestReleaseUrl);
    SH_CHECK(seen->seen_agent == "SilentHillPC/1.4.3");
    SH_CHECK(seen->seen_timeout == up::kTimeoutMs);
    const std::optional<up::Release> r = check.take_newer();
    SH_CHECK(r && r->tag == "v9.0.0");
    SH_CHECK(!check.take_newer());
    check.stop();
}

SH_TEST(update_check_without_network_only_logs) {
    up::UpdateCheck check;
    up::Fetched none;
    none.error = "no curl program";
    SH_CHECK(check.start(std::make_unique<FakeFetcher>(none), kCurrent));
    SH_CHECK(wait_finished(check));
    SH_CHECK(!check.take_newer());
    SH_CHECK(check.line().find("no curl program") != std::string::npos);
}

SH_TEST(update_check_stop_cancels_a_request_under_way) {
    up::UpdateCheck check;
    auto fetcher = std::make_unique<FakeFetcher>(up::Fetched{}, true);
    FakeFetcher* seen = fetcher.get();
    SH_CHECK(check.start(std::move(fetcher), kCurrent));
    for (int i = 0; i < 500 && !seen->waiting; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const auto before = std::chrono::steady_clock::now();
    check.stop();
    SH_CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(2));
    SH_CHECK(!check.finished() && !check.take_newer() && check.line().empty());
}
