// Meretek millimeterben. Y=0 a NYAK USB feloli ele.
part = "base"; // [base, lid]
board_width = 28;
board_length = 57;
board_height = 12; // A NYAK aljatol az objektiv tetejeig.
lens_y = 37;
lens_diameter = 7;

wall = 2;
floor = 2;
lid_thickness = 2;
board_clearance = 0.35;
underside_clearance = 1.2;
top_clearance = 0.6;
lid_clearance = 0.20;
button_y = 11;
button_opening_width = 24;
button_opening_length = 9;

$fn = 40;
overlap = 0.02;
outer_x = -board_clearance - wall;
outer_y = -wall;
inner_width = board_width + 2 * board_clearance;
outer_width = inner_width + 2 * wall;
outer_length = board_length + board_clearance + 2 * wall;
board_z = floor + underside_clearance;
rim_z = board_z + board_height + top_clearance;

// A ket oldalso sin csak a NYAK szele ala nyulik be.
module base() {
    translate([outer_x, outer_y, 0])
        cube([outer_width, outer_length, floor]);

    for (x = [outer_x, board_width + board_clearance]) {
        translate([x, outer_y, floor - overlap])
            cube([wall, outer_length, rim_z - floor + overlap]);
    }

    translate([outer_x + wall - overlap, board_length + board_clearance, floor - overlap])
        cube([inner_width + 2 * overlap, wall, rim_z - floor + overlap]);

    for (x = [-board_clearance - overlap, board_width - 1.4]) {
        translate([x, 0, floor - overlap])
            cube([1.4 + board_clearance + overlap, board_length, underside_clearance + overlap]);
        translate([x, -wall, floor - overlap])
            cube([1.4 + board_clearance + overlap, wall + overlap, underside_clearance + 0.7 + overlap]);
    }
}

// Kulso feluletevel a nyomtatoasztalon, a peremek felfele allnak.
module lid() {
    difference() {
        union() {
            translate([outer_x, outer_y, 0])
                cube([outer_width, outer_length, lid_thickness]);
            for (x = [-board_clearance + lid_clearance,
                      board_width + board_clearance - lid_clearance - 1.2]) {
                translate([x, 17, lid_thickness - overlap])
                    cube([1.2, 8, 2.2 + overlap]);
                translate([x, board_length - 10, lid_thickness - overlap])
                    cube([1.2, 8, 2.2 + overlap]);
            }
        }
        // A kifelé szélesedő nyílás kisebb eséllyel takarja a kamera látómezejét.
        translate([board_width / 2, lens_y, -overlap])
            cylinder(h = lid_thickness + 2 * overlap,
                     d1 = lens_diameter + 6, d2 = lens_diameter + 2);
        translate([(board_width - button_opening_width) / 2,
                   button_y - button_opening_length / 2, -overlap])
            cube([button_opening_width, button_opening_length, lid_thickness + 2 * overlap]);
    }
}

assert(part == "base" || part == "lid", "part: base vagy lid");
if (part == "base") base();
if (part == "lid") lid();
