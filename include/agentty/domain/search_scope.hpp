#pragma once
// agentty::SearchScope -- what tool_search may return for one request (#98).
//
// The request's tool plan decides it: the tools it left on demand, and the
// ones it already put on the wire. tool_search searches only `on_demand`, so
// it never returns a tool the turn filtered out (prefill, weak model,
// subagent type) or one the model can already call.
//
// Names, not ToolDef pointers: the catalog can be replaced between the plan
// and the call, and a name re-resolves against whatever is live then.

#include <string>
#include <vector>

namespace agentty {

struct SearchScope {
    std::vector<std::string> on_demand;   // reachable only through tool_search
    std::vector<std::string> loaded;      // on the wire, callable directly

    friend bool operator==(const SearchScope&, const SearchScope&) = default;
};

} // namespace agentty
