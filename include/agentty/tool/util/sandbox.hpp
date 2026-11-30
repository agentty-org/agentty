#pragma once
// agentty::tools::util::sandbox — OS-native sandbox layer for the bash /
// diagnostics tools.
//
// The workspace boundary in fs_helpers.cpp gates *declared* paths (the
// `path` arg to `read`, `write`, `edit`, etc.). It can't gate what a
// shell command actually does at runtime — `bash "cd /etc && cat passwd"`
// declares no path, runs through `Effect::Exec`, and (under Ask) prompts
// the user once for "this bash call." That's the wrong granularity:
// after one approval the model can do anything inside the OS process
// boundary.
//
// This module wraps the shell command in an OS-native sandbox so even
// an approved bash call is constrained to the workspace + system libs
// + network. Backends:
//
//   Linux   — claybin (vendored library, no binary to install): user
//             namespaces where available, plus landlock, seccomp-bpf and
//             cgroup2. Needs no root and no package.
//   macOS   — sandbox-exec (built in since 10.5). Apple deprecated
//             the public docs but the binary still works on 14+ and
//             takes a Scheme-style profile.
//   Windows — no-op. AppContainer + Job Objects are the right
//             primitives but the surface is large enough that getting
//             it right deserves its own milestone. Documented gap.
//
// The module is opt-in via `--sandbox=on` / opt-out via `--sandbox=off`
// / smart-default `--sandbox=auto` (use if available, warn otherwise).
// An unset CLI flag is auto.
//
// Tools call `run_shell_command(...)` instead of `run_command_s(...)`
// directly — same SubprocessResult shape, but the shell command is
// transparently wrapped when sandbox is active. `is_active()` /
// `describe_state()` are exposed for status surfaces (banner, "agentty
// status", README docs).

#include <maya/core/target.hpp>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>   // shared_ptr — config_snapshot's return type
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agentty/domain/sandbox_config.hpp"
#include "agentty/tool/util/sandbox_claybin.hpp"
#include "agentty/tool/util/subprocess.hpp"
#include "agentty/util/child_process.hpp"   // ChildProcess::Spawn: child_spawner's hook

namespace agentty::tools::util::handoff { struct TrustedSnapshot; }

