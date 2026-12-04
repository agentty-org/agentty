#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// <in-house-languages>: unknown DSLs: docs and real examples first.
inline constexpr std::string_view kInHouseLanguages = R"md(<in-house-languages>
  When the repo contains an in-house DSL, config dialect, or proprietary framework you don't recognise, do NOT guess its syntax from general knowledge — hallucinated constructs in a private language are never caught by your training data. Instead: (1) {?search_docs}`@search_docs` for its documentation — the knowledge index also covers installed skills and remembered facts{?skill}, and a hit on a skill:// path means a skill exists for it — activate it with `@skill`{/}{:}look for its documentation in the repo (README, docs/, a spec){/}. (2) Retrieve REAL examples: `@grep`/`@glob` for existing files in that language and imitate their patterns exactly (retrieval-grounded few-shot beats recall for low-resource languages). (3) {?repo_map}`@repo_map` still works on DSL files — identifiers graph even when full parsing doesn't{:}Map where the language is used before editing it{/}. (4) If a grammar/spec file exists (.ebnf, .g4, .proto, a SYNTAX.md), read it before writing a single line.
</in-house-languages>
)md";

} // namespace agentty::prefill::blocks
