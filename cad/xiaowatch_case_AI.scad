// ============================================================================
// XiaoWatch Parametric Case & Back Cover (Pure OpenSCAD — No External Libs)
// ============================================================================
// Derived directly from:
//   - Seeed Studio Round Display.STEP (5.00 mm glass+LCD+PCB stack, 3 standoffs)
//   - XiaoWatch_case.stl (original Microsoft 3D Builder geometry & clearances)
//
// Print orientation:
//   - Case prints REAR-DOWN (Z=0 on bed = wrist rim, Z=case_h = front glass rim)
//     so lugs sit flush on the bed (zero lug supports!) and the PCB seating face
//     prints dead-flat facing upward. Use light tree supports only under the flat
//     Z=6.47 mm underside of the internal locating flange.
//   - Back cover prints WRIST-DOWN (Z=0 on bed = outer back face, zero supports).
// ============================================================================

/* [View & Export] */
// Select which part(s) to generate
part = "both"; // [both:Both (Print Plate), case:Case Only, back:Back Cover Only, cutaway:Assembled Cross-Section (Y-Z), cutaway_hr:HR Sensor Cross-Section (X-Z)]
// Case styling preset
style = "v2_sleek"; // [v2_sleek:v2 Sleek (Chamfered + Swept Lugs), v1_classic:v1 Classic (Clean Cylinder)]
// Circle smoothness ($fn)
curve_segments = 96; // [48:12:144]

/* [Display Fit & Core Dimensions (mm)] */
// Main inner bore receiving 43.35 mm cover glass & PCB (43.50 = +0.15 mm / 0.075 mm per side)
bore_dia = 43.50; // [43.20:0.02:44.20]
// Mid-case wall thickness (unified solid wall; v1 was 1.19 mm + patch strips)
wall_thick = 2.20; // [1.40:0.10:3.50]
// Total case body height (excluding back cover outer flange)
case_h = 13.87; // [12.50:0.05:16.00]
// Front display pocket depth (display stack = 5.00 mm; 4.90 leaves +0.10 mm proud)
front_pocket_depth = 4.90; // [4.50:0.05:5.50]
// Internal PCB support shelf thickness
shelf_thick = 2.50; // [1.80:0.10:3.50]
// Internal PCB support shelf bore ID (40.00 mm matches original)
shelf_id = 40.00; // [38.00:0.20:41.50]
// Clearance hole diameter for the display's 3x Ø3.47 mm brass standoffs
standoff_hole_dia = 3.60; // [3.40:0.05:4.00]

/* [Visual Profile & Front Seal (v2_sleek)] */
// Top bezel 2-stage chamfer height (auto-clamped if Option B O-ring groove is enabled)
top_chamfer = 1.60; // [0.00:0.05:2.20]
// Bottom wrist-tuck bevel on case lower edge (flows continuously into sculpted back cover taper)
bottom_chamfer = 0.90; // [0.00:0.05:2.20]
// Add subtle 3 o'clock crown-guard shoulders flanking the USB-C cutout
add_crown_guards = true;
// Option B: Add 45° captive radial O-ring groove behind the tight 43.60 mm front opening
add_glass_oring_groove = false;
// Physical cover glass outer diameter (used to size Option B groove for 15% squeeze)
glass_dia = 43.35; // [43.00:0.05:43.60]
// Option B O-ring cross-section (0.8 mm fits flush glass; 1.0 mm pairs best with front_pocket_depth=5.20)
oring_cs = 0.80; // [0.80:0.10:1.00]
// Fine diametral tweak on O-ring groove root for filament shrinkage (+ = looser, - = tighter)
oring_fit_adjust = 0.00; // [-0.40:0.04:0.40]

/* [Lugs & Strap (mm)] */
// Width between lugs (20.20 mm fits standard 20 mm watch straps)
strap_width = 20.20; // [18.00:0.10:24.20]
// Flat land chord distance from watch center between strap lugs (1.00 mm min wall at x=0 -> 1.75 mm pin-to-wall clearance)
strap_land_y = 22.75; // [22.55:0.05:23.80]
// Vertical height of recessed flat strap pocket from rear bed (upper half above this + 45° ramp stays 100% round!)
strap_pocket_h = 6.00; // [5.20:0.10:8.00]
// Shelf angular half-span around +Y top lug centerline (degrees) & -Y bottom lug bridge half-span
top_shelf_half_deg = 45; // [30:5:55]
// Width of each lug arm at the spring-bar tip (sweeps smoothly wider into the round case wall!)
lug_arm_width = 3.40; // [2.80:0.10:5.50]
// Radial distance from watch center to spring-bar pin center (orig = 24.75)
lug_pin_r = 24.50; // [23.80:0.10:26.00]
// Material radius around spring-bar center at lug tip (orig = 4.0 -> 57.4 L2L)
lug_tip_r = 2.65; // [2.20:0.05:4.00]
// Spring-bar hole height from rear rim (lowered from 4.20 -> 3.15 mm so watch hugs wrist & stabilizes HR sensor!)
lug_pin_from_rear = 3.15; // [2.80:0.05:6.50]
// Spring-bar pin hole diameter
lug_pin_dia = 1.50; // [1.20:0.05:2.00]

