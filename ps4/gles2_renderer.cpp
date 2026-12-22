// GoldenNote - OpenGL ES 2.0 (Piglet) implementation of RenderBackend for PS4.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gles2_renderer.hpp"

#include "graphics_plan.hpp"
#include "platform/ps5/system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>

namespace hui::ps4
{

namespace
{

constexpr int kGlassWidth = 480;
constexpr int kGlassHeight = 270;
// 16384 quads * 4 vertices = 65536 (fits in GL_UNSIGNED_SHORT indices).
constexpr std::size_t kMaxQuadsPerBatch = 16000;

constexpr const char *kQuadVertex = R"(
attribute vec2 a_corner;
attribute vec4 a_rect;
attribute vec4 a_top;
attribute vec4 a_bottom;
attribute vec4 a_border;
attribute vec4 a_params;
attribute vec4 a_extra;
uniform vec4 u_viewport;
uniform vec2 u_surface;
varying vec4 v_local_virt;
varying vec4 v_uv_half;
varying vec4 v_top;
varying vec4 v_bottom;
varying vec4 v_border;
varying vec4 v_params;
varying vec4 v_extra;
varying float v_t;
void main()
{
    int shape = int(a_params.w + 0.5);
    vec2 size = a_rect.zw;
    float pad = (shape == 1 || shape == 3) ? 0.0 : a_params.z + 1.0 / u_viewport.x;
    vec2 local = mix(vec2(-pad), size + vec2(pad), a_corner);
    vec2 centred = local - 0.5 * size;
    vec2 virt = a_rect.xy + local;
    bool box = (shape == 0 || shape == 2 || shape == 5);
    if (box && a_extra.x != 0.0)
    {
        float c = cos(a_extra.x);
        float s = sin(a_extra.x);
        virt = a_rect.xy + 0.5 * size + vec2(c * centred.x - s * centred.y,
                                             s * centred.x + c * centred.y);
    }
    v_local_virt = vec4(centred, virt);
    v_uv_half = vec4(mix(a_extra.xy, a_extra.zw, a_corner), 0.5 * size);
    v_t = (shape == 0 && a_extra.y > 0.5) ? clamp(local.x / max(size.x, 1e-3), 0.0, 1.0)
                                          : clamp(local.y / max(size.y, 1e-3), 0.0, 1.0);
    v_top = a_top;
    v_bottom = a_bottom;
    v_border = a_border;
    v_params = a_params;
    v_extra = a_extra;
    vec2 surface = virt * u_viewport.x + u_viewport.yz;
    vec2 ndc = surface / u_surface * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
}
)";

constexpr const char *kQuadFragment = R"(
precision highp float;
uniform vec4 u_viewport;
uniform sampler2D u_texture;
uniform sampler2D u_fonts[6];
uniform int u_nv12;
uniform sampler2D u_video_y;
uniform sampler2D u_video_uv;
uniform vec4 u_yuv;
varying vec4 v_local_virt;
varying vec4 v_uv_half;
varying vec4 v_top;
varying vec4 v_bottom;
varying vec4 v_border;
varying vec4 v_params;
varying vec4 v_extra;
varying float v_t;

float round_box(vec2 p, vec2 b, float r)
{
    vec2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float triangle_sdf(vec2 p, vec2 p0, vec2 p1, vec2 p2)
{
    vec2 e0 = p1 - p0, e1 = p2 - p1, e2 = p0 - p2;
    vec2 v0 = p - p0, v1 = p - p1, v2 = p - p2;
    vec2 q0 = v0 - e0 * clamp(dot(v0, e0) / dot(e0, e0), 0.0, 1.0);
    vec2 q1 = v1 - e1 * clamp(dot(v1, e1) / dot(e1, e1), 0.0, 1.0);
    vec2 q2 = v2 - e2 * clamp(dot(v2, e2) / dot(e2, e2), 0.0, 1.0);
    float s = sign(e0.x * e2.y - e0.y * e2.x);
    vec2 d = min(min(vec2(dot(q0, q0), s * (v0.x * e0.y - v0.y * e0.x)),
                     vec2(dot(q1, q1), s * (v1.x * e1.y - v1.y * e1.x))),
                 vec2(dot(q2, q2), s * (v2.x * e2.y - v2.y * e2.x)));
    return -sqrt(d.x) * sign(d.y);
}

float star5(vec2 p, float r, float rf)
{
    vec2 k1 = vec2(0.809016994375, -0.587785252292);
    vec2 k2 = vec2(-k1.x, k1.y);
    p.x = abs(p.x);
    p -= 2.0 * max(dot(k1, p), 0.0) * k1;
    p -= 2.0 * max(dot(k2, p), 0.0) * k2;
    p.x = abs(p.x);
    p.y -= r;
    vec2 ba = rf * vec2(-k1.y, k1.x) - vec2(0.0, 1.0);
    float h = clamp(dot(p, ba) / dot(ba, ba), 0.0, r);
    return length(p - ba * h) * sign(p.y * ba.x - p.x * ba.y);
}

void main()
{
    vec2 v_local = v_local_virt.xy;
    vec2 v_virtual = v_local_virt.zw;
    vec2 v_uv = v_uv_half.xy;
    vec2 v_half = v_uv_half.zw;
    float px = 1.0 / u_viewport.x;
    int shape = int(v_params.w + 0.5);
    vec4 fill = mix(v_top, v_bottom, v_t);
    vec4 color;
    if (shape == 0)
    {
        float radius = min(v_params.x, min(v_half.x, v_half.y));
        float d = round_box(v_local, v_half, radius);
        color = fill;
        if (v_params.y > 0.0)
        {
            float inner = clamp(0.5 - (d + v_params.y) / px, 0.0, 1.0);
            color = mix(v_border, fill, inner);
        }
        color.a *= clamp(0.5 - d / px, 0.0, 1.0);
    }
    else if (shape == 1)
    {
        int slot = int(v_params.z + 0.5);
        float sdf;
        if (slot == 1)
            sdf = texture2D(u_fonts[0], v_uv).r;
        else if (slot == 2)
            sdf = texture2D(u_fonts[1], v_uv).r;
        else if (slot == 3)
            sdf = texture2D(u_fonts[2], v_uv).r;
        else if (slot == 4)
            sdf = texture2D(u_fonts[3], v_uv).r;
        else if (slot == 5)
            sdf = texture2D(u_fonts[4], v_uv).r;
        else if (slot == 6)
            sdf = texture2D(u_fonts[5], v_uv).r;
        else
            sdf = texture2D(u_texture, v_uv).r;
        float distance = (sdf - 0.5) * 2.0 * v_params.x;
        color = vec4(fill.rgb, fill.a * clamp(distance / px + 0.5, 0.0, 1.0));
    }
    else if (shape == 2)
    {
        float radius = min(v_params.x, min(v_half.x, v_half.y));
        float d = round_box(v_local, v_half, radius);
        color = vec4(fill.rgb, fill.a * (1.0 - smoothstep(-v_params.z, v_params.z, d)));
    }
    else if (shape == 3)
    {
        if (u_nv12 != 0)
        {
            float y = (texture2D(u_video_y, v_uv).r - u_yuv.x) * u_yuv.y;
            vec2 uv_raw = texture2D(u_video_uv, v_uv).ra;
            vec2 uv = (uv_raw - vec2(128.0 / 255.0)) * u_yuv.z;
            vec3 rgb;
            if (u_yuv.w > 0.5)
                rgb = vec3(y + 1.5748 * uv.y, y - 0.187324 * uv.x - 0.468124 * uv.y,
                           y + 1.8556 * uv.x);
            else
                rgb = vec3(y + 1.402 * uv.y, y - 0.344136 * uv.x - 0.714136 * uv.y,
                           y + 1.772 * uv.x);
            color = vec4(clamp(rgb, 0.0, 1.0), 1.0) * fill;
        }
        else
        {
            color = texture2D(u_texture, v_uv) * fill;
        }
        if (v_params.x > 0.0)
        {
            float radius = min(v_params.x, min(v_half.x, v_half.y));
            color.a *= clamp(0.5 - round_box(v_local, v_half, radius) / px, 0.0, 1.0);
        }
    }
    else if (shape == 4)
    {
        vec2 pa = v_virtual - v_extra.xy;
        vec2 ba = v_extra.zw - v_extra.xy;
        float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
        float d = length(pa - ba * h) - 0.5 * v_params.y;
        color = vec4(fill.rgb, fill.a * clamp(0.5 - d / px, 0.0, 1.0));
    }
    else if (shape == 8)
    {
        float cut = min(v_params.x, min(v_half.x, v_half.y));
        vec2 q = abs(v_local) - v_half;
        float box = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0);
        float d = max(box, (q.x + q.y + cut) * 0.70710678);
        color = fill;
        if (v_params.y > 0.0)
        {
            float inner = clamp(0.5 - (d + v_params.y) / px, 0.0, 1.0);
            color = mix(v_border, fill, inner);
        }
        color.a *= clamp(0.5 - d / px, 0.0, 1.0);
    }
    else if (shape == 7)
    {
        float rb = 0.5 * v_params.y;
        float ra = min(v_half.x, v_half.y) - rb;
        float half_sweep = 0.5 * v_extra.x;
        float mid = v_params.x + half_sweep;
        float cm = cos(mid);
        float sm = sin(mid);
        vec2 p = vec2(v_local.x, -v_local.y);
        p = vec2(abs(p.x * cm - p.y * sm), p.x * sm + p.y * cm);
        vec2 sc = vec2(sin(half_sweep), cos(half_sweep));
        float ring = abs(length(p) - ra);
        float d;
        if (v_extra.y > 0.5)
            d = max(ring - rb, p.x * sc.y - p.y * sc.x);
        else
            d = ((sc.y * p.x > sc.x * p.y) ? length(p - sc * ra) : ring) - rb;
        color = vec4(fill.rgb, fill.a * clamp(0.5 - d / px, 0.0, 1.0));
    }
    else if (shape == 6)
    {
        vec2 p = vec2(v_local.x, -v_local.y);
        float d = star5(p, min(v_half.x, v_half.y), 0.45);
        if (v_params.y > 0.0)
            d = abs(d + 0.5 * v_params.y) - 0.5 * v_params.y;
        color = vec4(fill.rgb, fill.a * clamp(0.5 - d / px, 0.0, 1.0));
    }
    else
    {
        float d = triangle_sdf(v_local, vec2(0.0, -v_half.y), vec2(-v_half.x, v_half.y),
                               vec2(v_half.x, v_half.y));
        if (v_params.y > 0.0)
            d = abs(d + 0.5 * v_params.y) - 0.5 * v_params.y;
        color = vec4(fill.rgb, fill.a * clamp(0.5 - d / px, 0.0, 1.0));
    }
    if (color.a <= 0.0)
        discard;
    gl_FragColor = color;
}
)";

