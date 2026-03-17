#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv) {
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return 1;
    
    int screen = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen), 
                0, 0, 400, 300, 1, 
                BlackPixel(dpy, screen), WhitePixel(dpy, screen));
                
    XStoreName(dpy, win, argc > 1 ? argv[1] : "TestWindow");
    XSelectInput(dpy, win, ExposureMask | KeyPressMask);
    XMapWindow(dpy, win);
    
    XEvent e;
    while(1) {
        XNextEvent(dpy, &e);
        if(e.type == KeyPress) break;
    }
    
    XCloseDisplay(dpy);
    return 0;
}
