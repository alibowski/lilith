/*
 * Animation settings.
 * All durations are in seconds. All "bezier" strings are cubic-bezier easing
 * curves given as "x1,y1,x2,y2" (CSS cubic-bezier control points); values
 * above 1.0 on the y axis produce an overshoot.
 */

/* --- Tag (workspace) switching --- */
#define animatetag   1  /* 1 = animate tag switches, 0 = switch instantly */
#define tagstyle     2  /* 0 = whole view slides, 1 = old windows fade out in place, 2 = old windows play the close animation and new ones the open animation */
#define tagduration  0.4  /* length of the tag switch animation */
#define tagbezier    ".28,.67,.28,1.04"  /* easing curve of the tag switch animation */

/* 1 = the canvas view offset carries over when switching tags and windows
 * sent to another tag keep their on-screen position; 0 = every tag restores
 * its own saved view. */
#define TAG_KEEP_VIEW 1

/* --- Inertia: floating windows keep gliding after being flicked with
 *     the mouse and slowly come to rest --- */
#define animateinertia    1  /* 1 = enable inertia, 0 = windows stop as soon as released */
#define inertiatau        0.4  /* decay time constant: larger = longer glide */
#define inertiagain       0.6  /* multiplier applied to the measured release velocity */
#define inertiamaxspeed   2400  /* maximum glide speed (px/s) */
#define inertiaminstart   150  /* release speed (px/s) below which no glide starts */
#define inertiaminspeed   20  /* speed (px/s) below which the glide stops */
#define inertiawindowms   100  /* only pointer samples from the last N ms are used to estimate the release velocity */
#define inertiastalems    100  /* no glide if the pointer was idle for this many ms before release */

/* --- Canvas panning (homecanvas, movecanvas, centering windows, ...) --- */
#define animatecanvas 1  /* 1 = animate canvas movement, 0 = jump instantly */
#define canvasduration 0.7  /* length of the canvas pan animation */
#define canvasbezier ".28,.67,.28,1.04"  /* easing curve of the canvas pan animation */

/* --- Focus glide: focusdir / focusstackcenter pan the canvas so the newly
 *     focused window ends up centred (other windows slide off the edges) --- */
#define focusglide 1  /* 1 = animate, 0 = jump */
#define focusglideduration 0.35  /* length of the glide */
#define focusglidebezier ".22,.8,.24,1"  /* easing curve of the glide (ease-out) */

/* --- Move/resize animation: programmatic geometry changes (togglefillmax,
 *     client maximise requests, fullscreen on/off, keyboard move/resize)
 *     glide to the new box; mouse drags always follow the cursor 1:1.
 *     The client is configured once and its buffer is stretched meanwhile. --- */
#define animatemove    1  /* 1 = enabled, 0 = windows jump to their new geometry */
#define moveduration   0.3  /* animation length */
#define movebezier     ".05,.9,.2,1"  /* easing curve: fast start, long soft landing */
#define animatekeymove 1  /* 1 = also animate keyboard move/resize steps */

/* --- Window close animation: the window shrinks and fades out --- */
#define animateclose   1  /* 1 = enabled, 0 = windows vanish instantly */
#define closeduration  0.4  /* animation length */
#define closebezier    ".28,.67,.28,1.04"  /* easing curve */
#define closescale     0.8  /* final size relative to the original (1.0 = no shrink) */
#define closealpha     0.0  /* final opacity (0.0 = fully transparent) */

/* --- Window open animation: the window grows and fades in --- */
#define animateopen   1  /* 1 = enabled, 0 = windows appear instantly */
#define openduration  0.4  /* animation length */
#define openbezier    ".28,.67,.28,1.04"  /* easing curve */
#define openscale     0.8  /* starting size relative to the final size */
#define openalpha     0.0  /* starting opacity (0.0 = fully transparent) */
#define openalphaend  0.0  /* fraction of openduration after which the window is fully opaque (linear fade); 0 = fade follows openbezier */

/* --- Canvas zoom --- */
#define ZOOMMIN 0.3  /* smallest allowed zoom factor (0.3 = 30%); also used to warn when the wallpaper is too small */
#define ZOOMMAX 1  /* largest allowed zoom factor (1 = 100%) */
#define animatezoom 1.5  /* non-zero = animate zoom changes, 0 = instant (only used as an on/off switch) */
#define zoomduration 0.55  /* length of the zoom animation */
#define zoombezier ".22,1.3,.36,1.0"  /* easing curve (y > 1 gives a slight overshoot) */
#define movecanvasmouse_multiplier_is_affected_by_zoom 0  /* 1 = mouse canvas dragging is divided by the zoom factor, 0 = raw pointer distance */
#define ZOOM_IN_TOWARDS_CURSOR 0  /* reserved: not read by the current code (zoom is anchored at the center of the monitor) */
#define ZOOM_OUT_TOWARDS_CURSOR 0  /* reserved: not read by the current code (zoom is anchored at the center of the monitor) */
/* Text when zoomed out: windows are drawn from their 1x buffer, shrunk
 * smoothly (from box-filtered halved copies below 50%), so text stays
 * clean and keeps its layout.  zoomclientscale 1 instead asks clients
 * that support wp_fractional_scale_v1 to re-render at output scale x zoom
 * once the zoom settles: sharper in GTK4 and Chromium, but terminals that
 * lay text out on a pixel grid (foot, kitty, Alacritty...) then change
 * their number of columns and rows, reflowing at every zoom change, and
 * tiny fonts get hinted into blocky glyphs.  All four have built-in
 * defaults and may be left out. */
#define zoomclientscale 0  /* 1 = ask clients to render at the zoomed size, 0 = always shrink their 1x buffer */
#define zoomclientscalemin 0.25  /* never ask clients to render below this zoom (the rest is downscaled) */
#define zoomsettlems 120  /* ms the zoom must stay still before clients are asked to re-render */
#define zoomnearest 0  /* filter for scaled windows: 0 = bilinear (smooth), 1 = nearest (sharp but drops pixel rows, garbling text) */
