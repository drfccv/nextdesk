// Isolated EIS server: never connects to or injects into the real desktop.
#include <libeis.h>
#include <linux/input-event-codes.h>

#include <cassert>
#include <chrono>
#include <thread>

#include "wayland_eis_input.h"

int main() {
  using crossdesk::WaylandEisInput;
  using namespace std::chrono_literals;
  assert(WaylandEisInput::Available());
  auto* server = eis_new(nullptr);
  assert(server && eis_setup_backend_fd(server) == 0);
  const int fd = eis_backend_fd_add_client(server);
  assert(fd >= 0);
  auto input = WaylandEisInput::Open(fd, "selected-output", true, true);
  assert(input && !input->Key(KEY_A, true));

  eis_device* device = nullptr;
  bool moved = false, pressed = false, released = false, clicked = false,
       scrolled = false;
  auto pump = [&] {
    eis_dispatch(server);
    while (auto* event = eis_get_event(server)) {
      switch (eis_event_get_type(event)) {
        case EIS_EVENT_CLIENT_CONNECT: {
          auto* client = eis_event_get_client(event);
          eis_client_connect(client);
          auto* seat = eis_client_new_seat(client, "test");
          eis_seat_configure_capability(seat, EIS_DEVICE_CAP_KEYBOARD);
          eis_seat_configure_capability(seat, EIS_DEVICE_CAP_POINTER_ABSOLUTE);
          eis_seat_configure_capability(seat, EIS_DEVICE_CAP_BUTTON);
          eis_seat_configure_capability(seat, EIS_DEVICE_CAP_SCROLL);
          eis_seat_add(seat);
          eis_seat_unref(seat);
          break;
        }
        case EIS_EVENT_SEAT_BIND:
          if (!device && eis_event_seat_has_capability(event, EIS_DEVICE_CAP_KEYBOARD) &&
              eis_event_seat_has_capability(event, EIS_DEVICE_CAP_POINTER_ABSOLUTE)) {
            device = eis_seat_new_device(eis_event_get_seat(event));
            for (auto cap : {EIS_DEVICE_CAP_KEYBOARD, EIS_DEVICE_CAP_POINTER_ABSOLUTE,
                             EIS_DEVICE_CAP_BUTTON, EIS_DEVICE_CAP_SCROLL})
              eis_device_configure_capability(device, cap);
            auto* other = eis_device_new_region(device);
            eis_region_set_size(other, 400, 500);
            eis_region_set_mapping_id(other, "unselected-output");
            eis_region_add(other);
            eis_region_unref(other);
            auto* selected = eis_device_new_region(device);
            eis_region_set_size(selected, 800, 600);
            eis_region_set_offset(selected, 400, 50);
            eis_region_set_physical_scale(selected, 1.25);
            eis_region_set_mapping_id(selected, "selected-output");
            eis_region_add(selected);
            eis_region_unref(selected);
            eis_device_add(device);
            eis_device_resume(device);
          }
          break;
        case EIS_EVENT_POINTER_MOTION_ABSOLUTE:
          assert(eis_event_pointer_get_absolute_x(event) == 600);
          assert(eis_event_pointer_get_absolute_y(event) == 350);
          moved = true;
          break;
        case EIS_EVENT_KEYBOARD_KEY:
          assert(eis_event_keyboard_get_key(event) == KEY_A);
          if (eis_event_keyboard_get_key_is_press(event)) pressed = true;
          else released = true;
          break;
        case EIS_EVENT_BUTTON_BUTTON:
          assert(eis_event_button_get_button(event) == BTN_LEFT);
          clicked = true;
          break;
        case EIS_EVENT_SCROLL_DISCRETE:
          assert(eis_event_scroll_get_discrete_dx(event) == 0);
          assert(eis_event_scroll_get_discrete_dy(event) == -240);
          scrolled = true;
          break;
        default: break;
      }
      eis_event_unref(event);
    }
  };
  auto wait_until = [&](auto predicate) {
    for (int i = 0; i < 1000; ++i) {
      pump();
      input->Poll();
      if (predicate()) return true;
      std::this_thread::sleep_for(1ms);
    }
    return false;
  };
  assert(wait_until([&] { return input->Move(.25, .50); }));
  assert(input->Key(KEY_A, true));
  assert(input->Key(KEY_A, false));
  assert(input->Button(BTN_LEFT, true));
  assert(input->Button(BTN_LEFT, false));
  assert(input->Scroll(0, -2));
  assert(wait_until([&] { return moved && pressed && released && clicked && scrolled; }));
  eis_device_pause(device);
  for (int i = 0; i < 10; ++i) { pump(); input->Poll(); }
  assert(!input->Key(KEY_A, true) && !input->Move(.25, .50));
  input->Shutdown();
  assert(!input->Poll() && !input->Key(KEY_A, true));
  eis_device_unref(device);
  eis_unref(server);
}
