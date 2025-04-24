/**
 * x11-minimap.c
 *
 * An X11 application that displays a minimap view of visible top-level windows.
 * Features:
 * - Displays window representations proportionally based on screen aspect ratio.
 * - Allows moving desktop windows by dragging their representations in the minimap.
 * - Updates minimap when desktop windows are moved, resized, created, or destroyed.
 * - Handles resize events of the minimap window itself, recalculating scale.
 * - Requests window manager to unmaximize windows before dragging them.
 * - Ignores its own window and override-redirect windows (menus, tooltips).
 * - Provides visible borders for window representations.
 *
 * Compilation:
 *   gcc x11-minimap.c -o x11-minimap -lX11 -lm
 *   (Ensure libX11-devel or libx11-dev package is installed)
 *
 * CMake: Use the provided CMakeLists.txt
 * Nix: Use the provided flake.nix
 */

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h> // For Atoms
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>    // For usleep
#include <math.h>      // For aspect ratio calculations, link with -lm
#include <errno.h>     // For perror

// --- Configuration ---
#define INITIAL_MAX_MINIMAP_WIDTH 350 // Max size for initial calculation
#define INITIAL_MAX_MINIMAP_HEIGHT 250
#define MIN_MINIMAP_WIDTH 50          // Minimum allowed size on resize
#define MIN_MINIMAP_HEIGHT 50
#define BORDER_WIDTH 1                // X Window border (distinct from internal rect borders)
#define REFRESH_DELAY_US 50000        // Optional delay for certain ops (e.g., after unmaximize)

// --- Global Variables ---
Display *display = NULL;
Window root = None;
Window minimap_win = None; // Initialize to None
int screen = 0;
int screen_width = 0, screen_height = 0;
Colormap default_colormap = None;

// --- Dimensions and Scale (Updated by resize handler) ---
int current_win_width = 0, current_win_height = 0;      // Actual dimensions of the minimap X window frame
int scaled_content_width = 0, scaled_content_height = 0; // Dimensions of the *content* area matching aspect ratio
double scale = 0.0;                                     // Single scale factor

// --- Graphics Contexts ---
GC gc_draw = None;      // For black fill / borders
GC gc_clear = None;     // For white background / contrasting borders
GC gc_highlight = None; // For red fill (dragged window)

// --- Atoms ---
Atom wm_delete_window = None;
// EWMH Atoms
Atom net_wm_state = None;
Atom net_wm_state_maximized_vert = None;
Atom net_wm_state_maximized_horz = None;
// EWMH Actions (Standard values)
const long NET_WM_STATE_REMOVE = 0;
const long NET_WM_STATE_ADD    = 1;
const long NET_WM_STATE_TOGGLE = 2;


// --- Window Tracking ---
typedef struct {
    Window win;
    XRectangle rect_actual;   // Actual geometry on screen
    XRectangle rect_minimap; // Calculated geometry in minimap
} MappedWindow;

MappedWindow *mapped_windows = NULL;
int mapped_windows_count = 0;
int mapped_windows_capacity = 0;

// --- Dragging State ---
Bool is_dragging = False;
Window dragged_window = None;
int drag_offset_x = 0;
int drag_offset_y = 0;

// --- Function Declarations ---
void setup_x();
void create_minimap_window();
void setup_graphics_contexts();
void subscribe_to_events();
void populate_initial_windows();
void run_event_loop();
void redraw_minimap();
void update_minimap_size_and_scale(int new_win_width, int new_win_height);
void handle_expose(XExposeEvent *e);
void handle_button_press(XButtonEvent *e);
void handle_button_release(XButtonEvent *e);
void handle_motion_notify(XMotionEvent *e);
void handle_configure_notify(XConfigureEvent *e); // Root window's configure handler
void handle_minimap_configure(XConfigureEvent *e); // OUR window's configure handler
void handle_map_notify(XMapEvent *e);
void handle_unmap_notify(XUnmapEvent *e);
void handle_client_message(XClientMessageEvent *e);
void add_mapped_window(Window w, XWindowAttributes *attrs);
void remove_mapped_window(Window w);
void update_mapped_window(Window w, XConfigureEvent *conf_event);
int find_mapped_window_index(Window w);
void calculate_minimap_rect(MappedWindow *mw);
Bool is_window_maximized(Window win);
void request_window_unmaximize(Window win);
void cleanup();

