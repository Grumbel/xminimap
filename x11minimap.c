#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h> // For WM_DELETE_WINDOW
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h> // For usleep
#include <math.h>   // For floor/ceil if needed, ensure linked with -lm

// --- Configuration ---
// Define MAXIMUM desired dimensions for the minimap
#define MAX_MINIMAP_WIDTH 350
#define MAX_MINIMAP_HEIGHT 250
#define BORDER_WIDTH 1
#define REFRESH_DELAY_US 50000 // 50ms delay between forced redraws if needed

// --- Global Variables ---
Display *display;
Window root;
Window minimap_win;
int screen;
int screen_width, screen_height;
Colormap default_colormap;
Atom wm_delete_window;

// Calculated minimap dimensions and scale
int minimap_width, minimap_height; // Actual size, calculated to match aspect ratio
double scale;                      // Single scale factor (since aspect ratio matches)

GC gc_draw, gc_clear, gc_highlight; // Graphics contexts

// Structure to hold info about windows shown in minimap
typedef struct {
    Window win;
    XRectangle rect_actual;   // Actual geometry on screen
    XRectangle rect_minimap; // Calculated geometry in minimap
} MappedWindow;

MappedWindow *mapped_windows = NULL;
int mapped_windows_count = 0;
int mapped_windows_capacity = 0;

// Dragging state
Bool is_dragging = False;
Window dragged_window = None;
int drag_offset_x = 0;
int drag_offset_y = 0;

// --- Function Declarations ---
// (Declarations remain the same)
void setup_x();
void create_minimap_window();
void setup_graphics_contexts();
void subscribe_to_events();
void run_event_loop();
void redraw_minimap();
void handle_expose(XExposeEvent *e);
void handle_button_press(XButtonEvent *e);
void handle_button_release(XButtonEvent *e);
void handle_motion_notify(XMotionEvent *e);
void handle_configure_notify(XConfigureEvent *e);
void handle_map_notify(XMapEvent *e);
void handle_unmap_notify(XUnmapEvent *e);
void handle_client_message(XClientMessageEvent *e);
void add_mapped_window(Window w, XWindowAttributes *attrs);
void remove_mapped_window(Window w);
void update_mapped_window(Window w, XConfigureEvent *conf_event);
int find_mapped_window_index(Window w);
void calculate_minimap_rect(MappedWindow *mw);
void cleanup();


// --- Main Function ---
int main() {
    setup_x();                // Calculates dimensions and scale here
    create_minimap_window();  // Uses calculated dimensions
    setup_graphics_contexts();
    subscribe_to_events();
    redraw_minimap();         // Initial draw
    run_event_loop();
    cleanup();
    return 0;
}

// --- Function Implementations ---

void setup_x() {
    display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "Error: Could not open X display\n");
        exit(1);
    }
    screen = DefaultScreen(display);
    root = RootWindow(display, screen);
    screen_width = DisplayWidth(display, screen);
    screen_height = DisplayHeight(display, screen);
    default_colormap = DefaultColormap(display, screen);

    if (screen_width <= 0 || screen_height <= 0) {
        fprintf(stderr, "Error: Invalid screen dimensions (%d x %d)\n", screen_width, screen_height);
        XCloseDisplay(display);
        exit(1);
    }

    // --- Calculate Minimap Dimensions based on Aspect Ratio ---
    double screen_aspect = (double)screen_width / screen_height;

    // Calculate potential width based on max height, and vice versa
    double width_based_on_max_h = MAX_MINIMAP_HEIGHT * screen_aspect;
    double height_based_on_max_w = MAX_MINIMAP_WIDTH / screen_aspect;

    // Choose the dimensions that fit within *both* MAX_WIDTH and MAX_HEIGHT
    if (width_based_on_max_h <= MAX_MINIMAP_WIDTH) {
        // Height is the limiting factor
        minimap_width = (int)(width_based_on_max_h + 0.5); // Round to nearest int
        minimap_height = MAX_MINIMAP_HEIGHT;
    } else {
        // Width is the limiting factor
        minimap_width = MAX_MINIMAP_WIDTH;
        minimap_height = (int)(height_based_on_max_w + 0.5); // Round to nearest int
    }

    // Ensure minimum size
    if (minimap_width < 10) minimap_width = 10;
    if (minimap_height < 10) minimap_height = 10;

    printf("Screen: %d x %d (Aspect: %.3f)\n", screen_width, screen_height, screen_aspect);
    printf("Minimap Max: %d x %d\n", MAX_MINIMAP_WIDTH, MAX_MINIMAP_HEIGHT);
    printf("Calculated Minimap: %d x %d\n", minimap_width, minimap_height);

    // --- Calculate Single Scaling Factor ---
    // Since aspect ratios match, scale_x and scale_y should be the same
    scale = (double)minimap_width / screen_width;
    // Optional sanity check: double scale_y_check = (double)minimap_height / screen_height;
    // printf("Scale X: %f, Scale Y Check: %f\n", scale, scale_y_check);

    if (scale <= 0) {
         fprintf(stderr, "Error: Calculated scale factor is invalid (%f)\n", scale);
         XCloseDisplay(display);
         exit(1);
    }

    wm_delete_window = XInternAtom(display, "WM_DELETE_WINDOW", False);
}

