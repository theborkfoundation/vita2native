#ifndef VITA3K_SHADER_RECOMPILER_IFACE_C_H
#define VITA3K_SHADER_RECOMPILER_IFACE_C_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t guest_index;  /* GXM uniform buffer index (14 is the default buffer) */
    uint32_t host_index;   /* member index in the SSBO container (0 is default) */
    uint32_t offset;       /* byte offset in the SSBO container */
    uint32_t guest_size;   /* bytes the guest buffer occupies */
    uint32_t member_size;  /* bytes reserved in the container (16-byte aligned) */
} Vita3kUniformBufferLayout;

/* One GXP program parameter, as the recompiler sees it. Used by debug tracing. */
typedef struct {
    char name[64];
    uint32_t category;
    uint32_t type;
    uint32_t component_count;
    uint32_t container_index; /* GXM uniform buffer index, 14 is the default buffer */
    uint32_t resource_index;  /* float offset inside the container */
    uint32_t array_size;
} Vita3kProgramParameter;

bool convert_gxp_to_spirv_c(uint32_t **spirv, uint32_t *num_instr, const SceGxmProgram *program,
                            const char *shader_name, bool support_shader_interlock,
                            bool support_texture_barrier, bool direct_fragcolor, bool spirv_shader,
                            const SceGxmVertexAttribute *hint_attributes,
                            uint32_t num_hint_attributes, bool maskupdate, bool force_shader_debug,
                            bool (*dumper)(const char *ext, const char *dump));

bool convert_gxp_to_glsl_c(char **glsl, const SceGxmProgram *program, const char *shader_name,
                           bool support_shader_interlock, bool support_texture_barrier,
                           bool direct_fragcolor, bool spirv_shader,
                           const SceGxmVertexAttribute *hint_attributes,
                           uint32_t num_hint_attributes, bool maskupdate, bool force_shader_debug,
                           bool (*dumper)(const char *ext, const char *dump));

/*
 * Same as above, but the shader sees the texture formats bound at draw time.
 * The recompiler derives each fetch's component count/type from them, so a
 * single-channel depth mask must not be described as RGBA.
 */
bool convert_gxp_to_spirv_c_hinted(uint32_t **spirv, uint32_t *num_instr,
                                   const SceGxmProgram *program, const char *shader_name,
                                   bool support_shader_interlock, bool support_texture_barrier,
                                   bool direct_fragcolor, bool spirv_shader,
                                   const SceGxmVertexAttribute *hint_attributes,
                                   uint32_t num_hint_attributes, const uint32_t *fragment_formats,
                                   const uint32_t *vertex_formats, uint32_t color_format,
                                   bool maskupdate, bool force_shader_debug,
                                   bool (*dumper)(const char *ext, const char *dump));

/*
 * Like convert_gxp_to_spirv_c_hinted, but when the fragment program's output
 * blending is the standard source-alpha blend, emits a shader without
 * framebuffer fetch and reports that hardware GL blending must be enabled.
 */
bool convert_gxp_to_spirv_c_blend(uint32_t **spirv, uint32_t *num_instr,
                                  const SceGxmProgram *program, const char *shader_name,
                                  bool support_shader_interlock, bool support_texture_barrier,
                                  bool direct_fragcolor, bool spirv_shader,
                                  const SceGxmVertexAttribute *hint_attributes,
                                  uint32_t num_hint_attributes, const uint32_t *fragment_formats,
                                  const uint32_t *vertex_formats, uint32_t color_format,
                                  bool maskupdate, bool force_shader_debug,
                                  bool (*dumper)(const char *ext, const char *dump),
                                  bool *fast_blend_out);

bool convert_gxp_to_glsl_c_hinted(char **glsl, const SceGxmProgram *program, const char *shader_name,
                                  bool support_shader_interlock, bool support_texture_barrier,
                                  bool direct_fragcolor, bool spirv_shader,
                                  const SceGxmVertexAttribute *hint_attributes,
                                  uint32_t num_hint_attributes, const uint32_t *fragment_formats,
                                  const uint32_t *vertex_formats, uint32_t color_format,
                                  bool maskupdate, bool force_shader_debug,
                                  bool (*dumper)(const char *ext, const char *dump));

/* Component count/type the recompiler infers from a texture format. */
uint32_t vita3k_gxm_texture_hint_key(uint32_t format);

/* True when the GXM fragment program reads the destination colour buffer. */
bool vita3k_gxm_program_uses_frag_color(const SceGxmProgram *program);

/*
 * Returns the storage-buffer layout Vita3K's SPIR-V recompiler uses for the
 * program's uniform buffers (default uniforms and named buffers share one
 * container per stage). Returns the total container size in bytes and fills up
 * to `max` entries in host-index order.
 */
uint32_t vita3k_gxm_get_uniform_buffer_layout(const SceGxmProgram *program,
                                              Vita3kUniformBufferLayout *out, uint32_t max);

/* Enumerates the program's parameters; returns the number written (up to max). */
uint32_t vita3k_gxm_get_parameters(const SceGxmProgram *program, Vita3kProgramParameter *out,
                                   uint32_t max);

#ifdef __cplusplus
}
#endif

#endif
