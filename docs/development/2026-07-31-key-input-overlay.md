# Key Input Overlay

URLab now has a compact viewport overlay for twist-control keys. The dashboard
left panel owns only the `Key Overlay` toggle; the overlay itself is a private
Slate widget added through `UGameViewportClient::AddViewportWidgetContent`.
This avoids the runtime-built `UUserWidget`/`WidgetTree` path, which was not
reliably painting as an independent HUD element.

`UMjTwistController` stores local keyboard state and remote/web key state
separately. `GetDisplayKeyState(ControlSource)` returns local keys for UI
control and remote keys for ZMQ control. The existing
`set_twist_control_state` RPC accepts an optional `keys` object and returns the
stored remote key map, while preserving the older `dash_active` behavior.

The overlay layout mirrors the URLab_Bridge web controller: `Q W E`, `A S D`,
and `Shift Space`. Buttons use fixed pixel sizes and a bottom-center
`SConstraintCanvas` slot, so window resizing repositions the widget without
making it dominate the scene. The Slate widget is non-hit-testable, so it does
not steal mouse or keyboard input from the simulation.