void create_minimap_window() {
    XSetWindowAttributes attrs;
    attrs.background_pixel = WhitePixel(display, screen);
    attrs.border_pixel = BlackPixel(display, screen);
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       ButtonMotionMask | StructureNotifyMask;

    // --- Use calculated dimensions ---
    minimap_win = XCreateWindow(display, root,
                                0, 0, // Initial position
                                minimap_width, minimap_height, // Use calculated size
                                BORDER_WIDTH,
                                DefaultDepth(display, screen),
                                InputOutput,
                                DefaultVisual(display, screen),
                                CWBackPixel | CWBorderPixel | CWEventMask,
                                &attrs);

    // Set size hints (optional, but good practice)
    XSizeHints *size_hints = XAllocSizeHints();
    if (size_hints) {
        // Allow user resize, but specify base and min size same as initial
        size_hints->flags = PMinSize | PBaseSize;
        size_hints->min_width = size_hints->base_width = minimap_width;
        size_hints->min_height = size_hints->base_height = minimap_height;
        // You could also set max size if desired:
        // size_hints->flags |= PMaxSize;
        // size_hints->max_width = minimap_width;
        // size_hints->max_height = minimap_height;

        XSetWMNormalHints(display, minimap_win, size_hints);
        XFree(size_hints);
    }

    XStoreName(display, minimap_win, "X11 Minimap");
    XSetWMProtocols(display, minimap_win, &wm_delete_window, 1);
    XMapWindow(display, minimap_win);
    XFlush(display);
}

// setup_graphics_contexts remains the same as the previous version
void setup_graphics_contexts() {
    XGCValues values;
    unsigned long valuemask = 0;
    XColor screen_color, exact_color;

    // Optional: Add debug prints for pixel values
    unsigned long black = BlackPixel(display, screen);
    unsigned long white = WhitePixel(display, screen);
    // printf("Debug: BlackPixel=%lu, WhitePixel=%lu\n", black, white);

    // GC for normal fill (black) & potentially black borders if needed later
    values.foreground = black;
    values.background = white; // For stippling etc.
    values.line_width = 1;
    values.line_style = LineSolid;
    values.fill_style = FillSolid; // Important for filling
    valuemask = GCForeground | GCBackground | GCLineWidth | GCLineStyle | GCFillStyle;
    gc_draw = XCreateGC(display, minimap_win, valuemask, &values);

    // GC for highlight fill (red)
    if (XAllocNamedColor(display, default_colormap, "red", &screen_color, &exact_color)) {
         values.foreground = screen_color.pixel;
         // printf("Debug: RedPixel=%lu\n", screen_color.pixel);
    } else {
        fprintf(stderr, "Warning: Could not allocate 'red' color, using black.\n");
        values.foreground = black;
    }
    values.fill_style = FillSolid; // Important for filling
    valuemask = GCForeground | GCFillStyle; // Only need these for red fill GC
    gc_highlight = XCreateGC(display, minimap_win, valuemask, &values);

    // GC for clearing background AND drawing contrasting (white) borders
    values.foreground = white;
    values.line_width = 1;       // Need line attributes for XDrawRectangle
    values.line_style = LineSolid; // Need line attributes for XDrawRectangle
    valuemask = GCForeground | GCLineWidth | GCLineStyle; // Use these attributes
    gc_clear = XCreateGC(display, minimap_win, valuemask, &values);
}


// subscribe_to_events remains the same
void subscribe_to_events() {
    XSelectInput(display, root, SubstructureNotifyMask | StructureNotifyMask);
}

