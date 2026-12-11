#include "input.h"

#ifdef CBN_TEST_INPUT_PROBE
#    include <vector>

namespace {
/// Events injected by tests. Kept outside input_manager and behind the probe
/// macro so a production build carries neither the storage nor the branch.
std::vector<input_event> queued_input_events;
} // namespace
#endif

input_event input_manager::get_input_event() {
#ifdef CBN_TEST_INPUT_PROBE
    if (!queued_input_events.empty()) {
        const input_event event = queued_input_events.front();
        queued_input_events.erase(queued_input_events.begin());
        if (event.type == input_event_t::keyboard) {
            previously_pressed_key = event.get_first_input();
        }
        return event;
    }
#endif
    return poll_input_event();
}

#ifdef CBN_TEST_INPUT_PROBE
void input_manager::queue_input_event(input_event event) { queued_input_events.push_back(event); }
#endif
