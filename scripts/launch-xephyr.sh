#!/bin/sh
Xephyr -br -ac -noreset -screen 800x600 :1 &
XEPHYR_PID=$!
sleep 1

DISPLAY=:1 ./build/smolwm &
WM_PID=$!

# Start sxhkd specifically for Xephyr display
DISPLAY=:1 sxhkd -c ~/.config/smolwm/sxhkdrc &
SXHKD_PID=$!

# Launch a couple of test windows
DISPLAY=:1 xterm &
sleep 0.5
DISPLAY=:1 xterm &
sleep 0.5
DISPLAY=:1 xterm &
sleep 1

# Wait for WM to exit
wait $WM_PID
kill $XEPHYR_PID $SXHKD_PID
