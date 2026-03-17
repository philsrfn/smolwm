#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xinerama.h>
#include <X11/keysym.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* ---- constants ---- */
#define MODKEY Mod4Mask
#define NUMWS 9
#define LAY_TILE 0
#define LAY_MONO 1

/* ---- types ---- */
typedef struct Client Client;
struct Client {
  Window win;
  int x, y, w, h;
  int isfloating;
  int isfullscreen;
  int ws;  /* which workspace this client belongs to */
  int mon; /* which monitor this client is on */
  Client *next;
};

typedef struct {
  int x, y, w, h; /* geometry */
  int curws;      /* active workspace on this monitor */
} Monitor;

typedef struct {
  int border_width;
  int gaps;
  unsigned long active_border;
  unsigned long inactive_border;
} Config;

/* ---- globals ---- */
static Display *dpy;
static int screen;
static Window root;
static int sw, sh; /* full display dimensions (fallback) */
static Monitor *mons = NULL;
static int nmons = 0;
static int selmon = 0; /* index of focused monitor */
static Client *clients = NULL;
static int layouts[NUMWS]; /* per-workspace layout (LAY_TILE / LAY_MONO) */
static Config conf;
static int running = 1;
static int ipc_sock = -1;

/* EWMH atoms */
static Atom wm_protocols, wm_delete_window;
static Atom net_wm_state, net_fullscreen;
static Atom net_wm_window_type, net_wm_window_type_dialog;
static Atom net_wm_window_type_dock, net_wm_window_type_splash;
static Atom net_current_desktop, net_number_desktops;
static Atom net_wm_name, net_active_window;

/* ---- forward decls ---- */
static void arrange(int m);
static Client *wintoclient(Window w);
static void setfullscreen(Client *c, int full);
static void updatebar(void);
static int monforpt(int x, int y);

/* ---- event handler decls ---- */
static void maprequest(XEvent *e);
static void configurerequest(XEvent *e);
static void destroynotify(XEvent *e);
static void unmapnotify(XEvent *e);
static void buttonpress(XEvent *e);
static void enternotify(XEvent *e);
static void expose(XEvent *e);
static void clientmessage(XEvent *e);
static void propertynotify(XEvent *e);

static void (*handler[LASTEvent])(XEvent *) = {
    [MapRequest] = maprequest,
    [ConfigureRequest] = configurerequest,
    [DestroyNotify] = destroynotify,
    [UnmapNotify] = unmapnotify,
    [ButtonPress] = buttonpress,
    [EnterNotify] = enternotify,
    [Expose] = expose,
    [ClientMessage] = clientmessage,
    [PropertyNotify] = propertynotify,
};

/* ---- monitor helpers ---- */

/* Return monitor index whose rectangle contains (x,y), or selmon */
static int monforpt(int x, int y) {
  for (int i = 0; i < nmons; i++) {
    Monitor *m = &mons[i];
    if (x >= m->x && x < m->x + m->w && y >= m->y && y < m->y + m->h)
      return i;
  }
  return selmon;
}

/* Return monitor index a client lives on (by window origin) */
static int monforclient(Client *c) {
  return monforpt(c->x + c->w / 2, c->y + c->h / 2);
}

/* ---- config ---- */
static unsigned long getcolor(const char *colstr) {
  Colormap cmap = DefaultColormap(dpy, screen);
  XColor color;
  if (!XAllocNamedColor(dpy, cmap, colstr, &color, &color))
    return 0;
  return color.pixel;
}

static void load_config(void) {
  conf.border_width = 2;
  conf.gaps = 10;
  conf.active_border = getcolor("#88c0d0");
  conf.inactive_border = getcolor("#4c566a");

  char path[512];
  const char *home = getenv("HOME");
  if (!home)
    return;
  snprintf(path, sizeof(path), "%s/.config/smolwm/smolwmrc", home);

  FILE *f = fopen(path, "r");
  if (!f)
    return;

  char line[256];
  while (fgets(line, sizeof(line), f)) {
    char key[128], val[128];
    if (sscanf(line, "%127[^=]=%127s", key, val) == 2) {
      if (strcmp(key, "border_width") == 0)
        conf.border_width = atoi(val);
      else if (strcmp(key, "gaps") == 0)
        conf.gaps = atoi(val);
      else if (strcmp(key, "active_border") == 0)
        conf.active_border = getcolor(val);
      else if (strcmp(key, "inactive_border") == 0)
        conf.inactive_border = getcolor(val);
    }
  }
  fclose(f);
}

