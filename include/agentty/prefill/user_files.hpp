#pragma once
// agentty::prefill - where the user's instruction files live, and reading
// them: AGENTS.md (global, root, nearest package) and the CLAUDE.md tiers.
// Moved from provider/msg_shared.hpp: these are prompt content, not wire
// helpers. Reads the filesystem, so it is part of gathering, not composing.

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include "agentty/prefill/compose.hpp"          // AgentsMd, agents_md_block
#include "agentty/util/home_dir.hpp"           // home_dir_or_empty: the one home resolution
#include "agentty/util/user_root.hpp"          // single per-user root (~/.agentty)

namespace agentty::prefill {

// Read a text file, swallowing any I/O error (missing / unreadable → empty).
// Truncated to `cap` bytes so one rogue multi-MB CLAUDE.md can't poison the
// system prompt on every turn. Trailing whitespace is trimmed so a wrapper tag
// never gets a blank line jammed against it.
//
// A truncated file SAYS SO, in the returned text. This matters more here than
// anywhere else the codebase caps a read: AGENTS.md is INSTRUCTIONS, and the
// reader is the model. Cutting silently at 64 KiB meant a rule written near
// the bottom -- "never delete files without asking" is exactly the kind of
// thing people put at the end -- simply did not reach the model, while the
// author watched the top of their file take effect and reasonably concluded
// the whole thing had.
//
// The marker is addressed to the model rather than logged, because the model
// is who needs it: it is the one being asked to follow instructions it has
// only part of, and it can say so when the missing part matters. A log line
// would be read by nobody at the moment it counts.
[[nodiscard]] inline std::string read_capped_file(
    const std::filesystem::path& p, std::size_t cap = 64u * 1024u) {
    std::error_code ec;
    if (p.empty() || !std::filesystem::is_regular_file(p, ec) || ec) return {};
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::string s((std::istreambuf_iterator<char>(f)),
                   std::istreambuf_iterator<char>());
    const bool truncated = s.size() > cap;
    if (truncated) s.resize(cap);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r'
                          || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    if (truncated)
        s += "\n\n[truncated at " + std::to_string(cap / 1024)
           + " KB — the rest of this file was NOT read]";
    return s;
}

// The reader used for every instruction file. gather() passes its mtime-cached
// reader, so a turn costs a stat per file; it must keep the cap and trim.
using agents_md_reader = std::string (*)(const std::filesystem::path&);

// read_capped_file with its default cap, as an agents_md_reader (the
// two-parameter function itself does not bind to the pointer type).
[[nodiscard]] inline std::string read_capped_default(
    const std::filesystem::path& p) {
    return read_capped_file(p);
}

// Resolve the global AGENTS.md — a user-level file that applies across
// all projects, analogous to Codex's ~/.codex/AGENTS.md and OpenCode's
// ~/.config/opencode/AGENTS.md. Not part of the published agents.md spec
// (which is project-scoped only), but a pragmatic extension that major
// tools implement.
//
// Three candidates are checked in priority order; the first non-empty file
// wins:
//   1. ~/.agentty/AGENTS.md  — agentty-specific global guidance
//   2. ~/.agents/AGENTS.md   — shared global guidance for any agent tool
//   3. ~/.codex/AGENTS.md    — Codex's global file ($CODEX_HOME if set), so
//                              a Codex user's rules carry over as-is
//
// Returns the path to the first existing non-empty file, or an empty path
// when no candidate exists.
[[nodiscard]] inline std::filesystem::path resolve_global_agents_md(
    agents_md_reader read_file = &read_capped_default) noexcept {
    const auto home = ::agentty::util::home_dir_or_empty();
    const auto root = ::agentty::util::user_root();
    std::filesystem::path codex;
    if (const char* c = std::getenv("CODEX_HOME"); c && *c) codex = c;
    else if (!home.empty()) codex = home / ".codex";

    const std::filesystem::path candidates[] = {
        root.empty() ? std::filesystem::path{} : root / "AGENTS.md",
        home.empty() ? std::filesystem::path{} : home / ".agents" / "AGENTS.md",
        codex.empty() ? std::filesystem::path{} : codex / "AGENTS.md",
    };
    for (const auto& p : candidates) {
        if (p.empty()) continue;
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec) && !ec && !read_file(p).empty())
            return p;
    }
    return {};
}

// Where the CLAUDE.md tiers live, matching Claude Code:
//   User    ~/.claude/CLAUDE.md ($CLAUDE_CONFIG_DIR if set); ~/CLAUDE.md
//           is still read when that is missing, for older setups
//   Project ./CLAUDE.md, and ./.claude/CLAUDE.md (both, in that order)
//   Local   ./CLAUDE.local.md
[[nodiscard]] inline std::filesystem::path resolve_user_claude_md() noexcept {
    const auto home = ::agentty::util::home_dir_or_empty();
    std::filesystem::path dir;
    if (const char* c = std::getenv("CLAUDE_CONFIG_DIR"); c && *c) dir = c;
    else if (!home.empty()) dir = home / ".claude";
    std::error_code ec;
    if (!dir.empty() && std::filesystem::is_regular_file(dir / "CLAUDE.md", ec))
        return dir / "CLAUDE.md";
    return home.empty() ? std::filesystem::path{} : home / "CLAUDE.md";
}
inline constexpr const char* kProjectClaudeMd[] = {"CLAUDE.md", ".claude/CLAUDE.md"};

