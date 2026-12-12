#pragma once
// agentty::Library — what is installed on disk: skills, their approvals,
// slash commands and the hooks file, as a value.
//
// Read on a worker (cmd::load_library) and held on the Model, so reducers
// and panels look things up here instead of walking the disk on the UI
// thread. Reloaded at startup and after each turn.

#include <string>
#include <vector>

#include "agentty/scope/scope.hpp"
#include "agentty/tool/commands.hpp"
#include "agentty/tool/hooks.hpp"
#include "agentty/tool/skills.hpp"
#include "agentty/util/io.hpp"

namespace agentty {

struct Library {
    bool                                  loaded = false;
    std::vector<tools::skills::Skill>     skills;
    // Cataloged vs installed, and the cap that decided — cached with the
    // discovery, so carrying it here costs no extra walk. Panels show the
    // gap instead of implying the catalog IS the library.
    tools::skills::CatalogStats           skills_catalog;
    std::vector<tools::skills::Shadowed>  shadowed;
    scope::Approvals                      skill_approvals;
    std::vector<tools::commands::Command> commands;
    std::string                           hooks_file;      // "" when none
    bool                                  hooks_pending = false;
    // Every hooks file (global, project) with its approval state.
    std::vector<tools::hooks::FileState>  hooks_files;
    // Matchers of the approved PreToolUse hooks, so kick_pending_tools can
    // tell which calls need the hook stage without reading the disk.
    std::vector<std::string>              hooks_pre_tool;
    // Subagent types that came from a project .agentty/agents/. The task card
    // tags them; reading the directories from the view would be disk IO.
    std::vector<std::string>              project_agents;

    [[nodiscard]] bool is_project_agent(std::string_view name) const noexcept {
        for (const auto& a : project_agents)
            if (a == name) return true;
        return false;
    }

    [[nodiscard]] const tools::skills::Skill* skill(std::string_view name) const noexcept {
        for (const auto& s : skills)
            if (s.name == name) return &s;
        return nullptr;
    }
    // Same scope, same name, two directories: worth flagging.
    [[nodiscard]] bool shadowed_within_scope(std::string_view name) const noexcept {
        const auto* w = skill(name);
        if (!w) return false;
        for (const auto& sh : shadowed)
            if (sh.name == name && sh.source == w->source) return true;
        return false;
    }
};

// Read everything above from disk. Worker-side only.
[[nodiscard]] Library read_library(Io);

}  // namespace agentty
