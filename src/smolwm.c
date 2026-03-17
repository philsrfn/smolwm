#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>
#include <fcntl.h>

static Display *dpy;
static int screen;
static Window root;

static void maprequest(XEvent *e);
static void configurerequest(XEvent *e);
static void destroynotify(XEvent *e);
static void unmapnotify(XEvent *e);
static void buttonpress(XEvent *e);
static void enternotify(XEvent *e);
static void expose(XEvent *e);

static void (*handler[LASTEvent]) (XEvent *) = {
    [MapRequest] = maprequest,
    [ConfigureRequest] = configurerequest,
    [DestroyNotify] = destroynotify,
    [UnmapNotify] = unmapnotify,
    [ButtonPress] = buttonpress,
    [EnterNotify] = enternotify,
    [Expose] = expose
};

typedef struct Client Client;
struct Client {
    Window win;
    int x, y, w, h;
    int isfloating;
    Client *next;
};

static Client *clients = NULL;
static int sw, sh; // screen width, height

static void arrange(void);
static Client *wintoclient(Window w);

#define MODKEY Mod4Mask
static int running = 1;

typedef struct {
    int border_width;
    int gaps;
    unsigned long active_border;
    unsigned long inactive_border;
} Config;
static Config conf;

static unsigned long getcolor(const char *colstr) {
    Colormap cmap = DefaultColormap(dpy, screen);
    XColor color;
    if (!XAllocNamedColor(dpy, cmap, colstr, &color, &color)) return 0;
    return color.pixel;
}

static void load_config(void) {
    // Defaults
    conf.border_width = 2;
    conf.gaps = 10;
    conf.active_border = getcolor("#ffaa00");
    conf.inactive_border = getcolor("#444444");

    char path[512];
    const char *home = getenv("HOME");
    if (!home) return;
    snprintf(path, sizeof(path), "%s/.config/smolwm/smolwmrc", home);
    
    FILE *f = fopen(path, "r");
    if (!f) return;
    
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char key[128], val[128];
        if (sscanf(line, "%127[^=]=%127s", key, val) == 2) {
            if (strcmp(key, "border_width") == 0) conf.border_width = atoi(val);
            else if (strcmp(key, "gaps") == 0) conf.gaps = atoi(val);
            else if (strcmp(key, "active_border") == 0) conf.active_border = getcolor(val);
            else if (strcmp(key, "inactive_border") == 0) conf.inactive_border = getcolor(val);
        }
    }
    fclose(f);
}

static void grabkeys(void) {
    XUngrabButton(dpy, AnyButton, AnyModifier, root);
    XGrabButton(dpy, Button1, MODKEY, root, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None);
    XGrabButton(dpy, Button3, MODKEY, root, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None);
}

