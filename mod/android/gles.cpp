#include "gles.h"

#include <dlfcn.h>
#include <stddef.h>
#include <string.h>

#include "font.h"
#include "log.h"

namespace caramel {
namespace {

// GLES2 enums, spelled out so this file needs no GL headers at build time.
constexpr unsigned GL_VERTEX_SHADER = 0x8b31;
constexpr unsigned GL_FRAGMENT_SHADER = 0x8b30;
constexpr unsigned GL_COMPILE_STATUS = 0x8b81;
constexpr unsigned GL_LINK_STATUS = 0x8b82;
constexpr unsigned GL_TEXTURE_2D = 0x0de1;
constexpr unsigned GL_TEXTURE0 = 0x84c0;
constexpr unsigned GL_TEXTURE_MIN_FILTER = 0x2801;
constexpr unsigned GL_TEXTURE_MAG_FILTER = 0x2800;
constexpr unsigned GL_TEXTURE_WRAP_S = 0x2802;
constexpr unsigned GL_TEXTURE_WRAP_T = 0x2803;
constexpr unsigned GL_NEAREST = 0x2600;
constexpr unsigned GL_CLAMP_TO_EDGE = 0x812f;
constexpr unsigned GL_ALPHA = 0x1906;
constexpr unsigned GL_UNSIGNED_BYTE = 0x1401;
constexpr unsigned GL_FLOAT = 0x1406;
constexpr unsigned GL_TRIANGLES = 0x0004;
constexpr unsigned GL_BLEND = 0x0be2;
constexpr unsigned GL_DEPTH_TEST = 0x0b71;
constexpr unsigned GL_CULL_FACE = 0x0b44;
constexpr unsigned GL_SCISSOR_TEST = 0x0c11;
constexpr unsigned GL_SRC_ALPHA = 0x0302;
constexpr unsigned GL_ONE_MINUS_SRC_ALPHA = 0x0303;
constexpr unsigned GL_ARRAY_BUFFER = 0x8892;
constexpr unsigned GL_VIEWPORT = 0x0ba2;
constexpr unsigned GL_CURRENT_PROGRAM = 0x8b8d;
constexpr unsigned GL_ACTIVE_TEXTURE = 0x84e0;
constexpr unsigned GL_TEXTURE_BINDING_2D = 0x8069;
constexpr unsigned GL_ARRAY_BUFFER_BINDING = 0x8894;
constexpr unsigned GL_UNPACK_ALIGNMENT = 0x0cf5;
constexpr unsigned GL_VERTEX_ARRAY_BINDING = 0x85b5;

const char* const kVertexShader =
    "attribute vec2 aPos;\n"
    "attribute vec4 aColor;\n"
    "attribute vec2 aUV;\n"
    "uniform vec2 uViewport;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vUV;\n"
    "void main() {\n"
    "  vec2 ndc = vec2(aPos.x / uViewport.x * 2.0 - 1.0, 1.0 - aPos.y / uViewport.y * 2.0);\n"
    "  gl_Position = vec4(ndc, 0.0, 1.0);\n"
    "  vColor = aColor;\n"
    "  vUV = aUV;\n"
    "}\n";

const char* const kFragmentShader =
    "precision mediump float;\n"
    "varying vec4 vColor;\n"
    "varying vec2 vUV;\n"
    "uniform sampler2D uFont;\n"
    "uniform float uTextured;\n"
    "void main() {\n"
    "  float mask = mix(1.0, texture2D(uFont, vUV).a, uTextured);\n"
    "  gl_FragColor = vec4(vColor.rgb, vColor.a * mask);\n"
    "}\n";

/// The GLES2 entry points this renderer needs, resolved once.
struct Gl {
  unsigned (*create_shader)(unsigned);
  void (*shader_source)(unsigned, int, const char* const*, const int*);
  void (*compile_shader)(unsigned);
  void (*get_shader_iv)(unsigned, unsigned, int*);
  void (*get_shader_info_log)(unsigned, int, int*, char*);
  unsigned (*create_program)();
  void (*attach_shader)(unsigned, unsigned);
  void (*link_program)(unsigned);
  void (*get_program_iv)(unsigned, unsigned, int*);
  void (*get_program_info_log)(unsigned, int, int*, char*);
  void (*use_program)(unsigned);
  int (*get_attrib_location)(unsigned, const char*);
  int (*get_uniform_location)(unsigned, const char*);
  void (*uniform1i)(int, int);
  void (*uniform1f)(int, float);
  void (*uniform2f)(int, float, float);
  void (*enable_vertex_attrib_array)(unsigned);
  void (*disable_vertex_attrib_array)(unsigned);
  void (*vertex_attrib_pointer)(unsigned, int, unsigned, unsigned char, int, const void*);
  void (*gen_textures)(int, unsigned*);
  void (*bind_texture)(unsigned, unsigned);
  void (*tex_image_2d)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
  void (*tex_parameteri)(unsigned, unsigned, int);
  void (*pixel_storei)(unsigned, int);
  void (*active_texture)(unsigned);
  void (*draw_arrays)(unsigned, int, int);
  void (*enable)(unsigned);
  void (*disable)(unsigned);
  void (*blend_func)(unsigned, unsigned);
  void (*viewport)(int, int, int, int);
  void (*get_integrv)(unsigned, int*);
  void (*get_booleanv)(unsigned, unsigned char*);
  void (*bind_buffer)(unsigned, unsigned);
  void (*bind_vertex_array)(unsigned);
  void (*delete_program)(unsigned);
  void (*delete_textures)(int, const unsigned*);
};

Gl g_gl;
bool g_gl_loaded = false;

template <typename T>
bool resolve(void* library, const char* name, T* out) {
  void* symbol = dlsym(library, name);
  if (symbol == nullptr) {
    logf(Level::kError, "libGLESv2.so has no %s", name);
    return false;
  }
  *out = reinterpret_cast<T>(symbol);
  return true;
}

bool compile_shader(unsigned type, const char* source, unsigned* out) {
  const unsigned shader = g_gl.create_shader(type);
  g_gl.shader_source(shader, 1, &source, nullptr);
  g_gl.compile_shader(shader);
  int status = 0;
  g_gl.get_shader_iv(shader, GL_COMPILE_STATUS, &status);
  if (status == 0) {
    char log[512];
    int length = 0;
    g_gl.get_shader_info_log(shader, static_cast<int>(sizeof(log)), &length, log);
    logf(Level::kError, "shader compile failed: %s", log);
    return false;
  }
  *out = shader;
  return true;
}

void capture(GlState* state) {
  g_gl.get_integrv(GL_CURRENT_PROGRAM, &state->program);
  g_gl.get_integrv(GL_ARRAY_BUFFER_BINDING, &state->array_buffer);
  g_gl.get_integrv(GL_TEXTURE_BINDING_2D, &state->texture);
  g_gl.get_integrv(GL_ACTIVE_TEXTURE, &state->active_texture);
  g_gl.get_integrv(GL_UNPACK_ALIGNMENT, &state->unpack_alignment);
  g_gl.get_integrv(GL_VIEWPORT, state->viewport);
  // A VAO left bound is the one piece of state that silently breaks the game's
  // next draw on ES3, and ES2 drivers answer the query with an error, so it is
  // only asked for when the driver has the binding entry point.
  state->have_vertex_array = g_gl.bind_vertex_array != nullptr;
  if (state->have_vertex_array) {
    state->vertex_array = 0;
    g_gl.get_integrv(GL_VERTEX_ARRAY_BINDING, &state->vertex_array);
  }
  unsigned char flag = 0;
  g_gl.get_booleanv(GL_BLEND, &flag);
  state->blend = flag != 0;
  g_gl.get_booleanv(GL_DEPTH_TEST, &flag);
  state->depth_test = flag != 0;
  g_gl.get_booleanv(GL_CULL_FACE, &flag);
  state->cull_face = flag != 0;
  g_gl.get_booleanv(GL_SCISSOR_TEST, &flag);
  state->scissor = flag != 0;
}

void restore(const GlState& state) {
  const auto set_flag = [](unsigned key, bool wanted) {
    if (wanted) {
      g_gl.enable(key);
    } else {
      g_gl.disable(key);
    }
  };
  g_gl.viewport(state.viewport[0], state.viewport[1], state.viewport[2], state.viewport[3]);
  set_flag(GL_BLEND, state.blend);
  set_flag(GL_DEPTH_TEST, state.depth_test);
  set_flag(GL_CULL_FACE, state.cull_face);
  set_flag(GL_SCISSOR_TEST, state.scissor);
  g_gl.use_program(static_cast<unsigned>(state.program));
  g_gl.active_texture(static_cast<unsigned>(state.active_texture));
  g_gl.bind_texture(GL_TEXTURE_2D, static_cast<unsigned>(state.texture));
  if (g_gl.bind_buffer != nullptr) {
    g_gl.bind_buffer(GL_ARRAY_BUFFER, static_cast<unsigned>(state.array_buffer));
  }
  if (state.have_vertex_array && g_gl.bind_vertex_array != nullptr) {
    g_gl.bind_vertex_array(static_cast<unsigned>(state.vertex_array));
  }
  g_gl.pixel_storei(GL_UNPACK_ALIGNMENT, state.unpack_alignment);
}

// Deleting GL objects is only legal with a current context, so teardown is
// deferred to the next frame; until then the ids stay valid and nothing here
// calls into the driver with a zero id or a null array.
void release_if_pending(OverlayRenderer* renderer) {
  if (renderer->release_pending.load(std::memory_order_relaxed) == 0) {
    return;
  }
  renderer->release_pending.store(0, std::memory_order_relaxed);
  if (renderer->program != 0 && g_gl.delete_program != nullptr) {
    g_gl.delete_program(renderer->program);
  }
  if (renderer->atlas != 0 && g_gl.delete_textures != nullptr) {
    const unsigned atlas = renderer->atlas;
    g_gl.delete_textures(1, &atlas);
  }
  logf(Level::kInfo, "overlay released program %u and atlas %u", renderer->program,
       renderer->atlas);
  renderer->program = 0;
  renderer->atlas = 0;
  renderer->ready = false;
  renderer->failed = false;
}

bool ensure_program(OverlayRenderer* renderer) {
  if (renderer->ready) {
    return true;
  }
  if (renderer->failed) {
    return false;
  }
  unsigned vertex = 0;
  unsigned fragment = 0;
  if (!compile_shader(GL_VERTEX_SHADER, kVertexShader, &vertex) ||
      !compile_shader(GL_FRAGMENT_SHADER, kFragmentShader, &fragment)) {
    renderer->failed = true;
    return false;
  }
  renderer->program = g_gl.create_program();
  g_gl.attach_shader(renderer->program, vertex);
  g_gl.attach_shader(renderer->program, fragment);
  g_gl.link_program(renderer->program);
  int status = 0;
  g_gl.get_program_iv(renderer->program, GL_LINK_STATUS, &status);
  if (status == 0) {
    char log[512];
    int length = 0;
    g_gl.get_program_info_log(renderer->program, static_cast<int>(sizeof(log)), &length, log);
    logf(Level::kError, "program link failed: %s", log);
    renderer->failed = true;
    return false;
  }
  renderer->loc_viewport = g_gl.get_uniform_location(renderer->program, "uViewport");
  renderer->loc_font = g_gl.get_uniform_location(renderer->program, "uFont");
  renderer->loc_textured = g_gl.get_uniform_location(renderer->program, "uTextured");
  renderer->loc_pos = g_gl.get_attrib_location(renderer->program, "aPos");
  renderer->loc_color = g_gl.get_attrib_location(renderer->program, "aColor");
  renderer->loc_uv = g_gl.get_attrib_location(renderer->program, "aUV");
  // A location of -1 means the linker dropped the input. Cast to unsigned it is
  // 0xFFFFFFFF, which every driver rejects; refuse the program instead of
  // issuing a call that is invalid by construction.
  if (renderer->loc_viewport < 0 || renderer->loc_font < 0 || renderer->loc_textured < 0 ||
      renderer->loc_pos < 0 || renderer->loc_color < 0 || renderer->loc_uv < 0) {
    logf(Level::kError, "overlay program is missing inputs (viewport %d font %d textured %d "
                        "pos %d colour %d uv %d)",
         renderer->loc_viewport, renderer->loc_font, renderer->loc_textured, renderer->loc_pos,
         renderer->loc_color, renderer->loc_uv);
    renderer->failed = true;
    return false;
  }

  font_build_atlas(renderer->atlas_bytes, static_cast<int>(sizeof(renderer->atlas_bytes)));
  g_gl.gen_textures(1, &renderer->atlas);
  g_gl.bind_texture(GL_TEXTURE_2D, renderer->atlas);
  g_gl.pixel_storei(GL_UNPACK_ALIGNMENT, 1);
  g_gl.tex_image_2d(GL_TEXTURE_2D, 0, static_cast<int>(GL_ALPHA), kAtlasWidth, kAtlasHeight, 0,
                    GL_ALPHA, GL_UNSIGNED_BYTE, renderer->atlas_bytes);
  g_gl.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, static_cast<int>(GL_NEAREST));
  g_gl.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, static_cast<int>(GL_NEAREST));
  g_gl.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, static_cast<int>(GL_CLAMP_TO_EDGE));
  g_gl.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, static_cast<int>(GL_CLAMP_TO_EDGE));
  renderer->ready = true;
  logf(Level::kInfo, "overlay program %u and atlas %u are up", renderer->program, renderer->atlas);
  return true;
}

