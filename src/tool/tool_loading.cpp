// agentty::tools::tool_loading — see tool_loading.hpp.

#include "agentty/tool/tool_loading.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "agentty/domain/catalog.hpp"
#include "agentty/io/persistence.hpp"
#include "agentty/mcp/client.hpp"
#include "agentty/prefill/policy.hpp"
#include "agentty/provider/selection.hpp"
#include "agentty/tool/subagent.hpp"
#include "agentty/util/snapshot.hpp"
#include "agentty/util/dbglog.hpp"
#include "agentty/util/logx.hpp"

namespace agentty::tools::tool_loading {

namespace {

util::AtomicSnapshot<plan::Loading>& slot() {
    static util::AtomicSnapshot<plan::Loading> s;
    return s;
}

util::AtomicSnapshot<plan::Profile>& profile_slot() {
    static util::AtomicSnapshot<plan::Profile> s;
    return s;
}

// ── The lean schemas ───────────────────────────────────────────────────────
//
// What a lean request advertises for each core tool, in place of the full
// schema. Two rules, both from what small models are trained on:
//
//  * The argument NAMES other harnesses use (Claude Code, opencode, pi):
//    file_path, old_string / new_string / replace_all, command / timeout,
//    offset / limit. Every one is already accepted by the dispatchers as an
//    alias of ours (mcp-cpp ArgReader, canonify_tool_args), so the tool runs
//    exactly the same code; only the vocabulary the model sees changes.
//  * One or two sentences each, and only the arguments a model needs. The
//    full descriptions teach agentty-specific affordances (display_description,
//    head_lines, block context) that a frontier model uses well and a small
//    model spends attention on.
//
// The full tool still accepts every argument it always did: a model that
// knows more can pass more.
nlohmann::json obj(std::initializer_list<std::pair<const char*, nlohmann::json>> props,
                   std::initializer_list<const char*> required) {
    nlohmann::json p = nlohmann::json::object();
    for (const auto& [k, v] : props) p[k] = v;
    nlohmann::json r = nlohmann::json::array();
    for (const char* k : required) r.push_back(k);
    return {{"type", "object"}, {"properties", std::move(p)}, {"required", std::move(r)}};
}
nlohmann::json str(const char* d)  { return {{"type", "string"}, {"description", d}}; }
nlohmann::json num(const char* d)  { return {{"type", "integer"}, {"description", d}}; }
nlohmann::json flag(const char* d) { return {{"type", "boolean"}, {"description", d}}; }

struct LeanSchema { std::string_view name; std::string description; nlohmann::json schema; };

const std::vector<LeanSchema>& lean_schemas() {
    static const std::vector<LeanSchema> s = [] {
        std::vector<LeanSchema> v;
        v.push_back({"read",
            "Read a file. Returns numbered lines. Use offset and limit for a slice of a large file.",
            obj({{"file_path", str("Path to the file")},
                 {"offset", num("First line to read (1-based)")},
                 {"limit", num("Number of lines to read")}},
                {"file_path"})});
        v.push_back({"write",
            "Create or overwrite a file with the given content.",
            obj({{"file_path", str("Path to the file")},
                 {"content", str("The full file content")}},
                {"file_path", "content"})});
        v.push_back({"edit",
            "Replace old_string with new_string in a file. old_string must match the file "
            "(whitespace may differ) and be unique unless replace_all is true. Read the file first.",
            obj({{"file_path", str("Path to the file")},
                 {"old_string", str("Exact text to replace")},
                 {"new_string", str("Text to put in its place")},
                 {"replace_all", flag("Replace every occurrence")}},
                {"file_path", "old_string", "new_string"})});
        v.push_back({"apply_patch",
            "Apply a unified diff (--- a/x / +++ b/x headers, @@ hunks) to one or more files.",
            obj({{"patch", str("The diff")}}, {"patch"})});
        v.push_back({"shell",
            "Run a shell command in the workspace and return its output and exit code. "
            "Use it to run tests, builds and git.",
            obj({{"command", str("The command to run")},
                 {"timeout", num("Seconds before it is stopped (default 60, max 600)")}},
                {"command"})});
        v.push_back({"grep",
            "Search file contents with a regex. Returns matching lines with file and line number.",
            obj({{"pattern", str("Regex to search for")},
                 {"path", str("Directory or file to search (default: workspace)")},
                 {"glob", str("Only files matching this glob, e.g. *.py")}},
                {"pattern"})});
        v.push_back({"glob",
            "Find files by name pattern, e.g. **/*.py.",
            obj({{"pattern", str("Glob pattern")},
                 {"path", str("Directory to search (default: workspace)")}},
                {"pattern"})});
        v.push_back({"list_dir",
            "List a directory's files and subdirectories.",
            obj({{"path", str("Directory (default: workspace)")}}, {})});
        return v;
    }();
    return s;
}

const LeanSchema* lean_schema(std::string_view name) {
    for (const auto& s : lean_schemas())
        if (s.name == name) return &s;
    return nullptr;
}

// What one search returns by default, and at most.
constexpr std::size_t kDefaultHits = 5;
constexpr std::size_t kMaxHits = 20;

} // namespace

ExecResult run_search(const std::vector<ToolDef>& catalog,
                      const std::optional<SearchScope>& scope,
                      const nlohmann::json& args) {
    std::string query;
    if (args.is_object() && args.contains("query") && args["query"].is_string())
        query = args["query"].get<std::string>();
    if (query.empty())
        return std::unexpected(ToolError::invalid_args(
            "query is required: words describing the task, or select:<name>[,<name>]"));
    std::size_t k = kDefaultHits;
    if (args.is_object() && args.contains("limit") && args["limit"].is_number_integer())
        k = static_cast<std::size_t>(std::clamp<long long>(args["limit"].get<long long>(),
                                                           1, static_cast<long long>(kMaxHits)));

    auto usable = [](const ToolDef& t) {
        return t.advertise && t.skipped.empty() && !withheld_by_policy(t)
            && t.name.value != plan::kSearchToolName;
    };
    auto pick = [&](const std::vector<std::string>& names) {
        const std::unordered_set<std::string_view> want(names.begin(), names.end());
        std::vector<ToolDef> out;
        for (const auto& t : catalog)
            if (want.contains(t.name.value) && usable(t)) out.push_back(t);
        return out;
    };
    std::vector<ToolDef> searchable;
    if (scope) {
        // Only what this request left on demand: never a tool the turn
        // filtered out, and never one the model can already call.
        searchable = pick(scope->on_demand);
    } else {
        // No plan behind this call (mcp-serve, or a call run with no turn in
        // flight): the whole catalog, minus the core tools every plan loads.
        for (const auto& t : catalog)
            if (usable(t) && !(t.origin == ToolOrigin::Native && plan::is_lean_core(t.name.value)))
                searchable.push_back(t);
    }
    const std::size_t n_searchable = searchable.size();

    // select: resolves each name against the loaded tools too, so a loaded
    // `read` beats an on-demand `mcp__fs__read`, and is reported, not loaded.
    std::vector<plan::Hit> hits;
    std::vector<std::string> already;
    if (scope && query.starts_with("select:")) {
        const std::size_t n_on_demand = searchable.size();
        for (auto& t : pick(scope->loaded)) searchable.push_back(std::move(t));
        for (const auto& h : plan::search(searchable, query, k)) {
            if (static_cast<std::size_t>(h.tool - searchable.data()) < n_on_demand)
                hits.push_back(h);
            else
                already.push_back(h.tool->name.value);
        }
    } else {
        hits = plan::search(searchable, query, k);
    }
    // A miss logs ok=1 like a hit; the count is what tells them apart.
    AGT_LOG(Tool, Debug, "tool_search.result", "hits={} already={} searchable={} scoped={}",
            hits.size(), already.size(), n_searchable, scope ? 1 : 0);

    ToolOutput out;
    // No `loaded:` marker for these: this result loads nothing for them.
    std::string already_note;
    if (!already.empty()) {
        already_note = "Already loaded, call directly:";
        for (const auto& n : already) already_note += " " + n;
        already_note += ".";
    }
    if (hits.empty()) {
        if (!already_note.empty()) {
            out.text = std::move(already_note);
            return out;
        }
        out.text = "No tools matched \"" + query + "\". Try other words, the server's "
                   "name, or select:<exact_name>. " + std::to_string(n_searchable)
                 + " tools are searchable.";
        return out;
    }
    // Header, then one `loaded:` line per hit. That marker is what the thread
    // reads back (plan::loaded_in) to keep these tools on the wire, and what
    // the Anthropic wire turns into tool_reference blocks. Each hit carries
    // its schema too, so a wire that can't load tools mid-turn still lets the
    // model call it right away by name.
    out.text = std::to_string(hits.size()) + (hits.size() == 1 ? " tool" : " tools")
             + " loaded for this conversation. Call them by name.\n";
    if (!already_note.empty()) out.text += already_note + "\n";
    for (const auto& h : hits) {
        const auto& t = *h.tool;
        std::string desc = t.description;
        if (const auto nl = desc.find('\n'); nl != std::string::npos) desc.resize(nl);
        if (desc.size() > 200) desc = desc.substr(0, 197) + "...";
        out.text += std::string{plan::kLoadedMarker} + t.name.value + " - " + desc + "\n";
        out.text += "  schema: "
                  + (t.input_schema.is_null() ? std::string{"{}"} : t.input_schema.dump()) + "\n";
    }
    return out;
}

void seed(Io io) {
    if (slot().load()) return;
    plan::Loading l = plan::Loading::Auto;
    plan::Profile pr = plan::Profile::Auto;
    try {
        const auto s = persistence::load_settings(io);
        l  = plan::loading_from(s.tool_loading);
        pr = plan::profile_from(s.tool_profile);
    } catch (const std::exception& e) {
        util::dbglog("tool_loading.seed", e.what());
    } catch (...) {
        util::dbglog("tool_loading.seed", "non-std exception");
    }
    (void)profile_slot().store_if_empty(std::move(pr));
    (void)slot().store_if_empty(std::move(l));
}

plan::Loading current() {
    const auto s = slot().load();
    return s ? *s : plan::Loading::Auto;
}

void install(plan::Loading l) { slot().store(std::move(l)); }

plan::Profile current_profile() {
    if (const char* e = std::getenv("AGENTTY_TOOL_PROFILE"); e && e[0])
        return plan::profile_from(e);
    const auto s = profile_slot().load();
    return s ? *s : plan::Profile::Auto;
}

void install_profile(plan::Profile p) { profile_slot().store(std::move(p)); }

bool auto_lean(const provider::Selection& sel, std::size_t context_window,
               std::string_view model) {
    // A model the catalog already calls weak at tools.
    if (!model.empty() && is_weak_model(model)) return true;
    // A small window: 14k of schemas is a real share of 32k, and these are
    // the servers small models run on.
    if (context_window > 0 && context_window <= 65'536) return true;
    // A server you run (llama.cpp, Ollama, vLLM, LM Studio on this box or
    // the LAN). The model there is almost always small, the prefill is paid
    // on your own GPU, and the compact system prompt already applies to
    // exactly this set (prefill::uses_local_prompt).
    if (sel.kind == provider::Kind::OpenAI && prefill::uses_local_prompt(sel)) return true;
    // Known size, small: <= 32B total parameters.
    if (!model.empty()) {
        const int b = ModelCapabilities::from_id(model).params_b;
        if (b > 0 && b <= 32) return true;
    }
    return false;
}

const ToolDef& search_tool() {
    static const ToolDef def = [] {
        ToolDef d;
        d.name.value = std::string{plan::kSearchToolName};
        d.description =
            "Find and load more tools. Many tools are not loaded yet to save "
            "context; search by what you want to do (any language, typos are "
            "fine), a server name, or select:<exact_name>[,<name>] to load known "
            "names. Loaded tools stay available for the rest of the conversation. "
            "Search before telling the user a capability is missing.";
        d.input_schema = {
            {"type", "object"},
            {"properties", {
                {"query", {{"type", "string"},
                           {"description", "What you need, e.g. \"decompile a function\", "
                                           "\"slack\", or \"select:mcp__gh__list_prs\"."}}},
                {"limit", {{"type", "integer"},
                           {"description", "How many tools to load (default 5, max 20)."}}},
            }},
            {"required", {"query"}},
        };
        d.origin = ToolOrigin::Mcp;      // not native: the planner adds it
        d.origin_id = "catalog";
        d.effects = EffectSet{};         // pure: reads the catalog only
        d.scheduling_effects = d.effects;
        d.max_output_chars = 30'000;
        d.output_truncation = OutputTruncation::Head;
        d.timeout = std::chrono::milliseconds{10'000};
        d.execute = [](const maya::unlocked&, const nlohmann::json& args,
                       const CallContext& ctx) -> ExecResult {
            const Catalog cat = wire_tools();
            return run_search(*cat, ctx.search_scope, args);
        };
        return d;
    }();
    return def;
}

plan::Limits limits_for(const provider::Selection& sel, std::size_t context_window,
                        std::string_view model) {
    plan::Limits l;
    l.context_window = context_window;
    // Small local models don't search for tools reliably; give them what
    // fits instead. The same family list that hides footgun tools from them.
    l.search_capable = model.empty() || !is_weak_model(model);
    switch (current_profile()) {
        case plan::Profile::Full: l.lean = false; break;
        case plan::Profile::Lean: l.lean = true;  break;
        case plan::Profile::Auto: l.lean = auto_lean(sel, context_window, model); break;
    }
    if (sel.kind == provider::Kind::Anthropic) {
        // Anthropic takes deferred tools (up to 10,000) and expands
        // tool_reference blocks itself. Measured on the subscription
        // endpoint too: 124 tools, defer_loading and tool_reference all 200.
        l.discovery = plan::Discovery::DeferredReferences;
        l.max_tools = 0;
    } else {
        // OpenAI chat and Gemini reject >128 tools; OpenAI-compatible servers
        // copy that shape, and no model picks well past it anyway.
        l.discovery = plan::Discovery::ClientSide;
        l.max_tools = 128;
    }
    // AGENTTY_MCP_TOOL_BUDGET still works: it overrides the per-request cap
    // on loaded tools (0 = no cap). Unparsable or negative keeps the default.
    if (const char* e = std::getenv("AGENTTY_MCP_TOOL_BUDGET"); e && e[0]) {
        char* end = nullptr;
        const long v = std::strtol(e, &end, 10);
        if (end && *end == '\0' && v >= 0) l.max_tools = static_cast<std::size_t>(v);
    }
    return l;
}

plan::Plan plan_into(const Request& r, std::vector<provider::ToolSpec>& out) {
    // The planner works on a flat catalog. Build it from the caller's pool
    // (already filtered by policy and per-caller rules) plus tool_search.
    // A tool whose schema would fail the whole request never goes out.
    std::vector<ToolDef> flat;
    flat.reserve(r.pool.size());
    std::string skipped_note;
    for (const auto* t : r.pool) {
        if (!t || t->name.value == plan::kSearchToolName) continue;
        if (!t->skipped.empty()) {
            // Say so, so the model can explain a missing tool instead of
            // guessing (Claude Code does the same).
            if (skipped_note.size() < 1'500)
                skipped_note += "\n- " + t->origin_id + "/" + (t->origin_tool.empty() ? t->name.value : t->origin_tool)
                              + ": " + t->skipped;
            continue;
        }
        flat.push_back(*t);
    }
    ToolDef search = search_tool();
    // A model that can't search well gets everything it can take up front,
    // the way Claude Code and Codex gate tool search on the model. Lean is
    // the exception: it exists to keep the wire small, so the rest stays on
    // demand and tool_search is how a small model reaches it.
    const plan::Loading mode = (r.limits.search_capable || r.limits.lean)
                                   ? r.mode : plan::Loading::All;
    auto p = plan::make_plan(flat, r.loaded, &search, mode, r.limits);
    // Skipped tools are named for the model so it can explain a missing
    // tool: on tool_search when it's there, else on the first plugin tool.
    bool skipped_said = false;
    if (p.search) {
        // Say what can be found, by server, with the server's own
        // instructions, so the model knows WHEN to search instead of saying a
        // capability is missing. Sorted and stable, so the bytes only change
        // when the servers do.
        std::map<std::string, std::size_t> by_server;
        std::unordered_set<const ToolDef*> loaded_now;
        for (const auto& w : p.wire)
            if (w.tool && !w.deferred) loaded_now.insert(w.tool);
        for (const auto& t : flat)
            if (t.advertise && !loaded_now.contains(&t)) ++by_server[t.origin_id];
        std::map<std::string, std::string> notes;
        for (auto& [srv, text] : r.server_instructions) notes[srv] = text;
        std::string list;
        for (const auto& [srv, n] : by_server) {
            if (srv.empty()) continue;
            list += "\n- " + srv + " (" + std::to_string(n) + (n == 1 ? " tool)" : " tools)");
            if (auto it = notes.find(srv); it != notes.end()) list += ": " + it->second;
        }
        if (!list.empty())
            search.description += "\n\nServers with tools to find:" + list;
        // Lean: name the built-in tools left off the wire, so a small model
        // knows `test`, `git_diff` or `web_fetch` exist and can load one with
        // select:<name> instead of concluding the capability is missing.
        if (r.limits.lean) {
            std::string natives;
            for (const auto& t : flat)
                if (t.origin == ToolOrigin::Native && t.advertise && !loaded_now.contains(&t)
                    && t.name.value != plan::kSearchToolName) {
                    if (!natives.empty()) natives += ", ";
                    natives += t.name.value;
                }
            if (!natives.empty())
                search.description += "\n\nBuilt-in tools you can load with select:<name>: "
                                    + natives + ".";
        }
        if (!skipped_note.empty()) {
            search.description += "\n\nLeft out because their input schema is invalid (the "
                                  "server needs fixing):" + skipped_note;
            skipped_said = true;
        }
        for (auto& w : p.wire)
            if (w.tool && w.tool->name.value == plan::kSearchToolName) w.tool = &search;
    }
    for (const auto& w : p.wire) {
        const auto& t = *w.tool;
        // Lean: the core tools go out in their compact form.
        if (r.limits.lean && t.origin == ToolOrigin::Native && !w.deferred)
            if (const auto* ls = lean_schema(t.name.value)) {
                out.push_back({t.name.value, ls->description, ls->schema,
                               t.eager_input_streaming, false});
                continue;
            }
        std::string desc = t.description;
        if (!skipped_said && !skipped_note.empty() && t.origin == ToolOrigin::Mcp) {
            desc += "\n\n(agentty: some plugin tools were left out because their input schema "
                    "is invalid:" + skipped_note + ")";
            skipped_said = true;
        }
        out.push_back({t.name.value, std::move(desc), t.input_schema,
                       t.eager_input_streaming, w.deferred});
    }
    // The Placement pointers point into `flat`; don't hand them back.
    for (auto& w : p.wire) w.tool = nullptr;
    return p;
}

void annotate(mcp::PluginModel& m) {
    const plan::Loading mode = current();
    m.loading = std::string{plan::to_string(mode)};

    // The model a new thread would run, for its window.
    std::size_t window = 0;
    if (const auto cfg = subagent::current(); cfg.installed && !cfg.model.empty()) {
        for (const auto& mi : cfg.candidates)
            if (mi.id.value == cfg.model && mi.context_window > 0) {
                window = static_cast<std::size_t>(mi.context_window);
                break;
            }
        if (window == 0)
            window = static_cast<std::size_t>(std::max(0, catalog_context_window_for(cfg.model)));
    }
    m.context_window = window;

    const Catalog cat = wire_tools();
    Request r;
    for (const auto& t : *cat)
        if (!withheld_by_policy(t)) r.pool.push_back(&t);
    std::string model_id;
    if (const auto cfg = subagent::current(); cfg.installed) model_id = cfg.model;
    r.limits = limits_for(provider::active(), window, model_id);
    r.mode = mode;
    std::vector<provider::ToolSpec> specs;
    const auto p = plan_into(r, specs);

    // Which (server, tool) pairs ride the wire, keyed by the ToolDef's own
    // origin: the wire name may be shortened and hashed, the origin isn't.
    // Deferred specs are tracked apart from full ones: both reach the model,
    // but only one of them costs schema tokens up front.
    std::unordered_set<std::string> on_wire_names, deferred_names;
    for (const auto& s : specs)
        (s.defer_loading ? deferred_names : on_wire_names).insert(s.name);
    std::unordered_set<std::string> on_wire;          // "server\0tool"
    std::unordered_set<std::string> deferred;         // "server\0tool"
    std::unordered_map<std::string, std::string> skipped;
    for (const auto& t : *cat) {
        if (t.origin != ToolOrigin::Mcp || t.origin_tool.empty()) continue;
        const std::string key = t.origin_id + '\0' + t.origin_tool;
        if (!t.skipped.empty()) skipped[key] = t.skipped;
        else if (on_wire_names.contains(t.name.value)) on_wire.insert(key);
        else if (deferred_names.contains(t.name.value)) deferred.insert(key);
    }
    m.loaded_count = 0;
    m.on_demand_count = 0;
    m.cap = {};
    for (auto& srv : m.servers) {
        if (srv.disabled || !srv.connected || srv.passthrough) continue;
        for (auto& t : srv.tools) {
            if (!t.enabled) continue;
            const std::string key = srv.name + '\0' + t.name;
            if (auto it = skipped.find(key); it != skipped.end()) {
                t.skipped = it->second;
                ++m.cap.skipped_by_schema;
                continue;
            }
            t.on_demand = !on_wire.contains(key);
            (t.on_demand ? m.on_demand_count : m.loaded_count) += 1;
            if (deferred.contains(key)) ++m.cap.deferred;
            // capped_by_provider means exactly one thing: the cap put tools
            // off the wire even though the setting was "load all". That is
            // the only case where a tool the user asked for was refused.
            else if (t.on_demand && p.capped_by_provider)
                ++m.cap.skipped_by_budget;
        }
    }
    m.schema_tokens = p.schema_tokens;
    m.capped_by_provider = p.capped_by_provider;
    m.cap.max_tools = r.limits.max_tools;
}

static_assert(plan::kSearchToolName == prefill::kSearchTool);

prefill::Reach reach_of(const std::vector<const ToolDef*>& pool, const plan::Plan& plan) {
    prefill::Reach r;
    for (const ToolDef* t : pool)
        if (t->origin == ToolOrigin::Native) r.natives.set_tool(t->name.value, true);
    r.search = plan.search;
    return r;
}

std::vector<const ToolDef*> pool_of(const std::vector<ToolDef>& catalog,
                                    std::function_ref<bool(const ToolDef&)> keep) {
    std::vector<const ToolDef*> pool;
    for (const auto& t : catalog)
        if (!withheld_by_policy(t) && keep(t)) pool.push_back(&t);
    return pool;
}

} // namespace agentty::tools::tool_loading