static void buttonpress(XEvent *e) {
    XButtonPressedEvent *ev = &e->xbutton;
    Client *c = wintoclient(ev->subwindow);
    if (!c) return;
    XSetInputFocus(dpy, c->win, RevertToParent, CurrentTime);
    XRaiseWindow(dpy, c->win);
    XSetWindowBorder(dpy, c->win, conf.active_border); // Active border
    
    // Set other borders to inactive
    for (Client *tc = clients; tc; tc = tc->next) {
        if (tc != c) XSetWindowBorder(dpy, tc->win, conf.inactive_border);
    }
    
    if (ev->state & MODKEY) {
        c->isfloating = 1; // Dragging implies converting to float
        int rx, ry, rc;
        unsigned int rmask;
        Window ro, ch;
        XQueryPointer(dpy, root, &ro, &ch, &rx, &ry, &rc, &rc, &rmask);
        XGrabPointer(dpy, root, False, PointerMotionMask | ButtonPressMask | ButtonReleaseMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
                     
        XEvent ev_ptr;
        int diff_x = 0, diff_y = 0;
        do {
            XMaskEvent(dpy, PointerMotionMask | ButtonPressMask | ButtonReleaseMask, &ev_ptr);
            if (ev_ptr.type == MotionNotify) {
                diff_x = ev_ptr.xmotion.x - rx;
                diff_y = ev_ptr.xmotion.y - ry;
                if (ev->button == Button1) {
                    XMoveWindow(dpy, c->win, c->x + diff_x, c->y + diff_y);
                } else if (ev->button == Button3) {
                    int nw = c->w + diff_x > 10 ? c->w + diff_x : 10;
                    int nh = c->h + diff_y > 10 ? c->h + diff_y : 10;
                    XResizeWindow(dpy, c->win, nw, nh);
                }
            }
        } while (ev_ptr.type != ButtonRelease);
        
        XUngrabPointer(dpy, CurrentTime);
        if (ev->button == Button1) {
            c->x += diff_x;
            c->y += diff_y;
        } else if (ev->button == Button3) {
            c->w = c->w + diff_x > 10 ? c->w + diff_x : 10;
            c->h = c->h + diff_y > 10 ? c->h + diff_y : 10;
        }
        arrange();
    }
}

static void arrange(void) {
    int n = 0;
    for (Client *c = clients; c; c = c->next)
        if (!c->isfloating) n++;
        
    if (n == 0) return;
    
    int g = (n > 1) ? conf.gaps : 0; // Smart gaps
    int bw = (n > 1) ? conf.border_width : 0; // Smart borders
    
    int i = 0;
    for (Client *c = clients; c; c = c->next) {
        if (c->isfloating) {
            XSetWindowBorderWidth(dpy, c->win, conf.border_width);
            continue; 
        }
        
        int x, y, w, h;
        if (i == 0) { // Master
            x = g;
            y = g;
            w = (n == 1) ? sw - 2*g - 2*bw : (sw / 2) - g - (g/2) - 2*bw;
            h = sh - 2*g - 2*bw;
        } else { // Stack
            x = (sw / 2) + (g/2);
            y = g + (i - 1) * ((sh - 2*g) / (n - 1));
            w = (sw / 2) - g - (g/2) - 2*bw;
            h = ((sh - 2*g) / (n - 1)) - (i < n - 1 ? g : 0) - 2*bw;
        }
        XSetWindowBorderWidth(dpy, c->win, bw);
        XMoveResizeWindow(dpy, c->win, x, y, w, h);
        i++;
    }
}

static Client *wintoclient(Window w) {
    for (Client *c = clients; c; c = c->next)
        if (c->win == w) return c;
    return NULL;
}

static void manage(Window w, XWindowAttributes *wa) {
    Client *c = malloc(sizeof(Client));
    if (!c) return;
    c->win = w;
    c->x = wa->x; c->y = wa->y; c->w = wa->width; c->h = wa->height;
    c->isfloating = 0; // default to tiled
    c->next = clients;
    clients = c;
    
    XSetWindowBorderWidth(dpy, w, conf.border_width);
    XSetWindowBorder(dpy, w, conf.active_border);
    
    XSelectInput(dpy, w, EnterWindowMask | FocusChangeMask | PropertyChangeMask | StructureNotifyMask);
    XMapWindow(dpy, w);
    arrange();
    XSetInputFocus(dpy, w, RevertToParent, CurrentTime);
}

static void unmanage(Window w) {
    Client **tc;
    for (tc = &clients; *tc && (*tc)->win != w; tc = &(*tc)->next);
    if (*tc) {
        Client *c = *tc;
        *tc = c->next;
        free(c);
        arrange();
    }
}

/* Error handler: returns 0 to ignore errors (like window closed before we act on it) */
static int xerror(Display *d, XErrorEvent *ee) {
    (void)d; (void)ee; // Supress unused warnings
    return 0;
}

static void maprequest(XEvent *e) {
    XMapRequestEvent *ev = &e->xmaprequest;
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, ev->window, &wa)) return;
    if (wa.override_redirect) return;
    if (!wintoclient(ev->window)) manage(ev->window, &wa);
}

static void configurerequest(XEvent *e) {
    XConfigureRequestEvent *ev = &e->xconfigurerequest;
    XWindowChanges wc;
    wc.x = ev->x;
    wc.y = ev->y;
    wc.width = ev->width;
    wc.height = ev->height;
    wc.border_width = ev->border_width;
    wc.sibling = ev->above;
    wc.stack_mode = ev->detail;
    XConfigureWindow(dpy, ev->window, ev->value_mask, &wc);
}

static void destroynotify(XEvent *e) {
    XDestroyWindowEvent *ev = &e->xdestroywindow;
    unmanage(ev->window);
}

