// SPDX-License-Identifier: MIT
// Surgical .tpak v2 patch redirecting active __dong_on_event and __dong_on_timer callbacks.

declare function dong_host_emit_event(viewId: u32, eventName: string, payload: string): void;

export function __dong_on_event(_viewId: i32, _listenerId: i32): i32 {
  dong_host_emit_event(1, "tpak_cb", "event_patched");
  return 3; // DONG_EVT_ACTION_PREVENT_DEFAULT | DONG_EVT_ACTION_STOP_PROPAGATION
}

export function __dong_on_timer(_viewId: i32, timerId: i32): i32 {
  dong_host_emit_event(1, "tpak_cb", `timer_patched:${timerId}`);
  return 1;
}