/* [USB-C Port Cutout (3 o'clock / +X)] */
// USB-C cutout width
usb_width = 9.40; // [8.80:0.10:11.00]
// USB-C cutout height from rear case rim (back cover adds +0.30 mm relief -> 3.25 mm total)
usb_height = 2.95; // [2.40:0.10:3.80]
// Chamfer top of USB cutout at 45° for crisp bridging
usb_top_chamfer = 0.60; // [0.00:0.10:1.20]

/* [Back Cover & Screws (mm)] */
// Back cover outer flange thickness (wrist side)
back_flange_h = 1.50; // [1.20:0.05:2.20]
// Back cover inner floor thickness (1.09 mm = +0.25 mm more XIAO headspace vs original 1.34 mm)
back_floor_h = 1.09; // [0.85:0.05:2.00]
// Floor thickness under +X USB-C metal shell (0.95 mm = +0.25 mm more clearance vs original 1.20 mm)
usb_relief_floor_h = 0.95; // [0.75:0.05:1.50]
// Back cover centering plug engagement height
back_plug_h = 2.00; // [1.50:0.10:3.00]
// Diametral slip clearance for back cover plug inside case bore
back_plug_clearance = 0.25; // [0.10:0.05:0.50]
// Back cover plug wall inner diameter (35.0 mm matches original)
back_plug_id = 35.00; // [34.00:0.20:37.00]
// Total standoff column height from outer back face (matches original 6.85 mm)
back_boss_total_h = 6.85; // [6.40:0.05:7.50]
// Strengthened back cover screw boss OD (orig was 3.51 mm -> 0.63 mm wall!)
back_boss_od = 5.00; // [3.60:0.10:5.60]
// M2 screw clearance hole diameter
screw_hole_dia = 2.25; // [2.00:0.05:2.60]
// M2 screw head counterbore diameter & depth (widened to Ø4.50 mm & deepened so M2 heads sit fully flush)
screw_cbore_dia = 4.50; // [3.60:0.10:5.00]
screw_cbore_depth = 1.25; // [0.70:0.05:2.00]
// Shallow groove on back flange shoulder for Form-In-Place RTV gasket
add_fipg_groove = true;

/* [MAX30102 Heart-Rate Sensor Back (Single-Piece)] */
// Back-cover sensor layout preset
max_layout = "center_pod"; // [center_pod:Centered Optical Pod (Garmin-style 1-Piece), offcenter_flat:Off-Center Flat (-X, Zero Supports), center_flat:Centered Flat (Zero Supports), none:Standard v2 (No Sensor)]
// Extra wrist-side Z added by off-center flat layout (+1.15 mm clears 501522 over SD slot)
max_extra_z_offcenter = 1.15; // [0.00:0.05:2.00]
// Extra wrist-side Z added at apex by centered layouts (+1.85 mm clears XIAO at -0.45 mm)
max_extra_z_center = 1.85; // [1.40:0.05:2.40]
// Centered pod step height below the outer flange (1.55 mm drops outer rim to 15.77 mm & improves HR contact!)
max_pod_h = 1.55; // [0.60:0.05:1.85]
// Solid PETG skin shielding the 2.49 mm SOT-23 regulators from skin/sweat (optical window opens through this)
max_ldo_skin = 0.40; // [0.30:0.05:0.80]
// Off-center module X/Y (used only when max_layout == "offcenter_flat")
max_offcenter_x = -9.50; // [-10.20:0.10:-8.80]
max_offcenter_y = 0.00; // [-1.50:0.10:1.50]
// MAX30102 PCB clearance (0.36 mm total = 0.18 mm/side -> 15.96 x 20.86 mm drop-in pocket)
max_pcb_clear = 0.36; // [0.20:0.04:0.60]
// Optical window size for 5.70 x 3.40 mm MAX30102 sensor IC (dead-centered on module)
max_win_w = 6.10; // [5.80:0.10:6.80]
max_win_h = 3.80; // [3.50:0.10:4.60]
// Show translucent ghost reference parts (MAX30102, 501522 LiPo, microSD, XIAO) in cutaway_hr
show_hr_ghosts = true;

/* [Hidden] */
$fn = curve_segments;
eps = 0.02;

// Exact Seeed Studio Round Display mounting standoff coordinates (mm)
// Right-handed frame shared by BOTH rear-down watch_case() & wrist-down back_cover():
//   +X = 3 o'clock (USB-C), +Z = toward front cover glass, -Y = 6 o'clock (FPC chin)
// Matches original XiaoWatch_case.stl Group B back cover & Seeed STEP verbatim!
standoffs = [
    [ 11.811, -15.594],
    [-11.811, -15.594],
    [  0.000,  19.460]
];

bore_r = bore_dia / 2;
outer_r = bore_r + wall_thick;
shelf_r = shelf_id / 2;
plug_r = (bore_dia - back_plug_clearance) / 2;

// Effective back cover vertical shift for active MAX30102 layout
// (Preserves exact case seating seam, boss engagement, and XIAO -0.41 mm clear plane!)
has_max_sensor   = (max_layout != "none");
is_max_centered  = (max_layout == "center_pod" || max_layout == "center_flat");
is_center_pod    = (max_layout == "center_pod");
eff_extra_z      = !has_max_sensor ? 0
                 : (is_max_centered ? max_extra_z_center : max_extra_z_offcenter);
