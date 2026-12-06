#pragma once
// agentty::tools::util::sandbox::claybin_backend — the library-based sandbox
// backend, alongside the bwrap one.
//
// Header kept free of claybin's own headers so the rest of agentty does not
// need claybin's include path, and so a build with AGENTTY_HAVE_CLAYBIN off
// compiles this file away entirely.
//
// The interface is deliberately narrow: a Posture (what to bind, what to cap)
// in, a pid out. Everything about SUPERVISING the child -- poll, drain, idle
// deadline, SIGTERM/SIGKILL, reap -- stays in subprocess.cpp, which already
// does it correctly for both the sandboxed and unsandboxed paths. A sandbox
// backend that also owned the supervise loop would be two implementations of
// the hard part.
//
// Platform note: on Windows the two int handle fields of SpawnResult carry
// HANDLEs, not descriptors -- `pidfd` is the child's PROCESS handle (the
// waitable exit; jaal's windows_process::adopt consumes it), and `kill_tree`
// closes in on the JOB handle (KILL_ON_JOB_CLOSE = the tree kill).

#include <maya/core/target.hpp>
#include <cstdint>
#include <functional>
#include <utility>
#include <span>
#include <string>
#include <vector>

#include "agentty/tool/util/sandbox_netproxy.hpp"

namespace agentty::tools::util::sandbox::claybin_backend {

// Whether an env var from agentty's own environment reaches the sandboxed
// child. Always drops desktop/session sockets and provider API keys -- even a
// name the user lists in env_keep, and even under EnvScope::Host -- then the
// rest is sandbox_cfg::env_allowed for `env_scope` (a sandbox_cfg::EnvScope).
[[nodiscard]] bool box_env_keeps(std::string_view key, int env_scope,
                                 std::span<const std::string> keep,
                                 std::string_view value = {}) noexcept;

#if !MAYA_OS_APPLE
// clay::probe_host() calls made for spawns (each forks probe children).
// A work budget for tests: back-to-back spawns must share one probe.
[[nodiscard]] std::uint64_t host_probes_for_test() noexcept;
#endif

// What to build. Populated from the SHARED read-set constants in sandbox.cpp
// rather than restated here -- see the note at the top of sandbox_claybin.cpp
// about a backend that restated them and granted read on `/`.
struct Posture {
    std::vector<std::string> system_read_roots;  // kSystemReadRoots
    // Merged-/usr aliases: /lib -> usr/lib and friends, recreated as the same
    // symlink instead of bound. A bind flattens /lib into a real directory,
    // and the i386 loader's ../lib32/ld-linux.so.2 then resolves under /lib32
    // instead of /usr/lib32. {link, target}; only targets inside /usr.
    std::vector<std::pair<std::string, std::string>> system_links;
    std::vector<std::string> etc_readable;       // kEtcReadable
    std::vector<std::string> home_tool_dirs;     // $HOME + kHomeToolSubdirs
    // Extra read/write grants the user added in the pane, on top of the scope.
    std::vector<std::string> read_paths;
    std::vector<std::string> write_paths;
    // Absolute paths masked after every grant. Credentials, agent state, and
    // whatever the user added to deny_paths. See kAlwaysMasked.
    std::vector<std::string> masked;
    // Host-trusted paths that EXIST and must be read-only: .vscode/tasks.json,
    // .git/hooks/*, .git/config, hooks.json. The PREVENTION half of the trust
    // handoff gate.
    //
    // Not masked and not denied -- bound over themselves read-only, so the
    // guest reads the real contents and gets EROFS on write. Masking would
    // break every legitimate reader (git needs its own config); a landlock
    // deny cannot express "this path only" under a writable workspace at all
    // (measured: within one ruleset rights INHERIT and a deeper stricter rule
    // does not subtract -- docs/design/shell-write-gate.md). A read-only bind
    // is exact, needs no grammar, and no quoting trick evades it because the
    // wall is the filesystem.
    //
    // Needs a mount namespace, so this is ABSENT on a host that denies
    // unprivileged userns -- which is why the detection half exists and runs
    // everywhere regardless.
    std::vector<std::string> handoff_ro;
    // Writable self-binds that pin a dir in place: each git dir, and nested
    // repo roots under the strict postures. A mount point cannot be renamed
    // (EBUSY), so the read-only binds inside cannot be moved off.
    std::vector<std::string> handoff_anchor;
    // agentty's own per-user config (util::trust_roots), existing paths only.
    // build_policy binds each one read-only over itself wherever a writable
    // bind would otherwise expose it -- the workspace at (or above) $HOME, a
    // write path the user added, an agent's home -- after every writable
    // bind, masks re-applied on top. A root nothing writable reaches is left
    // alone: binding it would ADD it to the guest's view. Decided there, not
    // here, because callers append write paths after the posture is built.
    // Same namespace caveat as handoff_ro; the native write tools refuse
    // these on every host (handoff::is_own_config).
    std::vector<std::string> own_config_ro;
    std::string workspace;                       // read-write, bound last
    // Bind the workspace read-only (Role::RagPeer: a retrieval backend reads
    // the code and has no reason to change it).
    bool workspace_read_only{false};
    std::string cwd;                             // where the shell starts