// --- Main Function ---
int main() {
    setup_x(); // Includes initial size calculation
    if (!display) return 1; // Exit if setup failed

    create_minimap_window();
    if (minimap_win == None) { cleanup(); return 1; }

    setup_graphics_contexts();
    if (gc_draw == None || gc_clear == None || gc_highlight == None) {
        fprintf(stderr, "Error: Failed to create required Graphics Contexts.\n");
        cleanup(); return 1;
    }

    subscribe_to_events();
    populate_initial_windows(); // Get windows visible at startup
    redraw_minimap();           // Initial draw

    run_event_loop(); // Contains the main XNextEvent loop

    cleanup(); // Should ideally be reached only on exit request
    return 0;
}

// --- Function Implementations ---

void setup_x() {
    display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "Error: Could not open X display '%s'\n", XDisplayName(NULL));
        return; // Return NULL display to signal failure in main
    }
    screen = DefaultScreen(display);
    root = RootWindow(display, screen);
    screen_width = DisplayWidth(display, screen);
    screen_height = DisplayHeight(display, screen);
    default_colormap = DefaultColormap(display, screen);

    if (screen_width <= 0 || screen_height <= 0) {
        fprintf(stderr, "Error: Invalid screen dimensions (%d x %d)\n", screen_width, screen_height);
        cleanup(); // Close display if opened
        exit(1);   // Exit immediately
    }

    // --- Calculate INITIAL dimensions and scale ---
    update_minimap_size_and_scale(INITIAL_MAX_MINIMAP_WIDTH, INITIAL_MAX_MINIMAP_HEIGHT);

    printf("Screen: %d x %d\n", screen_width, screen_height);
    printf("Initial Minimap Size: %d x %d (Scale: %f)\n", current_win_width, current_win_height, scale);

    // --- Get Atoms ---
    wm_delete_window = XInternAtom(display, "WM_DELETE_WINDOW", False);
    net_wm_state = XInternAtom(display, "_NET_WM_STATE", False);
    net_wm_state_maximized_vert = XInternAtom(display, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    net_wm_state_maximized_horz = XInternAtom(display, "_NET_WM_STATE_MAXIMIZED_HORZ", False);

    if (wm_delete_window == None) {
        fprintf(stderr, "Warning: Could not get WM_DELETE_WINDOW atom.\n");
    }
    if (net_wm_state == None || net_wm_state_maximized_vert == None || net_wm_state_maximized_horz == None) {
        fprintf(stderr, "Warning: Could not get all required _NET_WM_STATE atoms. Maximize handling may be disabled.\n");
    }
}

void update_minimap_size_and_scale(int new_win_width, int new_win_height) {
    if (screen_width <= 0 || screen_height <= 0) return; // Need screen dimensions

    // Enforce minimum window size
    if (new_win_width < MIN_MINIMAP_WIDTH) new_win_width = MIN_MINIMAP_WIDTH;
    if (new_win_height < MIN_MINIMAP_HEIGHT) new_win_height = MIN_MINIMAP_HEIGHT;

    current_win_width = new_win_width;
    current_win_height = new_win_height;

    // Calculate content area size maintaining screen aspect ratio
    double screen_aspect = (double)screen_width / screen_height;
    double width_based_on_win_h = new_win_height * screen_aspect;
    double height_based_on_win_w = new_win_width / screen_aspect;

    if (width_based_on_win_h <= new_win_width) {
        scaled_content_width = (int)(width_based_on_win_h + 0.5);
        scaled_content_height = new_win_height;
    } else {
        scaled_content_width = new_win_width;
        scaled_content_height = (int)(height_based_on_win_w + 0.5);
    }

    if (scaled_content_width < 1) scaled_content_width = 1;
    if (scaled_content_height < 1) scaled_content_height = 1;

    // Calculate scale based on content width
    scale = (double)scaled_content_width / screen_width;
     if (scale <= 0) {
         fprintf(stderr, "Error: Calculated scale factor is invalid (%f), using fallback.\n", scale);
         scale = 0.01; // Minimal fallback
     }
}

