// prefill.cpp - the Settings -> Prefill panel, via the shared form.

#include "panels_prologue.hpp"
#include "agentty/runtime/view/form_panel.hpp"

namespace agentty::ui {

Element prefill_panel(const Model& m) {
    auto* o = m.ui.panel.get<pn::Prefill>();
    if (!o) return maya::Panel::empty();
    return maya::Panel{form_config(o->form, info,
                                  &o->scroll,
                                  panel_viewport_h(),
                                  panel_terminal_cols())}.build();
}

} // namespace agentty::ui