eff_pod_step     = is_center_pod ? min(max_pod_h, eff_extra_z) : 0; // Outer flange lifts by eff_pod_step
eff_flange_h     = back_flange_h + eff_extra_z;
eff_floor_h      = back_floor_h + eff_extra_z;
eff_usb_relief_h = usb_relief_floor_h + eff_extra_z;
eff_boss_total_h = back_boss_total_h + eff_extra_z;
// Deepen counterbore into flange while preserving >= 5.60 mm boss pass-through & >= 0.25 mm outer rim skin
eff_cbore_depth  = is_center_pod
                     ? (eff_pod_step + min(1.85, (eff_flange_h - eff_pod_step) - 0.25))
                     : (screw_cbore_depth + eff_extra_z);
eff_max_cx       = is_max_centered ? 0.0 : max_offcenter_x;
eff_max_cy       = is_max_centered ? 0.0 : max_offcenter_y;

// Helper: 2D rounded rectangle centered at (0, 0) for crisp drop-in pockets & optical aperture
module rrect_2d(w, h, r) {
    rr = min(r, min(w, h) / 2 - 0.01);
    offset(r = rr)
        square([w - 2 * rr, h - 2 * rr], center = true);
}

// In rear-down print coordinates (Z=0 is wrist rim, Z=case_h is front glass face):
shelf_top_z = case_h - front_pocket_depth;       // PCB rests here (Z ~ 8.97 mm)
shelf_bot_z = shelf_top_z - shelf_thick;         // Shelf underside (Z ~ 6.47 mm)
// Keep >= 1.1 mm outer rim behind the Option B O-ring groove when enabled
eff_top_chamfer = add_glass_oring_groove ? min(top_chamfer, 1.00) : top_chamfer;

// ============================================================================
// MAIN CASE BODY (Printed REAR-DOWN: Z=0 = rear rim, Z=case_h = front bezel)
// ============================================================================
module outer_case_solid() {
    if (style == "v2_sleek") {
        // Sculpted sports-watch profile:
        //   - Continuous 45° bottom wrist-tuck bevel that flows seamlessly into the tapered back cover
        //   - Sleek mid-case band
        //   - Refined 2-stage machined-style top bezel chamfer (catches crisp light & visually slims the side wall!)
        tc = eff_top_chamfer;
        bc = bottom_chamfer;
        rotate_extrude(convexity = 6)
            polygon(points = [
                [0,                  0],
                [outer_r - bc,       0],
                [outer_r,            bc],
                [outer_r,            case_h - tc],
                [outer_r - tc * 0.40, case_h - tc * 0.35],
                [outer_r - tc * 0.92, case_h],
                [0,                  case_h]
            ]);
    } else {
        // v1_classic clean unified cylinder with subtle 0.30 mm front bevel
        rotate_extrude(convexity = 6)
            polygon(points = [
                [0, 0],
                [outer_r, 0],
                [outer_r, case_h - 0.30],
                [outer_r - 0.30, case_h],
                [0, case_h]
            ]);
    }
}

module lug_station_slice(sx, sy, x_in, x_out, y_pos, z_bot, z_top, bot_ch, top_out_ch, top_in_ch) {
    // Thin 2D-extruded cross-section slab at y = sy * y_pos for smooth multi-station lofting
    w = max(0.8, x_out - x_in);
    h = max(0.8, z_top - z_bot);
    bc  = min(bot_ch, min(w * 0.40, h * 0.42));
    toc = min(top_out_ch, min(w * 0.42, h * 0.42));
    tic = min(top_in_ch,  min(w * 0.25, h * 0.30));
    pts = [
        [x_in,           z_bot],
        [x_out - bc,     z_bot],
        [x_out,          z_bot + bc],
        [x_out,          z_top - toc],
        [x_out - toc,    z_top],
        [x_in + tic,     z_top],
        [x_in,           z_top - tic]
    ];
    translate([0, sy * y_pos, 0])
        rotate([90, 0, 0])
            linear_extrude(height = 0.06, center = true)
                scale([sx, 1])
                    polygon(points = pts);
}

module single_lug_arm(sx, sy) {
    // sx in {-1, +1} (left/right), sy in {-1, +1} (bottom/top)
    x_in = strap_width / 2;

