/* HDR10 frames: the UI over the video, in PQ; see hdr_compose.h. */
#include "ui/hdr_compose.h"

#include <epoxy/gl.h>

#include "core/log.h"

typedef struct target {
    GLuint fbo, tex;
    int w, h;
} target;

static struct {
    target video, ui;
    GLuint prog, vao;
    GLint u_ref;
    bool failed; /* the program didn't build: no HDR10 frames this run */
} C;

static const char *vs_src = "#version 330 core\n"
                            "void main(){ vec2 c=vec2(float((gl_VertexID<<1)&2), float(gl_VertexID&2));\n"
                            "  gl_Position=vec4(c*2.0-1.0, 0.0, 1.0); }\n";

/* PQ (SMPTE ST 2084) both ways, as fractions of 10000 cd/m²; uRef is the
 * SDR white as such a fraction. */
static const char *fs_src =
    "#version 330 core\n"
    "uniform sampler2D uV; uniform sampler2D uU; uniform float uRef; out vec4 o;\n"
    "const float m1=0.1593017578125, m2=78.84375, c1=0.8359375, c2=18.8515625, c3=18.6875;\n"
    "vec3 pq_to_lin(vec3 e){ vec3 p=pow(clamp(e,0.0,1.0),vec3(1.0/m2));\n"
    "  return pow(max(p-c1,0.0)/(c2-c3*p),vec3(1.0/m1)); }\n"
    "vec3 lin_to_pq(vec3 y){ vec3 p=pow(clamp(y,0.0,1.0),vec3(m1));\n"
    "  return pow((c1+c2*p)/(1.0+c3*p),vec3(m2)); }\n"
    /* BT.709 to BT.2020 primaries (ITU-R BT.2087), on linear light;
     * GLSL matrices are column-major. */
    "const mat3 to2020=mat3(0.6274,0.0691,0.0164, 0.3293,0.9195,0.0880, 0.0433,0.0114,0.8956);\n"
    "vec3 ui_gamma(vec3 c){ return pow(max(to2020*pow(max(c,0.0),vec3(2.2)),0.0),vec3(1.0/2.2)); }\n"
    "void main(){ ivec2 p=ivec2(gl_FragCoord.xy);\n"
    "  vec4 u=texelFetch(uU,p,0); vec3 v=texelFetch(uV,p,0).rgb;\n"
    "  if(u.a<=0.0 && max(u.r,max(u.g,u.b))<=0.0){ o=vec4(v,1.0); return; }\n"
    "  vec3 g=pow(pq_to_lin(v)/uRef,vec3(1.0/2.2));\n"
    "  vec3 ug=u.a>0.0 ? ui_gamma(u.rgb/u.a)*u.a : ui_gamma(u.rgb);\n"
    "  vec3 m=ug+g*(1.0-u.a);\n"
    "  o=vec4(lin_to_pq(pow(max(m,0.0),vec3(2.2))*uRef),1.0); }\n";

static GLuint shader(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        BS_LOG_E("hdr", "the HDR compose shader didn't compile: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static bool program(void)
{
    if (C.prog || C.failed)
        return C.prog != 0;
    GLuint vs = shader(GL_VERTEX_SHADER, vs_src), fs = shader(GL_FRAGMENT_SHADER, fs_src);
    GLuint p = vs && fs ? glCreateProgram() : 0;
    if (p) {
        glAttachShader(p, vs);
        glAttachShader(p, fs);
        glLinkProgram(p);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            BS_LOG_E("hdr", "the HDR compose shader didn't link");
            glDeleteProgram(p);
            p = 0;
        }
    }
    if (vs)
        glDeleteShader(vs);
    if (fs)
        glDeleteShader(fs);
    if (!p) {
        C.failed = true;
        return false;
    }
    C.prog = p;
    C.u_ref = glGetUniformLocation(p, "uRef");
    glUseProgram(p);
    glUniform1i(glGetUniformLocation(p, "uV"), 0);
    glUniform1i(glGetUniformLocation(p, "uU"), 1);
    glGenVertexArrays(1, &C.vao);
    return true;
}

static void free_target(target *t)
{
    if (t->fbo)
        glDeleteFramebuffers(1, &t->fbo);
    if (t->tex)
        glDeleteTextures(1, &t->tex);
    *t = (target){0};
}

static GLuint ensure(target *t, int w, int h, GLenum format, const char *what)
{
    if (C.failed || !program())
        return 0;
    if (t->fbo && t->w == w && t->h == h)
        return t->fbo;
    free_target(t);
    glGenTextures(1, &t->tex);
    glBindTexture(GL_TEXTURE_2D, t->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, GL_RGBA,
                 format == GL_RGB10_A2 ? GL_UNSIGNED_INT_2_10_10_10_REV : GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        BS_LOG_E("hdr", "the HDR %s layer (%dx%d) couldn't be made (0x%x); HDR films go out as SDR", what, w, h,
                 status);
        free_target(t);
        C.failed = true;
        return 0;
    }
    t->w = w, t->h = h;
    return t->fbo;
}

unsigned bs_hdr_compose_video_target(int fb_w, int fb_h)
{
    return ensure(&C.video, fb_w, fb_h, GL_RGB10_A2, "video");
}

unsigned bs_hdr_compose_ui_target(int fb_w, int fb_h)
{
    GLuint fbo = ensure(&C.ui, fb_w, fb_h, GL_RGBA8, "UI");
    if (!fbo)
        return 0;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, fb_w, fb_h);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    return fbo;
}

void bs_hdr_compose_finish(int fb_w, int fb_h)
{
    if (!C.prog || !C.video.fbo || !C.ui.fbo)
        return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, fb_w, fb_h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glUseProgram(C.prog);
    glUniform1f(C.u_ref, BS_HDR_SDR_WHITE_NITS / 10000.0f);
    glBindVertexArray(C.vao);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, C.ui.tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, C.video.tex);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEnable(GL_BLEND);
}

void bs_hdr_compose_release(void)
{
    free_target(&C.video);
    free_target(&C.ui);
}
