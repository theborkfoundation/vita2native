/*
 * Contract test for the textureQueryLOD lowering.
 *
 * No title in the test library emits a textureQueryLOD query, and shader_smoke's
 * .gxp fixtures are binaries built elsewhere, so this pass would otherwise
 * never be exercised. What matters is the shape of the emitted GLSL: the
 * extension must only be `enabled' (a missing extension is a warning, not an
 * error), the fallback must sit behind the extension test, and its second
 * component must be the LOD lambda rather than a texture coordinate.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "glsl_lod.h"

static int failures;

static void expect(const char *name, int condition)
{
    if (!condition) {
        fprintf(stderr, "glsl_lod_smoke: %s\n", name);
        failures++;
    }
}

int main(void)
{
    static const char shader[] =
        "#version 310 es\n"
        "#extension GL_EXT_texture_query_lod : require\n"
        "precision highp float;\n"
        "layout(location = 0) out highp vec4 fragColor;\n"
        "uniform highp sampler2D tex;\n"
        "void main()\n"
        "{\n"
        "    fragColor = vec4(textureQueryLOD(tex, vec2(0.25, 0.5)), 0.0, 1.0);\n"
        "}\n";

    /* No query, no copy: the common shader must not pay for this pass. */
    expect("plain shader is left alone",
           glsl_lower_texture_query_lod("void main() {}\n") == NULL);
    expect("null input is rejected", glsl_lower_texture_query_lod(NULL) == NULL);

    char *lowered = glsl_lower_texture_query_lod(shader);

    expect("query shader is rewritten", lowered != NULL);
    if (lowered) {
        expect("require is downgraded",
               strstr(lowered, ": require") == NULL);
        expect("enable is kept", strstr(lowered, ": enable") != NULL);
        expect("fallback is conditional",
               strstr(lowered, "#ifndef GL_EXT_texture_query_lod") != NULL);
        expect("fallback maps the builtin",
               strstr(lowered, "#define textureQueryLOD v2n_textureQueryLOD") != NULL);

        /* x is the clamped level, y is the raw lambda the spec asks for. */
        expect("y is the lambda",
               strstr(lowered, "vec2(clamp(lambda, 0.0, max_lod), max(lambda, 0.0))") != NULL);

        /* The helpers must come before the first statement that uses them. */
        const char *helpers = strstr(lowered, "highp vec2 v2n_textureQueryLOD(");
        const char *use = strstr(lowered, "fragColor = vec4(");

        expect("helpers precede their use",
               helpers != NULL && use != NULL && helpers < use);
        expect("cube queries project onto a face",
               strstr(lowered, "v2n_cube_uv") != NULL);
        expect("version line survives",
               strncmp(lowered, "#version 310 es\n", 16) == 0);

        free(lowered);
    }

    if (failures)
        return 1;

    printf("glsl_lod_smoke: ok\n");
    return 0;
}
