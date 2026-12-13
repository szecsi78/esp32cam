// Asztali tarto a 65 mm atmeroju papir szamlaphoz. Meretek mm-ben.
base_width = 76;
base_depth = 46;
base_height = 4;
back_width = 62;
back_height = 53;
back_thickness = 3.2;
slot_width = 0.9;
lip_height = 5;
tilt = 12;
slot_y = 17;

eps = 0.05;
lean = tan(tilt);

// A profil koordinatai az Y/Z metszetben vannak.
module profile(width, points) {
    translate([-width/2, 0, 0])
        rotate([90, 0, 90])
            linear_extrude(height = width) polygon(points);
}

union() {
    translate([-base_width/2, 0, 0])
        cube([base_width, base_depth, base_height]);

    profile(back_width, [
        [slot_y + slot_width, base_height - eps],
        [slot_y + slot_width + back_thickness, base_height - eps],
        [slot_y + slot_width + back_thickness + back_height * lean, base_height + back_height],
        [slot_y + slot_width + back_height * lean, base_height + back_height]
    ]);

    // Az also, alacsony perem folott latszanak a mutatos skalak.
    profile(back_width, [
        [slot_y - 3.2, base_height - eps],
        [slot_y, base_height - eps],
        [slot_y + lip_height * lean - 0.5, base_height + lip_height],
        [slot_y - 2.4, base_height + lip_height]
    ]);

    // Az asztal feloli haromszogek merevitik a tamaszt.
    for (x = [-24, 24])
        translate([x, 0, 0])
            profile(4, [
                [slot_y + slot_width + back_thickness - 0.7, base_height - eps],
                [base_depth - 4, base_height - eps],
                [slot_y + slot_width + back_thickness - 0.7 + 34 * lean, base_height + 34]
            ]);
}
