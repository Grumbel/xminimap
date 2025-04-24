#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h> // For WM_DELETE_WINDOW
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h> // For usleep
#include <math.h> // For -lm linking if needed later, good practice

// --- Configuration ---
#define MINIMAP_WIDTH 300
#define MINIMAP_HEIGHT 200
#define BORDER_WIDTH 1
#define REFRESH_DELAY_US 50000 // 50ms delay between forced redraws if needed

// --- Global Variables ---
Display *display;
Window root;
Window minimap_win;
int screen;
int screen_width, screen_height;
double scale_x, scale_y;
GC gc_draw, gc_clear, gc_highlight; // Graphics contexts
Atom wm_delete_window;
Colormap default_colormap; // <-- Added: Store default colormap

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
void handle_configure_notify(XConfigureEvent *e); // Handles root window changes (our size)
void handle_map_notify(XMapEvent *e);             // Handles window creation/mapping
void handle_unmap_notify(XUnmapEvent *e);           // Handles window destruction/unmapping
void handle_client_message(XClientMessageEvent *e);
void add_mapped_window(Window w, XWindowAttributes *attrs);
void remove_mapped_window(Window w);
void update_mapped_window(Window w, XConfigureEvent *conf_event);
int find_mapped_window_index(Window w);
void calculate_minimap_rect(MappedWindow *mw);
void cleanup();

// --- Main Function ---
int main() {
    setup_x();
    create_minimap_window();
    setup_graphics_contexts();
    subscribe_to_events();

    // Initial population of windows
    redraw_minimap();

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
    default_colormap = DefaultColormap(display, screen); // <-- Added: Get colormap

    scale_x = (double)MINIMAP_WIDTH / screen_width;
    scale_y = (double)MINIMAP_HEIGHT / screen_height;

    // Atom for closing window gracefully
    wm_delete_window = XInternAtom(display, "WM_DELETE_WINDOW", False);
}

void create_minimap_window() {
    XSetWindowAttributes attrs;
    attrs.background_pixel = WhitePixel(display, screen);
    attrs.border_pixel = BlackPixel(display, screen);
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       ButtonMotionMask | StructureNotifyMask; // Need StructureNotify for resize

    minimap_win = XCreateWindow(display, root,
                                0, 0, // Initial position (window manager might move it)
                                MINIMAP_WIDTH, MINIMAP_HEIGHT,
                                BORDER_WIDTH,
                                DefaultDepth(display, screen),
                                InputOutput,
                                DefaultVisual(display, screen),
                                CWBackPixel | CWBorderPixel | CWEventMask,
                                &attrs);

    // Set window title
    XStoreName(display, minimap_win, "X11 Minimap");

    // Set WM_DELETE_WINDOW protocol
    XSetWMProtocols(display, minimap_win, &wm_delete_window, 1);

    XMapWindow(display, minimap_win);
    XFlush(display); // Ensure window is mapped before proceeding
}

void subscribe_to_events() {
    // Listen for events on our minimap window (handled by its attributes)

    // Listen for events on the ROOT window concerning its children
    // SubstructureNotifyMask: Child window creation, destruction, configuration, mapping
    // StructureNotifyMask: Root window configuration (e.g., screen size changes - less common)
    XSelectInput(display, root, SubstructureNotifyMask | StructureNotifyMask);
}