    if (style == "v2_sleek") {
        // Dress/sport integrated curved-horn lug (G1 tangent cubic Bezier sweep into round mid-case!):
        //  - Outer silhouette departs outer_r tangentially at 48° off 12/6 o'clock (zero crease or notch!)
        //  - Narrows organically from a broad muscular shoulder down to a tailored lug_arm_width tip
        //  - Top crest emerges flush right under the round 2-stage bezel & arcs smoothly downward
        //  - Bottom heel sits flat on Z=0 out past the case flank & lifts at <=45° to tip -> ZERO SUPPORTS!
        root_deg  = 49;
        r_start   = outer_r - 0.15;                     // tuck P0 0.15 mm inside outer_r -> zero coplanar z-fighting!
        x0        = r_start * sin(root_deg);
        y0        = r_start * cos(root_deg);
        // Exact tangent direction along outer_r circle toward +Y: (-cos, +sin)
        s_tan     = 6.4;
        x1        = outer_r * sin(root_deg) - s_tan * cos(root_deg);
        y1        = outer_r * cos(root_deg) + s_tan * sin(root_deg);
        x_tip     = x_in + lug_arm_width;
        y_tip     = lug_pin_r + lug_tip_r;
        x2        = x_tip + 0.15;
        y2        = lug_pin_r - 1.4;
        x3        = x_tip - 0.15;
        y3        = y_tip;

        z_root_top = case_h - eff_top_chamfer;          // flush right below the round top bezel!
        z_pin_top  = lug_pin_from_rear + lug_tip_r;     // generous meat above spring-bar hole (~5.8 mm)
        z_tip_top  = lug_pin_from_rear + 1.35;          // refined dress-watch lug nose top (~4.5 mm)
        z_tip_bot  = lug_pin_from_rear - 1.55;          // <=45° self-supporting lift (~1.60 mm) + extra pin meat!
        y_heel_end = lug_pin_r + 0.15;                  // flat Z=0 bed contact right past spring-bar center

        // Radial-exact bottom chamfer at root_deg so Z=0 edge meets outer_r-bottom_chamfer with ZERO step!
        root_bc = bottom_chamfer / sin(root_deg);

        steps = 16;
        for (i = [0 : steps - 1]) {
            t0 = i / steps;
            t1 = (i + 1) / steps;

            // Cubic Bezier outer plan-view coordinates (x, y)
            u0 = 1 - t0; u1 = 1 - t1;
            bx0 = u0*u0*u0*x0 + 3*u0*u0*t0*x1 + 3*u0*t0*t0*x2 + t0*t0*t0*x3;
            by0 = u0*u0*u0*y0 + 3*u0*u0*t0*y1 + 3*u0*t0*t0*y2 + t0*t0*t0*y3;
            bx1 = u1*u1*u1*x0 + 3*u1*u1*t1*x1 + 3*u1*t1*t1*x2 + t1*t1*t1*x3;
            by1 = u1*u1*u1*y0 + 3*u1*u1*t1*y1 + 3*u1*t1*t1*y2 + t1*t1*t1*y3;

            // Smooth convex turndown top arch (starts level right below bezel, curves smoothly down to nose!)
            zt0 = z_root_top - (z_root_top - z_tip_top) * pow(t0, 1.55);
            zt1 = z_root_top - (z_root_top - z_tip_top) * pow(t1, 1.55);

            // Guarantee full structural wall above the spring-bar pin
            zt0_eff = max(zt0, by0 <= lug_pin_r ? z_pin_top : z_tip_top + (z_pin_top - z_tip_top) * max(0, (y_tip - by0) / lug_tip_r));
            zt1_eff = max(zt1, by1 <= lug_pin_r ? z_pin_top : z_tip_top + (z_pin_top - z_tip_top) * max(0, (y_tip - by1) / lug_tip_r));

            // Flat Z=0 bed heel out to y_heel_end, then smooth <=45° lift up to z_tip_bot (ZERO supports!)
            zb0 = (by0 <= y_heel_end) ? 0 : min(z_tip_bot, (by0 - y_heel_end) * 0.78);
            zb1 = (by1 <= y_heel_end) ? 0 : min(z_tip_bot, (by1 - y_heel_end) * 0.78);

            // Radial-matched bottom wrist-tuck bevel at root, tapering smoothly toward lug nose
            bc0 = root_bc * (1 - 0.65 * t0);
            bc1 = root_bc * (1 - 0.65 * t1);

            // Sculpted outer top dress bevel (blends from 0.15 at case wall -> crisp 0.72 mm swept facet!)
            toc0 = 0.15 + 0.58 * sin(t0 * 145);
            toc1 = 0.15 + 0.58 * sin(t1 * 145);

            // Straight inner strap channel wall at x_in; tucked cleanly inside case wall near root
            xin0 = (t0 < 0.25) ? max(x_in, bx0 - 4.5) : x_in;
            xin1 = (t1 < 0.25) ? max(x_in, bx1 - 4.5) : x_in;

            hull() {
                lug_station_slice(sx, sy, xin0, bx0, by0, zb0, zt0_eff, bc0, toc0, 0.28);
                lug_station_slice(sx, sy, xin1, bx1, by1, zb1, zt1_eff, bc1, toc1, 0.28);
            }
        }

        // Softly chamfered dress-watch nose cap at the very end of the lug (no sharp cut tip!)
        hull() {
            lug_station_slice(sx, sy, x_in, x3, y3, z_tip_bot, z_tip_top, root_bc * 0.35, 0.48, 0.28);
            lug_station_slice(sx, sy, x_in + 0.22, x3 - 0.28, y3 + 0.28, z_tip_bot + 0.28, z_tip_top - 0.28, 0.25, 0.25, 0.18);
        }
    } else {
        // v1_classic clean rounded-ear lug
        x_out = x_in + lug_arm_width;
        x_mid = (x_in + x_out) / 2;
        hull() {
            translate([sx * x_mid, sy * lug_pin_r, lug_pin_from_rear])
                rotate([0, 90, 0])
                    cylinder(h = lug_arm_width, r = lug_tip_r, center = true);
            translate([sx * x_mid, sy * (outer_r - 2.5), lug_pin_from_rear])
                rotate([0, 90, 0])
                    cylinder(h = lug_arm_width, r = lug_tip_r, center = true);
        }
    }
}

module crown_guards() {
    // Sleek, low-profile diver-watch crown guards smoothly blended into the mid-case & bottom bevel:
    //   - Starts right above bottom_chamfer so it frames the USB-C port cleanly with no awkward underside gap
    //   - Tapered top & bottom nose at ~45° for crisp support-free printing
    guard_r   = outer_r + 1.15;
    guard_z0  = bottom_chamfer;
    guard_z1  = min(case_h - eff_top_chamfer - 1.2, 7.6);
    guard_mid = (guard_z0 + guard_z1) / 2;
    guard_h   = guard_z1 - guard_z0;

