// Glassfin: a small, pale schooling fish of lakes, rivers and seas. Original Voxcraft creature.
// Rig "fish": the tail fin and pectoral fins are driven procedurally (swim / flop).
include <lib.scad>

vx_bone("body", "", [0, 3, 0]);
vx_bone("tail_fin", "body", [0, 3, 4.5]);
vx_bone("fin_l", "body", [-1.5, 2, -1]);
vx_bone("fin_r", "body", [ 1.5, 2, -1]);

vx_box("body", [-1.5, 0.5, -4.5], [3, 5, 9], "glassfin_scales", "glassfin_face");
vx_box("body", [-0.5, 5.5, -1.5], [1, 2, 4], "glassfin_fin");         // dorsal fin
vx_box("tail_fin", [-0.5, 0, 4.5], [1, 6, 4], "glassfin_fin");
vx_box("fin_l", [-3.5, 1.5, -2], [2, 1, 3], "glassfin_fin");
vx_box("fin_r", [ 1.5, 1.5, -2], [2, 1, 3], "glassfin_fin");