void create_minimap_window() {
    XSetWindowAttributes attrs;
    attrs.background_pixel = WhitePixel(display, screen);
    attrs.border_pixel = BlackPixel(display, screen);
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       ButtonMotionMask | StructureNotifyMask; // Listen for ConfigureNotify

    minimap_win = XCreateWindow(display, root, 0, 0, // Initial pos
                                current_win_width, current_win_height, // Initial size
                                BORDER_WIDTH, DefaultDepth(display, screen), InputOutput,
                                DefaultVisual(display, screen),
                                CWBackPixel | CWBorderPixel | CWEventMask, &attrs);

    if (minimap_win == None) {
        fprintf(stderr, "Error: Failed to create minimap window.\n");
        return; // Let main handle cleanup
    }

    // Set size hints - suggest minimum, allow flexibility
    XSizeHints *size_hints = XAllocSizeHints();
    if (size_hints) {
        size_hints->flags = PMinSize;
        size_hints->min_width = MIN_MINIMAP_WIDTH;
        size_hints->min_height = MIN_MINIMAP_HEIGHT;
        XSetWMNormalHints(display, minimap_win, size_hints);
        XFree(size_hints);
    } else {
         fprintf(stderr, "Warning: Failed to allocate size hints.\n");
    }

    XStoreName(display, minimap_win, "X11 Minimap");
    if (wm_delete_window != None) {
        XSetWMProtocols(display, minimap_win, &wm_delete_window, 1);
    }
    XMapWindow(display, minimap_win);
    XFlush(display);
}

void setup_graphics_contexts() {
    XGCValues values;
    unsigned long valuemask = 0;
    XColor screen_color, exact_color;
    unsigned long black = BlackPixel(display, screen);
    unsigned long white = WhitePixel(display, screen);

    // GC for black fill and borders
    values.foreground = black;
    values.background = white;
    values.line_width = 1;
    values.line_style = LineSolid;
    values.fill_style = FillSolid;
    valuemask = GCForeground | GCBackground | GCLineWidth | GCLineStyle | GCFillStyle;
    gc_draw = XCreateGC(display, minimap_win, valuemask, &values);

    // GC for red highlight fill
    if (XAllocNamedColor(display, default_colormap, "red", &screen_color, &exact_color)) {
         values.foreground = screen_color.pixel;
    } else {
        fprintf(stderr, "Warning: Could not allocate 'red' color, using black instead.\n");
        values.foreground = black;
    }
    values.fill_style = FillSolid;
    valuemask = GCForeground | GCFillStyle;
    gc_highlight = XCreateGC(display, minimap_win, valuemask, &values);

    // GC for white background clear and contrasting borders
    values.foreground = white;
    values.line_width = 1;
    values.line_style = LineSolid;
    valuemask = GCForeground | GCLineWidth | GCLineStyle;
    gc_clear = XCreateGC(display, minimap_win, valuemask, &values);

    // Basic check if GC creation failed
    if (gc_draw == None || gc_clear == None || gc_highlight == None) {
         fprintf(stderr, "Error: Failed to create one or more GCs.\n");
         // GCs will be freed in cleanup if partially created
    }
}

void subscribe_to_events() {
    // Event mask for our window is set via attributes in XCreateWindow

    // Listen for events on the ROOT window concerning its children
    XSelectInput(display, root, SubstructureNotifyMask | StructureNotifyMask);
}