    for (sy = [-1, 1]) {
        hull() {
            // Soft rounded guard nose flanking the USB-C port
            translate([guard_r - 0.95, sy * (usb_width / 2 + 1.35), guard_mid])
                cylinder(h = max(1.2, guard_h - 2.1), r = 0.95, center = true);
            // Mid anchor embedded into outer case band
            translate([outer_r - 1.55, sy * (usb_width / 2 + 2.15), guard_mid])
                cylinder(h = guard_h, r = 1.45, center = true);
            // Smooth swept tail merging tangentially into round case flank
            translate([(outer_r - 1.35) * cos(26), sy * (outer_r - 1.35) * sin(26), guard_mid])
                cylinder(h = guard_h, r = 1.25, center = true);
        }
    }
}

module internal_shelf_solid() {
    // PCB standoff locating ears + 12 o'clock (±45° around +Y top lug) + 6 o'clock (between double bottom lugs) shelf arcs:
    //   - Strengthens both strap lug walls while staying far away from +X XIAO headers (<=28°) and -X microSD card slot (>=190°).
    //   - Top and bottom faces remain DEAD FLAT (Z = 6.47..8.97 mm).
    ear_r = 3.4; // generous Ø6.8 mm boss around the Ø3.6 mm standoff clearance hole
    bot_span_deg = 33; // stays strictly inside [-11.811, +11.811] bottom standoff centers (±37°)

    // Clip everything cleanly inside the case outer wall
    intersection() {
        outer_case_solid();
        union() {
            // Top lug strengthening shelf arc: within ±45° of +Y centerline (90° ± 45° = 45°..135°)
            rotate([0, 0, 90 - top_shelf_half_deg])
                rotate_extrude(angle = 2 * top_shelf_half_deg, convexity = 4)
                    polygon(points = [
                        [shelf_r,      shelf_bot_z],
                        [bore_r + 0.5, shelf_bot_z],
                        [bore_r + 0.5, shelf_top_z],
                        [shelf_r,      shelf_top_z]
                    ]);

            // Bottom lug saddle arc strictly between double bottom standoffs (270° ± 33° = 237°..303°)
            rotate([0, 0, 270 - bot_span_deg])
                rotate_extrude(angle = 2 * bot_span_deg, convexity = 4)
                    polygon(points = [
                        [shelf_r,      shelf_bot_z],
                        [bore_r + 0.5, shelf_bot_z],
                        [bore_r + 0.5, shelf_top_z],
                        [shelf_r,      shelf_top_z]
                    ]);

            // 3 flat-bottomed standoff locating ears
            for (pt = standoffs) {
                translate([pt[0], pt[1], shelf_bot_z])
                    cylinder(h = shelf_thick, r = ear_r);
            }
        }
    }
}

module watch_case() {
    difference() {
        union() {
            // Outer shell minus main bore + unified internal shelf
            difference() {
                union() {
                    outer_case_solid();
                    for (sx = [-1, 1], sy = [-1, 1])
                        single_lug_arm(sx, sy);
                    if (style == "v2_sleek" && add_crown_guards)
                        crown_guards();
                }
                // Main straight through-bore (display front pocket + rear cavity)
                translate([0, 0, -eps])
                    cylinder(h = case_h + 2 * eps, r = bore_r);
            }
            internal_shelf_solid();
        }

        // 1. Localized strap clearance pocket ONLY around pin barrel & lower strap zone
        //    (Z = 0 .. strap_pocket_h with a support-free 45° ramp back out to outer_r).
        //    Keeps the entire upper half of the watch body & top bezel 100% round!
        strap_ramp_h = max(0.4, outer_r - strap_land_y + 0.2);
        for (sy = [-1, 1]) {
            hull() {
                // Vertical flat land from Z=0..strap_pocket_h at |y| = strap_land_y (1.75 mm pin clearance)
                translate([-strap_width / 2, sy > 0 ? strap_land_y : -(strap_land_y + 16.0), -eps])
                    cube([strap_width, 16.0, strap_pocket_h + eps]);
                // 45° upper ramp tapering out beyond outer_r so upper case band stays cleanly circular
                translate([-strap_width / 2, sy > 0 ? (outer_r + 0.3) : -(outer_r + 16.3), strap_pocket_h + strap_ramp_h])
                    cube([strap_width, 16.0, 0.05]);
            }
        }

        // 2. Spring-bar pin holes through ONLY the 4x lug arms (never across the open strap gap!)
        for (sx = [-1, 1], sy = [-1, 1]) {
            arm_len = lug_arm_width + 2.0;
            arm_cx = sx * (strap_width / 2 + arm_len / 2 - 0.15);
            translate([arm_cx, sy * lug_pin_r, lug_pin_from_rear])
                rotate([0, 90, 0])
                    cylinder(h = arm_len, d = lug_pin_dia, center = true);
        }

        // 3. Three standoff clearance holes in internal shelf
        for (pt = standoffs) {
            translate([pt[0], pt[1], shelf_bot_z - eps])
                cylinder(h = shelf_thick + 2 * eps, d = standoff_hole_dia);
        }

        // 4. 3 o'clock (+X) USB-C port cutout at rear rim (with optional 45° top bridge chamfer)
        translate([bore_r - 2.0, 0, -eps]) {
            // Rectangular port slot
            translate([0, -usb_width / 2, 0])
                cube([wall_thick + 5.0, usb_width, usb_height - usb_top_chamfer + eps]);
            // Chamfered top arch for crisp support-free printing
            hull() {
                translate([0, -usb_width / 2, usb_height - usb_top_chamfer - eps])
                    cube([wall_thick + 5.0, usb_width, 0.05]);
                translate([0, -(usb_width - 2 * usb_top_chamfer) / 2, usb_height])
                    cube([wall_thick + 5.0, usb_width - 2 * usb_top_chamfer, 0.05]);
            }
        }

        // 5. Option B: Support-free CAPTIVE radial O-ring bore groove
        //    Closes back to exact bore_dia (43.500 mm) with a crisp 0.15 mm vertical top rim land
        //    (no knife-edge widening!), keeping a tight 0.075 mm/side gap around the 43.35 mm glass
        //    while centering a Metric 43.0 x 0.8 mm (or 1.0 mm) 50A silicone O-ring on the glass rim!
        if (add_glass_oring_groove) {
            gr = glass_dia / 2 + oring_cs * 0.85 + oring_fit_adjust / 2;
            depth = max(0.20, gr - bore_r);          // 0.605 mm for 0.8 CS; 0.775 mm for 1.0 CS
            top_land = 0.15;                         // solid vertical rim land at exact bore_r
            top_ramp_h = depth / tan(50);            // crisp 50° overhang over tiny 0.6 mm span
            root_flat = max(0.45, oring_cs * 0.68);
            z_land_bot   = case_h - top_land;
            z_top_corner = z_land_bot - top_ramp_h;
            z_bot_corner = z_top_corner - root_flat;
            z_ramp_lo    = z_bot_corner - depth;     // 45° self-supporting bottom lead-in ramp
            rotate_extrude(convexity = 4)
                polygon(points = [
                    [bore_r - 0.2, z_ramp_lo],
                    [bore_r,       z_ramp_lo],
                    [gr,           z_bot_corner],
                    [gr,           z_top_corner],
                    [bore_r,       z_land_bot],
                    [bore_r,       case_h + eps],
                    [bore_r - 0.2, case_h + eps]
                ]);
        }
    }
}

