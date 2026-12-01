// cmd_composer_editor.cpp — the EFFECT half of ^E (edit the prompt in
// $AGENTTY_EDITOR / $EDITOR). update/composer.cpp decides whether the
// editor may open; this file does the file IO and runs the child.

#include <maya/core/target.hpp>
#include "agentty/runtime/app/cmd_composer_editor.hpp"

#include <expected>
#include <string>
#include <utility>

#include "agentty/runtime/msg.hpp"

#if !MAYA_OS_WINDOWS
    #include <cerrno>
    #include <csignal>
    #include <cstring>
    #include <ctime>
    #include <filesystem>
    #include <format>
    #include <poll.h>
    #include <maya/runtime.hpp>
    #include "agentty/dirs/dirs.hpp"
    #include "agentty/io/shared_file.hpp"
#endif

namespace agentty::app::cmd {

namespace {

using Result = std::expected<std::string, std::string>;

#if !MAYA_OS_WINDOWS

namespace fs = std::filesystem;

// Removes the buffer on every path out of run_editor, success or not.
struct BufferFile {
    fs::path path;
    ~BufferFile() { std::error_code ec; fs::remove(path, ec); }
};

// Waits for the editor. INT/QUIT are ignored meanwhile, as system() does,
// so a ^C typed in the editor cannot take agentty down with it.
[[nodiscard]] Result wait_for(maya::platform::posix_process& proc) {
    struct sigaction ign{}, old_int{}, old_quit{};
    ign.sa_handler = SIG_IGN;
    ::sigaction(SIGINT,  &ign, &old_int);
    ::sigaction(SIGQUIT, &ign, &old_quit);
    pollfd pe{proc.exit_handle().get(), POLLIN, 0};
    while (::poll(&pe, 1, -1) < 0 && errno == EINTR) {}
    const auto status = proc.reap();
    ::sigaction(SIGINT,  &old_int,  nullptr);
    ::sigaction(SIGQUIT, &old_quit, nullptr);

    if (!status) return std::unexpected(std::string{"editor: could not read its exit status"});
    if (status->ok()) return std::string{};
    using kind = maya::platform::exit_status::kind;
    // 127 is the shell's "command not found": the variable names no program.
    if (status->how == kind::exited && status->code == 127)
        return std::unexpected(std::string{"editor not found, check AGENTTY_EDITOR / EDITOR"});
    return std::unexpected(std::format("editor {} {}, prompt left unchanged",
        status->how == kind::exited ? "exited with" : "killed by signal", status->code));
}

[[nodiscard]] Result run_editor(const std::string& text, const std::string& editor) {
    auto dir = ::agentty::dirs::resolve(::agentty::dirs::Spec{
        .root = ::agentty::dirs::Root::Project, .leaf = "cache"});
    if (!dir) return std::unexpected("editor: no project cache dir (" + dir.error().detail + ")");

    const BufferFile buf{dir->path / std::format("agentty_{}.md", static_cast<long long>(::time(nullptr)))};
    // A scratch file nobody else reads: no fsync needed.
    if (!persistence::write_atomic(IoAccess::grant(), buf.path, text,
                                   {.durability = persistence::Durability::Atomic}))
        return std::unexpected("editor: cannot write " + buf.path.string());

    // The value is a shell command, so `code --wait` or `nvim -c 'set ft=md'`
    // work; the path rides as $1, never spliced into the command text.
    namespace pf = maya::platform;
    pf::process_spec spec;
    spec.argv        = {"/bin/sh", "-c", editor + " \"$1\"", "sh", buf.path.string()};
    spec.stdin_from  = pf::stream_to::inherit;
    spec.stdout_to   = pf::stream_to::inherit;
    spec.stderr_to   = pf::stream_to::inherit;
    spec.new_session = false;   // a foreground job: it must own the tty's keys
    auto proc = pf::posix_process::spawn(spec);
    if (!proc) return std::unexpected(std::string{"editor failed to start: "} + std::strerror(proc.error().native));
    if (auto waited = wait_for(*proc); !waited) return waited;

    auto read_back = persistence::peek_file(buf.path);
    if (!read_back) return std::unexpected("editor: buffer file is gone: " + buf.path.string());
    std::string edited = std::move(*read_back);
    // Editors end the last line with a newline the prompt never had.
    while (!edited.empty() && (edited.back() == '\n' || edited.back() == '\r')) edited.pop_back();
    return edited;
}

#endif

}  // namespace

Cmd edit_in_editor(std::string text, std::string editor) {
#if !MAYA_OS_WINDOWS
    return Cmd::suspend([text = std::move(text), editor = std::move(editor)]() -> Msg {
        return Msg{ComposerEditorDone{run_editor(text, editor)}};
    });
#else
    (void)text; (void)editor;
    return Cmd::send(Msg{ComposerEditorDone{
        std::unexpected(std::string{"^E editor is not supported on Windows yet"})}});
#endif
}

}  // namespace agentty::app::cmd