// Populate the initial list of windows at startup
void populate_initial_windows() {
    Window root_ret, parent_ret, *children = NULL;
    unsigned int nchildren = 0;

    if (!XQueryTree(display, root, &root_ret, &parent_ret, &children, &nchildren)) {
        fprintf(stderr, "Warning: Initial XQueryTree failed.\n");
        return;
    }

    for (unsigned int i = 0; i < nchildren; i++) {
        if (children[i] == minimap_win) continue; // Ignore self

        XWindowAttributes attrs;
        // Use XGetWindowAttributes for filtering first
        if (XGetWindowAttributes(display, children[i], &attrs)) {
            // Add mapped, non-override-redirect windows
            if (attrs.map_state == IsViewable && !attrs.override_redirect) {
                 add_mapped_window(children[i], &attrs);
            }
        }
    }

    if (children) {
        XFree(children); // IMPORTANT: Free the list
    }
    printf("Populated initial windows: %d found.\n", mapped_windows_count);
}


void run_event_loop() {
    XEvent event;
    while (1) {
        XNextEvent(display, &event);

        if (event.xany.window == minimap_win) {
            // Handle events targeted at our minimap window
            switch (event.type) {
                case Expose: handle_expose(&event.xexpose); break;
                case ButtonPress: handle_button_press(&event.xbutton); break;
                case ButtonRelease: handle_button_release(&event.xbutton); break;
                case MotionNotify:
                    // Consume queued motion events for smoother dragging
                    while (XCheckTypedWindowEvent(display, minimap_win, MotionNotify, &event)) {}
                    handle_motion_notify(&event.xmotion); break;
                 case ConfigureNotify:
                    // Our window was moved or resized
                    handle_minimap_configure(&event.xconfigure);
                    break;
                case ClientMessage: handle_client_message(&event.xclient); break;
                // Add cases for other events if needed (e.g., KeyPress)
                default:
                    // Unhandled event on our window
                    break;
            }
        } else if (event.xany.window == root) {
            // Handle events related to root's children
            switch (event.type) {
                case ConfigureNotify: handle_configure_notify(&event.xconfigure); break;
                case MapNotify: handle_map_notify(&event.xmap); break;
                case UnmapNotify: handle_unmap_notify(&event.xunmap); break;
                case DestroyNotify:
                    // Only remove if it's not our window being destroyed (unlikely path)
                    if (event.xdestroywindow.window != minimap_win) {
                        remove_mapped_window(event.xdestroywindow.window);
                        redraw_minimap();
                    }
                    break;
                case CreateNotify:
                    // Usually handled better by MapNotify when window becomes visible
                    break;
                // Potentially handle PropertyNotify on root if needed (e.g., _NET_DESKTOP changes)
                default:
                     // Unhandled root event
                     break;
            }
        }
        // Ignore events targeted at other windows that aren't root children events
    }
}

void redraw_minimap() {
    if (minimap_win == None || gc_clear == None || gc_draw == None || gc_highlight == None) {
        fprintf(stderr, "Error: Cannot redraw, essential resources missing.\n");
        return;
    }

    // 1. Clear the *entire* current window frame using its background pixel (white)
    XClearWindow(display, minimap_win);
    // Alternative if XClearWindow isn't reliable (less likely):
    // XFillRectangle(display, minimap_win, gc_clear, 0, 0, current_win_width, current_win_height);

    // 2. Draw rectangles for windows currently in our list
    //    NOTE: This function *does not* query X for the current list.
    //    It relies on the event handlers (Map/Unmap/Configure) maintaining the list.
    for (int i = 0; i < mapped_windows_count; i++) {
        // Ensure minimap rect is calculated based on current scale
        calculate_minimap_rect(&mapped_windows[i]);

        int x = mapped_windows[i].rect_minimap.x;
        int y = mapped_windows[i].rect_minimap.y;
        unsigned int w = mapped_windows[i].rect_minimap.width;
        unsigned int h = mapped_windows[i].rect_minimap.height;

        if (w == 0 || h == 0) continue; // Skip invisible rectangles

        // Determine fill color
        GC current_gc_fill = (is_dragging && mapped_windows[i].win == dragged_window)
                             ? gc_highlight : gc_draw;

        // a. Fill the entire rectangle
        XFillRectangle(display, minimap_win, current_gc_fill, x, y, w, h);

        // b. Draw contrasting border (white) using gc_clear
        //    Using w,h directly usually works fine for the perimeter outline.
        XDrawRectangle(display, minimap_win, gc_clear, x, y, w, h);
        //    Alternative if border seems off-by-one:
        //    if (w > 0 && h > 0) {
        //        XDrawRectangle(display, minimap_win, gc_clear, x, y, w - 1, h - 1);
        //    }
    }

    // 3. Flush drawing commands
    XFlush(display);
}

