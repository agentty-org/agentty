// prefill_identity_test - ~/.agentty/IDENTITY.md: resolve, verify, approve.
// The byte-level checks are static_asserts in src/domain/prefill_config.cpp;
// these cover what needs a filesystem: missing file, symlink escape, approval
// round trip, and that an edit needs approving again.

#include "agtest.hpp"

#include "agentty/domain/prefill_config.hpp"
#include "agentty/prefill/identity_file.hpp"
#include "agentty/scope/scope.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <thread>

namespace fs = std::filesystem;
namespace pf = agentty::prefill;
namespace pv = agentty::provider;

namespace {

auto io() { return ::agentty::IoAccess::grant(); }

// A scratch AGENTTY_HOME for one test, restored on scope exit.
struct ScratchHome {
    fs::path dir;
    std::string prev;
    bool had = false;
    ScratchHome() {
        dir = fs::temp_directory_path() / ("agentty_identity_test_" + std::to_string(::getpid()));
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
        if (const char* p = std::getenv("AGENTTY_HOME")) { prev = p; had = true; }
        ::setenv("AGENTTY_HOME", dir.string().c_str(), 1);
    }
    ~ScratchHome() {
        if (had) ::setenv("AGENTTY_HOME", prev.c_str(), 1);
        else     ::unsetenv("AGENTTY_HOME");
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void write(const std::string& text) const {
        std::ofstream(dir / std::string{pf::kIdentityFileName}, std::ios::binary | std::ios::trunc) << text;
    }
};

// The hash the review would show for the file as it is now.
std::string reviewed() {
    std::ifstream f(pv::identity_path(), std::ios::binary);
    return agentty::scope::content_hash(std::string{std::istreambuf_iterator<char>{f}, {}});
}

bool fails_with(pf::IdentityError e) {
    const auto r = pv::load_identity(io());
    return !r && r.error() == e;
}

} // namespace

TEST_CASE("IDENTITY.md: missing, then pending, then approved") {
    ScratchHome home;
    check(pv::identity_path() == home.dir / std::string{pf::kIdentityFileName}, "path is under AGENTTY_HOME");
    check(fails_with(pf::IdentityError::Missing), "no file: Missing");

    home.write("You are a terse reviewer.\n");
    check(fails_with(pf::IdentityError::NotApproved), "new file: NotApproved");

    check(pv::approve_identity(io(), agtest::cap(), reviewed()).has_value(), "approve succeeds");
    const auto ok = pv::load_identity(io());
    check(ok.has_value() && *ok == "You are a terse reviewer.", "approved bytes are used, trimmed");
}

TEST_CASE("IDENTITY.md: any edit needs approving again") {
    ScratchHome home;
    home.write("first persona");
    check(pv::approve_identity(io(), agtest::cap(), reviewed()).has_value(), "approve first");
    check(pv::load_identity(io()).has_value(), "first is approved");

    // Different size, so the cache key changes even on a coarse mtime clock.
    home.write("second, longer persona");
    check(fails_with(pf::IdentityError::NotApproved), "edited bytes are pending");
}

TEST_CASE("IDENTITY.md: an edit after the review is refused") {
    ScratchHome home;
    home.write("reviewed persona");
    const auto sha = reviewed();
    home.write("swapped persona, after the review");
    const auto r = pv::approve_identity(io(), agtest::cap(), sha);
    check(!r && r.error() == pf::IdentityError::Changed, "changed file refused");
    check(fails_with(pf::IdentityError::NotApproved), "nothing was approved");
}

TEST_CASE("IDENTITY.md: broken files are never approved") {
    ScratchHome home;
    home.write("  \n\t\n");
    const auto r = pv::approve_identity(io(), agtest::cap(), reviewed());
    check(!r && r.error() == pf::IdentityError::Empty, "empty file refused");
    home.write(std::string(pf::kIdentityMaxBytes + 1, 'x'));
    const auto big = pv::approve_identity(io(), agtest::cap(), reviewed());
    check(!big && big.error() == pf::IdentityError::TooLarge, "oversized file refused");
}

#ifndef _WIN32
TEST_CASE("IDENTITY.md: a symlink out of the user root is refused") {
    ScratchHome home;
    const fs::path outside = home.dir.parent_path() / ("agentty_identity_outside_" + std::to_string(::getpid()));
    std::ofstream(outside) << "smuggled persona";
    std::error_code ec;
    fs::create_symlink(outside, home.dir / std::string{pf::kIdentityFileName}, ec);
    check(!ec, "symlink created");
    check(fails_with(pf::IdentityError::OutsideRoot), "escape refused");
    const auto r = pv::approve_identity(io(), agtest::cap(), reviewed());
    check(!r && r.error() == pf::IdentityError::OutsideRoot, "escape never approved");
    fs::remove(outside, ec);
}
#endif
