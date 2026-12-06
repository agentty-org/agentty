# prefill_layering.cmake — prefill/ may use tool/, tool/ may not use prefill/.
#
# prefill/ builds the system prompt. It READS the world through tool/ (the
# memory store, skills, the sandbox, the workspace root), so the dependency
# runs prefill -> tool. #142 moved the prompt out of provider/ and left the
# two including each other; this keeps the cycle from coming back:
#
#   * a fact both need lives below both (provider::runs_locally, the
#     domain/prefill_config.hpp types: Reach, SectionSet, kSearchTool);
#   * prompt TEXT lives in prefill/ (blocks/), and tool/ asks for it.
#
# The one exception is the host composition in src/tool/mcp_tools_backends.cpp:
# it wires the subagent runner and proactive retrieval to the app, and those
# need a finished prompt (prefill::subagent_prompt) and the ids a prompt shows
# (prefill::learned_ids_in_prompt). It is the composition root of the tool
# layer, not part of its core. Anything else that needs prefill/ belongs there
# or above (runtime/, acp/).
#
# Usage: cmake -DROOT=<repo root> -P prefill_layering.cmake
if(NOT DEFINED ROOT)
    message(FATAL_ERROR "prefill_layering: -DROOT=<repo root> required")
endif()
set(_allowed "src/tool/mcp_tools_backends.cpp")
file(GLOB_RECURSE _files
     "${ROOT}/src/tool/*.cpp" "${ROOT}/src/tool/*.hpp"
     "${ROOT}/include/agentty/tool/*.hpp")
set(_offenders "")
foreach(_f IN LISTS _files)
    file(RELATIVE_PATH _rel "${ROOT}" "${_f}")
    if(_rel IN_LIST _allowed)
        continue()
    endif()
    file(STRINGS "${_f}" _hits REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"]agentty/prefill/")
    foreach(_h IN LISTS _hits)
        string(STRIP "${_h}" _h)
        list(APPEND _offenders "    ${_rel}: ${_h}")
    endforeach()
endforeach()
if(_offenders)
    string(REPLACE ";" "\n" _report "${_offenders}")
    message(FATAL_ERROR
        "tool/ reached into prefill/:\n\n${_report}\n\n"
        "The dependency runs ONE WAY: prefill/ reads the world through tool/,\n"
        "never the reverse. Move a shared fact below both (provider/, domain/),\n"
        "or ask for prompt text from src/tool/mcp_tools_backends.cpp. See the\n"
        "notes at the top of tests/lint/prefill_layering.cmake.")
endif()
message(STATUS "prefill_layering ok: tool/ does not include prefill/")
