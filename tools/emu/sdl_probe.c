// Throwaway probe: how does system SDL3 classify the uhid device, and does
// trigger rumble reach it? Prints per-gamepad capabilities, sends rumble,
// then logs button/axis events.
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

static const char *conn(SDL_JoystickConnectionState s) {
  switch (s) {
  case SDL_JOYSTICK_CONNECTION_WIRED: return "wired";
  case SDL_JOYSTICK_CONNECTION_WIRELESS: return "wireless";
  case SDL_JOYSTICK_CONNECTION_UNKNOWN: return "unknown";
  default: return "invalid";
  }
}

int main(int argc, char **argv) {
  unsigned want_vid = argc > 2 ? strtoul(argv[1], 0, 16) : 0x045e, want_pid = argc > 2 ? strtoul(argv[2], 0, 16) : 0x0b13;
  if (!SDL_Init(SDL_INIT_GAMEPAD)) { printf("init: %s\n", SDL_GetError()); return 1; }
  SDL_Delay(1500);
  SDL_PumpEvents();
  int n = 0;
  SDL_JoystickID *ids = SDL_GetGamepads(&n);
  printf("gamepads: %d\n", n);
  SDL_Gamepad *probe = NULL;
  for (int i = 0; i < n; i++) {
    SDL_Gamepad *g = SDL_OpenGamepad(ids[i]);
    if (!g) { printf("open %u: %s\n", ids[i], SDL_GetError()); continue; }
    SDL_PropertiesID p = SDL_GetGamepadProperties(g);
    printf("[%u] name='%s' vid=%04x pid=%04x type=%s conn=%s path=%s\n", ids[i],
           SDL_GetGamepadName(g), SDL_GetGamepadVendor(g), SDL_GetGamepadProduct(g),
           SDL_GetGamepadStringForType(SDL_GetGamepadType(g)),
           conn(SDL_GetGamepadConnectionState(g)), SDL_GetGamepadPath(g));
    printf("     rumble=%d trigger_rumble=%d share=%d\n",
           SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false),
           SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false),
           SDL_GamepadHasButton(g, SDL_GAMEPAD_BUTTON_MISC1));
    printf("     touchpads=%d gyro=%d accel=%d rgb_led=%d player_led=%d\n", SDL_GetNumGamepadTouchpads(g),
           SDL_GamepadHasSensor(g, SDL_SENSOR_GYRO), SDL_GamepadHasSensor(g, SDL_SENSOR_ACCEL),
           SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false),
           SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_PLAYER_LED_BOOLEAN, false));
    if (SDL_GetGamepadVendor(g) == want_vid && SDL_GetGamepadProduct(g) == want_pid) probe = g;
  }
  if (!probe) { printf("probe gamepad not found\n"); SDL_Quit(); return 2; }
  printf("rumble main: %s\n", SDL_RumbleGamepad(probe, 0x4000, 0xC000, 400) ? "ok" : SDL_GetError());
  SDL_Delay(100);
  printf("rumble triggers: %s\n", SDL_RumbleGamepadTriggers(probe, 0x8000, 0xFFFF, 400) ? "ok" : SDL_GetError());
  printf("led: %s\n", SDL_SetGamepadLED(probe, 255, 0, 64) ? "ok" : SDL_GetError());
  Uint64 end = SDL_GetTicks() + 5000;
  int lt_events = 0;
  while (SDL_GetTicks() < end) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP)
        printf("button %s %s\n", SDL_GetGamepadStringForButton(e.gbutton.button), e.gbutton.down ? "down" : "up");
      else if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER)
        lt_events++;
    }
    SDL_Delay(5);
  }
  printf("left trigger axis events: %d\n", lt_events);
  SDL_Quit();
  return 0;
}