namespace agentty::tools::util::sandbox {

enum class Mode : std::uint8_t {
    Off,    // explicitly disabled, never wrap
    Auto,   // wrap if backend available, fall through with warning otherwise
    On,     // wrap if available, fail at startup if backend missing
};

enum class Backend : std::uint8_t {
    None,         // no backend detected / sandbox disabled
    Claybin,      // Linux, in-process via the claybin library
    SandboxExec,  // macOS sandbox-exec
};

// There is ONE Linux engine, and it is claybin.
//
// bwrap used to be a second, selectable backend. It was removed, and the
// argument for keeping it turned out not to survive the code it described.
// That argument was: the two engines fail on DIFFERENT hosts, so dropping
// bwrap trades a weaker sandbox for no sandbox on kernels without landlock
// (old RHEL). But claybin's availability floor is `landlock_abi > 0 ||
// seccomp` -- either one is enough -- and seccomp-bpf landed in Linux 3.5
// while the unprivileged user namespaces bwrap REQUIRES landed in 3.8. So
// every host that could run bwrap has seccomp, and therefore has claybin.
// The host the argument was defending does not exist.
//
// What claybin gives that the bwrap path never did, measured rather than
// argued (tests/sandbox_audit.cpp):
//
//     syscall.filter         seccomp-bpf        vs bwrap NONE
//     resource.mem/cpu/pids  cgroup2            vs bwrap NONE
//     filesystem.exec        landlock           vs bwrap partial
//     ptrace/kill broker     seccomp-notify     vs bwrap NONE
//
// There was no capability where bwrap won, which is why it was the fallback
// rather than the default, and why nothing is lost by its going.

// Install the user's saved sandbox policy. Call ONCE, at startup, before
// init(): the policy decides what the probe should be checking, so a config
// asking for a wall this kernel cannot build is caught at startup where it
// can be reported, rather than per-command where it looks like a broken tool.
//
// SEALED after the first call -- a later call is ignored and logs a warning.
// The sandbox policy is the one setting in agentty that is NOT live, and that
// is a deliberate trade rather than an implementation limit.
//
// A boundary that can move mid-session only ever moves usefully in the
// WEAKENING direction. The weakening is invisible (loosening a policy
// silently drops a seccomp rule, a cgroup cap, or a secret mask) and it
// cannot be undone, because re-tightening does not un-read a key that
// already left. It also makes the sandbox unauditable: two commands in one
// session get two different walls, with nothing recording which got which.
//
// So the pane writes to disk for the NEXT launch, and restart is the apply
// step. Every other setting in agentty stays live.
void set_config(const sandbox_cfg::Config& cfg);

// Has the policy been sealed (i.e. has set_config already run)? The Sandbox
// pane asks so it can tell the user that edits apply on restart, not now.
[[nodiscard]] bool config_sealed() noexcept;

// Break the seal. TESTS ONLY -- production code has no business calling this.
//
// Worth being precise about what the seal is and isn't, so this hook is not
// mistaken for a hole in it. The seal defends against a specific, real bug:
// the settings reducer calling set_config() on a live process, which is how
// the pane shipped and which silently moved the boundary mid-session. It is
// an invariant enforced in code because the same rule as a comment lasted one
// day.
//
// It is NOT a defence against arbitrary in-process code. Anything that can
// call agentty's own functions has already won -- it could spawn without the
// sandbox entirely. So a clearly-named test hook costs nothing against the
// threat this actually addresses, and the alternative (a fresh process per
// case) would make the sealing behaviour itself untestable.
//
// Named for_test like claybin_posture_for_test below, so a grep for
// `_for_test` finds every seam that exists only for the suite.
void reset_config_for_test() noexcept;

// The policy in force. Read by the settings pane to seed its form, and by
// anything that wants to report the posture.
//
// BY VALUE, not by reference, and not optional: the policy is republished
// (see set_config) while tool threads are reading it, so a reference into
// the live value would be a dangling pointer with a delay on it. Callers are
// form builders and status lines; the copy is three small vectors.
[[nodiscard]] sandbox_cfg::Config config();

// The policy as a shared, immutable snapshot.
//
// This is what anything on a WORKER thread should use, and what the spawn
// path uses: take one snapshot at the top of a command and read the whole
// policy from it. That is cheaper than config() (a refcount, no copy) and it
// is the only way to get a coherent read -- a save landing halfway through
// building a posture would otherwise mix two policies into one sandbox.
//
// Never null; before anyone calls set_config it is the default config, which
// is the posture claybin builds when nobody has tightened anything.
[[nodiscard]] std::shared_ptr<const sandbox_cfg::Config> config_snapshot() noexcept;

// Whether the ACTIVE backend can actually enforce the saved policy.
//
// Only claybin can. The policy's vocabulary -- a syscall profile, per-port
// network rules, W^X, cgroup2 caps, deny-under-grant path masks -- is
// claybin's; macOS sandbox-exec has no spelling for most of it, and Windows
// has no backend at all. So off Linux the pane is configuring something
// inert.
//
// That has to be SAID rather than silently tolerated: a security control the
// user believes they set and that is not running is worse than one they know
// they don't have. main.cpp warns at startup and the pane shows it inline.
// Returns true when there is no policy to enforce (nobody configured one),
// because then there is nothing being ignored.
[[nodiscard]] bool config_enforceable() noexcept;

// Set the requested mode (from --sandbox CLI flag) and probe the
// system for a usable backend. Idempotent; the result is cached.
// Returns false when mode == On and no backend was found — caller
// (main.cpp) should fail loud rather than silently dropping isolation.
[[nodiscard]] bool init(Mode requested);

[[nodiscard]] Mode    requested_mode() noexcept;
[[nodiscard]] Backend detected_backend() noexcept;

// True when sandbox is both requested AND a backend is available —
// i.e. when wrap_shell_command will actually wrap. Used for status
// banners and for skipping wrap on shorter paths (none yet, but the
// flag is the obvious one to query).
[[nodiscard]] bool is_active() noexcept;

// A failed command's output that looks like the sandbox refused it, and the
// note telling the model so. The note starts with kDenialTag on its own line.
inline constexpr std::string_view kDenialTag = "[sandbox] ";
[[nodiscard]] bool looks_like_denial(std::string_view out);
[[nodiscard]] std::string denial_note();

// The paths a failed command's output names as refused ("cat: /x: Permission
// denied", "touch: cannot touch '/x': Read-only file system", python's
// "Permission denied: '/x'"). Relative names are resolved against `cwd` and
// kept only if they exist. Pure apart from that; at most 8.
[[nodiscard]] std::vector<std::string> denied_paths(std::string_view out,
                                                    std::string_view cwd);

// Put the sandbox's file denials in the blocked-activity feed, which until
// now only saw brokered syscalls. A path is recorded only when the HOST user
// could have done what the command could not (access(2), read and write, or
// creating it in its directory): then the refusal came from the box, not from
// the file's own permissions. The kernel's landlock audit records say the
// same thing exactly, but reading them needs root; this needs nothing.
void record_denials(std::string_view out, std::string_view cwd);

// Is the workspace the user's home directory? Then every dotfile is writable
// to sandboxed commands (login files, ~/.local/bin). The Sandbox pane warns.
[[nodiscard]] bool workspace_is_home();

// Single-line describe of current state for the startup banner / status
// command. Examples:
//   "sandbox: active (claybin)"
//   "sandbox: active (claybin) · read-only paths: tool gate only ·
//    processes: not isolated (no user namespaces)"
//   "sandbox: off"
//   "sandbox: requested but no backend (kernel has neither landlock nor seccomp)"
[[nodiscard]] std::string describe_state();

// A load-bearing wall that the SHIPPED posture builds below full strength on
// this host, from the compile init() ran. Empty when every one is strong or
// there is no claybin posture. The banner, the settings row and the model's
// stanza all read this one list, so they cannot disagree about the host.
struct DegradedWall {
    std::string wall;        // claybin's name: "network.isolation"
    std::string strength;    // "partial" | "none"
    std::string mechanism;   // what claybin used instead, or why not
};
[[nodiscard]] std::vector<DegradedWall> degraded_walls();
// Why the host falls short, when it is one fact: "no user namespaces".
// Empty when the walls fall short for different reasons.
[[nodiscard]] std::string degraded_reason();
// The banner phrase ("network: shared with this host") and what it means for
// a command, phrased for the model ("...; do not probe local services").
// Pure: tests drive them with any wall.
[[nodiscard]] std::string degraded_phrase(const DegradedWall& w);
[[nodiscard]] std::string degraded_meaning(const DegradedWall& w);

// Run a shell command, wrapping it in the active sandbox when one
// exists. Same shape as util::run_command_s — drop-in replacement for
// the bash tool. When sandbox is Off / unavailable, falls through to
// the normal subprocess runner so behavior is preserved.
[[nodiscard]] SubprocessResult run_shell_command(
    std::string_view cmd,
    std::size_t max_bytes,
    std::chrono::seconds timeout);

// The same, with bytes fed to the command's stdin and stderr kept apart in
// SubprocessResult::err. For hooks, which read a JSON payload on stdin and
// answer with JSON on stdout. No denial note: the caller decides what the
// model sees.
[[nodiscard]] SubprocessResult run_shell_command_io(
    std::string_view cmd,
    std::string stdin_data,
    std::size_t max_bytes,
    std::chrono::seconds timeout);

// argv-form variant for callers that already build a typed argv (e.g.
// `diagnostics` invoking `cmake --build build`). Same wrap policy as
// the shell variant: the sandbox applied when active, no-op otherwise.
// Wraps without going through `sh -c`, preserving exact argv semantics
// that matter for things like commit messages with quotes / `$vars`.
[[nodiscard]] SubprocessResult run_argv(
    const std::vector<std::string>& argv,
    std::size_t max_bytes,
    std::chrono::seconds timeout);

// agentty's OWN git calls (file signals, checkpoints): `git <args>` over the
// repo at `repo_root`. A repository's config can name programs git runs
// (core.fsmonitor, filters, diff drivers), so these never run unconfined
// while a sandbox exists: confined with `repo_root` standing in for the
// workspace, so a repo above the workspace stays writable and its hooks and
// config stay read-only. No denial note and no blocked-feed records: the
// output is parsed, and a refusal here is agentty's, not the agent's.
// Without a sandbox, runs on the host with every program-naming key agentty
// can override turned off. `env` adds variables (GIT_INDEX_FILE).
// `sandbox_root`, when set, is the sandbox's workspace instead of `repo_root`:
// git runs in `repo_root` (a subdirectory, so its output is relative to it)
// while the sandbox covers the whole repo, .git included.
// `trusted`, when it walked `sandbox_root`, is reused instead of a fresh walk,
// so several calls in a row cost one walk.
[[nodiscard]] SubprocessResult run_git_confined(
    const std::string& repo_root,
    const std::vector<std::string>& args,
    std::size_t max_bytes,
    std::chrono::seconds timeout,
    const std::vector<std::pair<std::string, std::string>>& env = {},
    const std::string& sandbox_root = {},
    const handoff::TrustedSnapshot* trusted = nullptr);

// Escape a path for safe interpolation into the macOS sandbox-exec (SBPL)
// profile string. Exposed for testing the injection-hardening: `\` and `"`
// are backslash-escaped; a path containing a control character (which SBPL
// string literals can't represent) yields an EMPTY string so the caller
// omits the clause and fails closed. A path with no special chars is returned
// unchanged. On non-Apple builds this is a trivial passthrough of the same
// rules (kept cross-platform so the test compiles everywhere).
[[nodiscard]] std::string sbpl_escape(std::string_view path);

// Spawn `argv` inside the active sandbox, with both streams on `out_fd`.
//
// The posture is built HERE rather than handed out, because building it is
// the sandbox's job and a caller that assembles its own would be a second
// policy. exec.cpp used to reach for claybin_posture_for_test() to do this,
// which worked and was a lie: a `_for_test` seam in the production path.
//
// `cwd` is applied as a real directory change by the sandbox, not as a
// `cd ... &&` prefix on a shell string -- the prefix is re-parsed by the
// shell and denied by the boundary, which is how a background session died
// with "cd: Operation not permitted" while the identical foreground command
// worked.
//
// Returns started=false with a reason when no claybin backend is active.
// `extra_roots` are writable on top of the workspace (an editor session's
// additional folders). `trusted`, when the caller already took a snapshot of
// the workspace's trusted paths, is reused for the read-only binds instead of
// walking the tree again.
[[nodiscard]] claybin_backend::SpawnResult spawn_in_sandbox(
    const std::vector<std::string>& argv, std::string_view cwd, int out_fd,
    const std::vector<std::string>& extra_roots = {},
    const handoff::TrustedSnapshot* trusted = nullptr,
    const std::vector<std::pair<std::string, std::string>>& env = {},
    int err_fd = -1,    // -1: stderr shares out_fd
    int in_fd = -1);    // -1: stdin is /dev/null

#if MAYA_OS_APPLE
// macOS counterpart of spawn_in_sandbox for the jaal exec path. jaal cannot
// adopt a child someone else forked on darwin (no pidfd, so no watchable
// exit), so instead of handing back a pid this hands back the argv to spawn:
// `/usr/bin/sandbox-exec -p <profile> <argv...>`. The profile is claybin's
// compiled posture when claybin is the backend -- same read/write paths,
// masks and extra roots as spawn_shell -- and the legacy fixed profile when
// sandbox-exec is. Error (never the bare argv) when no profile can be made:
// the caller must fail closed. `workspace` overrides workspace_root() for the
// posture (agentty's own git over a repo above the workspace).
[[nodiscard]] std::expected<std::vector<std::string>, std::string>
wrap_argv_for_exec(const std::vector<std::string>& argv, std::string_view cwd,
                   const std::vector<std::string>& extra_roots = {},
                   std::string_view workspace = {});
#endif

// Testing hook: the REAL claybin posture this process would build from the
// sealed config snapshot right now, including the non-configurable masks and
// workspace sweep in sandbox.cpp. Empty/default on non-Linux builds.
[[nodiscard]] claybin_backend::Posture claybin_posture_for_test();

// ── Roles: WHAT a child is decides what it may touch ──
//
// Every process agentty starts is one of these, and its sandbox posture is a
// pure function of the role and the sealed config (posture_for). Commands go
// through run_child (one-shot, supervised); the long-lived roles go through
// spawn_long_lived, which hands back pipes for a JSON-RPC peer.
enum class Role : std::uint8_t {
    Command,    // shell tool, diagnostics, git, hooks, ACP terminals
    McpServer,  // a stdio MCP server: third-party code that speaks to the model
    Agent,      // an ACP agent (Claude Code, Codex, ...): its own config + its API
    RagPeer,    // a retrieval backend: reads the workspace, needs nothing else
};
[[nodiscard]] constexpr const char* to_string(Role r) noexcept {
    switch (r) {
        case Role::Command:   return "command";
        case Role::McpServer: return "mcp server";
        case Role::Agent:     return "agent";
        case Role::RagPeer:   return "rag peer";
    }
    return "command";
}

// What a role may do, beyond the shared base (system read set, masks,
// syscall filter, resource caps):
//
//   Command    workspace rw; network per config (Full via proxy / None / Ports)
//   McpServer  workspace rw; network per config, like a command; plus its own
//              cache dirs rw (npx/uvx install into them on first run)
//   Agent      workspace rw; FULL network through the proxy (it talks to its
//              own API); plus its own config dir rw (~/.claude, ~/.codex, ...),
//              which the base masks would otherwise hide from it
//   RagPeer    workspace READ-ONLY; no network
//
// Long-lived roles differ from Command in three runtime ways, all forced by
// having no supervise loop: no syscall broker (nobody polls it, so a brokered
// call would hang -- ptrace/kill fall back to the filter's flat deny), no
// wall-clock cap (a server runs for the session), and stdio is a pipe pair
// kept open for the life of the child.
[[nodiscard]] claybin_backend::Posture posture_for(Role role,
                                                   const std::vector<std::string>& argv);

// A long-lived child in the sandbox, with its pipes. pid/pidfd/fds are owned
// by the caller (util::ChildProcess adopts them). `keepalive` holds what the
// sandbox needs while the child runs (the network proxy, the cgroup).
struct LongLived {
    int pid = -1;
    int pidfd = -1;
    int stdin_fd = -1;    // write end
    int stdout_fd = -1;   // read end
    std::shared_ptr<void> keepalive;
    std::function<bool()> kill_tree;
};

// Spawn `argv` for `role`. Returns:
//   * a LongLived when the sandbox is active and the posture built,
//   * nullopt when the sandbox is OFF (the caller spawns plainly -- the user
//     chose that), and
//   * an error string when the sandbox is on but this child cannot be
//     sandboxed. FAIL CLOSED: the caller must not fall back to a plain spawn.
// Linux only today; other platforms return nullopt (see SANDBOX.md).
[[nodiscard]] std::expected<std::optional<LongLived>, std::string>
spawn_long_lived(Role role, const std::vector<std::string>& argv,
                 const std::vector<std::pair<std::string, std::string>>& env,
                 const std::string& cwd, bool quiet_stderr);

// The hook util::ChildProcess::Spawn::spawner takes, for `role`. Every
// long-lived child site sets it -- ONE line each -- so there is one way a
// server, an agent or a rag peer gets its sandbox. Throws (fail closed) when
// the sandbox is on and the child cannot be sandboxed.
[[nodiscard]] std::function<std::optional<::agentty::util::ChildProcess::Spawn::Adopt>(
    const ::agentty::util::ChildProcess::Spawn&)>
child_spawner(Role role);

// True when a command runs a JIT runtime (node, npm, deno, bun, java, ...)
// that needs RWX pages. Below Strict such a command gets W^X lifted, since
// it cannot start otherwise. Matches any word of a shell string by basename.
[[nodiscard]] bool command_needs_jit(std::string_view cmd) noexcept;

} // namespace agentty::tools::util::sandbox