/* ---- EWMH ---- */
static void init_atoms(void) {
  wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
  wm_delete_window = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
  net_wm_state = XInternAtom(dpy, "_NET_WM_STATE", False);
  net_fullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
  net_wm_window_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
  net_wm_window_type_dialog =
      XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
  net_wm_window_type_dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
  net_wm_window_type_splash =
      XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_SPLASH", False);
  net_current_desktop = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
  net_number_desktops = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
  net_wm_name = XInternAtom(dpy, "_NET_WM_NAME", False);
  net_active_window = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);

  /* advertise desktop count */
  long ndesks = NUMWS;
  XChangeProperty(dpy, root, net_number_desktops, XA_CARDINAL, 32,
                  PropModeReplace, (unsigned char *)&ndesks, 1);
}

static void updatebar(void) {
  long ws = mons[selmon].curws;
  XChangeProperty(dpy, root, net_current_desktop, XA_CARDINAL, 32,
                  PropModeReplace, (unsigned char *)&ws, 1);

  /* advertise active window */
  Window focused = None;
  int rev;
  XGetInputFocus(dpy, &focused, &rev);
  XChangeProperty(dpy, root, net_active_window, XA_WINDOW, 32, PropModeReplace,
                  (unsigned char *)&focused, 1);
}

/* Returns 1 if the window type atom matches any of the special types */
static int is_special_window(Window w) {
  Atom type;
  int fmt;
  unsigned long n, extra;
  unsigned char *data = NULL;
  if (XGetWindowProperty(dpy, w, net_wm_window_type, 0, 1, False, XA_ATOM,
                         &type, &fmt, &n, &extra, &data) == Success &&
      data) {
    Atom wtype = *(Atom *)data;
    XFree(data);
    if (wtype == net_wm_window_type_dialog ||
        wtype == net_wm_window_type_dock || wtype == net_wm_window_type_splash)
      return 1;
  }
  return 0;
}

/* Send WM_DELETE_WINDOW instead of XKillClient when possible */
static void close_window(Window w) {
  Atom *protos;
  int n;
  if (XGetWMProtocols(dpy, w, &protos, &n)) {
    for (int i = 0; i < n; i++) {
      if (protos[i] == wm_delete_window) {
        XFree(protos);
        XEvent ev = {0};
        ev.type = ClientMessage;
        ev.xclient.window = w;
        ev.xclient.message_type = wm_protocols;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = wm_delete_window;
        ev.xclient.data.l[1] = CurrentTime;
        XSendEvent(dpy, w, False, NoEventMask, &ev);
        return;
      }
    }
    XFree(protos);
  }
  XKillClient(dpy, w);
}

static void setfullscreen(Client *c, int full) {
  c->isfullscreen = full;
  Monitor *m = &mons[c->mon];
  if (full) {
    XChangeProperty(dpy, c->win, net_wm_state, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)&net_fullscreen, 1);
    XSetWindowBorderWidth(dpy, c->win, 0);
    XMoveResizeWindow(dpy, c->win, m->x, m->y, m->w, m->h);
    XRaiseWindow(dpy, c->win);
  } else {
    XChangeProperty(dpy, c->win, net_wm_state, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)0, 0);
    arrange(c->mon);
  }
}

/* ---- client management ---- */
static Client *wintoclient(Window w) {
  for (Client *c = clients; c; c = c->next)
    if (c->win == w)
      return c;
  return NULL;
}

static void focus(Client *c) {
  if (!c)
    return;
  /* update selmon when focusing a window on a different monitor */
  selmon = c->mon;
  XSetInputFocus(dpy, c->win, RevertToParent, CurrentTime);
  XSetWindowBorder(dpy, c->win, conf.active_border);
  for (Client *tc = clients; tc; tc = tc->next)
    if (tc != c)
      XSetWindowBorder(dpy, tc->win, conf.inactive_border);
  updatebar();
}

