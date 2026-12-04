// tool_loading_wire_test — #98 end to end through the real encoders.
//
// The planner decides; these check the bytes each provider actually gets:
//   Anthropic  every tool on the wire, on-demand ones `defer_loading`, the
//              cache pin on a non-deferred tool, and a tool_search result
//              turned into tool_reference blocks.
//   OpenAI     on-demand tools absent, never more than 128, and a deferred
//              flag can never leak into the body.

#include "agtest.hpp"

#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "agentty/provider/anthropic/transport.hpp"
#include "agentty/provider/msg_shared.hpp"
#include "agentty/tool/tool_loading.hpp"
#include "agentty/tool/tool_plan.hpp"

using namespace agentty;
namespace tl = agentty::tools::tool_loading;
namespace tp = agentty::tools::plan;
using agentty::tools::ToolDef;
using agentty::tools::ToolOrigin;

namespace {

std::vector<ToolDef> catalog(int mcp_tools) {
    std::vector<ToolDef> c;
    for (const char* n : {"read", "edit", "shell"}) {
        ToolDef t;
        t.name.value = n;
        t.origin = ToolOrigin::Native;
        t.input_schema = {{"type", "object"}};
        c.push_back(t);
    }
    for (int i = 0; i < mcp_tools; ++i) {
        ToolDef t;
        t.name.value = "mcp__srv__tool_" + std::to_string(i);
        t.description = "tool " + std::to_string(i);
        t.origin = ToolOrigin::Mcp;
        t.origin_id = "srv";
        t.input_schema = {{"type", "object"}};
        c.push_back(t);
    }
    return c;
}

std::vector<provider::ToolSpec> plan_for(const std::vector<ToolDef>& cat, provider::Kind kind,
                                         tp::Loading mode, tp::Loaded loaded = {}) {
    provider::Selection sel;
    sel.kind = kind;
    tl::Request r;
    for (const auto& t : cat) r.pool.push_back(&t);
    r.loaded = std::move(loaded);
    r.limits = tl::limits_for(sel, 200'000);
    r.mode = mode;
    std::vector<provider::ToolSpec> out;
    (void)tl::plan_into(r, out);
    return out;
}

// A thread whose one tool_search call loaded `names`.
Thread searched(std::initializer_list<const char*> names) {
    Thread t;
    Message u;
    u.role = Role::User;
    u.text = "find tools";
    t.messages.push_back(u);
    Message a;
    a.role = Role::Assistant;
    ToolUse call;
    call.id.value = "toolu_1";
    call.name.value = "tool_search";
    call.args = {{"query", "x"}};
    std::string out = "loaded for this conversation.\n";
    for (const char* n : names)
        out += std::string{tp::kLoadedMarker} + n + " - d\n  schema: {\"type\":\"object\"}\n";
    call.status = ToolUse::Done{{}, {}, out};
    a.tool_calls.push_back(call);
    t.messages.push_back(a);
    return t;
}

// The `content` of that call's tool_result on the Anthropic wire.
nlohmann::json search_result_content(const Thread& t,
                                     const std::optional<std::vector<std::string>>& wire_tools) {
    const auto body = nlohmann::json::parse(
        provider::anthropic::messages_json_string(t, false, wire_tools));
    return body.at(2).at("content").at(0).at("content");
}

bool all_references(const nlohmann::json& content) {
    if (!content.is_array() || content.empty()) return false;
    for (const auto& b : content)
        if (b.at("type") != "tool_reference") return false;
    return true;
}

std::string search(const std::vector<ToolDef>& cat, const std::optional<SearchScope>& scope,
                   std::string query) {
    const auto r = tl::run_search(cat, scope, {{"query", std::move(query)}});
    if (!r) return "error: " + r.error().detail;
    return r->text;
}

} // namespace

TEST_CASE("tool loading wire: lean sends compact schemas in common argument names") {
    std::vector<ToolDef> cat;
    for (const char* n : {"read", "write", "edit", "apply_patch", "shell", "grep", "glob",
                          "list_dir", "test", "git_diff"}) {
        ToolDef t;
        t.name.value = n;
        t.origin = ToolOrigin::Native;
        t.description = std::string(2000, 'x');   // a long full description
        t.input_schema = {{"type", "object"}};
        cat.push_back(t);
    }
    provider::Selection sel;
    sel.kind = provider::Kind::OpenAI;
    tl::Request r;
    for (const auto& t : cat) r.pool.push_back(&t);
    r.limits = tl::limits_for(sel, 200'000);
    r.limits.lean = true;
    r.mode = tp::Loading::Auto;
    std::vector<provider::ToolSpec> out;
    (void)tl::plan_into(r, out);

    std::size_t bytes = 0;
    bool saw_edit = false, saw_search = false;
    for (const auto& s : out) {
        bytes += s.description.size() + s.input_schema.dump().size();
        CHECK(s.name != "git_diff");
        if (s.name == "edit") {
            saw_edit = true;
            const auto& p = s.input_schema["properties"];
            CHECK(p.contains("file_path"));
            CHECK(p.contains("old_string"));
            CHECK(p.contains("new_string"));
        }
        if (s.name == "tool_search") {
            saw_search = true;
            // It names the built-ins left off the wire.
            CHECK(s.description.find("git_diff") != std::string::npos);
            CHECK(s.description.find("test") != std::string::npos);
        }
    }
    CHECK(saw_edit);
    CHECK(saw_search);
    // The 8 core schemas plus tool_search stay small.
    CHECK(bytes < 7'000);
}

TEST_CASE("tool loading wire: auto goes lean for local servers and small models") {
    provider::Selection hosted;
    hosted.kind = provider::Kind::Anthropic;
    CHECK(!tl::auto_lean(hosted, 200'000, "claude-sonnet-4-5"));
    CHECK(tl::auto_lean(hosted, 32'768, "claude-sonnet-4-5"));   // a small window

    provider::Selection local;
    local.kind = provider::Kind::OpenAI;
    local.openai_endpoint.host = "127.0.0.1";
    local.openai_endpoint.port = 8080;
    local.openai_endpoint.use_tls = false;
    CHECK(tl::auto_lean(local, 200'000, "some-model"));

    provider::Selection api;
    api.kind = provider::Kind::OpenAI;
    CHECK(tl::auto_lean(api, 200'000, "qwen3-coder:30b"));      // <= 32B by its id
    CHECK(!tl::auto_lean(api, 200'000, "qwen3-coder:480b"));
    CHECK(!tl::auto_lean(api, 400'000, "gpt-5"));
}

TEST_CASE("tool loading wire: Anthropic defers, OpenAI omits (#98)") {
    const auto cat = catalog(200);
    const auto a = plan_for(cat, provider::Kind::Anthropic, tp::Loading::OnDemand);
    const auto o = plan_for(cat, provider::Kind::OpenAI, tp::Loading::OnDemand);

    std::size_t a_deferred = 0;
    for (const auto& s : a) a_deferred += s.defer_loading ? 1 : 0;
    CHECK(a.size() == cat.size() + 1);           // every tool + tool_search
    CHECK(a_deferred == 200);
    CHECK(a.back().name == "tool_search");
    CHECK(!a.back().defer_loading);

    for (const auto& s : o) CHECK(!s.defer_loading);
    CHECK(o.size() == 3 + 1);                    // natives + tool_search
    CHECK(o.back().name == "tool_search");
    // The search tool names what it can find.
    CHECK(o.back().description.find("srv (200 tools)") != std::string::npos);
}

TEST_CASE("tool loading wire: OpenAI never gets more than 128 tools") {
    const auto cat = catalog(500);
    const auto o = plan_for(cat, provider::Kind::OpenAI, tp::Loading::All);
    CHECK(o.size() <= 128);
    CHECK(o.back().name == "tool_search");       // the rest stay reachable
    // And the chat encoder drops anything deferred, as a backstop.
    std::vector<provider::ToolSpec> mixed = o;
    mixed.push_back({"leak", "x", {{"type", "object"}}, false, /*defer_loading=*/true});
    CHECK(provider::wire::openai_chat_tools(mixed).size() == o.size());
}

TEST_CASE("tool loading wire: a tool_search hit on Anthropic is a tool_reference") {
    Thread t;
    Message u;
    u.role = Role::User;
    u.text = "decompile main";
    t.messages.push_back(u);
    Message a;
    a.role = Role::Assistant;
    ToolUse call;
    call.id.value = "toolu_1";
    call.name.value = "tool_search";
    call.args = {{"query", "decompile"}};
    call.status = ToolUse::Done{{}, {}, std::string{"1 tool loaded for this conversation.\n"}
        + std::string{tp::kLoadedMarker} + "mcp__bn__decompile_function - Decompile\n"
        + "  schema: {\"type\":\"object\"}\n"};
    a.tool_calls.push_back(call);
    t.messages.push_back(a);

    const auto body = nlohmann::json::parse(provider::anthropic::messages_json_string(t));
    // messages[2] is the user turn carrying the tool_result.
    const auto& content = body.at(2).at("content");
    REQUIRE(content.is_array());
    const auto& result = content.at(0);
    CHECK(result.at("type") == "tool_result");
    bool ref = false, other = false;
    for (const auto& b : result.at("content")) {
        if (b.at("type") == "tool_reference" && b.at("tool_name") == "mcp__bn__decompile_function")
            ref = true;
        else
            other = true;
    }
    CHECK(ref);
    // The live API 400s a tool_result mixing references with other blocks.
    CHECK(!other);
    // And the thread now counts it as loaded.
    CHECK(tp::loaded_in(t).contains("mcp__bn__decompile_function"));
}

TEST_CASE("tool loading wire: a loaded tool stays on the OpenAI wire next turn") {
    const auto cat = catalog(200);
    const auto before = plan_for(cat, provider::Kind::OpenAI, tp::Loading::OnDemand);
    const auto after = plan_for(cat, provider::Kind::OpenAI, tp::Loading::OnDemand,
                                {"mcp__srv__tool_150"});
    bool found = false;
    for (const auto& s : after) found |= s.name == "mcp__srv__tool_150";
    CHECK(found);
    CHECK(after.size() == before.size() + 1);
}

// ── tool_reference only for tools the request defines ────────────────────
// The API fails a request that references a tool missing from `tools`, and
// the result stays in history, so every later request in the thread would
// fail too. Such a result goes as text instead.

TEST_CASE("tool loading wire: references go out when every name is defined, deferred or loaded") {
    const auto t = searched({"mcp__a__one", "mcp__a__two"});
    // A tool loaded since the search is no longer deferred; the old result
    // keeps its references so its bytes (and the prompt cache) don't change.
    const auto c = search_result_content(t, std::vector<std::string>{"read", "mcp__a__one", "mcp__a__two"});
    CHECK(all_references(c));
    CHECK(c.size() == 2);
}

TEST_CASE("tool loading wire: a name the request doesn't define sends the result as text") {
    const auto t = searched({"mcp__a__one", "mcp__gone__tool"});
    const auto c = search_result_content(t, std::vector<std::string>{"read", "mcp__a__one"});
    REQUIRE(c.is_string());
    CHECK(c.get<std::string>().find("mcp__gone__tool") != std::string::npos);
}

TEST_CASE("tool loading wire: a request with no tools sends the result as text") {
    // Compaction, a forced final report, tools off: history, no `tools`.
    const auto c = search_result_content(searched({"mcp__a__one"}), std::vector<std::string>{});
    CHECK(c.is_string());
}

TEST_CASE("tool loading wire: no tool list given skips the check") {
    CHECK(all_references(search_result_content(searched({"mcp__a__one"}), std::nullopt)));
}

// ── run_search within the request's scope ────────────────────────────────

namespace {

std::vector<ToolDef> scope_catalog() {
    std::vector<ToolDef> c;
    for (const char* n : {"read", "git_log", "web_fetch"}) {
        ToolDef t;
        t.name.value = n;
        t.origin = ToolOrigin::Native;
        t.description = std::string{n} + " tool";
        t.input_schema = {{"type", "object"}};
        c.push_back(t);
    }
    ToolDef m;
    m.name.value = "mcp__srv__fetch_page";
    m.description = "Fetch a page";
    m.origin = ToolOrigin::Mcp;
    m.origin_id = "srv";
    m.input_schema = {{"type", "object"}};
    c.push_back(m);
    return c;
}

} // namespace

TEST_CASE("tool search scope: finds an on-demand native (the lean-profile miss)") {
    const auto cat = scope_catalog();
    const SearchScope scope{{"git_log", "web_fetch", "mcp__srv__fetch_page"}, {"read"}};
    const auto out = search(cat, scope, "select:git_log,web_fetch");
    CHECK(out.find(std::string{tp::kLoadedMarker} + "git_log") != std::string::npos);
    CHECK(out.find(std::string{tp::kLoadedMarker} + "web_fetch") != std::string::npos);
}

TEST_CASE("tool search scope: never returns a tool the turn left out") {
    // The prefill turned off MCP: the plan never saw the plugin tool.
    const auto cat = scope_catalog();
    const SearchScope scope{{"git_log", "web_fetch"}, {"read"}};
    CHECK(search(cat, scope, "select:mcp__srv__fetch_page").find(tp::kLoadedMarker) == std::string::npos);
    const auto kw = search(cat, scope, "fetch page");
    CHECK(kw.find("mcp__srv__fetch_page") == std::string::npos);
}

TEST_CASE("tool search scope: an empty scope finds nothing") {
    const auto out = search(scope_catalog(), SearchScope{}, "select:git_log");
    CHECK(out.find(tp::kLoadedMarker) == std::string::npos);
}

TEST_CASE("tool search scope: select: of a loaded tool says it is already loaded") {
    const SearchScope scope{{"web_fetch"}, {"read", "git_log"}};
    const auto out = search(scope_catalog(), scope, "select:git_log");
    CHECK(out.find("Already loaded") != std::string::npos);
    CHECK(out.find("git_log") != std::string::npos);
    // Nothing is loaded by this answer, so no marker for loaded_in to read.
    CHECK(out.find(tp::kLoadedMarker) == std::string::npos);
}

TEST_CASE("tool search scope: select: of a loaded name never loads a server's tool of that short name") {
    auto cat = scope_catalog();
    ToolDef fs;
    fs.name.value = "mcp__fs__read";
    fs.description = "Read a file over fs";
    fs.origin = ToolOrigin::Mcp;
    fs.origin_id = "fs";
    fs.input_schema = {{"type", "object"}};
    cat.insert(cat.begin(), fs);   // first in the catalog, so order can't save us
    const SearchScope scope{{"mcp__fs__read", "git_log"}, {"read"}};
    const auto out = search(cat, scope, "select:read");
    CHECK(out.find("Already loaded") != std::string::npos);
    CHECK(out.find(tp::kLoadedMarker) == std::string::npos);
    // Asking for it by its full name still loads it.
    CHECK(search(cat, scope, "select:mcp__fs__read").find(std::string{tp::kLoadedMarker} + "mcp__fs__read")
          != std::string::npos);
}

TEST_CASE("tool search scope: a mixed select: loads the new tools and names the loaded ones") {
    const SearchScope scope{{"git_log", "web_fetch"}, {"read"}};
    const auto out = search(scope_catalog(), scope, "select:git_log,read");
    CHECK(out.find(std::string{tp::kLoadedMarker} + "git_log") != std::string::npos);
    CHECK(out.find("Already loaded, call directly: read.") != std::string::npos);
    CHECK(out.find(std::string{tp::kLoadedMarker} + "read") == std::string::npos);
}

TEST_CASE("tool search scope: no scope searches the catalog outside the lean core") {
    const auto cat = scope_catalog();
    CHECK(search(cat, std::nullopt, "select:git_log").find(std::string{tp::kLoadedMarker} + "git_log")
          != std::string::npos);
    CHECK(search(cat, std::nullopt, "select:read").find(tp::kLoadedMarker) == std::string::npos);
}
