// Meretek mm-ben. Y=0 a NYAK USB feloli ele.
part = "both"; // [both, base, lid]
board_width = 28;
board_length = 57;
board_height = 12; // A NYAK aljatol az objektiv tetejeig.
lens_y = 37;
lens_diameter = 7;
camera_lip_height = 3;
camera_lip_inner_d = 14;
camera_lip_wall = 1.2;

wall = 2;
floor = 2;
lid_thickness = 2.4;
lip_height = 2;
lip_thickness = 1.2;
lip_clearance = 0.45; // Oldalankent, a belso faltol.
board_clearance = 0.4;
underside_clearance = 1.2;
top_clearance = -0.4; // Az objektiv 0.4 mm-rel a fedel nyilasaba er.

// Az USB-C aljzatok kozepe a bal NYAK-eltol, a foto alapjan becsulve.
usb_side = "right"; // [left, right]
usb_left_x = 7;
usb_right_x = 19;
usb_x = usb_side == "left" ? usb_left_x : usb_right_x;
covered_usb_x = usb_side == "left" ? usb_right_x : usb_left_x;
covered_usb_wall = 0.9;
usb_width = 11.8;
usb_height = 6.6;
usb_center_above_board_bottom = 3.1;

// M3 ho-beolvasztos betet. A furatot a sajat betethez kell igazitani.
insert_bore = 4.1;
insert_depth = 6;
screw_clearance = 3.4;
boss_radius = 3.2;
print_gap = 6;

$fn = 32;
eps = 0.02;
outer_x = -board_clearance - wall;
outer_y = -board_clearance - wall;
outer_w = board_width + 2 * (board_clearance + wall);
outer_l = board_length + 2 * (board_clearance + wall);
board_z = floor + underside_clearance;
rim_z = board_z + board_height + top_clearance;
screw_offset = board_clearance + 3;
screw_x = [-screw_offset, board_width + screw_offset];
screw_y = [8, board_length - 8];

module screw_positions() {
    for (x = screw_x, y = screw_y)
        translate([x, y, 0]) children();
}

module base() {
    difference() {
        union() {
            difference() {
                translate([outer_x, outer_y, 0])
                    cube([outer_w, outer_l, rim_z]);
                translate([-board_clearance, -board_clearance, floor])
                    cube([board_width + 2 * board_clearance,
                          board_length + 2 * board_clearance, rim_z - floor + eps]);
            }

            // Keskeny tamasztas a NYAK ket hosszanti ele alatt.
            for (x = [-board_clearance - eps, board_width - 1.4])
                translate([x, 0, floor - eps])
                    cube([1.4 + board_clearance + eps, board_length, underside_clearance + eps]);

            screw_positions() cylinder(h = rim_z, r = boss_radius);
        }

        // A tapcsatlakozo nyilasa a kulso falon.
        translate([usb_x - usb_width / 2, outer_y - eps,
                   board_z + usb_center_above_board_bottom - usb_height / 2])
            cube([usb_width, wall + 2 * eps, usb_height]);

        // Belso hely a masik aljzat kiallo femburkolatanak.
        translate([covered_usb_x - usb_width / 2,
                   outer_y + covered_usb_wall,
                   board_z + usb_center_above_board_bottom - usb_height / 2])
            cube([usb_width, wall - covered_usb_wall + eps, usb_height]);

        // Vakfuratok a betetekhez. Az alj zart marad.
        screw_positions()
            translate([0, 0, rim_z - insert_depth])
                cylinder(h = insert_depth + eps, d = insert_bore);
    }
}

module lid_lip() {
    edge = -board_clearance + lip_clearance;
    width = board_width - 2 * edge;
    length = board_length - 2 * edge;
    difference() {
        translate([edge, edge, lid_thickness - eps])
            cube([width, length, lip_height + eps]);
        translate([edge + lip_thickness, edge + lip_thickness, lid_thickness - 2 * eps])
            cube([width - 2 * lip_thickness, length - 2 * lip_thickness, lip_height + 3 * eps]);
    }
}

// A fedel kulso felulete fekszik a targyasztalon.
module lid() {
    difference() {
        union() {
            translate([outer_x, outer_y, 0])
                cube([outer_w, outer_l, lid_thickness]);
            lid_lip();
            translate([board_width / 2, lens_y, lid_thickness - eps])
                cylinder(h = camera_lip_height + eps,
                         d = camera_lip_inner_d + 2 * camera_lip_wall);
            screw_positions() cylinder(h = lid_thickness, r = boss_radius);
        }

        translate([board_width / 2, lens_y, -eps])
            cylinder(h = lid_thickness + 2 * eps,
                     d1 = lens_diameter + 4, d2 = lens_diameter + 1.6);
        translate([board_width / 2, lens_y, lid_thickness])
            cylinder(h = camera_lip_height + eps, d = camera_lip_inner_d);

        screw_positions()
            translate([0, 0, -eps])
                cylinder(h = lid_thickness + 2 * eps, d = screw_clearance);
    }
}

assert(part == "base" || part == "lid" || part == "both");
assert(usb_side == "left" || usb_side == "right");
assert(covered_usb_wall > 0 && covered_usb_wall < wall);
assert(insert_depth < rim_z - floor);
assert(insert_bore / 2 < screw_offset - board_clearance);
if (part == "base" || part == "both") base();
if (part == "lid") lid();
if (part == "both")
    translate([board_width + 2 * (screw_offset + boss_radius) + print_gap, 0, 0])
        lid();