static void grabkeys(void) {
  XUngrabButton(dpy, AnyButton, AnyModifier, root);
  XGrabButton(dpy, Button1, MODKEY, root, False, ButtonPressMask, GrabModeAsync,
              GrabModeAsync, None, None);
  XGrabButton(dpy, Button3, MODKEY, root, False, ButtonPressMask, GrabModeAsync,
              GrabModeAsync, None, None);
}

/* ---- layout ---- */
static void arrange(int m) {
  Monitor *mon = &mons[m];
  int curws = mon->curws;
  int lay = layouts[curws];

  /* collect visible tiled clients on this monitor and workspace */
  int n = 0;
  for (Client *c = clients; c; c = c->next)
    if (c->mon == m && c->ws == curws && !c->isfloating && !c->isfullscreen)
      n++;

  if (n == 0)
    return;

  int mx = mon->x, my = mon->y, mw = mon->w, mh = mon->h;

  if (lay == LAY_MONO) {
    for (Client *c = clients; c; c = c->next) {
      if (c->mon != m || c->ws != curws || c->isfloating || c->isfullscreen)
        continue;
      XSetWindowBorderWidth(dpy, c->win, 0);
      XMoveResizeWindow(dpy, c->win, mx, my, mw, mh);
    }
    return;
  }

  /* master-stack tiling */
  int g = (n > 1) ? conf.gaps : 0;
  int bw = (n > 1) ? conf.border_width : 0;
  int i = 0;
  for (Client *c = clients; c; c = c->next) {
    if (c->mon != m || c->ws != curws || c->isfloating || c->isfullscreen) {
      if (c->mon == m && c->ws == curws && c->isfloating)
        XSetWindowBorderWidth(dpy, c->win, conf.border_width);
      continue;
    }
    int x, y, w, h;
    if (i == 0) {
      x = mx + g;
      y = my + g;
      w = (n == 1) ? mw - 2 * g - 2 * bw : mw / 2 - g - g / 2 - 2 * bw;
      h = mh - 2 * g - 2 * bw;
    } else {
      int slots = n - 1;
      x = mx + mw / 2 + g / 2;
      y = my + g + (i - 1) * ((mh - 2 * g) / slots);
      w = mw / 2 - g - g / 2 - 2 * bw;
      h = (mh - 2 * g) / slots - (i < slots ? g : 0) - 2 * bw;
    }
    XSetWindowBorderWidth(dpy, c->win, bw);
    XMoveResizeWindow(dpy, c->win, x, y, w, h);
    i++;
  }
}

/* arrange all monitors */
static void arrange_all(void) {
  for (int i = 0; i < nmons; i++)
    arrange(i);
}

/* show/hide clients when switching workspaces on a monitor */
static void showws(int m, int ws) {
  for (Client *c = clients; c; c = c->next) {
    if (c->mon != m)
      continue;
    if (c->ws == ws)
      XMapWindow(dpy, c->win);
    else
      XUnmapWindow(dpy, c->win);
  }
}

static void manage(Window w, XWindowAttributes *wa) {
  /* skip special window types */
  if (is_special_window(w)) {
    XMapWindow(dpy, w);
    return;
  }

  Client *c = calloc(1, sizeof(Client));
  if (!c)
    return;
  c->win = w;
  c->x = wa->x;
  c->y = wa->y;
  c->w = wa->width;
  c->h = wa->height;
  c->isfloating = 0;

  /* assign to the monitor the pointer is currently on */
  {
    Window ro, ch;
    int rx, ry, wx2, wy2;
    unsigned int mask;
    XQueryPointer(dpy, root, &ro, &ch, &rx, &ry, &wx2, &wy2, &mask);
    c->mon = monforpt(rx, ry);
  }
  c->ws = mons[c->mon].curws;
  c->next = clients;
  clients = c;

  XSetWindowBorderWidth(dpy, w, conf.border_width);
  XSetWindowBorder(dpy, w, conf.active_border);
  XSelectInput(dpy, w,
               EnterWindowMask | FocusChangeMask | PropertyChangeMask |
                   StructureNotifyMask);
  XMapWindow(dpy, w);
  arrange(c->mon);
  focus(c);
}