    // ── network ──────────────────────────────────────────────────────────
    // Mirrors sandbox_cfg::NetMode as an int, so this header stays free of
    // the domain type and a build without claybin does not need it.
    //   0 = Full (share the host netns), 1 = None, 2 = Ports
    int net_mode{0};
    std::vector<std::uint16_t> allow_ports;
    // Full-mode proxy's host-name allowlist (sandbox_cfg::Config::allow_hosts).
    std::vector<std::string> allow_hosts;

    // ── syscalls ─────────────────────────────────────────────────────────
    // sandbox_cfg::SyscallMode as an int: 0 = Off, 1 = Compiler, 2 = Strict.
    int syscall_mode{1};
    bool wx_protect{true};

    // ── hardening ────────────────────────────────────────────────────────
    bool scope_ipc{true};
    bool close_inherited_fds{true};

    // ── resources ────────────────────────────────────────────────
    std::uint64_t tmp_bytes{512ull * 1024 * 1024};
    std::uint64_t memory_bytes{0};   // 0 = no cap
    std::uint64_t max_processes{0};  // 0 = no cap
    std::uint32_t cpu_percent{0};    // 0 = no cap, 100 = one core
    std::uint32_t max_open_files{0}; // 0 = no cap (RLIMIT_NOFILE)
    std::uint32_t wall_clock_secs{0};// 0 = no cap
    std::uint32_t cpu_secs{0};       // 0 = no cap (RLIMIT_CPU)

    // ── identity ────────────────────────────────────────────────
    // Not containment -- the guest cannot escalate either way. This is about
    // what leaks into build output and test fixtures.
    bool fake_hostname{false};

    // sandbox_cfg::EnvScope as an int (0 = Toolchain), and the user's extra
    // names for it.
    int env_scope{0};
    std::vector<std::string> env_keep;
    // Variables the posture itself sets (GIT_CONFIG_GLOBAL under Minimal).
    // Added after the scope filter; a request's own env still wins.
    std::vector<std::pair<std::string, std::string>> extra_env;

    // ── syscall brokering ────────────────────────────────────────
    // Decide ptrace and kill at runtime from their scalar arguments, instead
    // of denying them flatly. See sandbox_broker.hpp.
    //
    // A FLAG rather than always-on, because brokering makes the child's
    // progress depend on the parent answering: the kernel blocks a brokered
    // syscall until someone responds, so a supervisor that is not being polled
    // is a hang. spawn_shell only sets it when it can hand the listener to a
    // runner that will poll it.
    bool broker{false};
};

// One wall and how strongly it is enforced, straight from claybin's guarantee
// report. Exposed so `describe_state()` can name what is actually up instead
// of printing "active".
struct Wall {
    std::string name;
    std::string strength;  // "strong" | "partial" | "none"
    // WHICH mechanism got it there: "landlock abi 10", "cgroup2 memory.max",
    // "seccomp-bpf", "mount-ns".
    //
    // Not decoration. "strong" alone is a claim; "strong via landlock abi 10"
    // is a claim with its receipt attached, and the difference matters because
    // the SAME capability can be strong by two different routes with different
    // failure modes -- filesystem.read is mount-ns when namespaces work and
    // landlock when they do not, and a user debugging a denial needs to know
    // which. It was missing here while the settings pane already reported it,
    // so the two surfaces disagreed about how much they knew.
    std::string mechanism;
};

struct Report {
    bool ok{false};
    std::string detail;  // why not, when !ok
    std::vector<Wall> walls;
};

struct SpawnResult {
    bool started{false};
    int pid{-1};
    int pidfd{-1};
    std::string start_error;

    // The seccomp listener, when the policy brokers syscalls. -1 otherwise.
    //
    // The CALLER owns it and MUST poll it for as long as the child runs: a
    // brokered syscall blocks the guest thread in the kernel until someone
    // answers, so an unpolled listener is a hang rather than a weaker wall.
    // `service_broker` below is how to answer one.
    int supervisor_fd{-1};

    // Answer ONE pending notification. Returns false when the listener is
    // finished (guest gone, fd closed), after which the caller stops polling.
    //
    // A callback rather than exposing the Listener, so the tool layer never
    // includes a claybin header: the decision policy, the TOCTOU recheck and
    // the audit record all live behind this one call.
    std::function<bool()> service_broker;

