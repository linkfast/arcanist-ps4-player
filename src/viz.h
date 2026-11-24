// LinkFast PRO'VIZ on the TV (src/viz.c): U4 EX in full with PRO'VIZ's own shaders on Latte (proviz's GX2 backend,
// rust/wiiuviz), HighPulse and U4 EX's triangle lists (proviz::gs, src/gs_run.c) as the fallback. Listens to what plays
// (a demo signal while nothing does).
#ifndef VIZ_H
#define VIZ_H

#define VIZ_U4EX 0
#define VIZ_HIGHPULSE 1

void viz_init(void);
void viz_shutdown(void);
// The show on the TV's screen (being drawn: gfx_screen(GFX_TV)), w x h its layout.
void viz_draw(int w, int h);
// The show's next picture, drawn off screen with its own GX2 context: between the GamePad's frame and the TV's.
void viz_render(void);
// Scenes (U4 EX): the next (1) or previous (-1), pinned; back to the rotation.
void viz_scene(int dir);
void viz_rotate(void);
// U4 EX ↔ HighPulse.
void viz_switch(void);
void viz_toggle_stats(void);
int viz_stats_shown(void);
// What is on screen ("U4 EX · Galaxy", "HighPulse"), and how it is drawn ("GX2 shaders 1280x720 60 fps").
const char *viz_name(void);
const char *viz_how(void);

#endif