void run_event_loop() {
    XEvent event;
    while (1) {
        XNextEvent(display, &event);

        // Dispatch based on event type and window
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
                    // Process all motion events in queue for smoother dragging
                    while (XCheckTypedWindowEvent(display, minimap_win, MotionNotify, &event)) {
                       // Handle events inside the loop if needed for extreme cases,
                       // but usually handling the last one is sufficient.
                    }
                    // Handle the last one we peeked or the original one
                    handle_motion_notify(&event.xmotion);
                    break;
                 case ConfigureNotify: // Our window resized
                    // Potentially recalculate scales if minimap size changes
                    // For simplicity, we keep minimap size fixed, but this is where you'd handle it.
                    // printf("Minimap ConfigureNotify\n");
                    break;
                case ClientMessage:
                     handle_client_message(&event.xclient);
                     break;
                // Add default case for unhandled events on our window?
                // default:
                //    printf("Unhandled minimap event: %d\n", event.type);
                //    break;

            }
        } else if (event.xany.window == root) {
            // Events happening to children of the root window
            switch (event.type) {
                case ConfigureNotify: { // <-- Added braces
                    // A top-level window was moved or resized
                    update_mapped_window(event.xconfigure.window, &event.xconfigure);
                    redraw_minimap(); // Redraw needed
                    break;
                } // <-- Added braces
                case MapNotify: { // <-- Added braces
                    // A top-level window became visible
                    // We get geometry info via XGetWindowAttributes here
                     XWindowAttributes attrs; // <-- Moved declaration inside block
                    if(XGetWindowAttributes(display, event.xmap.window, &attrs) && attrs.map_state == IsViewable) {
                        // Filter before adding
                         if (event.xmap.window != minimap_win && !attrs.override_redirect) {
                            add_mapped_window(event.xmap.window, &attrs);
                            redraw_minimap(); // Redraw needed
                         }
                    }
                    break;
                } // <-- Added braces
                case UnmapNotify: { // <-- Added braces
                    // A top-level window was unmapped (closed or hidden)
                    // Check if the window generating the event is the one unmapped
                    // or if it's a parent reporting its child unmapped
                    remove_mapped_window(event.xunmap.window);
                    redraw_minimap(); // Redraw needed
                    break;
                } // <-- Added braces
                case CreateNotify:
                     // Window created, but might not be mapped yet. MapNotify is more reliable
                     // for tracking visible windows. We also don't usually get geometry here reliably.
                     break;
                 case DestroyNotify: { // <-- Added braces
                     // Window destroyed. UnmapNotify usually precedes this if managed.
                     remove_mapped_window(event.xdestroywindow.window);
                     redraw_minimap();
                     break;
                 } // <-- Added braces
                // Other root events like screen resize could be handled here too
                // case ConfigureRequest: // Less common for this app
                // case MapRequest:       // Less common for this app
                // default:
                //    printf("Unhandled root event: %d\n", event.type);
                //    break;
            }
        } else {
             // Event received for a window that is neither root nor our minimap.
             // This can happen, e.g., if a window we track gets events we didn't filter.
             // printf("Event %d received for unexpected window 0x%lx\n", event.type, event.xany.window);
        }
    }
}

// --- Function Implementations ---

// (Include setup_x, create_minimap_window etc. as before)
// ...

void setup_graphics_contexts() {
    XGCValues values;
    unsigned long valuemask = 0;
    XColor screen_color, exact_color;

    // GC for drawing window outlines and normal fill (black)
    values.foreground = BlackPixel(display, screen);
    values.background = WhitePixel(display, screen); // Background for line stippling etc. (not used here)
    values.line_width = 1;
    values.line_style = LineSolid;
    values.fill_style = FillSolid; // Explicitly set for filling
    valuemask = GCForeground | GCBackground | GCLineWidth | GCLineStyle | GCFillStyle;
    gc_draw = XCreateGC(display, minimap_win, valuemask, &values);

    // GC for highlighting the dragged window (red fill)
    if (XAllocNamedColor(display, default_colormap, "red", &screen_color, &exact_color)) {
         values.foreground = screen_color.pixel;
    } else {
        fprintf(stderr, "Warning: Could not allocate 'red' color, using black instead.\n");
        values.foreground = BlackPixel(display, screen); // Fallback
    }
    // --- Ensure fill style is set for highlight GC too ---
    values.fill_style = FillSolid;
    // We only need Foreground and FillStyle for this GC
    valuemask = GCForeground | GCFillStyle;
    gc_highlight = XCreateGC(display, minimap_win, valuemask, &values);


    // GC for clearing the background (usually WhitePixel)
    // XClearWindow is preferred, but having this GC might be useful for other purposes.
    values.foreground = WhitePixel(display, screen);
    valuemask = GCForeground;
    gc_clear = XCreateGC(display, minimap_win, valuemask, &values);
}

// ... (other functions like subscribe_to_events, run_event_loop, etc.) ...

