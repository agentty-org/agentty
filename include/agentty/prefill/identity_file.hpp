#pragma once
// agentty::provider - the custom identity file (~/.agentty/IDENTITY.md).
//
// The pure checks (size, UTF-8, empty, approved) are prefill::verify_identity.
// This layer adds what needs the filesystem: resolving the path, refusing a
// symlink that leaves the user root, reading, and the content-hash approval
// store. The user root is a trust root the sandbox keeps read-only to the
// agent, and approval guards against every other writer: any byte change
// needs approving again.

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

#include <maya/runtime.hpp>   // maya::unlocked

#include "agentty/domain/prefill_config.hpp"
#include "agentty/util/io.hpp"

namespace agentty::provider {

// <user root>/IDENTITY.md; empty when there is no safe user root.
[[nodiscard]] std::filesystem::path identity_path();

// The identity text to send, or why there is none. Cached by mtime, so a turn
// costs one stat(); an edit or an approval is seen on the next call.
[[nodiscard]] std::expected<std::string, prefill::IdentityError> load_identity(Io);

// Approves the file's current bytes, only if their content hash is
// `reviewed_sha`, the hash the user was shown (else Changed). Fails with the
// reason when the file does not pass the other checks, so a broken file is
// never approved.
[[nodiscard]] std::expected<void, prefill::IdentityError>
approve_identity(Io, const maya::unlocked&, std::string_view reviewed_sha);

} // namespace agentty::provider