// run_event_loop remains the same structure
// (Ensure internal logic like handling ConfigureNotify on minimap_win itself
// would recalculate scale/dimensions if resizing were allowed and implemented)
void run_event_loop() {
    XEvent event;
    while (1) {
        XNextEvent(display, &event);

        if (event.xany.window == minimap_win) {
            switch (event.type) {
                case Expose:
                    handle_expose(&event.xexpose);
                    break;
                case ButtonPress:
                    handle_button_press(&event.xbutton);
                    break;
                case ButtonRelease:
                    handle_button_release(&event.xbutton);
                    break;
                case MotionNotify:
                    while (XCheckTypedWindowEvent(display, minimap_win, MotionNotify, &event)) {}
                    handle_motion_notify(&event.xmotion);
                    break;
                 case ConfigureNotify: // Our window configured (e.g., moved by WM)
                    // If we allowed resizing, we'd need to recalculate scale here
                    // based on event.xconfigure.width/height and maybe redraw all.
                    // printf("Minimap ConfigureNotify: %dx%d\n", event.xconfigure.width, event.xconfigure.height);
                    break;
                case ClientMessage:
                     handle_client_message(&event.xclient);
                     break;
                default:
                   break;
            }
        } else if (event.xany.window == root) {
            // Events happening to children of the root window
            switch (event.type) {
                case ConfigureNotify: {
                    update_mapped_window(event.xconfigure.window, &event.xconfigure);
                    redraw_minimap();
                    break;
                }
                case MapNotify: {
                     XWindowAttributes attrs;
                    if(XGetWindowAttributes(display, event.xmap.window, &attrs) && attrs.map_state == IsViewable) {
                         if (event.xmap.window != minimap_win && !attrs.override_redirect) {
                            add_mapped_window(event.xmap.window, &attrs);
                            redraw_minimap();
                         }
                    }
                    break;
                }
                case UnmapNotify: {
                    remove_mapped_window(event.xunmap.window);
                    redraw_minimap();
                    break;
                }
                 case DestroyNotify: {
                     remove_mapped_window(event.xdestroywindow.window);
                     redraw_minimap();
                     break;
                 }
                 case CreateNotify: break; // Handled by MapNotify mostly
                 // Potentially handle screen resize events on root here if needed
                 // (StructureNotifyMask on root might catch this)
                default:
                   break;
            }
        } else {
           // Event for some other window? Ignore for now.
        }
    }
}

// redraw_minimap remains the same logic (uses calculated rects)
void redraw_minimap() {
    // 1. Clear window to background color (WhitePixel) using gc_clear
    // Ensures the background is reliably the color we'll use for contrasting borders.
    XFillRectangle(display, minimap_win, gc_clear, 0, 0, minimap_width, minimap_height);

    // 2. Rebuild window list (same logic as before)
    Window root_ret_q, parent_ret_q, *children = NULL;
    unsigned int nchildren = 0;
    if (mapped_windows) free(mapped_windows);
    mapped_windows = NULL;
    mapped_windows_count = 0; mapped_windows_capacity = 0;

    if (XQueryTree(display, root, &root_ret_q, &parent_ret_q, &children, &nchildren)) {
        for (unsigned int i = 0; i < nchildren; i++) {
            if (children[i] == minimap_win) continue;
            XWindowAttributes attrs;
            if (XGetWindowAttributes(display, children[i], &attrs)) {
                if (attrs.map_state == IsViewable && !attrs.override_redirect) {
                    add_mapped_window(children[i], &attrs);
                }
            }
        }
        if (children) XFree(children);
    } else { fprintf(stderr, "Warning: XQueryTree failed\n"); }

    // 3. Draw rectangles for all tracked windows
    for (int i = 0; i < mapped_windows_count; i++) {
        calculate_minimap_rect(&mapped_windows[i]);

        // Base rectangle dimensions
        int x = mapped_windows[i].rect_minimap.x;
        int y = mapped_windows[i].rect_minimap.y;
        unsigned int w = mapped_windows[i].rect_minimap.width;
        unsigned int h = mapped_windows[i].rect_minimap.height;

        // Skip drawing if dimensions are zero (won't show anyway)
        if (w == 0 || h == 0) continue;

        // Determine fill GC (highlighted or normal)
        GC current_gc_fill = (is_dragging && mapped_windows[i].win == dragged_window) ? gc_highlight : gc_draw;

        // --- Simplified Drawing: Fill FULL Area, then Draw White Border ---

        // a. Fill the entire rectangle area first
        XFillRectangle(display, minimap_win, current_gc_fill, x, y, w, h);

        // b. Draw the border *after* the fill using the contrasting white GC (`gc_clear`)
        //    Using the exact same coordinates (x, y, w, h).
        //    The 1-pixel line width should trace the perimeter.
        XDrawRectangle(display, minimap_win, gc_clear, x, y, w, h);

        // --- NOTE on XDrawRectangle dimensions ---
        // If the above still doesn't show a border, the next thing to try is the
        // w-1, h-1 adjustment, as Xlib coordinates can be complex.
        // Replace the above XDrawRectangle with:
        /*
        if (w > 0 && h > 0) {
            unsigned int draw_rect_w = w - 1;
            unsigned int draw_rect_h = h - 1;
            XDrawRectangle(display, minimap_win, gc_clear, x, y, draw_rect_w, draw_rect_h);
        }
        */
    } // End loop through windows

    // 4. Flush drawing commands
     XFlush(display);
}