void redraw_minimap() {
    // 1. Clear window to background color (should be WhitePixel)
    XClearWindow(display, minimap_win);

    // 2. Rebuild window list (consider optimizing later if performance is an issue)
    Window root_ret_q, parent_ret_q, *children = NULL;
    unsigned int nchildren = 0;

    if (mapped_windows) {
        free(mapped_windows);
        mapped_windows = NULL;
        mapped_windows_count = 0;
        mapped_windows_capacity = 0;
    }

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
        if (children) {
            XFree(children);
        }
    } else {
         fprintf(stderr, "Warning: XQueryTree failed\n");
    }

    // 3. Draw rectangles for all tracked windows
    for (int i = 0; i < mapped_windows_count; i++) {
        calculate_minimap_rect(&mapped_windows[i]);

        // Base rectangle dimensions from calculation (guaranteed >= 1x1 if original > 0x0)
        int base_x = mapped_windows[i].rect_minimap.x;
        int base_y = mapped_windows[i].rect_minimap.y;
        unsigned int base_w = mapped_windows[i].rect_minimap.width;
        unsigned int base_h = mapped_windows[i].rect_minimap.height;

        // Determine fill GC (highlighted or normal)
        GC current_gc_fill = (is_dragging && mapped_windows[i].win == dragged_window) ? gc_highlight : gc_draw;

        // --- Inset Fill and Border Drawing ---

        // Define the border area (using base dimensions)
        int border_x = base_x;
        int border_y = base_y;
        unsigned int border_w = base_w;
        unsigned int border_h = base_h;

        // Calculate coordinates for the fill (inset by 1 pixel if possible)
        int fill_x = border_x;
        int fill_y = border_y;
        unsigned int fill_w = border_w;
        unsigned int fill_h = border_h;
        Bool use_inset_fill = (border_w >= 3 && border_h >= 3);

        if (use_inset_fill) {
             fill_x = border_x + 1;
             fill_y = border_y + 1;
             fill_w = border_w - 2;
             fill_h = border_h - 2;
        }
        // If not using inset (window too small), fill coords remain same as border coords.

        // Draw the fill area
        if (fill_w > 0 && fill_h > 0) {
             XFillRectangle(display, minimap_win, current_gc_fill,
                           fill_x, fill_y, fill_w, fill_h);
        }

        // Draw the border outline using gc_draw (black) around the base area
        if (border_w > 0 && border_h > 0) {
             // Adjust width/height for XDrawRectangle quirk (doesn't draw last row/col)
             // Pass w-1, h-1 to cover the full w*h area outline. Check for >0 first.
             unsigned int draw_rect_w = (border_w > 0) ? border_w - 1 : 0;
             unsigned int draw_rect_h = (border_h > 0) ? border_h - 1 : 0;

             XDrawRectangle(display, minimap_win, gc_draw, // Always use black border
                            border_x, border_y,
                            draw_rect_w, draw_rect_h);
        }
    } // End loop through windows

    // 4. Flush drawing commands
     XFlush(display);
}

// (Include rest of the code: main, add_mapped_window, calculate_minimap_rect, etc.)

void handle_expose(XExposeEvent *e) {
    // Redraw the area specified in the expose event
    // For simplicity, we redraw everything if any part is exposed
    if (e->count == 0) { // Only handle the last expose event in a series
         redraw_minimap();
    }
}

void handle_button_press(XButtonEvent *e) {
    if (e->button == Button1) { // Left mouse button
        // Check if click is inside any minimap rectangle
        for (int i = mapped_windows_count - 1; i >= 0; i--) { // Iterate backwards (topmost first)
            if (e->x >= mapped_windows[i].rect_minimap.x &&
                e->x < (mapped_windows[i].rect_minimap.x + mapped_windows[i].rect_minimap.width) &&
                e->y >= mapped_windows[i].rect_minimap.y &&
                e->y < (mapped_windows[i].rect_minimap.y + mapped_windows[i].rect_minimap.height))
            {
                is_dragging = True;
                dragged_window = mapped_windows[i].win;
                // Calculate offset from top-left corner of *minimap* rect
                drag_offset_x = e->x - mapped_windows[i].rect_minimap.x;
                drag_offset_y = e->y - mapped_windows[i].rect_minimap.y;

                // Raise the actual window (optional, for visual feedback)
                XRaiseWindow(display, dragged_window);

                // Grab pointer to receive motion events even outside the window
                // Also grab the keyboard if you needed key events during drag
                XGrabPointer(display, minimap_win, True, // owner_events = True
                             ButtonMotionMask | ButtonReleaseMask, // event_mask
                             GrabModeAsync, GrabModeAsync, // pointer_mode, keyboard_mode
                             None, // confine_to window (None means no confinement)
                             None, // cursor (None means default cursor)
                             CurrentTime);
                 redraw_minimap(); // Redraw to highlight
                break; // Found the window, stop searching
            }
        }
    }
}

