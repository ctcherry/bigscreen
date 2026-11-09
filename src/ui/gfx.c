/* GL batch drawer; see gfx.h. Shader and SDF from the render-loop spike. */
#include "ui/gfx.h"

#include <epoxy/gl.h>
#include <math.h>
#include <stddef.h>

#include "core/util.h"

enum { MODE_RRECT = 0, MODE_GLYPH = 1, MODE_RING = 2, MODE_IMAGE = 3, MODE_SOFT = 4 };

typedef struct vtx {
    float x, y;         /* window pixels */
    float u, v;
    float r, g, b, a;   /* premultiplied */
    float lx, ly;       /* pixels from the shape's centre */
    float hx, hy;       /* half size in pixels */
    float rad, mode, width, glow; /* pixels */
} vtx;

#define MAX_VERTS (6 * 8192)

static struct {
    GLuint prog, vao, vbo;
    GLint u_screen;
    GLuint atlas;
    int atlas_size;
    GLuint bound; /* the texture the queued quads sample */
    vtx verts[MAX_VERTS];
    int nv;
    int fb_w, fb_h;
    bs_view view;
    float alpha;
} G;

static const char *vs_src =
    "#version 330 core\n"
    "layout(location=0) in vec2 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aCol;\n"
    "layout(location=3) in vec4 aLH; layout(location=4) in vec4 aRM;\n"
    "uniform vec2 uScreen;\n"
    "out vec2 vUV; out vec4 vCol; out vec2 vLocal; out vec2 vHalf; out vec4 vRM;\n"
    "void main(){ vUV=aUV; vCol=aCol; vLocal=aLH.xy; vHalf=aLH.zw; vRM=aRM;\n"
    "  gl_Position=vec4(aPos.x/uScreen.x*2.0-1.0, 1.0-aPos.y/uScreen.y*2.0, 0.0, 1.0); }\n";

static const char *fs_src =
    "#version 330 core\n"
    "in vec2 vUV; in vec4 vCol; in vec2 vLocal; in vec2 vHalf; in vec4 vRM;\n"
    "uniform sampler2D uTex; out vec4 o;\n"
    "float sdrr(vec2 p, vec2 b, float r){ vec2 q=abs(p)-b+vec2(r);\n"
    "  return length(max(q,0.0))+min(max(q.x,q.y),0.0)-r; }\n"
    "void main(){ int m=int(vRM.y+0.5);\n"
    "  if(m==1){ o=vCol*texture(uTex,vUV).r; return; }\n"
    "  float d=sdrr(vLocal,vHalf,vRM.x);\n"
    "  if(m==0){ o=vCol*clamp(0.5-d,0.0,1.0); return; }\n"
    /* Art: straight-alpha RGBA, premultiplied here, masked to the rounded rect. */
    "  if(m==3){ vec4 t=texture(uTex,vUV); o=vec4(t.rgb*t.a,t.a)*vCol*clamp(0.5-d,0.0,1.0); return; }\n"
    /* A soft-edged fill: full inside, fading over vRM.z either side of the edge. */
    "  if(m==4){ o=vCol*(1.0-smoothstep(-vRM.z,vRM.z,d)); return; }\n"
    "  float w=vRM.z; float ring=clamp(d+0.5,0.0,1.0)*clamp(w-d+0.5,0.0,1.0);\n"
    "  float gl=max(vRM.w,1.0);\n"
    /* Fades fully out by 3 glow widths, where the quad ends. */
    "  float g=(d>w)?exp(-(d-w)/gl)*0.55*(1.0-smoothstep(w+1.5*gl,w+3.0*gl,d)):0.0;\n"
    "  o=vCol*max(ring,g); }\n";

static GLuint compile(GLenum type, const char *src, char **error)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        *error = bs_xasprintf("the UI shader didn't compile: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

bool bs_gfx_init(char **error)
{
    GLuint vs = compile(GL_VERTEX_SHADER, vs_src, error);
    if (!vs)
        return false;
    GLuint fs = compile(GL_FRAGMENT_SHADER, fs_src, error);
    if (!fs) {
        glDeleteShader(vs);
        return false;
    }
    G.prog = glCreateProgram();
    glAttachShader(G.prog, vs);
    glAttachShader(G.prog, fs);
    glLinkProgram(G.prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(G.prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        *error = bs_xstrdup("the UI shader didn't link");
        return false;
    }
    glUseProgram(G.prog);
    glUniform1i(glGetUniformLocation(G.prog, "uTex"), 0);
    G.u_screen = glGetUniformLocation(G.prog, "uScreen");

    glGenVertexArrays(1, &G.vao);
    glBindVertexArray(G.vao);
    glGenBuffers(1, &G.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, G.vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof G.verts, NULL, GL_STREAM_DRAW);
    GLsizei st = sizeof(vtx);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, x));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, u));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, r));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, lx));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, rad));
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    G.alpha = 1;
    return true;
}