void submit(const OverlayRenderer& renderer, const Batch& batch, bool textured) {
  if (batch.count == 0) {
    return;
  }
  const int stride = static_cast<int>(sizeof(Vertex));
  // Client-side vertex arrays are only legal with no buffer bound: with the
  // game's VBO still bound, vertexAttribPointer reads the CPU pointer as an
  // offset into that buffer.
  if (g_gl.bind_buffer != nullptr) {
    g_gl.bind_buffer(GL_ARRAY_BUFFER, 0);
  }
  g_gl.uniform1f(renderer.loc_textured, textured ? 1.0f : 0.0f);
  const uint8_t* base = reinterpret_cast<const uint8_t*>(batch.data);
  g_gl.vertex_attrib_pointer(static_cast<unsigned>(renderer.loc_pos), 2, GL_FLOAT, 0, stride,
                             base + offsetof(Vertex, x));
  g_gl.vertex_attrib_pointer(static_cast<unsigned>(renderer.loc_color), 4, GL_FLOAT, 0, stride,
                             base + offsetof(Vertex, r));
  g_gl.vertex_attrib_pointer(static_cast<unsigned>(renderer.loc_uv), 2, GL_FLOAT, 0, stride,
                             base + offsetof(Vertex, u));
  g_gl.draw_arrays(GL_TRIANGLES, 0, batch.count);
}

}  // namespace