void handle_button_release(XButtonEvent *e) {
    if (e->button == Button1) {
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
        // Calculate new *actual* window position based on mouse position in minimap
        int new_actual_x = (int)((e->x - drag_offset_x) / scale_x);
        int new_actual_y = (int)((e->y - drag_offset_y) / scale_y);

        // Move the *actual* window
        // Note: This might fight with the window manager slightly.
        // A more robust way involves sending ClientMessages (_NET_MOVERESIZE_WINDOW)
        // but XMoveWindow is simpler for this example.
        XMoveWindow(display, dragged_window, new_actual_x, new_actual_y);

        // Update our internal representation immediately for smoother visual feedback
        // (though a ConfigureNotify will arrive shortly anyway)
         int index = find_mapped_window_index(dragged_window);
         if (index != -1) {
             mapped_windows[index].rect_actual.x = new_actual_x;
             mapped_windows[index].rect_actual.y = new_actual_y;
             // Width/Height don't change here, only position
             calculate_minimap_rect(&mapped_windows[index]);

             // Instead of full redraw, could optimize to just redraw the moved item
             // and potentially clear its old location, but full redraw is easier.
             redraw_minimap();
         } else {
            // Should not happen if dragging started correctly
            fprintf(stderr, "Warning: Dragged window 0x%lx not found in list during motion.\n", dragged_window);
            // As a safety measure, stop dragging
            is_dragging = False;
            dragged_window = None;
            XUngrabPointer(display, CurrentTime);
            redraw_minimap();
         }

        XFlush(display); // Make move effective immediately
    }
}

void handle_client_message(XClientMessageEvent *e) {
    // Check if the message type is the WM_PROTOCOLS atom
     Atom wm_protocols = XInternAtom(display, "WM_PROTOCOLS", False);
     if (e->message_type == wm_protocols) {
        // Check if the protocol is WM_DELETE_WINDOW
        if ((Atom)e->data.l[0] == wm_delete_window) {
            printf("WM_DELETE_WINDOW received, exiting.\n");
            cleanup();
            exit(0);
        }
    }
}

// --- Mapped Window List Management ---

void add_mapped_window(Window w, XWindowAttributes *attrs) {
    // Avoid adding duplicates or our own window
    if (w == minimap_win || find_mapped_window_index(w) != -1) {
        return;
    }
    // Also filter based on attributes passed in (redundant check but safe)
    if (attrs->override_redirect || attrs->map_state != IsViewable) {
        return;
    }


    // Resize array if needed
    if (mapped_windows_count >= mapped_windows_capacity) {
        mapped_windows_capacity = (mapped_windows_capacity == 0) ? 16 : mapped_windows_capacity * 2;
        MappedWindow *new_list = realloc(mapped_windows, mapped_windows_capacity * sizeof(MappedWindow));
        if (!new_list) {
            perror("Failed to realloc mapped_windows");
            // Continue without adding, or exit? For robustness, continue.
            return;
        }
        mapped_windows = new_list;
    }

    // Add the window
    MappedWindow *mw = &mapped_windows[mapped_windows_count];
    mw->win = w;

    // Use XGetGeometry + XTranslateCoordinates for accurate root-relative position
    Window root_ret; // <-- FIX: Declare root_ret
    Window child_ret;
    int root_x, root_y; // Variables to receive geometry results
    unsigned int width, height, border, depth;

    if (XGetGeometry(display, w, &root_ret, // Use root_ret to check if geometry is valid
                     &root_x, &root_y, &width, &height, &border, &depth))
    {
        // Need coordinates relative to root, translate if necessary
        int dest_x, dest_y;
        // Translate the origin (0,0) of the window 'w' to coordinates relative to the root window
        if (XTranslateCoordinates(display, w, root, 0, 0, &dest_x, &dest_y, &child_ret)) {
           mw->rect_actual.x = dest_x;
           mw->rect_actual.y = dest_y;
           mw->rect_actual.width = width;  // Use width/height from XGetGeometry
           mw->rect_actual.height = height;
        } else {
             printf("Warning: XTranslateCoordinates failed for win 0x%lx\n", w);
            // Fallback to attributes (might be relative to parent, not root)
           mw->rect_actual.x = attrs->x;
           mw->rect_actual.y = attrs->y;
           mw->rect_actual.width = attrs->width;
           mw->rect_actual.height = attrs->height;
        }
    } else {
       printf("Warning: XGetGeometry failed for win 0x%lx\n", w);
       // Fallback to attributes as last resort
       mw->rect_actual.x = attrs->x;
       mw->rect_actual.y = attrs->y;
       mw->rect_actual.width = attrs->width;
       mw->rect_actual.height = attrs->height;
    }


    calculate_minimap_rect(mw);
    mapped_windows_count++;

    // printf("Added window 0x%lx (%d, %d, %u, %u)\n", w, mw->rect_actual.x, mw->rect_actual.y, mw->rect_actual.width, mw->rect_actual.height);
}