void bs_gfx_shutdown(void)
{
    if (G.vbo)
        glDeleteBuffers(1, &G.vbo);
    if (G.vao)
        glDeleteVertexArrays(1, &G.vao);
    if (G.prog)
        glDeleteProgram(G.prog);
    G.vbo = G.vao = G.prog = 0;
}

void bs_gfx_flush(void)
{
    if (!G.nv)
        return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, G.bound);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(vtx) * (size_t)G.nv), G.verts, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, G.nv);
    G.nv = 0;
}

static void begin(int fb_w, int fb_h, bs_view view)
{
    G.fb_w = fb_w;
    G.fb_h = fb_h;
    G.view = view;
    G.alpha = 1;
    G.nv = 0;
    glUseProgram(G.prog);
    glBindVertexArray(G.vao);
    glBindBuffer(GL_ARRAY_BUFFER, G.vbo);
    glUniform2f(G.u_screen, (float)fb_w, (float)fb_h);
    glViewport(0, 0, fb_w, fb_h);
    glDisable(GL_SCISSOR_TEST);
    /* libmpv's render may have left other state behind. */
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glActiveTexture(GL_TEXTURE0);
}

void bs_gfx_begin(int fb_w, int fb_h, bs_view view, bs_color clear)
{
    begin(fb_w, fb_h, view);
    glClearColor(clear.r, clear.g, clear.b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
}

void bs_gfx_begin_over(int fb_w, int fb_h, bs_view view) { begin(fb_w, fb_h, view); }

void bs_gfx_end(void)
{
    bs_gfx_flush();
    glDisable(GL_SCISSOR_TEST);
}

bs_view bs_gfx_view(void) { return G.view; }

void bs_gfx_set_alpha(float alpha) { G.alpha = alpha; }
float bs_gfx_alpha(void) { return G.alpha; }

void bs_gfx_clip(const bs_rect *r)
{
    bs_gfx_flush();
    if (!r) {
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    float s = G.view.scale;
    int x0 = (int)floorf(r->x * s + G.view.off_x), x1 = (int)ceilf((r->x + r->w) * s + G.view.off_x);
    int y0 = (int)floorf(r->y * s + G.view.off_y), y1 = (int)ceilf((r->y + r->h) * s + G.view.off_y);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x0, G.fb_h - y1, x1 - x0, y1 - y0); /* GL's origin is bottom-left */
}

static void push_quad_dir(float x0, float y0, float x1, float y1, float cx, float cy, float hx, float hy, float u0,
                          float v0, float u1, float v1, bs_color top, bs_color bottom, float rad, int mode, float width,
                          float glow, bool horizontal)
{
    if (G.nv + 6 > MAX_VERTS)
        bs_gfx_flush();
    float at = top.a * G.alpha, ab = bottom.a * G.alpha;
    vtx base = {.hx = hx, .hy = hy, .rad = rad, .mode = (float)mode, .width = width, .glow = glow};
    vtx c[4];
    for (int i = 0; i < 4; i++) {
        c[i] = base;
        bool right = i == 1 || i == 2, low = i >= 2;
        c[i].x = right ? x1 : x0;
        c[i].y = low ? y1 : y0;
        c[i].u = right ? u1 : u0;
        c[i].v = low ? v1 : v0;
        bool second = horizontal ? right : low; /* `bottom` is the right-hand colour when horizontal */
        bs_color col = second ? bottom : top;
        float a = second ? ab : at;
        c[i].r = col.r * a;
        c[i].g = col.g * a;
        c[i].b = col.b * a;
        c[i].a = a;
        c[i].lx = c[i].x - cx;
        c[i].ly = c[i].y - cy;
    }
    vtx *v = &G.verts[G.nv];
    v[0] = c[0], v[1] = c[1], v[2] = c[2], v[3] = c[0], v[4] = c[2], v[5] = c[3];
    G.nv += 6;
}

static void push_quad(float x0, float y0, float x1, float y1, float cx, float cy, float hx, float hy, float u0,
                      float v0, float u1, float v1, bs_color top, bs_color bottom, float rad, int mode, float width,
                      float glow)
{
    push_quad_dir(x0, y0, x1, y1, cx, cy, hx, hy, u0, v0, u1, v1, top, bottom, rad, mode, width, glow, false);
}

void bs_gfx_hgradient(bs_rect r, bs_color left, bs_color right)
{
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    /* One quad, interpolated across: no seams. A large "radius-0" box with
     * no anti-aliasing margin, since it's meant to butt against neighbours. */
    push_quad_dir(x0, y0, x0 + w, y0 + h, x0 + w / 2, y0 + h / 2, w / 2 + 2, h / 2 + 2, 0, 0, 0, 0, left, right, 0,
                  MODE_RRECT, 0, 0, true);
}

void bs_gfx_rrect(bs_rect r, float radius, bs_color top, bs_color bottom)
{
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    float m = 1; /* so the anti-aliased edge isn't cut off */
    push_quad(x0 - m, y0 - m, x0 + w + m, y0 + h + m, x0 + w / 2, y0 + h / 2, w / 2, h / 2, 0, 0, 0, 0, top, bottom,
              radius * s, MODE_RRECT, 0, 0);
}

void bs_gfx_line(float x0, float y0, float x1, float y1, float width, bs_color c)
{
    float s = G.view.scale;
    float ax = x0 * s + G.view.off_x, ay = y0 * s + G.view.off_y;
    float bx = x1 * s + G.view.off_x, by = y1 * s + G.view.off_y;
    float len = hypotf(bx - ax, by - ay);
    float dx = len > 0 ? (bx - ax) / len : 1, dy = len > 0 ? (by - ay) / len : 0;
    float w = width * s;
    float hx = len / 2 + w / 2, hy = w / 2; /* the capsule's half size */
    float mx = hx + 1, my = hy + 1;         /* so the anti-aliased edge isn't cut off */
    float cx = (ax + bx) / 2, cy = (ay + by) / 2;
    if (G.nv + 6 > MAX_VERTS)
        bs_gfx_flush();
    float a = c.a * G.alpha;
    vtx c4[4];
    for (int i = 0; i < 4; i++) {
        float sx = (i == 1 || i == 2) ? mx : -mx;
        float sy = i >= 2 ? my : -my;
        c4[i] = (vtx){.hx = hx, .hy = hy, .rad = hy, .mode = MODE_RRECT, .r = c.r * a, .g = c.g * a, .b = c.b * a, .a = a};
        c4[i].x = cx + dx * sx - dy * sy;
        c4[i].y = cy + dy * sx + dx * sy;
        c4[i].lx = sx;
        c4[i].ly = sy;
    }
    vtx *v = &G.verts[G.nv];
    v[0] = c4[0], v[1] = c4[1], v[2] = c4[2], v[3] = c4[0], v[4] = c4[2], v[5] = c4[3];
    G.nv += 6;
}

void bs_gfx_ring(bs_rect r, float radius, float width, float glow, bs_color c)
{
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    float m = (width + glow * 3) * s + 1;
    push_quad(x0 - m, y0 - m, x0 + w + m, y0 + h + m, x0 + w / 2, y0 + h / 2, w / 2, h / 2, 0, 0, 0, 0, c, c,
              radius * s, MODE_RING, width * s, glow * s);
}

void bs_gfx_soft_rect(bs_rect r, float radius, float soft, bs_color c)
{
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    float m = soft * s + 1;
    push_quad(x0 - m, y0 - m, x0 + w + m, y0 + h + m, x0 + w / 2, y0 + h / 2, w / 2, h / 2, 0, 0, 0, 0, c, c,
              radius * s, MODE_SOFT, soft * s, 0);
}

/* Queued quads all sample one texture; switching flushes them first. */
static void use_texture(GLuint texture)
{
    if (texture != G.bound) {
        bs_gfx_flush();
        G.bound = texture;
    }
}

void bs_gfx_set_atlas(unsigned texture, int atlas_size)
{
    if (texture != G.atlas && G.bound == G.atlas)
        bs_gfx_flush();
    G.atlas = texture;
    G.atlas_size = atlas_size;
}

void bs_gfx_glyph(float px, float py, float pw, float ph, float u0, float v0, float u1, float v1, bs_color c)
{
    use_texture(G.atlas);
    push_quad(px, py, px + pw, py + ph, 0, 0, 0, 0, u0, v0, u1, v1, c, c, 0, MODE_GLYPH, 0, 0);
}

void bs_gfx_image(bs_rect r, float radius, unsigned texture, float opacity)
{
    if (!texture || opacity <= 0)
        return;
    use_texture(texture);
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    /* No anti-aliasing margin here: it would stretch the texture's edge. */
    bs_color white = {1, 1, 1, opacity};
    push_quad(x0, y0, x0 + w, y0 + h, x0 + w / 2, y0 + h / 2, w / 2, h / 2, 0, 0, 1, 1, white, white, radius * s,
              MODE_IMAGE, 0, 0);
}
