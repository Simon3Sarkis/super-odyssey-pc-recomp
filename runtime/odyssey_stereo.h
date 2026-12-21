// Stereoscopic 3D (Display tab "3D display"; runtime/hle/odyssey_stereo.c): the scene drawn twice a frame, once from
// each eye's camera, and the two pictures shown side by side, over / under, or woven for a LeiaSR display (Acer
// SpatialLabs, Samsung Odyssey 3D: runtime/nvn/vulkan/leiasr.c).
//
// How the two cameras are made (odyssey_stereo_camera): the frame's draw loop runs twice per game frame (odyssey_120.c:
// the second draw is an extra draw, as at 120 FPS - no gameplay tick, the texture allocator reset), and at
// StageScene::drawMain's camera copy (odyssey_camera_draw) each draw's eye and target are moved half the eyes'
// separation along the camera's right vector, the view matrix is made again by the game's own sead::LookAtCamera, and
// the scene projection gets a horizontal offset (x' = x + k z): the asymmetric frustum of a parallel-axis stereo camera -
// the point at the convergence distance lands on the same screen column in both eyes, the far distance a fixed
// parallax apart (the setting "3D depth": that parallax as a share of the picture's width). Everything the game
// computes from its camera (culling, the deferred lighting, fog, the sun's shadow cascades, screen-space effects) then
// agrees with the picture it draws; the shadow maps themselves are drawn from the light, not the camera, and are left
// alone - the classic broken-shadow and wrong-lighting artefacts of a driver-level stereo don't arise.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct Cpu Cpu;

// The setting is on (a 3D mode chosen) on a platform that can show it
bool odyssey_stereo_on(void);
// (odyssey_camera_draw) the LookAtCamera copy `cam` (sead::Camera: view matrix at +8, eye / target / up at +0x38, the
// nine floats `pose`) placed for `eye` (0 left, 1 right) and its view matrix made (update_matrix: sead::LookAtCamera::
// doUpdateMatrix), the scene's projection offset for the convergence until odyssey_stereo_draw_end.
// scene: the StageScene (its projection is read for the field of view).
void odyssey_stereo_camera(Cpu *c, uint64_t scene, uint64_t cam, uint64_t update_matrix, float *pose, int eye);
// (hle/odyssey_120.c stage_draw) the camera placed for the eye before the game's graphics preparation, and the shadow
// director's camera after it: view = the camera's matrix and eye / target / up (0x54 bytes) from before the eye
void odyssey_stereo_camera_only(Cpu *c, uint64_t scene, uint64_t cam, uint64_t update_matrix, float *pose, int eye);
void odyssey_stereo_shadow_fit(uint64_t scene, uint64_t cam, const void *view);
// (stage_draw, after the preparation) the mirrors' cameras and lookups for the eye the scene's camera is placed for
void odyssey_stereo_mirror(Cpu *c, uint64_t scene);
// (a StageScene's draw, before its eye's camera) whether the scene shows a menu with a 3D Mario over a flat picture - the
// wardrobe, the pause menu - and how far away he is: the auto convergence's distance for this draw.
void odyssey_stereo_menu(Cpu *c, uint64_t scene);
// (hle/odyssey_120.c proc_draw, after the frame's draw) the shadow director's stored-camera mode off again
void odyssey_stereo_draw_end(void);
// The convergence distance in effect (the screen plane, game units), for the overlay and the log
float odyssey_stereo_convergence(void);
// (hle/odyssey_wide.c) the scene projection's vertical field of view (radians) and aspect as the game sets them each
// frame: the fallback for the eyes' separation when the projection can't be read
void odyssey_stereo_projection_note(float fovy, float aspect);
