// Bristleback: a stocky, tusked forager of forests and taiga. Peaceful until struck - then it and
// its herd charge. Original Voxcraft creature. Shares the quadruped rig (and its clips).
include <lib.scad>

vx_bone("body", "", [0, 11, 0]);
vx_bone("head", "body", [0, 13, -8]);
vx_bone("leg_fl", "body", [-3.5, 6, -5]);
vx_bone("leg_fr", "body", [ 3.5, 6, -5]);
vx_bone("leg_bl", "body", [-3.5, 6,  6]);
vx_bone("leg_br", "body", [ 3.5, 6,  6]);
vx_bone("tail", "body", [0, 13, 9]);

// low, barrel-shaped body with a ridge of bristles along the spine
vx_box("body", [-5.5, 6, -8], [11, 9, 17], "bristleback_hide");
vx_box("body", [-1.5, 15, -7], [3, 2, 14], "bristleback_bristle");
// heavy head, snout and two upturned tusks
vx_box("head", [-4, 7, -15], [8, 8, 7], "bristleback_hide", "bristleback_face");
vx_box("head", [-2.5, 7, -17], [5, 4, 2], "bristleback_snout");
vx_box("head", [-4, 8, -17], [1, 4, 1], "bristleback_tusk");
vx_box("head", [ 3, 8, -17], [1, 4, 1], "bristleback_tusk");
vx_box("head", [-4, 14, -10], [2, 2, 1], "bristleback_hide");   // ears
vx_box("head", [ 2, 14, -10], [2, 2, 1], "bristleback_hide");
// short legs
vx_box("leg_fl", [-5.5, 0, -6.5], [3, 6, 3], "bristleback_leg");
vx_box("leg_fr", [ 2.5, 0, -6.5], [3, 6, 3], "bristleback_leg");
vx_box("leg_bl", [-5.5, 0,  4.5], [3, 6, 3], "bristleback_leg");
vx_box("leg_br", [ 2.5, 0,  4.5], [3, 6, 3], "bristleback_leg");
vx_box("tail", [-0.5, 10, 9], [1, 4, 1], "bristleback_bristle");
