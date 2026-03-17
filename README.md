# smolwm

tiny, non-reparenting tiling wm for x11. 
c99, socket-driven, nothing else.

## why

- binary is light.
- ipc-first. zero hardcoded keybinds. bring your own `sxhkd`.
- dynamic reload for colors/gaps/borders. no recompiling just to change a hex code.
- smart gaps
- focus follows mouse.
- 9 virtual workspaces, move windows between them with `moveto N`.
- tile + monocle layouts, per workspace, toggle on the fly.
- ewmh / icccm compliant. fullscreen, `WM_DELETE_WINDOW`, window type hints.
- `smolwm-msg status` for bar integration.

## layout

- `src/` — the logic.
- `scripts/` — xephyr test loop.
- `build/` — out of sight.

## setup

```bash
make
```

binaries land in `build/`. 

## config

it looks at `~/.config/smolwm/smolwmrc`.

```ini
border_width=2
gaps=10
active_border=#88c0d0
inactive_border=#4c566a
```

push changes with:
```bash
./build/smolwm-msg reload
```

## usage

no keys inside. use `sxhkd`.

```ini
# example sxhkdrc
super + Return
    xterm

super + shift + c
    ~/dev/smolwm/build/smolwm-msg close

super + space
    ~/dev/smolwm/build/smolwm-msg togglefloating

super + shift + r
    ~/dev/smolwm/build/smolwm-msg reload

super + shift + q
    ~/dev/smolwm/build/smolwm-msg quit
```

## testing

```bash
./scripts/launch-xephyr.sh
```

mit.