    // The guest's filtered outbound network, when the posture gave it one.
    //
    // Held by shared_ptr because SpawnResult is copied around and a running
    // proxy is not copyable. Keeping it here is what ties the proxy's life to
    // the command's: the last copy of this result going away stops it. The
    // runner never touches it.
    std::shared_ptr<netproxy::Proxy> net_proxy;

    // SIGKILL the guest and every descendant, atomically, when the posture got
    // a cgroup. Empty when it did not (no cgroup2, no delegation, or a kernel
    // below 5.14 with no cgroup.kill), and the caller then falls back to
    // signalling the process group.
    //
    // The group is not enough on its own: claybin puts the guest in a new
    // session, but nothing stops a descendant calling setsid() again and
    // stepping out of it. The cgroup has no such exit.
    std::function<bool()> kill_tree;
};

// Can this host actually build the sandbox? Forks and attempts the uid_map
// write, so it predicts spawn() rather than guessing from sysctls. Probed once.
[[nodiscard]] bool available();

// Landlock ABI of this host, 0 when absent. Same cached probe as available().
[[nodiscard]] std::uint32_t landlock_abi();

}  // namespace agentty::tools::util::sandbox::claybin_backend

// The host's capabilities, probed once per process (probing forks). For the
// preview and pickers; the spawn path probes live.
#if MAYA_OS_APPLE
#include "claybin/macos/backend.hpp"
namespace agentty::tools::util::sandbox::claybin_backend {
[[nodiscard]] const ::clay::macos::HostCapabilities& host();
}
#elif MAYA_OS_LINUX
#include "claybin/plan/compile.hpp"
namespace agentty::tools::util::sandbox::claybin_backend {
[[nodiscard]] const ::clay::HostCapabilities& host();
// What the Sandbox pane's preview compiles against: host(), unless a fixed
// host was pinned. The UI snapshots pin one so the pane renders the same on
// a CI runner without user namespaces as on a workstation; the spawn path
// never reads this.
[[nodiscard]] ::clay::HostCapabilities preview_host();
void pin_host_for_preview(const ::clay::HostCapabilities& caps);
}
#endif

namespace agentty::tools::util::sandbox::claybin_backend {

// Compile the posture and report which walls it yields, without running
// anything.
[[nodiscard]] Report describe(const Posture& p);

#if MAYA_OS_LINUX
// The same, against a DESCRIBED host rather than this one: what the shipped
// posture would do on a machine with no user namespaces (Ubuntu 24.04's
// AppArmor default), asked from a machine that has them. Tests use it; the
// pane could, to preview "what you lose without userns".
[[nodiscard]] Report describe_for_host(const Posture& p, const ::clay::HostCapabilities& h);
#endif

// Fork, apply the sandbox, exec `argv`. stdout_fd/stderr_fd are the CALLER's
// descriptors (typically both ends of one pipe); they survive the sandbox's
// close sweep and land on 1 and 2 in the guest. stdin_fd lands on 0; -1
// means /dev/null, which is what every tool gets. Returns as soon as the
// child is running -- the caller waits.
//
// The argv reaches the child exactly as given, which is the point: a commit
// message with quotes or a `$` in it must not be re-parsed on the way in.
[[nodiscard]] SpawnResult spawn_argv(const Posture& p,
                                     const std::vector<std::string>& argv,
                                     int stdout_fd, int stderr_fd,
                                     const std::vector<std::pair<std::string, std::string>>& env = {},
                                     int stdin_fd = -1);

// The same, with a shell in front: `/bin/sh -c shell_cmd`. Pipes, redirects
// and globs are part of what a shell tool is for. Implemented as a call to
// spawn_argv, so there is one spawn path rather than two.
[[nodiscard]] SpawnResult spawn_shell(const Posture& p, const std::string& shell_cmd,
                                      int stdout_fd, int stderr_fd, int stdin_fd = -1);

#if MAYA_OS_APPLE
// The posture compiled to seatbelt profile text -- exactly what spawn_shell
// hands sandbox_init(). For spawners that cannot use claybin's fork (jaal on
// darwin has no pidfd to adopt a foreign child by), so they run the same
// profile through /usr/bin/sandbox-exec instead. Empty + `error` on failure:
// callers must fail closed, never fall back to running unconfined.
[[nodiscard]] std::string compile_profile(const Posture& p, std::string& error);

// The darwin network gateway: agentty's filtering proxy on a kernel-chosen
// 127.0.0.1 port, started on first use and shared by every guest. 0 if it
// could not start, in which case Full network compiles to NO network.
[[nodiscard]] std::uint16_t macos_proxy_port(const std::vector<std::string>& allow_hosts);
// The http_proxy/https_proxy/ALL_PROXY assignments a guest under `p` needs
// ("K=V"), empty unless the posture is Full network and the proxy is up.
[[nodiscard]] std::vector<std::string> proxy_env(const Posture& p);
#endif

}  // namespace agentty::tools::util::sandbox::claybin_backend
