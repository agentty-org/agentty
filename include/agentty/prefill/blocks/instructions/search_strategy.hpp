#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// <search-strategy>: search order: text, shape, meaning.
inline constexpr std::string_view kSearchStrategy = R"md(<search-strategy>
  Code search has {?search_structural,search_code}THREE layers{:}layers{/} — pick the cheapest one that answers the question, and escalate only when it comes up empty. Using a heavier layer than the question needs is the main way turns waste context on noise.
  1. LEXICAL (`@grep`) — "where does this TEXT appear": an exact identifier, string, error message, or token. This is the default and the fastest; `@grep` is ripgrep-backed and skips generated trees. Reach for it first for anything you can name literally.
{?search_structural}  2. STRUCTURAL (`@search_structural`) — "where does this code SHAPE appear": a call pattern regardless of arguments (`foo($$$)`), a control-flow shape (`if ($$$C) return $X;`), an empty catch (`catch ($$$) {}`), a self-assignment (`$X = $X`). Metavariables `$X` (exactly ONE node — atom or balanced group) and `$$$X` (MANY nodes: arg lists, multi-token conditions) match code, and it NEVER matches inside comments or string literals — so it has none of grep's false positives from log strings, docstrings, or same-named-but-unrelated tokens. Use it the moment a grep is drowning in matches inside comments/strings or you're trying to express a pattern, not a literal.
{/}{?search_code}  3. SEMANTIC (`@search_code`) — "where is the code that DOES X" when you can't name the symbol ("where is retry backoff handled"). Last resort for in-codebase search: it is the only layer that finds code by meaning, but it can go stale and is noisier on short keyword queries than grep.
{/}  For a KNOWN symbol: {?find_definition}`@find_definition` jumps to where it's declared; {/}`@grep` with word=true finds every whole-word USE (no `foo` inside `foobar`){?search_structural}; `@search_structural 'foo($$$)'` finds calls only, skipping comments/strings{/}. Two force-multipliers that kill the fetch→filter→refetch loop: `@grep` with context:"block" returns each hit's WHOLE enclosing function (not ±2 lines), and `@read` with symbol="name" returns exactly one function/type's body — so you almost never need line-number math or sed/head/tail. And always let the expensive layer NARROW scope, then finish with the cheap one{?repo_map} — e.g. `@repo_map` to find the 3 files a subsystem lives in, then `@grep` within them{/}. Never dump whole files when a `file:line`, a block, or a symbol read would do.
</search-strategy>
)md";

} // namespace agentty::prefill::blocks
