#pragma once
// AGENTTY_STATIC_ASSERT_MSG(cond, msg): static_assert with a computed message
// (P2741: GCC 14, Clang 17) where the compiler takes one, so a failure can
// name what is wrong; a plain static_assert elsewhere (MSVC), which still
// fails the build. A macro because the message argument cannot be dropped
// any other way.

#if defined(__cpp_static_assert) && __cpp_static_assert >= 202306L
#define AGENTTY_STATIC_ASSERT_MSG(cond, msg) static_assert(cond, msg)
#else
#define AGENTTY_STATIC_ASSERT_MSG(cond, msg) static_assert(cond)
#endif
