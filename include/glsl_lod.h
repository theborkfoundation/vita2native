#ifndef GLSL_LOD_H
#define GLSL_LOD_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Rewrites a shader so textureQueryLOD() compiles on a driver without
 * GL_EXT_texture_query_lod.
 *
 * The extension directive is downgraded from `require' to `enable' (a warning
 * instead of an error) and a derivative-based fallback is emitted under
 * #ifndef GL_EXT_texture_query_lod, so a driver that has the extension still
 * gets the hardware's answer, including the sampler's LOD bias and limits.
 *
 * Returns a malloc()ed copy of the rewritten source, or NULL when the source
 * has no query to rewrite (so the common case copies nothing). The caller
 * frees it. Kept as its own unit because the fallback GLSL is only compiled on
 * drivers without the extension, which makes it easy to break, and because
 * shader_smoke's .gxp fixtures cannot express a query.
 */
char *glsl_lower_texture_query_lod(const char *source);

#ifdef __cplusplus
}
#endif

#endif