// Join the two project files; either may be empty.
[[nodiscard]] inline std::string join_project_claude_md(std::string a, std::string b) {
    if (a.empty()) return b;
    if (!b.empty()) a += "\n\n" + b;
    return a;
}

// AGENTS.md — the open standard for project-scoped agent guidance, stewarded
// by the Agentic AI Foundation (AAIF) under the Linux Foundation. See
// https://agents.md. The published spec is project-scoped only (no user
// tier, no local tier). However, major tools like Codex (~/.codex/AGENTS.md)
// and OpenCode (~/.config/opencode/AGENTS.md) implement a global/user scope
// as a pragmatic extension. agentty follows suit: when `global_path` is
// non-empty (resolved by the caller via resolve_global_agents_md()),
// its content is emitted in a separate <agents-md-global> block BEFORE the
// project-level <agents-md> block, so project guidance overrides global.
//
// The spec also describes nested monorepo files for subpackages: "Place
// another AGENTS.md inside each package. Agents automatically read the
// nearest file in the directory tree, so the closest one takes precedence."
// When `search_from` is a subdirectory of `workspace_root` (i.e. the agent's
// cwd is inside a package), we walk upward looking for a second AGENTS.md
// that is *not* the root file. If found, its content is emitted in a
// separate <agents-md-package> block so the model can distinguish root-level
// guidance from package-specific guidance and apply precedence correctly
// (nearest wins). The walk stops at workspace_root — never escapes the
// workspace boundary.
//
// `workspace_root` is passed in (rather than resolved here) so this header
// does not pull in tool/util/fs_helpers; the caller resolves the roots.
//
// Returns "" when ALL tiers (global + root) are missing/empty so callers
// elide the block without emitting an empty wrapper tag. Same 64 KiB cap +
// trailing-whitespace trim as CLAUDE.md, via read_capped_file.
//
// Wire shape (precedence low → high):
//   <agents-md-global>…</agents-md-global>      (optional, ~/.agentty/AGENTS.md)
//   <agents-md>…</agents-md>                      (root, <workspace_root>/AGENTS.md)
//   <agents-md-package>…</agents-md-package>      (optional, nearest nested)
// The nested block is skipped when the nearest AGENTS.md is the root file
// (same canonical path) to avoid duplication. Keeping the standardized public
// project guidance visually distinct from personal CLAUDE.md notes lets the
// model tell them apart and apply precedence correctly.
//
// `read_file` is the file-reader used for EVERY tier (global, root, nested);
// see agents_md_reader above. Tests use the uncached default.

// The AGENTS.md tiers' contents, unwrapped; compose() adds the tags.
// `package` is read only when root or global has content, because the
// block is elided otherwise.
[[nodiscard]] inline AgentsMd read_agents_md(
    const std::filesystem::path&   workspace_root,
    const std::filesystem::path&   search_from = {},
    const std::filesystem::path&   global_path = {},
    agents_md_reader               read_file   = &read_capped_default) {
    AgentsMd out;
    out.global = global_path.empty() ? std::string{} : read_file(global_path);
    out.root   = read_file(workspace_root / "AGENTS.md");
    if (out.root.empty() && out.global.empty()) return out;

    // Walk upward from `search_from` (the agent's cwd clamped inside the
    // workspace) for an AGENTS.md that is not the root file. Stops at
    // workspace_root; never escapes the workspace boundary.
    if (!search_from.empty()) {
        std::error_code ec;
        auto root_canon = std::filesystem::weakly_canonical(workspace_root, ec);
        if (ec) root_canon = workspace_root;
        auto root_agents = root_canon / "AGENTS.md";

        auto dir = std::filesystem::weakly_canonical(search_from, ec);
        if (ec) dir = search_from;

        while (dir.has_parent_path()
           && dir != root_canon
           && std::filesystem::is_directory(dir, ec) && !ec) {
            auto candidate = dir / "AGENTS.md";
            auto candidate_canon = std::filesystem::weakly_canonical(candidate, ec);
            if (!ec && std::filesystem::is_regular_file(candidate, ec) && !ec
                && candidate_canon != root_agents) {
                out.package = read_file(candidate);
                break;  // nearest found: stop walking
            }
            dir = dir.parent_path();
        }
    }
    return out;
}

// Read and wrap in one call, for tests of the walk and the wrapping.
[[nodiscard]] inline std::string agents_md_block(
    std::string_view               intro,
    const std::filesystem::path&   workspace_root,
    const std::filesystem::path&   search_from = {},
    const std::filesystem::path&   global_path = {},
    agents_md_reader               read_file   = &read_capped_default) {
    return agents_md_block(intro, read_agents_md(workspace_root, search_from,
                                                 global_path, read_file));
}

} // namespace agentty::prefill
