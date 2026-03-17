#!/bin/sh
# Launch smolwm in a dual-monitor Xephyr for testing.
# Xephyr with +xinerama simulates two side-by-side screens.
#
# Usage: ./scripts/launch-xephyr.sh
#
# Each screen is 800x600; combined virtual display is 1600x600.

DISPLAY_NUM=:1

# Some Xephyr builds use +xinerama +screen; others use -screen WxH+X+Y.
# Try the +xinerama form first.
Xephyr -br -ac -noreset \
    +xinerama \
    -screen 800x600 \
    -screen 800x600 \
    "$DISPLAY_NUM" &
XEPHYR_PID=$!
sleep 1

DISPLAY="$DISPLAY_NUM" ./build/smolwm &
WM_PID=$!

# Start sxhkd for the Xephyr display
DISPLAY="$DISPLAY_NUM" sxhkd -c ~/.config/smolwm/sxhkdrc &
SXHKD_PID=$!

# Launch test windows – spread across both monitors
sleep 0.3
DISPLAY="$DISPLAY_NUM" xterm -geometry 400x300+0+0 &
sleep 0.3
DISPLAY="$DISPLAY_NUM" xterm -geometry 400x300+800+0 &
sleep 0.3
DISPLAY="$DISPLAY_NUM" xterm -geometry 400x300+400+150 &
sleep 1

# Wait for WM to exit, then tear down
wait $WM_PID
kill $XEPHYR_PID $SXHKD_PID 2>/dev/null