void handle_expose(XExposeEvent *e) {
    // Redraw only the last expose event in a series
    if (e->count == 0) {
         redraw_minimap();
    }
}

void handle_button_press(XButtonEvent *e) {
    if (e->button == Button1) { // Left click
        // Check from topmost window downwards
        for (int i = mapped_windows_count - 1; i >= 0; i--) {
            MappedWindow *mw = &mapped_windows[i];
            // Check if click is within this window's minimap representation
            if (e->x >= mw->rect_minimap.x &&
                e->x < (mw->rect_minimap.x + (int)mw->rect_minimap.width) && // Cast width/height for safety
                e->y >= mw->rect_minimap.y &&
                e->y < (mw->rect_minimap.y + (int)mw->rect_minimap.height))
            {
                Window target_win = mw->win;

                // Check if maximized and request unmaximize BEFORE starting drag
                if (is_window_maximized(target_win)) {
                    printf("Window 0x%lx is maximized, requesting unmaximize...\n", target_win);
                    request_window_unmaximize(target_win);
                    // Optional small delay to allow WM to process, but adds latency
                    // usleep(REFRESH_DELAY_US);
                }

                // Setup dragging state
                is_dragging = True;
                dragged_window = target_win;
                drag_offset_x = e->x - mw->rect_minimap.x;
                drag_offset_y = e->y - mw->rect_minimap.y;

                // Raise the actual window (visual feedback)
                XRaiseWindow(display, dragged_window);

                // Grab pointer to get events outside the minimap window during drag
                XGrabPointer(display, minimap_win, True, // owner_events
                             ButtonMotionMask | ButtonReleaseMask, // event_mask
                             GrabModeAsync, GrabModeAsync, // pointer_mode, keyboard_mode
                             None, None, CurrentTime); // confine_to, cursor

                redraw_minimap(); // Redraw to show highlight
                break; // Window found and dragging started, exit loop
            }
        }
    }
}

void handle_button_release(XButtonEvent *e) {
    if (e->button == Button1) { // Left button release
        if (is_dragging) {
            is_dragging = False;
            dragged_window = None;
            XUngrabPointer(display, CurrentTime); // Release the pointer grab
            redraw_minimap(); // Redraw to remove highlight
            XFlush(display);
        }
    }
}

void handle_motion_notify(XMotionEvent *e) {
    if (is_dragging && dragged_window != None) {
        if (scale <= 0) return; // Avoid division by zero

        // Calculate new *actual* window top-left based on inverse scaling
        int new_actual_x = (int)((e->x - drag_offset_x) / scale);
        int new_actual_y = (int)((e->y - drag_offset_y) / scale);

        // Move the actual window on the desktop
        XMoveWindow(display, dragged_window, new_actual_x, new_actual_y);

        // Update our internal representation immediately for smoother feedback
        // (A ConfigureNotify event should arrive soon anyway)
        int index = find_mapped_window_index(dragged_window);
        if (index != -1) {
            mapped_windows[index].rect_actual.x = new_actual_x;
            mapped_windows[index].rect_actual.y = new_actual_y;
            calculate_minimap_rect(&mapped_windows[index]); // Update minimap rect
            redraw_minimap(); // Redraw to show movement instantly
        } else {
            // Should not happen if drag started correctly
            fprintf(stderr, "Warning: Dragged window 0x%lx lost during motion.\n", dragged_window);
            is_dragging = False; dragged_window = None;
            XUngrabPointer(display, CurrentTime); redraw_minimap();
        }
        XFlush(display); // Ensure move is processed immediately
    }
}