void remove_mapped_window(Window w) {
    int index = find_mapped_window_index(w);
    if (index != -1) {
         // Stop dragging if the removed window was being dragged
         if (is_dragging && dragged_window == w) {
            is_dragging = False;
            dragged_window = None;
            // Ungrab pointer ONLY if we were the one who grabbed it
            // It's possible the window manager grabbed it too, so be careful.
            // In this simple case, we assume our grab is the relevant one.
            XUngrabPointer(display, CurrentTime);
            printf("Stopped dragging removed window 0x%lx\n", w);
         }

        // Shift elements down
        if (index < mapped_windows_count - 1) {
            memmove(&mapped_windows[index], &mapped_windows[index + 1],
                    (mapped_windows_count - index - 1) * sizeof(MappedWindow));
        }
        mapped_windows_count--;
        // Optionally shrink capacity if count gets very low compared to capacity
        // e.g., if (mapped_windows_count * 4 < mapped_windows_capacity && mapped_windows_capacity > 16) { ... realloc smaller ... }

        // printf("Removed window 0x%lx\n", w);
    }
}

void update_mapped_window(Window w, XConfigureEvent *conf_event) {
    // This event comes from the ROOT window's perspective if we subscribed to
    // root's SubstructureNotifyMask. The event's x, y, width, height should be
    // the new geometry of the child (w) relative to the root.
     int index = find_mapped_window_index(w);
     if (index != -1) {
        // Check if the event window matches the window we found
        // conf_event->window should be == w
        if (conf_event->window == mapped_windows[index].win) {
            mapped_windows[index].rect_actual.x = conf_event->x;
            mapped_windows[index].rect_actual.y = conf_event->y;
            mapped_windows[index].rect_actual.width = conf_event->width;
            mapped_windows[index].rect_actual.height = conf_event->height;
            calculate_minimap_rect(&mapped_windows[index]);
            // printf("Updated window 0x%lx via ConfigureNotify (%d, %d, %u, %u)\n", w, mapped_windows[index].rect_actual.x, mapped_windows[index].rect_actual.y, mapped_windows[index].rect_actual.width, mapped_windows[index].rect_actual.height);
        } else {
             // This might happen if the event is about a different window than expected? Unlikely for root ConfigureNotify.
             printf("Warning: ConfigureNotify event window 0x%lx does not match expected window 0x%lx\n", conf_event->window, w);
        }
     } else {
         // It's possible a ConfigureNotify arrives before MapNotify sometimes?
         // Or for a window we filtered out earlier (e.g., override_redirect).
         // Let's try adding it only if it seems valid now.
          XWindowAttributes attrs;
          if (XGetWindowAttributes(display, w, &attrs)) {
             // Check if it's now valid (mapped, not override_redirect, not us)
             if (w != minimap_win && attrs.map_state == IsViewable && !attrs.override_redirect) {
                 printf("Adding window 0x%lx discovered via ConfigureNotify\n", w);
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
    mw->rect_minimap.x = (int)(mw->rect_actual.x * scale_x);
    mw->rect_minimap.y = (int)(mw->rect_actual.y * scale_y);
    // Ensure minimum size for visibility, but don't exceed bounds
    mw->rect_minimap.width = (unsigned int)(mw->rect_actual.width * scale_x);
    if (mw->rect_minimap.width < 1) mw->rect_minimap.width = 1; // Min width 1
    mw->rect_minimap.height = (unsigned int)(mw->rect_actual.height * scale_y);
     if (mw->rect_minimap.height < 1) mw->rect_minimap.height = 1; // Min height 1
}

// --- Cleanup ---
void cleanup() {
    printf("Cleaning up...\n");
    if (mapped_windows) {
        free(mapped_windows);
        mapped_windows = NULL; // Good practice
        mapped_windows_count = 0;
        mapped_windows_capacity = 0;
    }
    if (display) {
        // Check if GCs were created before freeing
        if (gc_draw) XFreeGC(display, gc_draw);
        if (gc_clear) XFreeGC(display, gc_clear);
        if (gc_highlight) XFreeGC(display, gc_highlight);

        // Check if window was created before destroying
        // Avoids crash if startup failed before XCreateWindow
        if (minimap_win != None) {
            XDestroyWindow(display, minimap_win);
        }
        XCloseDisplay(display);
        display = NULL; // Good practice
    }
     printf("Cleanup complete.\n");
}