bool overlay_load(OverlayRenderer* renderer) {
  if (renderer == nullptr) {
    return false;
  }
  if (g_gl_loaded) {
    renderer->loaded = true;
    return true;
  }
  void* library = dlopen("libGLESv2.so", RTLD_NOW | RTLD_NOLOAD);
  if (library == nullptr) {
    library = dlopen("libGLESv2.so", RTLD_NOW);
  }
  if (library == nullptr) {
    logf(Level::kError, "libGLESv2.so is not loaded: the overlay cannot draw");
    return false;
  }
  bool ok = true;
  ok = resolve(library, "glCreateShader", &g_gl.create_shader) && ok;
  ok = resolve(library, "glShaderSource", &g_gl.shader_source) && ok;
  ok = resolve(library, "glCompileShader", &g_gl.compile_shader) && ok;
  ok = resolve(library, "glGetShaderiv", &g_gl.get_shader_iv) && ok;
  ok = resolve(library, "glGetShaderInfoLog", &g_gl.get_shader_info_log) && ok;
  ok = resolve(library, "glCreateProgram", &g_gl.create_program) && ok;
  ok = resolve(library, "glAttachShader", &g_gl.attach_shader) && ok;
  ok = resolve(library, "glLinkProgram", &g_gl.link_program) && ok;
  ok = resolve(library, "glGetProgramiv", &g_gl.get_program_iv) && ok;
  ok = resolve(library, "glGetProgramInfoLog", &g_gl.get_program_info_log) && ok;
  ok = resolve(library, "glUseProgram", &g_gl.use_program) && ok;
  ok = resolve(library, "glGetAttribLocation", &g_gl.get_attrib_location) && ok;
  ok = resolve(library, "glGetUniformLocation", &g_gl.get_uniform_location) && ok;
  ok = resolve(library, "glUniform1i", &g_gl.uniform1i) && ok;
  ok = resolve(library, "glUniform1f", &g_gl.uniform1f) && ok;
  ok = resolve(library, "glUniform2f", &g_gl.uniform2f) && ok;
  ok = resolve(library, "glEnableVertexAttribArray", &g_gl.enable_vertex_attrib_array) && ok;
  ok = resolve(library, "glDisableVertexAttribArray", &g_gl.disable_vertex_attrib_array) && ok;
  ok = resolve(library, "glVertexAttribPointer", &g_gl.vertex_attrib_pointer) && ok;
  ok = resolve(library, "glGenTextures", &g_gl.gen_textures) && ok;
  ok = resolve(library, "glBindTexture", &g_gl.bind_texture) && ok;
  ok = resolve(library, "glTexImage2D", &g_gl.tex_image_2d) && ok;
  ok = resolve(library, "glTexParameteri", &g_gl.tex_parameteri) && ok;
  ok = resolve(library, "glPixelStorei", &g_gl.pixel_storei) && ok;
  ok = resolve(library, "glActiveTexture", &g_gl.active_texture) && ok;
  ok = resolve(library, "glDrawArrays", &g_gl.draw_arrays) && ok;
  ok = resolve(library, "glEnable", &g_gl.enable) && ok;
  ok = resolve(library, "glDisable", &g_gl.disable) && ok;
  ok = resolve(library, "glBlendFunc", &g_gl.blend_func) && ok;
  ok = resolve(library, "glViewport", &g_gl.viewport) && ok;
  ok = resolve(library, "glGetIntegerv", &g_gl.get_integrv) && ok;
  ok = resolve(library, "glGetBooleanv", &g_gl.get_booleanv) && ok;
  // ES3 only; without it the overlay leaves the game's VAO bound, which is what
  // an ES2 driver had anyway.
  void* bind_buffer = dlsym(library, "glBindBuffer");
  g_gl.bind_buffer = reinterpret_cast<void (*)(unsigned, unsigned)>(bind_buffer);
  // ES3 only, and optional: ES2 has no vertex array objects to leak.
  void* bind_vertex_array = dlsym(library, "glBindVertexArray");
  g_gl.bind_vertex_array = reinterpret_cast<void (*)(unsigned)>(bind_vertex_array);
  if (!ok) {
    logf(Level::kError, "the GL driver is missing entry points the overlay needs");
    return false;
  }
  renderer->library = library;
  renderer->loaded = true;
  g_gl_loaded = true;
  logf(Level::kInfo, "resolved GLES2 from %p", library);
  return true;
}