constexpr const char *kMeshVertex = R"(
attribute vec2 a_position;
attribute vec4 a_color;
uniform vec4 u_viewport;
uniform vec2 u_surface;
varying vec4 v_color;
void main()
{
    vec2 surface = a_position * u_viewport.x + u_viewport.yz;
    vec2 ndc = surface / u_surface * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
    v_color = a_color;
}
)";

constexpr const char *kMeshFragment = R"(
precision highp float;
varying vec4 v_color;
void main()
{
    gl_FragColor = v_color;
}
)";

constexpr const char *kFullscreenVertex = R"(
attribute vec2 a_pos;
varying vec2 v_uv;
void main()
{
    v_uv = a_pos * 0.5 + 0.5;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)";

// Only what the game draws (BackdropMode::bokeh = 6) plus a plain gradient fallback for any
// other mode. Keeping the fragment shader small avoids the recursive crash inside Sony's
// libSceShaccVSH compiler on the full 13-mode uber-shader.
constexpr const char *kBackdropFragment = R"(
precision highp float;
uniform vec2 u_resolution;
uniform float u_time;
uniform int u_mode;
uniform vec4 u_colors[4];
uniform float u_opacity;

float hash(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

void main()
{
    vec2 uv = vec2(gl_FragCoord.x / u_resolution.x, 1.0 - gl_FragCoord.y / u_resolution.y);
    vec3 col = mix(u_colors[0].rgb, u_colors[1].rgb, uv.y);
    if (u_mode == 6)
    {
        float aspect = u_resolution.x / u_resolution.y;
        vec2 p = vec2(uv.x * aspect, uv.y);
        for (int i = 0; i < 16; ++i)
        {
            float fi = float(i);
            float h1 = hash(vec2(fi, 1.3));
            float h2 = hash(vec2(fi, 7.9));
            float h3 = hash(vec2(fi, 13.1));
            vec2 c = vec2(h1 * aspect + 0.05 * sin(u_time * 0.2 + fi),
                          fract(h2 - u_time * (0.01 + 0.02 * h3)) * 1.3 - 0.15);
            float r = 0.05 + 0.13 * h3;
            col += mix(u_colors[2].rgb, u_colors[3].rgb, h1) *
                   smoothstep(r, r * 0.75, length(p - c)) * (0.05 + 0.07 * h2);
        }
    }
    col += (hash(gl_FragCoord.xy + fract(u_time) * 61.0) - 0.5) / 255.0;
    gl_FragColor = vec4(col, u_opacity);
}
)";