static void unmanage(Window w) {
  Client **tc;
  for (tc = &clients; *tc && (*tc)->win != w; tc = &(*tc)->next)
    ;
  if (*tc) {
    Client *c = *tc;
    int m = c->mon;
    *tc = c->next;
    free(c);
    arrange(m);
  }
}

/* ---- event handlers ---- */
static int xerror(Display *d, XErrorEvent *ee) {
  (void)d;
  (void)ee;
  return 0;
}

static void maprequest(XEvent *e) {
  XMapRequestEvent *ev = &e->xmaprequest;
  XWindowAttributes wa;
  if (!XGetWindowAttributes(dpy, ev->window, &wa))
    return;
  if (wa.override_redirect)
    return;
  if (!wintoclient(ev->window))
    manage(ev->window, &wa);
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
  /* ignore synthetic unmap events generated by our own XUnmapWindow calls */
  if (ev->send_event)
    return;
  Client *c = wintoclient(ev->window);
  if (c && c->ws != mons[c->mon].curws)
    return; /* we hid it, don't unmanage */
  unmanage(ev->window);
}

static void buttonpress(XEvent *e) {
  XButtonPressedEvent *ev = &e->xbutton;
  Client *c = wintoclient(ev->subwindow);
  if (!c)
    return;
  focus(c);
  XRaiseWindow(dpy, c->win);

  if (ev->state & MODKEY) {
    c->isfloating = 1;
    int rx, ry;
    unsigned int rmask;
    Window ro, ch;
    int wx2, wy2;
    XQueryPointer(dpy, root, &ro, &ch, &rx, &ry, &wx2, &wy2, &rmask);
    XGrabPointer(dpy, root, False,
                 PointerMotionMask | ButtonPressMask | ButtonReleaseMask,
                 GrabModeAsync, GrabModeAsync, None, None, CurrentTime);

    XEvent ev_ptr;
    int diff_x = 0, diff_y = 0;
    do {
      XMaskEvent(dpy, PointerMotionMask | ButtonPressMask | ButtonReleaseMask,
                 &ev_ptr);
      if (ev_ptr.type == MotionNotify) {
        diff_x = ev_ptr.xmotion.x - rx;
        diff_y = ev_ptr.xmotion.y - ry;
        if (ev->button == Button1)
          XMoveWindow(dpy, c->win, c->x + diff_x, c->y + diff_y);
        else if (ev->button == Button3) {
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
    /* update monitor assignment after drag */
    c->mon = monforclient(c);
    arrange(c->mon);
  }
}

static void enternotify(XEvent *e) {
  XCrossingEvent *ev = &e->xcrossing;
  if ((ev->mode != NotifyNormal || ev->detail == NotifyInferior) &&
      ev->window != root)
    return;
  Client *c = wintoclient(ev->window);
  if (c)
    focus(c);
}

static void expose(XEvent *e) { (void)e; }

static void clientmessage(XEvent *e) {
  XClientMessageEvent *ev = &e->xclient;
  Client *c = wintoclient(ev->window);
  if (!c)
    return;
  if (ev->message_type == net_wm_state) {
    int full = (ev->data.l[1] == (long)net_fullscreen ||
                ev->data.l[2] == (long)net_fullscreen);
    if (full) {
      int add = ev->data.l[0] == 1 || (ev->data.l[0] == 2 && !c->isfullscreen);
      setfullscreen(c, add);
    }
  }
}

static void propertynotify(XEvent *e) { (void)e; }

/* ---- IPC ---- */
static void init_ipc(void) {
  unlink("/tmp/smolwm.sock");
  ipc_sock = socket(AF_UNIX, SOCK_STREAM, 0);
  if (ipc_sock < 0)
    return;

  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  strncpy(addr.sun_path, "/tmp/smolwm.sock", sizeof(addr.sun_path) - 1);

  if (bind(ipc_sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    close(ipc_sock);
    ipc_sock = -1;
    return;
  }
  listen(ipc_sock, 10);
  int flags = fcntl(ipc_sock, F_GETFL, 0);
  fcntl(ipc_sock, F_SETFL, flags | O_NONBLOCK);
}

/* get focused window title */
static void get_focused_name(char *buf, int len) {
  Window focused;
  int rev;
  XGetInputFocus(dpy, &focused, &rev);
  if (focused == None || focused == root) {
    snprintf(buf, len, "none");
    return;
  }
  char *name = NULL;
  if (XFetchName(dpy, focused, &name) && name) {
    strncpy(buf, name, len - 1);
    XFree(name);
  } else {
    snprintf(buf, len, "untitled");
  }
}

static void handle_msg(int client_sock, char *msg) {
  /* strip newline */
  msg[strcspn(msg, "\n")] = 0;

  if (strcmp(msg, "quit") == 0) {
    running = 0;

  } else if (strcmp(msg, "close") == 0) {
    Window focused;
    int rev;
    XGetInputFocus(dpy, &focused, &rev);
    if (focused != root)
      close_window(focused);

  } else if (strcmp(msg, "reload") == 0) {
    load_config();
    arrange_all();

  } else if (strcmp(msg, "togglefloating") == 0) {
    Window focused;
    int rev;
    XGetInputFocus(dpy, &focused, &rev);
    Client *c = wintoclient(focused);
    if (c) {
      c->isfloating = !c->isfloating;
      arrange(c->mon);
    }

  } else if (strcmp(msg, "togglefullscreen") == 0) {
    Window focused;
    int rev;
    XGetInputFocus(dpy, &focused, &rev);
    Client *c = wintoclient(focused);
    if (c)
      setfullscreen(c, !c->isfullscreen);

  } else if (strcmp(msg, "togglelayout") == 0) {
    int ws = mons[selmon].curws;
    layouts[ws] = (layouts[ws] == LAY_TILE) ? LAY_MONO : LAY_TILE;
    arrange(selmon);

  } else if (strncmp(msg, "workspace ", 10) == 0) {
    int ws = atoi(msg + 10) - 1; /* 1-indexed from user */
    if (ws < 0 || ws >= NUMWS || ws == mons[selmon].curws)
      return;
    showws(selmon, ws);
    mons[selmon].curws = ws;
    arrange(selmon);
    updatebar();
    /* focus first visible client on this monitor */
    for (Client *c = clients; c; c = c->next) {
      if (c->mon == selmon && c->ws == ws) {
        focus(c);
        break;
      }
    }

  } else if (strncmp(msg, "moveto ", 7) == 0) {
    int ws = atoi(msg + 7) - 1;
    if (ws < 0 || ws >= NUMWS)
      return;
    Window focused;
    int rev;
    XGetInputFocus(dpy, &focused, &rev);
    Client *c = wintoclient(focused);
    if (c) {
      int m = c->mon;
      c->ws = ws;
      XUnmapWindow(dpy, c->win);
      arrange(m);
    }

  } else if (strncmp(msg, "focusmon ", 9) == 0) {
    /* focusmon next|prev */
    const char *dir = msg + 9;
    int nm;
    if (strcmp(dir, "next") == 0)
      nm = (selmon + 1) % nmons;
    else
      nm = (selmon + nmons - 1) % nmons;
    if (nm == selmon || nmons < 2)
      return;
    selmon = nm;
    updatebar();
    /* focus first visible client on new monitor, or root */
    int found = 0;
    for (Client *c = clients; c; c = c->next) {
      if (c->mon == selmon && c->ws == mons[selmon].curws) {
        focus(c);
        found = 1;
        break;
      }
    }
    if (!found) {
      /* warp pointer to centre of monitor so future clicks land right */
      Monitor *m = &mons[selmon];
      XWarpPointer(dpy, None, root, 0, 0, 0, 0, m->x + m->w / 2,
                   m->y + m->h / 2);
    }

  } else if (strncmp(msg, "sendmon ", 8) == 0) {
    /* sendmon next|prev — move focused window to another monitor */
    const char *dir = msg + 8;
    int nm;
    if (strcmp(dir, "next") == 0)
      nm = (selmon + 1) % nmons;
    else
      nm = (selmon + nmons - 1) % nmons;
    if (nm == selmon || nmons < 2)
      return;
    Window focused;
    int rev;
    XGetInputFocus(dpy, &focused, &rev);
    Client *c = wintoclient(focused);
    if (!c)
      return;
    int oldmon = c->mon;
    c->mon = nm;
    c->ws = mons[nm].curws;
    arrange(oldmon);
    arrange(nm);
    focus(c);

  } else if (strcmp(msg, "status") == 0) {
    char title[256];
    get_focused_name(title, sizeof(title));
    char resp[512];
    snprintf(resp, sizeof(resp), "mon:%d/%d ws:%d/%d layout:%s title:%s\n",
             selmon + 1, nmons, mons[selmon].curws + 1, NUMWS,
             layouts[mons[selmon].curws] == LAY_MONO ? "mono" : "tile", title);
    write(client_sock, resp, strlen(resp));
  }
}

/* ---- Xinerama monitor detection ---- */
static void detect_monitors(void) {
  int xin_event, xin_error;
  if (XineramaQueryExtension(dpy, &xin_event, &xin_error) &&
      XineramaIsActive(dpy)) {
    int n;
    XineramaScreenInfo *info = XineramaQueryScreens(dpy, &n);
    if (info && n > 0) {
      mons = calloc(n, sizeof(Monitor));
      if (!mons) {
        XFree(info);
        goto fallback;
      }
      nmons = n;
      for (int i = 0; i < n; i++) {
        mons[i].x = info[i].x_org;
        mons[i].y = info[i].y_org;
        mons[i].w = info[i].width;
        mons[i].h = info[i].height;
        mons[i].curws = 0;
      }
      XFree(info);
      printf("smolwm: %d monitor(s) detected via Xinerama\n", nmons);
      return;
    }
    if (info)
      XFree(info);
  }
fallback:
  /* single monitor fallback */
  mons = calloc(1, sizeof(Monitor));
  if (!mons) {
    fprintf(stderr, "smolwm: OOM\n");
    exit(1);
  }
  nmons = 1;
  mons[0].x = 0;
  mons[0].y = 0;
  mons[0].w = sw;
  mons[0].h = sh;
  mons[0].curws = 0;
  printf("smolwm: single monitor (%dx%d)\n", sw, sh);
}

/* ---- setup / run / cleanup ---- */
static void setup(void) {
  screen = DefaultScreen(dpy);
  root = RootWindow(dpy, screen);
  sw = DisplayWidth(dpy, screen);
  sh = DisplayHeight(dpy, screen);

  load_config();
  detect_monitors();
  init_atoms();

  for (int i = 0; i < NUMWS; i++)
    layouts[i] = LAY_TILE;

  XSetErrorHandler(xerror);
  XSelectInput(dpy, root,
               SubstructureRedirectMask | SubstructureNotifyMask |
                   PropertyChangeMask);
  grabkeys();
  signal(SIGPIPE, SIG_IGN);
  updatebar();

  printf("smolwm started. monitors:%d ws:1/%d\n", nmons, NUMWS);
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
      if (ipc_sock > maxfd)
        maxfd = ipc_sock;
    }

    if (XPending(dpy)) {
      XEvent ev;
      while (XPending(dpy) && !XNextEvent(dpy, &ev))
        if (handler[ev.type])
          handler[ev.type](&ev);
    } else if (select(maxfd + 1, &fds, NULL, NULL, NULL) > 0) {
      if (ipc_sock != -1 && FD_ISSET(ipc_sock, &fds)) {
        struct sockaddr_un ca;
        socklen_t len = sizeof(ca);
        int cs = accept(ipc_sock, (struct sockaddr *)&ca, &len);
        if (cs >= 0) {
          char buf[1024] = {0};
          if (read(cs, buf, sizeof(buf) - 1) > 0)
            handle_msg(cs, buf);
          close(cs);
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
  free(mons);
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