// Handler for ConfigureNotify events on OUR window (resize/move)
void handle_minimap_configure(XConfigureEvent *e) {
    if (e->window != minimap_win) return; // Should not happen based on dispatch

    // Check if the size actually changed
    if (e->width != current_win_width || e->height != current_win_height) {
        // Recalculate internal content dimensions and scale factor
        update_minimap_size_and_scale(e->width, e->height);
        // Trigger a full redraw to apply the new scale/layout
        printf("Minimap resized to %dx%d, recalculating scale...\n", e->width, e->height);
        redraw_minimap();
    }
    // Position changes (e->x, e->y) usually don't require action from us
}

// Handler for ConfigureNotify events on OTHER windows (from root)
void handle_configure_notify(XConfigureEvent *e) {
    if (e->window == minimap_win) return; // Ignore our own window here

    // This event reports changes to a child of the root window
    update_mapped_window(e->window, e);
    redraw_minimap(); // Redraw to reflect the change
}

void handle_map_notify(XMapEvent *e) {
    if (e->window == minimap_win) return; // Ignore map events for our own window

    XWindowAttributes attrs;
    // Check if the window is now viewable and not override-redirect
    if (XGetWindowAttributes(display, e->window, &attrs) &&
        attrs.map_state == IsViewable && !attrs.override_redirect)
    {
        // Add it to our list if it's not already there
        if (find_mapped_window_index(e->window) == -1) {
            add_mapped_window(e->window, &attrs);
            redraw_minimap();
        }
    }
}

void handle_unmap_notify(XUnmapEvent *e) {
    if (e->window == minimap_win) return; // Ignore unmap events for our own window

    // Remove the window from our list if it exists
    remove_mapped_window(e->window); // Handles check for existence internally
    redraw_minimap();
}

void handle_client_message(XClientMessageEvent *e) {
    // Check for WM_DELETE_WINDOW message
    if (e->message_type == XInternAtom(display, "WM_PROTOCOLS", False) &&
        (Atom)e->data.l[0] == wm_delete_window)
    {
        printf("WM_DELETE_WINDOW received, exiting.\n");
        // No need to call cleanup explicitly, exit loop and main will call it
        // Or, force exit if run_event_loop might somehow continue:
        cleanup();
        exit(0);
    }
    // Handle other client messages if needed
}