constexpr const char *kBlurFragment = R"(
precision highp float;
uniform sampler2D u_texture;
uniform vec2 u_step;
varying vec2 v_uv;
void main()
{
    vec4 c = texture2D(u_texture, v_uv) * 0.227027;
    c += (texture2D(u_texture, v_uv + u_step * 1.384615) +
          texture2D(u_texture, v_uv - u_step * 1.384615)) * 0.316216;
    c += (texture2D(u_texture, v_uv + u_step * 3.230769) +
          texture2D(u_texture, v_uv - u_step * 3.230769)) * 0.070270;
    gl_FragColor = vec4(c.rgb, 1.0);
}
)";

void compute_viewport(int width, int height, float *scale, float *ox, float *oy)
{
    const float sx = static_cast<float>(width) / gfx::kVirtualWidth;
    const float sy = static_cast<float>(height) / gfx::kVirtualHeight;
    *scale = std::min(sx, sy);
    *ox = (static_cast<float>(width) - gfx::kVirtualWidth * (*scale)) * 0.5f;
    *oy = (static_cast<float>(height) - gfx::kVirtualHeight * (*scale)) * 0.5f;
}

void log_link_error(const char *label, GLuint program)
{
    char info[512] = {};
    glGetProgramInfoLog(program, sizeof(info), nullptr, info);
    sys::log("[PS4]    FAILED: linking %s: %s", label, info);
}

std::vector<std::string> read_skip_file(const char *path)
{
    if (path == nullptr || *path == '\0')
        return {};
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0)
        return {};
    char buf[512];
    std::string text;
    for (;;)
    {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0)
            break;
        text.append(buf, static_cast<std::size_t>(n));
        if (text.size() >= 4096)
            break;
    }
    ::close(fd);
    return parse_shader_skip(text);
}

void write_skip_file(const char *path, const std::vector<std::string> &names)
{
    if (path == nullptr || *path == '\0')
        return;
    if (names.empty())
    {
        (void)::unlink(path);
        return;
    }
    const std::string text = format_shader_skip(names);
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return;
    std::size_t done = 0;
    while (done < text.size())
    {
        const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
        if (n <= 0)
            break;
        done += static_cast<std::size_t>(n);
    }
    (void)::fsync(fd);
    ::close(fd);
}

} // namespace

Gles2Renderer::~Gles2Renderer()
{
    release();
}

GLuint Gles2Renderer::compile_shader(const char *label, GLenum stage, const char *source)
{
    // The console's compiler takes 110 to 260 ms for a program, and could crash in one of them.
    const char *const kind = stage == GL_VERTEX_SHADER ? "vs" : "fs";
    sys::log("[PS4] -> shader %s (%s)", label, kind);
    const std::int64_t from = sys::monotonic_us();
    GLuint shader = glCreateShader(stage);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_TRUE)
    {
        sys::log("[PS4]    ok: %s (%s), %d ms", label, kind,
                 static_cast<int>((sys::monotonic_us() - from) / 1000));
        return shader;
    }
    char info[512] = {};
    glGetShaderInfoLog(shader, sizeof(info), nullptr, info);
    sys::log("[PS4]    FAILED: shader %s (%s): %s", label, kind, info);
    glDeleteShader(shader);
    return 0;
}

