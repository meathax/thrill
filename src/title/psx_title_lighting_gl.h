#ifndef PSX_TITLE_LIGHTING_GL_H
#define PSX_TITLE_LIGHTING_GL_H

/* Included by the GL post-effect executor on the context owner. The game
 * renders one VRAM page while displaying the other, even in wide mode. */
#include "psx_title_lighting.h"
#include "psx_title_shadow.h"

static struct {
    GLuint tex;
    int page, width, source, split, end;
    float focal;
} tk_light;

static void tk_light_reset(void) {
    memset(&tk_light, 0, sizeof tk_light);
    psx_title_light_clear(0);
    psx_title_light_clear(1);
}

static void tk_light_upload(int fresh) {
    if (!fresh) return;
    /* An in-between picture has no depth surface of its own: it is lit with the
     * last frame's scene, and the pages being filled must survive it. */
    if (psx_title_suppress_fighter_blobs() && !s_mask_src_valid && tk_light.page >= 0) return;
    if (!psx_title_suppress_fighter_blobs() || tk_light.page < 0) {
        if (tk_light.tex) glDeleteTextures(1, &tk_light.tex);
        tk_light_reset();
        return;
    }
    GtePostfxProjection projection = {0};
    gte_postfx_projection_read(&projection);
    const float focal = projection.h > 0 ? (float)projection.h : 450.f;
    const TkLightScene scene = psx_title_light_present(tk_light.page, focal);
    if (scene.rows <= 0) {
        if (scene.rows != TK_LIGHT_REPEAT || tk_light.source != tk_light.page)
            tk_light.end = tk_light.split = 0;
        return;
    }
    p_glActiveTexture(PSXGL_TEXTURE0);
    if (!tk_light.tex) {
        glGenTextures(1, &tk_light.tex);
        glBindTexture(GL_TEXTURE_2D, tk_light.tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, 0x8814 /* RGBA32F */, TK_LIGHT_ROW,
                     TK_LIGHT_ROWS, 0, GL_RGBA, GL_FLOAT, NULL);
    } else glBindTexture(GL_TEXTURE_2D, tk_light.tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, TK_LIGHT_ROW, scene.rows,
                    GL_RGBA, GL_FLOAT, scene.texels);
    tk_light.source = tk_light.page;
    tk_light.focal = focal;
    tk_light.split = scene.fighter_end;
    tk_light.end = scene.scene_end;
}

#endif
