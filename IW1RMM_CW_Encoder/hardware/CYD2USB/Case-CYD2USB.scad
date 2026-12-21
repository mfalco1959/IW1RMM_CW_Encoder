// Dimensions in mm. Select "frontale" or "retro".
parte = "frontale"; // [frontale,retro]

// Coordinates in the original STL assembly.
centro_micro = 16.4;
centro_usb_c = 26.6;
larghezza_micro = 10.5;
larghezza_usb_c = 12.5;
z_min_apertura = -4.0;
z_max_apertura = 2.3;

// Both plug housings can enter the wall opening.
// The original Micro-USB recess lies between these limits.
module apertura_usb() {
    y_min = centro_micro - larghezza_micro / 2;
    y_max = centro_usb_c + larghezza_usb_c / 2;
    translate([86.8, y_min, z_min_apertura])
        cube([5, y_max-y_min, z_max_apertura-z_min_apertura]);
}

module incisione() {
    translate([80, 28, 7-0.4])
        rotate([0, 0, 90])
            linear_extrude(height=0.6)
                text("CW Encoder", size=5.5, font="Liberation Sans:style=Bold",
                     halign="center", valign="center", $fn=32);
}

assert(parte == "frontale" || parte == "retro", "Selezionare frontale o retro");
difference() {
    if (parte == "frontale")
        import("originali/Case-Front_Panel.stl", convexity=10);
    else
        import("originali/Case-Rear_Panel.stl", convexity=10);
    apertura_usb();
    if (parte == "frontale") incisione();
}