// ============================================================================
// BACK COVER (Printed WRIST-DOWN: Z=0 = outer wrist face, Z=eff_boss_total_h = boss tips)
// ============================================================================
module back_cover() {
    plug_total_h = eff_flange_h + back_plug_h; // 3.50 mm (or 4.65 mm with Option 2 MAX30102)
    flange_top_r = (style == "v2_sleek") ? (outer_r - bottom_chamfer) : outer_r;
    // Keep flat wrist bottom >= R=22.20 mm (or 21.95 mm with Option 2 comfort chamfer) so M2 Ø4.0 mm
    // counterbores at R=19.56 mm (outer rim R=21.56 mm) remain 100% enclosed!
    flange_bot_r = max(22.25, flange_top_r - (style == "v2_sleek" ? 1.10 : 0.75));
    plug_ir = back_plug_id / 2;

    // MAX30102 Option 2 pocket elevations (Z=0 is outer wrist skin face):
    //   - Optical glass & 2.49 mm LDOs sit at Z = max_ldo_skin (0.45 mm)
    //   - Bare PCB edges seat dead-flat on Z = max_pcb_seat_z (0.45 + 1.20 = 1.65 mm)
    //   - Flat PCB back sits at Z = max_pcb_seat_z + 1.30 = 2.95 mm
    //   - MicroSD slot underside is at Z = 7.47 + eff_extra_z = 8.62 mm -> 5.67 mm for 5.00 mm 501522 LiPo!
    max_pkt_w      = 15.60 + max_pcb_clear;
    max_pkt_h      = 20.50 + max_pcb_clear;
    max_pcb_seat_z = max_ldo_skin + 1.20;