GLuint Gles2Renderer::link_program(const char *label, GLuint vs, GLuint fs)
{
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    return prog;
}

bool Gles2Renderer::init_quad_program()
{
    GLuint vs = compile_shader("quad", GL_VERTEX_SHADER, kQuadVertex);
    GLuint fs = vs ? compile_shader("quad", GL_FRAGMENT_SHADER, kQuadFragment) : 0;
    if (!fs)
    {
        if (vs)
            glDeleteShader(vs);
        return false;
    }
    quad_prog_ = link_program("quad", vs, fs);
    glBindAttribLocation(quad_prog_, 0, "a_corner");
    glBindAttribLocation(quad_prog_, 1, "a_rect");
    glBindAttribLocation(quad_prog_, 2, "a_top");
    glBindAttribLocation(quad_prog_, 3, "a_bottom");
    glBindAttribLocation(quad_prog_, 4, "a_border");
    glBindAttribLocation(quad_prog_, 5, "a_params");
    glBindAttribLocation(quad_prog_, 6, "a_extra");
    glLinkProgram(quad_prog_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(quad_prog_, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE)
    {
        log_link_error("quad", quad_prog_);
        glDeleteProgram(quad_prog_);
        quad_prog_ = 0;
        return false;
    }
    quad_u_viewport_ = glGetUniformLocation(quad_prog_, "u_viewport");
    quad_u_surface_ = glGetUniformLocation(quad_prog_, "u_surface");
    quad_u_texture_ = glGetUniformLocation(quad_prog_, "u_texture");
    for (std::size_t i = 0; i < gfx::kFontSlots; ++i)
    {
        char name[32];
        std::snprintf(name, sizeof(name), "u_fonts[%zu]", i);
        quad_u_fonts_[i] = glGetUniformLocation(quad_prog_, name);
    }
    quad_u_nv12_ = glGetUniformLocation(quad_prog_, "u_nv12");
    quad_u_video_y_ = glGetUniformLocation(quad_prog_, "u_video_y");
    quad_u_video_uv_ = glGetUniformLocation(quad_prog_, "u_video_uv");
    quad_u_yuv_ = glGetUniformLocation(quad_prog_, "u_yuv");

    glUseProgram(quad_prog_);
    glUniform1i(quad_u_texture_, 0);
    for (std::size_t i = 0; i < gfx::kFontSlots; ++i)
        glUniform1i(quad_u_fonts_[i], static_cast<GLint>(1 + i));
    glUniform1i(quad_u_video_y_, 7);
    glUniform1i(quad_u_video_uv_, 8);
    glUseProgram(0);
    return true;
}

bool Gles2Renderer::init_mesh_program()
{
    GLuint vs = compile_shader("mesh", GL_VERTEX_SHADER, kMeshVertex);
    GLuint fs = vs ? compile_shader("mesh", GL_FRAGMENT_SHADER, kMeshFragment) : 0;
    if (!fs)
    {
        if (vs)
            glDeleteShader(vs);
        return false;
    }
    mesh_prog_ = link_program("mesh", vs, fs);
    glBindAttribLocation(mesh_prog_, 0, "a_position");
    glBindAttribLocation(mesh_prog_, 1, "a_color");
    glLinkProgram(mesh_prog_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(mesh_prog_, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE)
    {
        log_link_error("mesh", mesh_prog_);
        glDeleteProgram(mesh_prog_);
        mesh_prog_ = 0;
        return false;
    }
    mesh_u_viewport_ = glGetUniformLocation(mesh_prog_, "u_viewport");
    mesh_u_surface_ = glGetUniformLocation(mesh_prog_, "u_surface");
    return true;
}

bool Gles2Renderer::init_backdrop_program()
{
    GLuint vs = compile_shader("backdrop", GL_VERTEX_SHADER, kFullscreenVertex);
    GLuint fs = vs ? compile_shader("backdrop", GL_FRAGMENT_SHADER, kBackdropFragment) : 0;
    if (!fs)
    {
        if (vs)
            glDeleteShader(vs);
        return false;
    }
    backdrop_prog_ = link_program("backdrop", vs, fs);
    glBindAttribLocation(backdrop_prog_, 0, "a_pos");
    glLinkProgram(backdrop_prog_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(backdrop_prog_, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE)
    {
        log_link_error("backdrop", backdrop_prog_);
        glDeleteProgram(backdrop_prog_);
        backdrop_prog_ = 0;
        return false;
    }
    backdrop_u_resolution_ = glGetUniformLocation(backdrop_prog_, "u_resolution");
    backdrop_u_time_ = glGetUniformLocation(backdrop_prog_, "u_time");
    backdrop_u_mode_ = glGetUniformLocation(backdrop_prog_, "u_mode");
    backdrop_u_colors_ = glGetUniformLocation(backdrop_prog_, "u_colors");
    backdrop_u_opacity_ = glGetUniformLocation(backdrop_prog_, "u_opacity");
    return true;
}

bool Gles2Renderer::init_blur_program()
{
    GLuint vs = compile_shader("blur", GL_VERTEX_SHADER, kFullscreenVertex);
    GLuint fs = vs ? compile_shader("blur", GL_FRAGMENT_SHADER, kBlurFragment) : 0;
    if (!fs)
    {
        if (vs)
            glDeleteShader(vs);
        return false;
    }
    blur_prog_ = link_program("blur", vs, fs);
    glBindAttribLocation(blur_prog_, 0, "a_pos");
    glLinkProgram(blur_prog_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = GL_FALSE;
    glGetProgramiv(blur_prog_, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE)
    {
        log_link_error("blur", blur_prog_);
        glDeleteProgram(blur_prog_);
        blur_prog_ = 0;
        return false;
    }
    blur_u_texture_ = glGetUniformLocation(blur_prog_, "u_texture");
    blur_u_step_ = glGetUniformLocation(blur_prog_, "u_step");
    return true;
}

bool Gles2Renderer::init_glass_targets()
{
    glGenFramebuffers(2, glass_fbo_);
    glGenTextures(2, glass_tex_);
    for (int i = 0; i < 2; ++i)
    {
        glBindTexture(GL_TEXTURE_2D, glass_tex_[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kGlassWidth, kGlassHeight, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, glass_fbo_[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, glass_tex_[i],
                               0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            sys::log("[PS4] glass FBO %d incomplete", i);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            return false;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}

bool Gles2Renderer::init(const char *shader_skip_path)
{
    // Only quad and mesh are required; backdrop and blur are optional and degrade cleanly.
    if (!init_quad_program() || !init_mesh_program())
        return false;

    std::vector<std::string> skipped = read_skip_file(shader_skip_path);
    auto try_optional = [&](const char *name, auto fn) -> bool
    {
        if (std::find(skipped.begin(), skipped.end(), name) != skipped.end())
        {
            sys::log("[PS4] skipping optional shader %s (listed in %s; delete that file to try "
                     "again)",
                     name, shader_skip_path != nullptr ? shader_skip_path : "(none)");
            return false;
        }
        // Record the shader before invoking the compiler: a crash inside libSceShaccVSH leaves
        // this marker on disk so the next start skips it automatically.
        if (shader_skip_path != nullptr && *shader_skip_path != '\0')
        {
            std::vector<std::string> pending = skipped;
            pending.emplace_back(name);
            write_skip_file(shader_skip_path, pending);
        }
        const bool ok = fn();
        // Compiler returned without crashing: restore the previous skip list.
        if (shader_skip_path != nullptr && *shader_skip_path != '\0')
            write_skip_file(shader_skip_path, skipped);
        if (!ok)
            sys::log("[PS4] optional shader %s failed; continuing without it", name);
        return ok;
    };

    (void)try_optional("backdrop", [this] { return init_backdrop_program(); });
    if (try_optional("blur", [this] { return init_blur_program(); }))
    {
        if (!init_glass_targets())
        {
            sys::log("[PS4] glass render targets failed; continuing without glass blur");
            glDeleteProgram(blur_prog_);
            blur_prog_ = 0;
        }
    }

    glGenBuffers(1, &quad_vbo_);
    glGenBuffers(1, &quad_ibo_);
    glGenBuffers(1, &mesh_vbo_);
    glGenBuffers(1, &fullscreen_vbo_);

    static constexpr float kQuadPos[8] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    glBindBuffer(GL_ARRAY_BUFFER, fullscreen_vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuadPos), kQuadPos, GL_STATIC_DRAW);

    quad_indices_.resize(kMaxQuadsPerBatch * 6);
    for (std::size_t q = 0; q < kMaxQuadsPerBatch; ++q)
    {
        const std::uint16_t base = static_cast<std::uint16_t>(q * 4);
        quad_indices_[q * 6 + 0] = base + 0;
        quad_indices_[q * 6 + 1] = base + 1;
        quad_indices_[q * 6 + 2] = base + 2;
        quad_indices_[q * 6 + 3] = base + 1;
        quad_indices_[q * 6 + 4] = base + 3;
        quad_indices_[q * 6 + 5] = base + 2;
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_ibo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(quad_indices_.size() * sizeof(std::uint16_t)),
                 quad_indices_.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
}

void Gles2Renderer::release()
{
    clear_video();
    for (GLuint &t : font_textures_)
    {
        if (t != 0)
            glDeleteTextures(1, &t);
        t = 0;
    }
    next_font_slot_ = 0;
    if (glass_fbo_[0] || glass_fbo_[1])
        glDeleteFramebuffers(2, glass_fbo_);
    if (glass_tex_[0] || glass_tex_[1])
        glDeleteTextures(2, glass_tex_);
    glass_fbo_[0] = glass_fbo_[1] = glass_tex_[0] = glass_tex_[1] = 0;
    if (quad_vbo_)
        glDeleteBuffers(1, &quad_vbo_);
    if (quad_ibo_)
        glDeleteBuffers(1, &quad_ibo_);
    if (mesh_vbo_)
        glDeleteBuffers(1, &mesh_vbo_);
    if (fullscreen_vbo_)
        glDeleteBuffers(1, &fullscreen_vbo_);
    quad_vbo_ = quad_ibo_ = mesh_vbo_ = fullscreen_vbo_ = 0;
    if (quad_prog_)
        glDeleteProgram(quad_prog_);
    if (mesh_prog_)
        glDeleteProgram(mesh_prog_);
    if (backdrop_prog_)
        glDeleteProgram(backdrop_prog_);
    if (blur_prog_)
        glDeleteProgram(blur_prog_);
    quad_prog_ = mesh_prog_ = backdrop_prog_ = blur_prog_ = 0;
}

std::uint32_t Gles2Renderer::create_font_texture(const gfx::Font &font)
{
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, font.atlas_width(), font.atlas_height(), 0,
                 GL_LUMINANCE, GL_UNSIGNED_BYTE, font.atlas().data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (next_font_slot_ < gfx::kFontSlots)
    {
        const std::uint32_t slot = next_font_slot_++;
        font_textures_[slot] = tex;
        return gfx::kFontHandleBase | (slot + 1);
    }
    return tex;
}

std::uint32_t Gles2Renderer::create_texture(int width, int height, const std::uint8_t *rgba)
{
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}

void Gles2Renderer::update_texture(std::uint32_t texture, int width, int height,
                                   const std::uint8_t *rgba)
{
    if (texture == 0)
        return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

void Gles2Renderer::release_texture(std::uint32_t texture)
{
    if (texture == 0 || gfx::is_font_handle(texture))
        return;
    const GLuint name = texture;
    glDeleteTextures(1, &name);
}

std::uint32_t Gles2Renderer::set_video(const gfx::VideoPicture &picture)
{
    const bool nv12 = picture.nv12();
    if ((!nv12 && picture.rgba == nullptr) || picture.width <= 0 || picture.height <= 0)
        return 0;
    if (video_width_ != picture.width || video_height_ != picture.height || video_nv12_ != nv12)
        clear_video();

    const std::size_t idx = next_video_;
    VideoSlot &slot = video_slots_[idx];
    if (nv12)
    {
        const int w = picture.width;
        const int h = picture.height;
        const int cw = (w + 1) / 2;
        const int ch = (h + 1) / 2;
        const int pitch = picture.pitch > 0 ? picture.pitch : w;

        const bool create = (slot.y_tex == 0);
        if (create)
        {
            glGenTextures(1, &slot.y_tex);
            glGenTextures(1, &slot.uv_tex);
        }
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

        // Y plane
        const std::uint8_t *y_src = picture.y;
        if (pitch != w)
        {
            video_scratch_.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
            for (int r = 0; r < h; ++r)
                std::memcpy(video_scratch_.data() + static_cast<std::size_t>(r) * w,
                            picture.y + static_cast<std::size_t>(r) * pitch, w);
            y_src = video_scratch_.data();
        }
        glActiveTexture(GL_TEXTURE7);
        glBindTexture(GL_TEXTURE_2D, slot.y_tex);
        if (create)
        {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, w, h, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE,
                         y_src);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        else
        {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_LUMINANCE, GL_UNSIGNED_BYTE, y_src);
        }

        // UV interleaved plane
        const int uv_row = cw * 2;
        const std::uint8_t *uv_src = picture.uv;
        if (pitch != uv_row)
        {
            video_scratch_.resize(static_cast<std::size_t>(uv_row) * static_cast<std::size_t>(ch));
            for (int r = 0; r < ch; ++r)
                std::memcpy(video_scratch_.data() + static_cast<std::size_t>(r) * uv_row,
                            picture.uv + static_cast<std::size_t>(r) * pitch, uv_row);
            uv_src = video_scratch_.data();
        }
        glActiveTexture(GL_TEXTURE8);
        glBindTexture(GL_TEXTURE_2D, slot.uv_tex);
        if (create)
        {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA, cw, ch, 0, GL_LUMINANCE_ALPHA,
                         GL_UNSIGNED_BYTE, uv_src);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        else
        {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cw, ch, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE,
                            uv_src);
        }
        active_video_handle_ = slot.y_tex;
        active_video_slot_ = idx;
    }
    else
    {
        if (slot.rgba_tex == 0)
            slot.rgba_tex = create_texture(picture.width, picture.height, picture.rgba);
        else
            update_texture(slot.rgba_tex, picture.width, picture.height, picture.rgba);
        active_video_handle_ = slot.rgba_tex;
        active_video_slot_ = idx;
    }

    video_width_ = picture.width;
    video_height_ = picture.height;
    video_nv12_ = nv12;
    video_bt709_ = picture.bt709;
    video_full_range_ = picture.full_range;
    next_video_ = (next_video_ + 1) % video_slots_.size();
    return active_video_handle_;
}

void Gles2Renderer::clear_video()
{
    for (VideoSlot &s : video_slots_)
    {
        if (s.y_tex)
            glDeleteTextures(1, &s.y_tex);
        if (s.uv_tex)
            glDeleteTextures(1, &s.uv_tex);
        if (s.rgba_tex)
            glDeleteTextures(1, &s.rgba_tex);
        s = {};
    }
    video_width_ = video_height_ = 0;
    video_nv12_ = false;
    active_video_handle_ = 0;
    active_video_slot_ = 0;
}

void Gles2Renderer::begin()
{
    layers_.clear();
}

void Gles2Renderer::backdrop(const gfx::BackdropSpec &spec, float opacity)
{
    if (spec.mode == gfx::BackdropMode::none || opacity <= 0.0f)
        return;
    Layer layer;
    layer.kind = Layer::Kind::backdrop;
    layer.backdrop = spec;
    layer.opacity = opacity;
    layers_.push_back(layer);
}

void Gles2Renderer::draw(const gfx::DrawList &list)
{
    if (list.runs().empty())
        return;
    Layer layer;
    layer.kind = Layer::Kind::draw_list;
    layer.list = &list;
    layers_.push_back(layer);
}

void Gles2Renderer::glass()
{
    Layer layer;
    layer.kind = Layer::Kind::glass;
    layers_.push_back(layer);
}

void Gles2Renderer::render_backdrop(const gfx::BackdropSpec &spec, float opacity, int width,
                                    int height)
{
    const int mode = static_cast<int>(spec.mode);
    if (backdrop_prog_ == 0)
    {
        if (mode < 20 && opacity >= 1.0f)
        {
            glDisable(GL_SCISSOR_TEST);
            glClearColor(spec.colors[0].r, spec.colors[0].g, spec.colors[0].b, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        return;
    }

    int shader_mode = mode;
    if (spec.mode != gfx::BackdropMode::bokeh)
    {
        shader_mode = 0;
        const std::uint32_t bit =
            (mode >= 0 && mode < 32) ? (std::uint32_t{1} << mode) : std::uint32_t{0x80000000u};
        if ((logged_unknown_modes_ & bit) == 0)
        {
            logged_unknown_modes_ |= bit;
            sys::log("[PS4] backdrop mode %d is not built in; drawing a plain gradient", mode);
        }
    }

    glUseProgram(backdrop_prog_);
    glUniform2f(backdrop_u_resolution_, static_cast<float>(width), static_cast<float>(height));
    glUniform1f(backdrop_u_time_, spec.time);
    glUniform1i(backdrop_u_mode_, shader_mode);
    float colors[16];
    for (int i = 0; i < 4; ++i)
    {
        colors[i * 4 + 0] = spec.colors[i].r;
        colors[i * 4 + 1] = spec.colors[i].g;
        colors[i * 4 + 2] = spec.colors[i].b;
        colors[i * 4 + 3] = spec.colors[i].a;
    }
    glUniform4fv(backdrop_u_colors_, 4, colors);
    glUniform1f(backdrop_u_opacity_, opacity);

    const bool blend = opacity < 1.0f || static_cast<int>(spec.mode) >= 20;
    if (blend)
    {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    else
    {
        glDisable(GL_BLEND);
    }
    glDisable(GL_SCISSOR_TEST);
    glBindBuffer(GL_ARRAY_BUFFER, fullscreen_vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    ++last_draw_calls_;
}

void Gles2Renderer::render_list(const gfx::DrawList &list, int width, int height)
{
    float scale = 1.0f, ox = 0.0f, oy = 0.0f;
    compute_viewport(width, height, &scale, &ox, &oy);

    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    for (std::size_t i = 0; i < gfx::kFontSlots; ++i)
    {
        if (font_textures_[i] != 0)
        {
            glActiveTexture(static_cast<GLenum>(GL_TEXTURE1 + i));
            glBindTexture(GL_TEXTURE_2D, font_textures_[i]);
        }
    }

    const auto &instances = list.instances();
    const auto &mesh_verts = list.mesh_vertices();
    const float yuv_params[4] = {
        video_full_range_ ? 0.0f : 16.0f / 255.0f,
        video_full_range_ ? 1.0f : 255.0f / 219.0f,
        video_full_range_ ? 1.0f : 255.0f / 224.0f,
        video_bt709_ ? 1.0f : 0.0f,
    };

    for (const gfx::Run &run : list.runs())
    {
        if (run.count == 0)
            continue;
        if (run.clipped)
        {
            const int sx = static_cast<int>(std::floor(run.clip.x * scale + ox));
            const int sy = static_cast<int>(std::floor(run.clip.y * scale + oy));
            const int sw = static_cast<int>(std::ceil(run.clip.w * scale));
            const int sh = static_cast<int>(std::ceil(run.clip.h * scale));
            glEnable(GL_SCISSOR_TEST);
            glScissor(sx, height - sy - sh, std::max(0, sw), std::max(0, sh));
        }
        else
        {
            glDisable(GL_SCISSOR_TEST);
        }

        if (run.mesh)
        {
            glUseProgram(mesh_prog_);
            glUniform4f(mesh_u_viewport_, scale, ox, oy, 0.0f);
            glUniform2f(mesh_u_surface_, static_cast<float>(width), static_cast<float>(height));
            glBindBuffer(GL_ARRAY_BUFFER, mesh_vbo_);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(run.count * sizeof(gfx::MeshVertex)),
                         mesh_verts.data() + run.first, GL_STREAM_DRAW);
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(gfx::MeshVertex),
                                  reinterpret_cast<const void *>(0));
            glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(gfx::MeshVertex),
                                  reinterpret_cast<const void *>(2 * sizeof(float)));
            glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(run.count));
            glDisableVertexAttribArray(0);
            glDisableVertexAttribArray(1);
            ++last_draw_calls_;
            continue;
        }

        glUseProgram(quad_prog_);
        glUniform4f(quad_u_viewport_, scale, ox, oy, 0.0f);
        glUniform2f(quad_u_surface_, static_cast<float>(width), static_cast<float>(height));

        const bool is_nv12 = video_nv12_ && run.texture != 0 && run.texture == active_video_handle_;
        glUniform1i(quad_u_nv12_, is_nv12 ? 1 : 0);
        if (is_nv12)
        {
            const VideoSlot &slot = video_slots_[active_video_slot_];
            glActiveTexture(GL_TEXTURE7);
            glBindTexture(GL_TEXTURE_2D, slot.y_tex);
            glActiveTexture(GL_TEXTURE8);
            glBindTexture(GL_TEXTURE_2D, slot.uv_tex);
            glUniform4fv(quad_u_yuv_, 1, yuv_params);
        }
        else if (run.texture != 0 && !gfx::is_font_handle(run.texture))
        {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, run.texture);
        }

        std::size_t remaining = run.count;
        std::size_t offset = run.first;
        while (remaining > 0)
        {
            const std::size_t chunk = std::min(remaining, kMaxQuadsPerBatch);
            quad_vertices_.resize(chunk * 4);
            static constexpr float kCorners[4][2] = {
                {0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}};
            for (std::size_t i = 0; i < chunk; ++i)
            {
                const gfx::Instance &inst = instances[offset + i];
                for (int c = 0; c < 4; ++c)
                {
                    QuadVertex &v = quad_vertices_[i * 4 + c];
                    v.corner[0] = kCorners[c][0];
                    v.corner[1] = kCorners[c][1];
                    std::memcpy(v.rect, inst.rect, sizeof(v.rect));
                    std::memcpy(v.top, inst.color_top, sizeof(v.top));
                    std::memcpy(v.bottom, inst.color_bottom, sizeof(v.bottom));
                    std::memcpy(v.border, inst.border_color, sizeof(v.border));
                    std::memcpy(v.params, inst.params, sizeof(v.params));
                    std::memcpy(v.extra, inst.extra, sizeof(v.extra));
                }
            }

            glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(quad_vertices_.size() * sizeof(QuadVertex)),
                         quad_vertices_.data(), GL_STREAM_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_ibo_);

            const GLsizei stride = static_cast<GLsizei>(sizeof(QuadVertex));
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            glEnableVertexAttribArray(2);
            glEnableVertexAttribArray(3);
            glEnableVertexAttribArray(4);
            glEnableVertexAttribArray(5);
            glEnableVertexAttribArray(6);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride,
                                  reinterpret_cast<const void *>(offsetof(QuadVertex, corner)));
            glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride,
                                  reinterpret_cast<const void *>(offsetof(QuadVertex, rect)));
            glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride,
                                  reinterpret_cast<const void *>(offsetof(QuadVertex, top)));
            glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride,
                                  reinterpret_cast<const void *>(offsetof(QuadVertex, bottom)));
            glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, stride,
                                  reinterpret_cast<const void *>(offsetof(QuadVertex, border)));
            glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride,
                                  reinterpret_cast<const void *>(offsetof(QuadVertex, params)));
            glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, stride,
                                  reinterpret_cast<const void *>(offsetof(QuadVertex, extra)));

            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(chunk * 6), GL_UNSIGNED_SHORT,
                           nullptr);

            for (GLuint a = 0; a < 7; ++a)
                glDisableVertexAttribArray(a);

            ++last_draw_calls_;
            last_instances_ += chunk;
            offset += chunk;
            remaining -= chunk;
        }
    }
    glDisable(GL_SCISSOR_TEST);
}

