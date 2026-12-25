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
part = "both"; // [both:Both (Print Plate), case:Case Only, back:Back Cover Only, cutaway:Assembled Cross-Section]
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
// Top bezel 45° chamfer size (auto-clamped to 0.70 mm if Option B O-ring groove is enabled)
top_chamfer = 1.45; // [0.00:0.05:2.20]
// Bottom wrist-tuck 45° bevel on case lower edge
bottom_chamfer = 1.45; // [0.00:0.05:2.20]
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
strap_pocket_h = 6.75; // [5.80:0.10:8.00]
// Shelf angular half-span around +Y top lug centerline (degrees) & -Y bottom lug bridge half-span
top_shelf_half_deg = 45; // [30:5:55]
// Width of each lug arm
lug_arm_width = 4.00; // [3.00:0.20:5.50]
// Radial distance from watch center to spring-bar pin center (orig = 24.75)
lug_pin_r = 24.50; // [23.80:0.10:26.00]
// Material radius around spring-bar center at lug tip (orig = 4.0 -> 57.4 L2L)
lug_tip_r = 2.65; // [2.20:0.05:4.00]
// Spring-bar hole height from rear rim (matches Z_orig=9.67 -> 4.20 from rear)
lug_pin_from_rear = 4.20; // [3.00:0.10:6.50]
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
// M2 screw head counterbore diameter & depth
screw_cbore_dia = 4.00; // [3.60:0.10:4.50]
screw_cbore_depth = 0.95; // [0.70:0.05:1.20]
// Shallow groove on back flange shoulder for Form-In-Place RTV gasket
add_fipg_groove = true;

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
        // 3-tier diver-watch profile: 45° bottom wrist-tuck + sleek mid-band + 45° top bezel chamfer
        rotate_extrude(convexity = 6)
            polygon(points = [
                [0, 0],
                [outer_r - bottom_chamfer, 0],
                [outer_r, bottom_chamfer],
                [outer_r, case_h - eff_top_chamfer],
                [outer_r - eff_top_chamfer, case_h],
                [0, case_h]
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

module single_lug_arm(sx, sy) {
    // sx in {-1, +1} (left/right), sy in {-1, +1} (bottom/top)
    x_in  = strap_width / 2;
    x_out = x_in + lug_arm_width;
    x_mid = (x_in + x_out) / 2;

    if (style == "v2_sleek") {
        // Sculpted, support-free integrated lug:
        //  - Sits flat on rear bed (Z=0) at root & sweeps cleanly up to rounded spring-bar tip
        //  - Front-facing slope ramps upward at ~45° from tip to bezel (zero overhangs!)
        //  - Outer flank tapers tangentially into the round mid-case (eliminates sharp root notch!)
        lug_top_tip_z = lug_pin_from_rear + lug_tip_r;
        root_top_z = min(case_h - top_chamfer, lug_top_tip_z + 2.6);

        hull() {
            // Rounded spring-bar tip
            translate([sx * x_mid, sy * lug_pin_r, lug_pin_from_rear])
                rotate([0, 90, 0])
                    cylinder(h = lug_arm_width, r = lug_tip_r, center = true);
            // Tapered bottom heel resting cleanly on Z=0 bed (45° lift toward tip = zero overhangs!)
            translate([sx * x_mid, sy * (lug_pin_r - lug_pin_from_rear + lug_tip_r * 0.72), 0.35])
                cube([lug_arm_width, 2.2, 0.7], center = true);
            // Outer swept shoulder tangent into the round case wall (smooth plan-view transition!)
            translate([sx * (x_out + 1.3), sy * (outer_r - 5.2), (root_top_z + bottom_chamfer) / 2])
                cylinder(h = root_top_z - bottom_chamfer, r = 1.6, center = true);
            // Rear base of outer shoulder meeting the 45° bottom wrist-tuck cleanly
            translate([sx * (x_out + 0.4), sy * (outer_r - 5.4), 0.4])
                cylinder(h = 0.8, r = 1.2, center = true);
            // Inner root anchor keeping crisp 20.20 mm strap channel walls
            translate([sx * (x_in + 0.6), sy * (outer_r - 2.4), root_top_z / 2])
                cube([1.2, 4.2, root_top_z], center = true);
        }
    } else {
        // v1_classic clean rounded-ear lug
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
    // Sleek, low-profile diver-watch crown guards smoothly blended into mid-case band
    // Respects the 45° bottom wrist-tuck bevel and tapers organically into the round flank!
    guard_r   = outer_r + 1.15;
    guard_z0  = bottom_chamfer;
    guard_z1  = min(case_h - top_chamfer - 1.2, 8.2);
    guard_mid = (guard_z0 + guard_z1) / 2;
    guard_h   = guard_z1 - guard_z0;

    for (sy = [-1, 1]) {
        hull() {
            // Soft rounded guard nose flanking the USB-C port (tapered top & bottom at 45°!)
            translate([guard_r - 1.0, sy * (usb_width / 2 + 1.4), guard_mid])
                cylinder(h = max(1.2, guard_h - 2.2), r = 1.0, center = true);
            // Mid anchor embedded into outer case bevel
            translate([outer_r - 1.6, sy * (usb_width / 2 + 2.2), guard_mid])
                cylinder(h = guard_h, r = 1.5, center = true);
            // Smooth swept tail merging tangentially into round case wall
            translate([(outer_r - 1.4) * cos(25), sy * (outer_r - 1.4) * sin(25), guard_mid])
                cylinder(h = guard_h, r = 1.3, center = true);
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
// BACK COVER (Printed WRIST-DOWN: Z=0 = outer wrist face, Z=6.85 = boss tips)
// ============================================================================
module back_cover() {
    plug_total_h = back_flange_h + back_plug_h; // 3.50 mm
    flange_top_r = (style == "v2_sleek") ? (outer_r - bottom_chamfer) : outer_r;
    // Keep flat wrist bottom >= R=22.20 mm so M2 Ø4.0 mm counterbores at R=19.56 stay fully surrounded!
    flange_bot_r = max(22.25, flange_top_r - (style == "v2_sleek" ? 1.10 : 0.75));
    plug_ir = back_plug_id / 2;

    difference() {
        union() {
            // 1. Base bowl: tapered outer flange + centering plug ring, already hollowed to back_floor_h
            difference() {
                union() {
                    // Tapered wrist-side outer flange (Z = 0 .. back_flange_h)
                    rotate_extrude(convexity = 4)
                        polygon(points = [
                            [0,            0],
                            [flange_bot_r, 0],
                            [flange_top_r, back_flange_h],
                            [0,            back_flange_h]
                        ]);
                    // Centering plug cylinder (Z = back_flange_h .. plug_total_h)
                    translate([0, 0, back_flange_h - eps])
                        cylinder(h = back_plug_h + eps, r = plug_r);
                }
                // Hollow interior cavity down to back_floor_h (1.34 mm floor)
                translate([0, 0, back_floor_h])
                    cylinder(h = plug_total_h - back_floor_h + 1.0, r = plug_ir);
            }

            // 2. Strengthened & gusseted M2 standoff columns (added AFTER cavity cut -> zero undercuts!)
            intersection() {
                cylinder(h = back_boss_total_h + 1, r = plug_r);
                union() {
                    for (pt = standoffs) {
                        // Main reinforced boss column (Ø5.0 mm -> 1.38 mm wall!)
                        translate([pt[0], pt[1], back_floor_h - eps])
                            cylinder(h = back_boss_total_h - back_floor_h + eps, d = back_boss_od);
                        // Conical base fillet / gusset seated solidly on back_floor_h & fused into plug wall
                        translate([pt[0], pt[1], back_floor_h - eps])
                            cylinder(h = back_plug_h + (back_flange_h - back_floor_h) + 0.6,
                                     d1 = back_boss_od + 2.4, d2 = back_boss_od);
                    }
                }
            }
        }

        // 1. +X (3 o'clock) USB-C receptacle / shroud relief channel (+0.25 mm deeper headspace!)
        translate([13.60, -usb_width / 2, usb_relief_floor_h])
            cube([flange_top_r - 12.0, usb_width, plug_total_h]);

        // 1b. Extra XIAO PCB corner clearance on +X (clears 17.5 mm-wide XIAO out to X=+19.8 mm
        //     at back_floor_h while preserving a continuous 1.0 mm outer plug rim!)
        intersection() {
            translate([0, 0, back_floor_h])
                cylinder(h = plug_total_h, r = plug_r - 1.0);
            translate([12.0, -9.0, back_floor_h])
                cube([10.0, 18.0, plug_total_h]);
        }

        // 2. -X (9 o'clock) interior chord relief for LiPo battery / rear PCB edge
        //    Preserves a continuous 1.0 mm outer plug skirt for clean rear alignment & sealing!
        intersection() {
            translate([0, 0, 1.66])
                cylinder(h = back_plug_h + 1.0, r = plug_r - 1.0);
            translate([-plug_r, -10.0, 1.66])
                cube([plug_r - 16.0, 20.0, back_plug_h + 1.0]);
        }

        // 3. Three M2 screw clearance holes + wrist-side flush screw-head counterbores
        for (pt = standoffs) {
            // Through clearance bore (Ø2.25 mm)
            translate([pt[0], pt[1], -eps])
                cylinder(h = back_boss_total_h + 2 * eps, d = screw_hole_dia);
            // Flush counterbore on wrist side (Ø4.00 mm x 0.95 mm deep)
            translate([pt[0], pt[1], -eps])
                cylinder(h = screw_cbore_depth + eps, d = screw_cbore_dia);
        }

        // 4. Optional micro-channel on flange shoulder for Form-In-Place RTV gasket
        if (add_fipg_groove && (flange_top_r - plug_r) >= 1.15) {
            g_r = (plug_r + flange_top_r) / 2;
            translate([0, 0, back_flange_h - 0.35])
                difference() {
                    cylinder(h = 0.5, r = g_r + 0.35);
                    translate([0, 0, -eps])
                        cylinder(h = 0.6, r = g_r - 0.35);
                }
        }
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
                translate([0, 0, -back_flange_h])
                    back_cover();
        }
        translate([0, -50, -5])
            cube([50, 100, 30]);
    }
} else if (part == "check_overlap") {
    // Automated interference check (0.01 mm off Z=0 seating seam): must be EMPTY!
    intersection() {
        watch_case();
        translate([0, 0, -back_flange_h - 0.01])
            back_cover();
    }
}