    difference() {
        union() {
            // 1. Base bowl: tapered outer flange + centering plug ring, already hollowed to eff_floor_h
            difference() {
                union() {
                    // Tapered wrist-side outer flange (Z = eff_pod_step .. eff_flange_h) + optional centered pod
                    if (is_center_pod) {
                        // Single-piece concentric Garmin/Amazfit-style comfort optical pod (Z = 0 .. eff_pod_step):
                        //   - 3-stage soft-edge wrist pad (eliminates sharp ring marks on skin; self-supporting slope!)
                        //   - Outer flange continues the case's wrist-tuck taper inward (eliminates boxy seam step!)
                        //   - Keeps >= 0.44 mm solid wall outside all three Ø4.50 mm M2 counterbores (outer R=21.81)
                        pod_r_top = 14.90;
                        pod_r_mid = 14.15;
                        pod_r_lo  = max(12.60, pod_r_mid - max(0.30, eff_pod_step - 0.55));
                        pod_r_bot = max(12.00, pod_r_lo - 0.45);
                        rim_r_bot = 22.35;
                        rim_r_mid = 22.58;
                        rotate_extrude(convexity = 8)
                            polygon(points = [
                                [0,            0],
                                [pod_r_bot,    0],
                                [pod_r_lo,     min(0.32, eff_pod_step * 0.25)],
                                [pod_r_mid,    max(0.40, eff_pod_step - 0.25)],
                                [pod_r_top,    eff_pod_step],
                                [rim_r_bot,    eff_pod_step],
                                [rim_r_mid,    eff_pod_step + 0.25],
                                [flange_top_r, eff_flange_h],
                                [0,            eff_flange_h]
                            ]);
                    } else if (has_max_sensor) {
                        // Sleek flat-bed 2-tier diver-watch wrist bevel (100% support-free!)
                        // Keeps R>=22.25 mm at Z=0 so widened Ø4.50 mm counterbores at R=19.56 stay 100% enclosed!
                        rotate_extrude(convexity = 4)
                            polygon(points = [
                                [0,            0],
                                [22.25,        0],
                                [22.55,        0.40],
                                [flange_top_r, eff_flange_h],
                                [0,            eff_flange_h]
                            ]);
                    } else {
                        rotate_extrude(convexity = 4)
                            polygon(points = [
                                [0,            0],
                                [flange_bot_r, 0],
                                [flange_top_r, eff_flange_h],
                                [0,            eff_flange_h]
                            ]);
                    }
                    // Centering plug cylinder (Z = eff_flange_h .. plug_total_h)
                    translate([0, 0, eff_flange_h - eps])
                        cylinder(h = back_plug_h + eps, r = plug_r);
                }
                // Hollow interior cavity down to eff_floor_h
                translate([0, 0, eff_floor_h])
                    cylinder(h = plug_total_h - eff_floor_h + 1.0, r = plug_ir);
            }

            // 2. Strengthened & gusseted M2 standoff columns (added AFTER cavity cut -> zero undercuts!)
            intersection() {
                cylinder(h = eff_boss_total_h + 1, r = plug_r);
                union() {
                    for (pt = standoffs) {
                        // Main reinforced boss column (Ø5.0 mm -> 1.38 mm wall!)
                        translate([pt[0], pt[1], eff_floor_h - eps])
                            cylinder(h = eff_boss_total_h - eff_floor_h + eps, d = back_boss_od);
                        // Conical base fillet / gusset seated solidly on eff_floor_h & fused into plug wall
                        translate([pt[0], pt[1], eff_floor_h - eps])
                            cylinder(h = back_plug_h + (eff_flange_h - eff_floor_h) + 0.6,
                                     d1 = back_boss_od + 2.4, d2 = back_boss_od);
                    }
                }
            }
        }

        // 1. +X (3 o'clock) USB-C receptacle / shroud relief channel (+0.25 mm deeper headspace!)
        translate([13.60, -usb_width / 2, eff_usb_relief_h])
            cube([flange_top_r - 12.0, usb_width, plug_total_h]);

        // 1b. Extra XIAO PCB corner clearance on +X (clears 17.5 mm-wide XIAO out to X=+19.8 mm
        //     at eff_floor_h while preserving a continuous 1.0 mm outer plug rim!)
        intersection() {
            translate([0, 0, eff_floor_h])
                cylinder(h = plug_total_h, r = plug_r - 1.0);
            translate([12.0, -9.0, eff_floor_h])
                cube([10.0, 18.0, plug_total_h]);
        }

        // 2. -X (9 o'clock) interior chord relief for LiPo battery / rear PCB edge
        //    Preserves a continuous 1.0 mm outer plug skirt for clean rear alignment & sealing!
        intersection() {
            translate([0, 0, 1.66 + eff_extra_z])
                cylinder(h = back_plug_h + 1.0, r = plug_r - 1.0);
            translate([-plug_r, -10.0, 1.66 + eff_extra_z])
                cube([plug_r - 16.0, 20.0, back_plug_h + 1.0]);
        }

        // 2b. MAX30102 MH-ET LIVE Stepped Sensor Inset Pocket (centered or -X bay)
        //     - Drops straight in from inside (component face down toward wrist)
        //     - Outer PCB edges rest dead-flat on Z = max_pcb_seat_z -> zero compressive load on glass or LDOs!
        //     - Unified SMD + solder-pad well shields both SOT-23 LDOs behind max_ldo_skin solid PETG
        //     - Optical window opens ONLY over the 5.70 x 3.40 mm MAX30102 IC with a smooth wrist-side chamfer
        if (has_max_sensor) {
            translate([eff_max_cx, eff_max_cy, 0]) {
                // (a) Full PCB drop-in pocket from Z = max_pcb_seat_z all the way open upward
                //     Board rests dead-flat on two wide 2.58 x 15.96 mm end ledges (Y = ±7.85..±10.43) + side rails
                translate([0, 0, max_pcb_seat_z])
                    linear_extrude(height = plug_total_h - max_pcb_seat_z + 2.0)
                        rrect_2d(max_pkt_w, max_pkt_h, 1.80);

                // (b) Unified SMD + solder-pad relief well (14.20 x 15.70 mm, down to Z = max_ldo_skin = 0.45 mm)
                //     Eliminates thin nozzle slivers while clearing all SMDs, both SOT-23 LDOs, and ±6.09 mm pad fillets!
                translate([0, 0, max_ldo_skin])
                    linear_extrude(height = max_pcb_seat_z - max_ldo_skin + 0.5)
                        rrect_2d(14.20, 15.70, 0.90);

                // (c) Crisp optical through-window for the centered 5.70 x 3.40 mm MAX30102 IC
                translate([0, 0, -eps])
                    linear_extrude(height = max_ldo_skin + 0.25)
                        rrect_2d(max_win_w, max_win_h, 0.45);

                // (d) Gentle 45° outer wrist bevel around optical window (comfortable on skin + wide FOV)
                hull() {
                    translate([0, 0, -eps])
                        linear_extrude(height = 0.05)
                            rrect_2d(max_win_w + 0.60, max_win_h + 0.60, 0.65);
                    translate([0, 0, min(0.32, max_ldo_skin - 0.05)])
                        linear_extrude(height = 0.05)
                            rrect_2d(max_win_w, max_win_h, 0.45);
                }
            }
        }

        // 3. Three M2 screw clearance holes + wrist-side flush counterbores + soft skin-comfort entry bevel
        for (pt = standoffs) {
            // Through clearance bore (Ø2.25 mm)
            translate([pt[0], pt[1], -eps])
                cylinder(h = eff_boss_total_h + 2 * eps, d = screw_hole_dia);
            // Flush counterbore on wrist side (Ø4.50 mm x eff_cbore_depth deep -> same M2 x 10 mm screws!)
            translate([pt[0], pt[1], -eps])
                cylinder(h = eff_cbore_depth + eps, d = screw_cbore_dia);
            // Gentle 0.20 mm x 45° wrist-side entry chamfer on counterbore lip (smooth on skin + generous outer land!)
            translate([pt[0], pt[1], eff_pod_step - eps])
                cylinder(h = 0.22 + eps, d1 = screw_cbore_dia + 0.40, d2 = screw_cbore_dia);
        }

        // 4. Optional micro-channel on flange shoulder for Form-In-Place RTV gasket
        if (add_fipg_groove && (flange_top_r - plug_r) >= 1.15) {
            g_r = (plug_r + flange_top_r) / 2;
            translate([0, 0, eff_flange_h - 0.35])
                difference() {
                    cylinder(h = 0.5, r = g_r + 0.35);
                    translate([0, 0, -eps])
                        cylinder(h = 0.6, r = g_r - 0.35);
                }
        }
    }
}