void add_mapped_window(Window w, XWindowAttributes *attrs) {
    // Initial filtering (redundant but safe)
    if (w == minimap_win || attrs->override_redirect || attrs->map_state != IsViewable) {
        return;
    }
    // Check if already exists
    if (find_mapped_window_index(w) != -1) {
        // printf("Debug: Window 0x%lx already mapped.\n", w);
        return;
    }

    // Grow array if needed
    if (mapped_windows_count >= mapped_windows_capacity) {
        mapped_windows_capacity = (mapped_windows_capacity == 0) ? 16 : mapped_windows_capacity * 2;
        MappedWindow *new_list = realloc(mapped_windows, mapped_windows_capacity * sizeof(MappedWindow));
        if (!new_list) {
            perror("Failed to realloc mapped_windows");
            // Attempt to continue without adding?
            mapped_windows_capacity = mapped_windows_count; // Reset capacity
            return;
        }
        mapped_windows = new_list;
    }

    // Add the window details
    MappedWindow *mw = &mapped_windows[mapped_windows_count];
    mw->win = w;

    // Get geometry relative to root using XGetGeometry + XTranslateCoordinates
    Window root_ret, child_ret;
    int root_x, root_y;
    unsigned int width, height, border, depth;

    Status geom_status = XGetGeometry(display, w, &root_ret, &root_x, &root_y, &width, &height, &border, &depth);
    if (geom_status) {
        int dest_x, dest_y;
        // Translate window's origin (0,0) to root coordinates
        if (XTranslateCoordinates(display, w, root, 0, 0, &dest_x, &dest_y, &child_ret)) {
           mw->rect_actual.x = dest_x;
           mw->rect_actual.y = dest_y;
           mw->rect_actual.width = width;
           mw->rect_actual.height = height;
        } else {
             fprintf(stderr,"Warning: XTranslateCoordinates failed for win 0x%lx\n", w);
             // Fallback to attributes (may be inaccurate if reparented)
             mw->rect_actual.x = attrs->x; mw->rect_actual.y = attrs->y;
             mw->rect_actual.width = attrs->width; mw->rect_actual.height = attrs->height;
        }
    } else {
       fprintf(stderr, "Warning: XGetGeometry failed for win 0x%lx\n", w);
       // Fallback to attributes as last resort
       mw->rect_actual.x = attrs->x; mw->rect_actual.y = attrs->y;
       mw->rect_actual.width = attrs->width; mw->rect_actual.height = attrs->height;
    }

    calculate_minimap_rect(mw); // Calculate initial minimap pos/size
    mapped_windows_count++;
    // printf("Added window 0x%lx\n", w);
}

void remove_mapped_window(Window w) {
    int index = find_mapped_window_index(w);
    if (index != -1) {
        // If the window being removed is currently being dragged, stop the drag
         if (is_dragging && dragged_window == w) {
            is_dragging = False;
            dragged_window = None;
            XUngrabPointer(display, CurrentTime);
            printf("Stopped dragging removed window 0x%lx\n", w);
         }

        // Shift elements down to fill the gap
        if (index < mapped_windows_count - 1) {
            memmove(&mapped_windows[index], &mapped_windows[index + 1],
                    (mapped_windows_count - index - 1) * sizeof(MappedWindow));
        }
        mapped_windows_count--;
        // printf("Removed window 0x%lx\n", w);

        // Optional: Shrink array if it becomes very sparse
        // if (mapped_windows_capacity > 32 && mapped_windows_count * 3 < mapped_windows_capacity) { ... realloc smaller ... }
    }
}

void update_mapped_window(Window w, XConfigureEvent *conf_event) {
    // Ignore events for our own window
    if (w == minimap_win) return;

    int index = find_mapped_window_index(w);
    if (index != -1) {
        // Update actual geometry based on the ConfigureNotify event data
        // These coordinates are usually relative to the root for top-level windows
        mapped_windows[index].rect_actual.x = conf_event->x;
        mapped_windows[index].rect_actual.y = conf_event->y;
        mapped_windows[index].rect_actual.width = conf_event->width;
        mapped_windows[index].rect_actual.height = conf_event->height;
        // Recalculate the minimap representation based on new actual geometry
        calculate_minimap_rect(&mapped_windows[index]);
    } else {
         // Window not found? Maybe it became valid after initial filter? Try adding.
         XWindowAttributes attrs;
         if (XGetWindowAttributes(display, w, &attrs)) {
             if (attrs.map_state == IsViewable && !attrs.override_redirect) {
                 // printf("Adding window 0x%lx discovered via ConfigureNotify\n", w);
                 add_mapped_window(w, &attrs);
             }
         }
    }
}

int find_mapped_window_index(Window w) {
    for (int i = 0; i < mapped_windows_count; i++) {
        if (mapped_windows[i].win == w) {
            return i;
        }
    }
    return -1; // Not found
}