void Gles2Renderer::render_glass(std::size_t up_to_layer)
{
    if (blur_prog_ == 0 || glass_fbo_[0] == 0 || glass_fbo_[1] == 0)
        return;
    // Replay earlier layers into glass_fbo_[0] at 480x270, then two-pass blur.
    glBindFramebuffer(GL_FRAMEBUFFER, glass_fbo_[0]);
    glViewport(0, 0, kGlassWidth, kGlassHeight);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    for (std::size_t i = 0; i < up_to_layer; ++i)
    {
        const Layer &layer = layers_[i];
        if (layer.kind == Layer::Kind::backdrop)
            render_backdrop(layer.backdrop, layer.opacity, kGlassWidth, kGlassHeight);
        else if (layer.kind == Layer::Kind::draw_list && layer.list)
            render_list(*layer.list, kGlassWidth, kGlassHeight);
    }

    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(blur_prog_);
    glUniform1i(blur_u_texture_, 0);
    glBindBuffer(GL_ARRAY_BUFFER, fullscreen_vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);

    // Horizontal pass: glass_tex_[0] -> glass_fbo_[1]
    glBindFramebuffer(GL_FRAMEBUFFER, glass_fbo_[1]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, glass_tex_[0]);
    glUniform2f(blur_u_step_, 1.0f / static_cast<float>(kGlassWidth), 0.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    // Vertical pass: glass_tex_[1] -> glass_fbo_[0]
    glBindFramebuffer(GL_FRAMEBUFFER, glass_fbo_[0]);
    glBindTexture(GL_TEXTURE_2D, glass_tex_[1]);
    glUniform2f(blur_u_step_, 0.0f, 1.0f / static_cast<float>(kGlassHeight));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    glDisableVertexAttribArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Gles2Renderer::present(int width, int height, GLuint target_fbo)
{
    last_draw_calls_ = 0;
    last_instances_ = 0;

    // Pre-pass any glass layers before drawing to the main target framebuffer.
    for (std::size_t i = 0; i < layers_.size(); ++i)
    {
        if (layers_[i].kind == Layer::Kind::glass)
            render_glass(i);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
    glViewport(0, 0, width, height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    for (const Layer &layer : layers_)
    {
        if (layer.kind == Layer::Kind::backdrop)
            render_backdrop(layer.backdrop, layer.opacity, width, height);
        else if (layer.kind == Layer::Kind::draw_list && layer.list)
            render_list(*layer.list, width, height);
    }
}

} // namespace hui::ps4
