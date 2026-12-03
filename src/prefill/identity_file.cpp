// agentty::provider - the custom identity file. See identity_file.hpp.

#include "agentty/prefill/identity_file.hpp"

#include <maya/runtime.hpp>

#include "agentty/config/inventory.hpp"   // kIdentityApprovals
#include "agentty/scope/scope.hpp"        // Approvals, content_hash
#include "agentty/util/capped_read.hpp"
#include "agentty/util/user_root.hpp"

#include <cstdint>
#include <memory>
#include <system_error>
#include <variant>

namespace agentty::provider {

namespace fs = std::filesystem;
using prefill::IdentityError;

namespace {

// The file's bytes, or why there are none. A symlink is allowed only when it
// resolves inside the user root, which the sandbox keeps from the agent.
[[nodiscard]] std::expected<std::string, IdentityError> read_identity(const fs::path& p) {
    if (p.empty()) return std::unexpected(IdentityError::Missing);
    std::error_code ec_real, ec_root;
    const auto real = fs::weakly_canonical(p, ec_real);
    const auto root = fs::weakly_canonical(p.parent_path(), ec_root);
    if (ec_real || ec_root) return std::unexpected(IdentityError::Unreadable);
    if (real.parent_path() != root) return std::unexpected(IdentityError::OutsideRoot);

    const auto got = util::capped_read(real, prefill::kIdentityMaxBytes);
    if (std::holds_alternative<util::Absent>(got)) return std::unexpected(IdentityError::Missing);
    if (std::holds_alternative<util::TooBig>(got)) return std::unexpected(IdentityError::TooLarge);
    if (std::holds_alternative<util::Unreadable>(got)) return std::unexpected(IdentityError::Unreadable);
    return std::get_if<util::Content>(&got)->text;
}

[[nodiscard]] std::expected<std::string, IdentityError> verify_file(const fs::path& p) {
    return read_identity(p).and_then([](const std::string& bytes) {
        const bool ok = scope::load_approvals(config::kIdentityApprovals)
                            .approved(scope::content_hash(bytes));
        return prefill::verify_identity(bytes, ok);
    });
}

// One entry, keyed by the file's mtime and size and the approval store's: an
// edit to either is seen on the next turn.
struct Cached {
    std::int64_t file_mtime = -1;
    std::uintmax_t file_size = 0;
    std::int64_t store_mtime = -1;
    std::expected<std::string, IdentityError> result{std::unexpect, IdentityError::Missing};
};

[[nodiscard]] std::int64_t mtime_of(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    return ec ? -1 : static_cast<std::int64_t>(t.time_since_epoch().count());
}

} // namespace

fs::path identity_path() {
    const auto root = util::user_root();
    return root.empty() ? fs::path{} : root / prefill::kIdentityFileName;
}

std::expected<std::string, IdentityError> load_identity(Io) {
    // Read-mostly and replaced whole: a lock-free published value, as the
    // skills catalog cache does.
    static maya::published<const Cached> cache;

    const auto p = identity_path();
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    const auto store = util::user_state_dir() / config::kIdentityApprovals;
    Cached key{mtime_of(p), ec ? 0 : size, mtime_of(store), {}};

    if (const auto c = cache.current();
        c && c->file_mtime == key.file_mtime && c->file_size == key.file_size
          && c->store_mtime == key.store_mtime)
        return c->result;

    key.result = verify_file(p);
    cache.publish(std::make_shared<const Cached>(key));
    return key.result;
}

std::expected<void, IdentityError> approve_identity(Io io, const maya::unlocked& cap,
                                                   std::string_view reviewed_sha) {
    const auto bytes = read_identity(identity_path());
    if (!bytes) return std::unexpected(bytes.error());
    if (scope::content_hash(*bytes) != reviewed_sha) return std::unexpected(IdentityError::Changed);
    const auto checked = prefill::verify_identity(*bytes, /*approved=*/true);
    if (!checked) return std::unexpected(checked.error());

    auto store = scope::load_approvals(config::kIdentityApprovals);
    store.approve(scope::content_hash(*bytes));
    if (!scope::save_approvals(io, cap, config::kIdentityApprovals, store))
        return std::unexpected(IdentityError::Unreadable);
    return {};
}

} // namespace agentty::provider