// handle_expose remains the same
void handle_expose(XExposeEvent *e) {
    if (e->count == 0) {
         redraw_minimap();
    }
}

// handle_button_press remains the same
void handle_button_press(XButtonEvent *e) {
    if (e->button == Button1) {
        for (int i = mapped_windows_count - 1; i >= 0; i--) {
            if (e->x >= mapped_windows[i].rect_minimap.x &&
                e->x < (mapped_windows[i].rect_minimap.x + mapped_windows[i].rect_minimap.width) &&
                e->y >= mapped_windows[i].rect_minimap.y &&
                e->y < (mapped_windows[i].rect_minimap.y + mapped_windows[i].rect_minimap.height))
            {
                is_dragging = True;
                dragged_window = mapped_windows[i].win;
                drag_offset_x = e->x - mapped_windows[i].rect_minimap.x;
                drag_offset_y = e->y - mapped_windows[i].rect_minimap.y;
                XRaiseWindow(display, dragged_window);
                XGrabPointer(display, minimap_win, True, ButtonMotionMask | ButtonReleaseMask,
                             GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
                 redraw_minimap();
                break;
            }
        }
    }
}

// handle_button_release remains the same
void handle_button_release(XButtonEvent *e) {
    if (e->button == Button1) {
        if (is_dragging) {
            is_dragging = False;
            dragged_window = None;
            XUngrabPointer(display, CurrentTime);
            redraw_minimap();
            XFlush(display);
        }
    }
}

void handle_motion_notify(XMotionEvent *e) {
    if (is_dragging && dragged_window != None) {
        // --- Use single scale factor for inverse calculation ---
        int new_actual_x = (int)((e->x - drag_offset_x) / scale);
        int new_actual_y = (int)((e->y - drag_offset_y) / scale);

        XMoveWindow(display, dragged_window, new_actual_x, new_actual_y);

         int index = find_mapped_window_index(dragged_window);
         if (index != -1) {
             mapped_windows[index].rect_actual.x = new_actual_x;
             mapped_windows[index].rect_actual.y = new_actual_y;
             calculate_minimap_rect(&mapped_windows[index]); // Update minimap rect too
             redraw_minimap(); // Redraw to reflect immediate change
         } else {
            fprintf(stderr, "Warning: Dragged window 0x%lx not found in list during motion.\n", dragged_window);
            is_dragging = False; dragged_window = None;
            XUngrabPointer(display, CurrentTime); redraw_minimap(); // Stop drag, redraw
         }
        XFlush(display);
    }
}


// handle_client_message remains the same
void handle_client_message(XClientMessageEvent *e) {
     Atom wm_protocols = XInternAtom(display, "WM_PROTOCOLS", False);
     if (e->message_type == wm_protocols) {
        if ((Atom)e->data.l[0] == wm_delete_window) {
            printf("WM_DELETE_WINDOW received, exiting.\n");
            cleanup();
            exit(0);
        }
    }
}

// add_mapped_window remains the same
void add_mapped_window(Window w, XWindowAttributes *attrs) {
    if (w == minimap_win || find_mapped_window_index(w) != -1) return;
    if (attrs->override_redirect || attrs->map_state != IsViewable) return;

    if (mapped_windows_count >= mapped_windows_capacity) {
        mapped_windows_capacity = (mapped_windows_capacity == 0) ? 16 : mapped_windows_capacity * 2;
        MappedWindow *new_list = realloc(mapped_windows, mapped_windows_capacity * sizeof(MappedWindow));
        if (!new_list) { perror("realloc"); return; }
        mapped_windows = new_list;
    }

    MappedWindow *mw = &mapped_windows[mapped_windows_count];
    mw->win = w;

    Window root_ret, child_ret;
    int root_x, root_y;
    unsigned int width, height, border, depth;
    if (XGetGeometry(display, w, &root_ret, &root_x, &root_y, &width, &height, &border, &depth)) {
        int dest_x, dest_y;
        if (XTranslateCoordinates(display, w, root, 0, 0, &dest_x, &dest_y, &child_ret)) {
           mw->rect_actual.x = dest_x; mw->rect_actual.y = dest_y;
           mw->rect_actual.width = width; mw->rect_actual.height = height;
        } else { // Fallback
           printf("Warning: XTranslateCoordinates failed for 0x%lx\n", w);
           mw->rect_actual.x = attrs->x; mw->rect_actual.y = attrs->y;
           mw->rect_actual.width = attrs->width; mw->rect_actual.height = attrs->height;
        }
    } else { // Fallback
        printf("Warning: XGetGeometry failed for 0x%lx\n", w);
        mw->rect_actual.x = attrs->x; mw->rect_actual.y = attrs->y;
        mw->rect_actual.width = attrs->width; mw->rect_actual.height = attrs->height;
    }

    calculate_minimap_rect(mw); // Calculate initial minimap pos/size
    mapped_windows_count++;
}

// remove_mapped_window remains the same
void remove_mapped_window(Window w) {
    int index = find_mapped_window_index(w);
    if (index != -1) {
         if (is_dragging && dragged_window == w) {
            is_dragging = False; dragged_window = None;
            XUngrabPointer(display, CurrentTime);
         }
        if (index < mapped_windows_count - 1) {
            memmove(&mapped_windows[index], &mapped_windows[index + 1],
                    (mapped_windows_count - index - 1) * sizeof(MappedWindow));
        }
        mapped_windows_count--;
    }
}

// update_mapped_window remains the same
void update_mapped_window(Window w, XConfigureEvent *conf_event) {
     int index = find_mapped_window_index(w);
     if (index != -1) {
        if (conf_event->window == mapped_windows[index].win) {
            mapped_windows[index].rect_actual.x = conf_event->x;
            mapped_windows[index].rect_actual.y = conf_event->y;
            mapped_windows[index].rect_actual.width = conf_event->width;
            mapped_windows[index].rect_actual.height = conf_event->height;
            calculate_minimap_rect(&mapped_windows[index]); // Recalculate minimap pos/size
        }
     } else {
          XWindowAttributes attrs;
          if (XGetWindowAttributes(display, w, &attrs)) {
             if (w != minimap_win && attrs.map_state == IsViewable && !attrs.override_redirect) {
                 add_mapped_window(w, &attrs);
             }
          }
     }
}

// find_mapped_window_index remains the same
int find_mapped_window_index(Window w) {
    for (int i = 0; i < mapped_windows_count; i++) {
        if (mapped_windows[i].win == w) { return i; }
    }
    return -1;
}

void calculate_minimap_rect(MappedWindow *mw) {
    // --- Use single scale factor ---
    mw->rect_minimap.x = (int)(mw->rect_actual.x * scale);
    mw->rect_minimap.y = (int)(mw->rect_actual.y * scale);
    mw->rect_minimap.width = (unsigned int)(mw->rect_actual.width * scale);
    mw->rect_minimap.height = (unsigned int)(mw->rect_actual.height * scale);

    // Ensure minimum 1x1 size in minimap for visibility
    if (mw->rect_actual.width > 0 && mw->rect_minimap.width == 0) mw->rect_minimap.width = 1;
    if (mw->rect_actual.height > 0 && mw->rect_minimap.height == 0) mw->rect_minimap.height = 1;
}

// cleanup remains the same
void cleanup() {
    printf("Cleaning up...\n");
    if (mapped_windows) free(mapped_windows);
    if (display) {
        if (gc_draw) XFreeGC(display, gc_draw);
        if (gc_clear) XFreeGC(display, gc_clear);
        if (gc_highlight) XFreeGC(display, gc_highlight);
        if (minimap_win != None) XDestroyWindow(display, minimap_win);
        XCloseDisplay(display);
    }
     printf("Cleanup complete.\n");
}
