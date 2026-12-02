// prefill.cpp - the Settings -> Prefill panel, via the shared form.

#include "panels_prologue.hpp"
#include "agentty/runtime/view/form_panel.hpp"

namespace agentty::ui {

Element prefill_panel(const Model& m) {
    auto* o = m.ui.panel.get<pn::Prefill>();
    if (!o) return maya::Panel::empty();
    auto cfg = form_config(o->form, info, &o->scroll, panel_viewport_h(),
                           panel_terminal_cols());
    // Unruled headings draw in the accent colour, so they stand apart from
    // the rows under them (as in Stats).
    cfg.header_rule = false;
    return maya::Panel{std::move(cfg)}.build();
}

} // namespace agentty::ui