bool overlay_surface_size(float* width, float* height) {
  if (!g_gl_loaded || width == nullptr || height == nullptr) {
    return false;
  }
  int viewport[4] = {0, 0, 0, 0};
  g_gl.get_integrv(GL_VIEWPORT, viewport);
  if (viewport[2] <= 0 || viewport[3] <= 0) {
    // Once, not once per frame: a 0x0 viewport means there is no GLES context
    // to measure - the Vulkan backend, or a frame before the surface exists -
    // and repeating that every frame would bury everything else in the log.
    static bool warned = false;
    if (!warned) {
      warned = true;
      logf(Level::kWarn,
           "GL_VIEWPORT is %dx%d: there is no GLES surface to measure (a Vulkan backend, or no "
           "current context). The overlay cannot draw until this is non-zero.",
           viewport[2], viewport[3]);
    }
    return false;
  }
  *width = static_cast<float>(viewport[2]);
  *height = static_cast<float>(viewport[3]);
  return true;
}

bool overlay_draw(OverlayRenderer* renderer, const Batch& solid_batch, const Batch& glyph_batch,
                  float width, float height) {
  if (renderer == nullptr || !renderer->loaded || width < 32 || height < 32) {
    return false;
  }
  release_if_pending(renderer);
  // Captured before `ensure_program`: building the program and uploading the
  // atlas bind and change state too, and it is the game's to get back.
  GlState saved{};
  capture(&saved);
  if (!ensure_program(renderer)) {
    restore(saved);
    return false;
  }
  g_gl.viewport(0, 0, static_cast<int>(width), static_cast<int>(height));
  g_gl.disable(GL_DEPTH_TEST);
  g_gl.disable(GL_CULL_FACE);
  g_gl.disable(GL_SCISSOR_TEST);
  g_gl.enable(GL_BLEND);
  g_gl.blend_func(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  g_gl.use_program(renderer->program);
  g_gl.uniform2f(renderer->loc_viewport, width, height);
  g_gl.active_texture(GL_TEXTURE0);
  g_gl.bind_texture(GL_TEXTURE_2D, renderer->atlas);
  g_gl.uniform1i(renderer->loc_font, 0);
  g_gl.enable_vertex_attrib_array(static_cast<unsigned>(renderer->loc_pos));
  g_gl.enable_vertex_attrib_array(static_cast<unsigned>(renderer->loc_color));
  g_gl.enable_vertex_attrib_array(static_cast<unsigned>(renderer->loc_uv));

  submit(*renderer, solid_batch, false);
  submit(*renderer, glyph_batch, true);

  g_gl.disable_vertex_attrib_array(static_cast<unsigned>(renderer->loc_pos));
  g_gl.disable_vertex_attrib_array(static_cast<unsigned>(renderer->loc_color));
  g_gl.disable_vertex_attrib_array(static_cast<unsigned>(renderer->loc_uv));
  restore(saved);
  renderer->frames += 1;
  return true;
}

void overlay_end(OverlayRenderer* renderer) {
  if (renderer == nullptr) {
    return;
  }
  renderer->release_pending.store(1, std::memory_order_relaxed);
  renderer->ready = false;
  logf(Level::kInfo, "overlay teardown requested; the next frame releases the GL objects");
}

}  // namespace caramel