// Reference ghost assembly for cutaway_hr inspection (MAX30102 + 501522 LiPo + microSD + XIAO)
module hr_reference_ghosts() {
    max_pcb_seat_z = max_ldo_skin + 1.20;
    // All Z coordinates relative to case rear rim (Z_case = Z_back - eff_flange_h)
    translate([0, 0, -eff_flange_h]) {
        // 1. MAX30102 MH-ET LIVE board (flat PCB + centered optical IC + LDOs)
        if (has_max_sensor) {
            translate([eff_max_cx, eff_max_cy, 0]) {
                color([0.1, 0.6, 0.2, 0.85])
                    translate([0, 0, max_pcb_seat_z])
                        linear_extrude(height = 1.30)
                            rrect_2d(15.60, 20.50, 1.60);
                color([0.9, 0.15, 0.15, 0.95])
                    translate([0, 0, max_ldo_skin + 0.60])
                        cube([5.70, 3.40, 1.20], center = true);
                color([0.2, 0.2, 0.2, 0.9]) {
                    translate([-1.0, -5.85, max_ldo_skin + 0.60]) cube([2.5, 3.2, 1.19], center = true);
                    translate([ 2.2,  6.00, max_ldo_skin + 0.70]) cube([2.5, 3.0, 1.00], center = true);
                }
            }
        }
        // 2. 501522 LiPo Battery (15 x 22 x 5.0 mm) seated against microSD underside (Z_back = 7.47 + eff_extra_z)
        color([0.95, 0.75, 0.15, 0.55])
            translate([-9.5, 0, (7.47 + eff_extra_z) - 2.50])
                cube([15.0, 22.0, 5.00], center = true);
        // 3. Round Display microSD slot envelope (Z_back = 7.47..10.47 + eff_extra_z)
        color([0.55, 0.55, 0.60, 0.6])
            translate([-5.55, 0, (7.47 + eff_extra_z) + 1.50])
                cube([9.5, 11.5, 3.00], center = true);
        // 4. XIAO nRF52840 Sense + headers envelope on +X half
        color([0.2, 0.45, 0.85, 0.45])
            translate([9.7, 0, (eff_floor_h + 0.15) + 4.60])
                cube([21.0, 17.5, 9.20], center = true);
    }
}

// ============================================================================
// LAYOUT / RENDER SELECTION
// ============================================================================
if (part == "case") {
    watch_case();
} else if (part == "back") {
    back_cover();
} else if (part == "both") {
    watch_case();
    translate([outer_r * 2 + 12, 0, 0])
        back_cover();
} else if (part == "cutaway") {
    // Assembled cross-section cut along X=0 (Y-Z plane) showing the 12 o'clock standoff
    // mating gap, flat locating flange underside, and back cover seated cleanly!
    difference() {
        union() {
            color("SteelBlue") watch_case();
            color("MediumSeaGreen")
                translate([0, 0, -eff_flange_h])
                    back_cover();
        }
        translate([0, -50, -10])
            cube([50, 100, 35]);
    }
} else if (part == "cutaway_hr") {
    // Assembled cross-section cut along Y=0 (X-Z plane) bisecting the MAX30102 optical window,
    // 501522 LiPo battery, microSD slot, and +X XIAO / USB-C clearance!
    difference() {
        union() {
            color("SteelBlue") watch_case();
            color("MediumSeaGreen")
                translate([0, 0, -eff_flange_h])
                    back_cover();
            if (show_hr_ghosts)
                hr_reference_ghosts();
        }
        translate([-50, -50, -10])
            cube([100, 50, 35]);
    }
} else if (part == "check_overlap") {
    // Automated interference check (0.01 mm off Z=0 seating seam): must be EMPTY!
    intersection() {
        watch_case();
        translate([0, 0, -eff_flange_h - 0.01])
            back_cover();
    }
}