static void unmapnotify(XEvent *e) {
    XUnmapEvent *ev = &e->xunmap;
    unmanage(ev->window);
}

static void enternotify(XEvent *e) {
    XCrossingEvent *ev = &e->xcrossing;
    if ((ev->mode != NotifyNormal || ev->detail == NotifyInferior) && ev->window != root)
        return;
    Client *c = wintoclient(ev->window);
    if (c) {
        XSetInputFocus(dpy, c->win, RevertToParent, CurrentTime);
        XSetWindowBorder(dpy, c->win, conf.active_border); // Active border
        for (Client *tc = clients; tc; tc = tc->next) {
            if (tc != c) XSetWindowBorder(dpy, tc->win, conf.inactive_border);
        }
    }
}

static void expose(XEvent *e) {
    (void)e; // Not currently needed without overlays
}

static void setup(void) {
    screen = DefaultScreen(dpy);
    root = RootWindow(dpy, screen);
    
    sw = DisplayWidth(dpy, screen);
    sh = DisplayHeight(dpy, screen);
    
    load_config(); // Load active config file

    XSetErrorHandler(xerror);

    // Select events on root window
    XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | PropertyChangeMask);
    grabkeys();
    
    printf("smolwm started successfully.\n");
}

static void handle_msg(char *msg) {
    if (strncmp(msg, "quit", 4) == 0) {
        running = 0;
    } else if (strncmp(msg, "close", 5) == 0) {
        Window focused;
        int revert;
        XGetInputFocus(dpy, &focused, &revert);
        if (focused != root) XKillClient(dpy, focused);
    } else if (strncmp(msg, "reload", 6) == 0) {
        load_config();
        arrange();
    } else if (strncmp(msg, "togglefloating", 14) == 0) {
        Window focused;
        int revert;
        XGetInputFocus(dpy, &focused, &revert);
        Client *c = wintoclient(focused);
        if (c) {
            c->isfloating = !c->isfloating;
            arrange();
        }
    }
}

static int ipc_sock = -1;
static void init_ipc(void) {
    unlink("/tmp/smolwm.sock");
    ipc_sock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (ipc_sock < 0) return;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, "/tmp/smolwm.sock", sizeof(addr.sun_path)-1);

    if (bind(ipc_sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(ipc_sock);
        ipc_sock = -1;
        return;
    }
    listen(ipc_sock, 10);
    
    // Set non-blocking
    int flags = fcntl(ipc_sock, F_GETFL, 0);
    fcntl(ipc_sock, F_SETFL, flags | O_NONBLOCK);
}

static void run(void) {
    XSync(dpy, False);
    int xfd = ConnectionNumber(dpy);
    
    while (running) {
        XFlush(dpy);
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(xfd, &fds);
        int maxfd = xfd;
        
        if (ipc_sock != -1) {
            FD_SET(ipc_sock, &fds);
            if (ipc_sock > maxfd) maxfd = ipc_sock;
        }

        if (XPending(dpy)) {
            XEvent ev;
            while (XPending(dpy) && !XNextEvent(dpy, &ev)) {
                if (handler[ev.type]) handler[ev.type](&ev);
            }
        } else {
            if (select(maxfd + 1, &fds, NULL, NULL, NULL) > 0) {
                if (ipc_sock != -1 && FD_ISSET(ipc_sock, &fds)) {
                    struct sockaddr_un client_addr;
                    socklen_t len = sizeof(client_addr);
                    int client_sock = accept(ipc_sock, (struct sockaddr*)&client_addr, &len);
                    if (client_sock >= 0) {
                        char buf[1024] = {0};
                        if (read(client_sock, buf, sizeof(buf)-1) > 0) {
                            handle_msg(buf);
                        }
                        close(client_sock);
                    }
                }
            }
        }
    }
}

static void cleanup(void) {
    if (ipc_sock != -1) {
        close(ipc_sock);
        unlink("/tmp/smolwm.sock");
    }
    XCloseDisplay(dpy);
}

int main(void) {
    if (!(dpy = XOpenDisplay(NULL))) {
        fprintf(stderr, "smolwm: cannot open display\n");
        return 1;
    }

    setup();
    init_ipc();
    run();
    cleanup();

    return 0;
}