void calculate_minimap_rect(MappedWindow *mw) {
    if (scale <= 0) return; // Prevent division by zero or invalid scale

    // Scale actual geometry to minimap geometry using the single scale factor
    mw->rect_minimap.x = (int)(mw->rect_actual.x * scale);
    mw->rect_minimap.y = (int)(mw->rect_actual.y * scale);
    mw->rect_minimap.width = (unsigned int)(mw->rect_actual.width * scale);
    mw->rect_minimap.height = (unsigned int)(mw->rect_actual.height * scale);

    // Ensure minimum 1x1 size in minimap for visibility if original had size
    if (mw->rect_actual.width > 0 && mw->rect_minimap.width == 0) mw->rect_minimap.width = 1;
    if (mw->rect_actual.height > 0 && mw->rect_minimap.height == 0) mw->rect_minimap.height = 1;
}

Bool is_window_maximized(Window win) {
    if (net_wm_state == None || net_wm_state_maximized_vert == None || net_wm_state_maximized_horz == None) {
        return False; // Cannot check if atoms are missing
    }

    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    Atom *data = NULL;
    Bool maximized = False;

    int result = XGetWindowProperty(display, win, net_wm_state, 0L, 1024L, False, XA_ATOM,
                                    &actual_type, &actual_format, &nitems, &bytes_after,
                                    (unsigned char **)&data);

    if (result == Success && data != NULL) {
        if (actual_type == XA_ATOM && actual_format == 32) {
            for (unsigned long i = 0; i < nitems; i++) {
                if (data[i] == net_wm_state_maximized_vert || data[i] == net_wm_state_maximized_horz) {
                    maximized = True;
                    break;
                }
            }
        }
        XFree(data); // IMPORTANT: Free the data
    } else if (result != Success) {
        fprintf(stderr,"Warning: XGetWindowProperty failed for _NET_WM_STATE on win 0x%lx\n", win);
    }
    // If data == NULL or wrong format/type, 'maximized' remains False

    return maximized;
}

void request_window_unmaximize(Window win) {
     if (net_wm_state == None || net_wm_state_maximized_vert == None || net_wm_state_maximized_horz == None) {
        fprintf(stderr, "Warning: Cannot send unmaximize, required atoms missing.\n");
        return;
    }

    XEvent event;
    memset(&event, 0, sizeof(event));
    event.xclient.type = ClientMessage;
    event.xclient.window = win;
    event.xclient.message_type = net_wm_state;
    event.xclient.format = 32;
    event.xclient.data.l[0] = NET_WM_STATE_REMOVE; // Action: Remove
    event.xclient.data.l[1] = net_wm_state_maximized_horz;
    event.xclient.data.l[2] = net_wm_state_maximized_vert;
    event.xclient.data.l[3] = 1; // Source indication: Application
    event.xclient.data.l[4] = 0; // Unused

    // Send event to the root window, requesting the WM to change state
    Status status = XSendEvent(display, root, False,
                               SubstructureRedirectMask | SubstructureNotifyMask,
                               &event);

    if (!status) {
         fprintf(stderr, "Warning: XSendEvent failed for unmaximize request.\n");
    }
    XFlush(display);
}

void cleanup() {
    printf("Cleaning up X11 resources...\n");

    // Free window list memory
    if (mapped_windows) {
        free(mapped_windows);
        mapped_windows = NULL;
        mapped_windows_count = 0;
        mapped_windows_capacity = 0;
    }

    // Free X resources only if display was opened successfully
    if (display) {
        // Free GCs only if they were created
        if (gc_draw) XFreeGC(display, gc_draw);
        if (gc_clear) XFreeGC(display, gc_clear);
        if (gc_highlight) XFreeGC(display, gc_highlight);

        // Destroy window only if it was created
        if (minimap_win != None) {
            XDestroyWindow(display, minimap_win);
        }

        // Close the display connection
        XCloseDisplay(display);
        display = NULL; // Mark display as closed
    }
    printf("Cleanup complete.\n");
}