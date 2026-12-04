# prefill_purity.cmake — the prompt's text is composed from values only.
#
# prefill/ has two halves:
#
#   composing   compose: turns a config and gathered Inputs into text,
#               from the static text in blocks/. Pure, so equal inputs give equal bytes and a
#               test builds Inputs by hand instead of stubbing the world.
#   gathering   gather, user_files, policy, identity_file, budget's
#               priced_catalog: read the files, the sandbox, memory, skills
#               and the tool registry, or pick by provider.
#
# The composing half may include only domain/ headers, compose.hpp and the
# blocks: everything else in agentty (tool/, provider/, util/, io/, and
# prefill's own gathering headers) can reach the world, and one include is all
# it takes to start reading it again. The gathering half may; that is its job.
#
# Usage: cmake -DROOT=<repo root> -P prefill_purity.cmake

if(NOT DEFINED ROOT)
    message(FATAL_ERROR "prefill_purity: -DROOT=<repo root> required")
endif()

set(_pure
    "${ROOT}/include/agentty/prefill/compose.hpp"
    "${ROOT}/include/agentty/prefill/tool_mentions.hpp"
    "${ROOT}/include/agentty/prefill/sections.hpp"
    "${ROOT}/src/prefill/compose.cpp"
    "${ROOT}/src/prefill/blocks.cpp")
# Every block header: text only.
file(GLOB_RECURSE _blocks "${ROOT}/include/agentty/prefill/blocks/*.hpp")
list(APPEND _pure ${_blocks})

# What a composing file may include from agentty; any other agentty header fails.
set(_allowed "^agentty/(domain/|prefill/compose\\.hpp$|prefill/tool_mentions\\.hpp$|prefill/sections\\.hpp$|prefill/blocks/)")

set(_offenders "")
foreach(_f IN LISTS _pure)
    if(NOT EXISTS "${_f}")
        message(FATAL_ERROR "prefill_purity: missing ${_f}; update the list")
    endif()
    file(STRINGS "${_f}" _hits REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"]agentty/")
    file(RELATIVE_PATH _rel "${ROOT}" "${_f}")
    foreach(_h IN LISTS _hits)
        string(REGEX REPLACE "^[ \t]*#[ \t]*include[ \t]*[<\"]([^>\"]*)[>\"].*$" "\\1" _path "${_h}")
        if(_path MATCHES "${_allowed}")
            continue()
        endif()
        string(STRIP "${_h}" _h)
        list(APPEND _offenders "    ${_rel}: ${_h}")
    endforeach()
endforeach()

if(_offenders)
    string(REPLACE ";" "\n" _report "${_offenders}")
    message(FATAL_ERROR
        "a composing prefill file reached into the world:\n\n${_report}\n\n"
        "Add what it needs to prefill::Inputs and read it in gather.cpp.\n"
        "See the note at the top of tests/lint/prefill_purity.cmake.")
endif()

message(STATUS "prefill purity: compose and blocks include no world headers")
