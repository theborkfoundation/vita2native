/*
 * textureQueryLOD lowering.
 *
 * SPIRV-Cross lowers OpImageQueryLod to textureQueryLOD() and requires
 * GL_EXT_texture_query_lod for ES targets. Drivers that have the extension
 * answer the query themselves, including the sampler's LOD bias and its
 * min/max limits, which a shader cannot read; only the drivers without it
 * (Panfrost on Mali-G31 is the one that matters here) need a fallback, and the
 * preprocessor picks between them at compile time so one cached source works
 * everywhere.
 *
 * The fallback is the implicit LOD from screen-space derivatives, which is what
 * the extension computes under the hood. textureQueryLOD returns the computed
 * LOD in x and, in y, the level of detail that anisotropic filtering would use
 * - the unclamped lambda. Returning the coordinate there, as an earlier version
 * did, is meaningless to a shader that reads y.
 */
#include <cstdlib>
#include <cstring>
#include <string>

#include "glsl_lod.h"

static void replace_all(std::string &text, const std::string &needle,
                        const std::string &replacement)
{
    size_t pos = 0;

    while ((pos = text.find(needle, pos)) != std::string::npos) {
        text.replace(pos, needle.size(), replacement);
        pos += replacement.size();
    }
}

static void lower_texture_query_lod(std::string &glsl)
{
    static const char extension_require[] = "#extension GL_EXT_texture_query_lod : require\n";
    static const char extension_enable[] = "#extension GL_EXT_texture_query_lod : enable\n";

    /* `enable' on a driver without the extension is a warning; `require' is a
       compile error, which is how a missing extension used to take the whole
       shader down instead of reaching the fallback below. */
    replace_all(glsl, extension_require, extension_enable);

    /* The block is inserted before the precision statements spirv-cross emits,
       so it declares the defaults it relies on instead of inheriting them. */
    static const char helpers[] =
        "#ifndef GL_EXT_texture_query_lod\n"
        "precision highp float;\n"
        "precision highp int;\n"
        "highp vec2 v2n_query_lod(highp vec2 dx, highp vec2 dy, highp float max_lod)\n"
        "{\n"
        "    highp float lambda = 0.5 * log2(max(dot(dx, dx), dot(dy, dy)));\n"
        "\n"
        "    /* x is clamped to the mip chain; y is the raw lambda, which can be\n"
        "       negative for magnification and is NaN-free at zero derivatives. */\n"
        "    return vec2(clamp(lambda, 0.0, max_lod), max(lambda, 0.0));\n"
        "}\n"
        "highp vec2 v2n_textureQueryLOD(highp sampler2D s, highp vec2 p)\n"
        "{\n"
        "    highp vec2 size = vec2(textureSize(s, 0));\n"
        "    return v2n_query_lod(dFdx(p * size), dFdy(p * size), log2(max(size.x, size.y)));\n"
        "}\n"
        "highp vec2 v2n_textureQueryLOD(highp sampler3D s, highp vec3 p)\n"
        "{\n"
        "    highp vec3 size = vec3(textureSize(s, 0));\n"
        "    /* Volume textures take the LOD from the s and t derivatives only. */\n"
        "    return v2n_query_lod(dFdx(p.xy * size.xy), dFdy(p.xy * size.xy),\n"
        "                         log2(max(max(size.x, size.y), size.z)));\n"
        "}\n"
        "highp vec2 v2n_cube_uv(highp vec3 p, highp float size)\n"
        "{\n"
        "    /* Project onto the selected face, in texel units, so the derivative\n"
        "       scale matches the 2D path (the face coordinates are in [-1, 1]). */\n"
        "    highp vec3 a = abs(p);\n"
        "    highp float m = max(a.x, max(a.y, a.z));\n"
        "    highp vec2 st;\n"
        "\n"
        "    if (a.x >= a.y && a.x >= a.z)\n"
        "        st = p.x >= 0.0 ? vec2(-p.z, -p.y) : vec2(p.z, -p.y);\n"
        "    else if (a.y >= a.z)\n"
        "        st = p.y >= 0.0 ? vec2(p.x, p.z) : vec2(p.x, -p.z);\n"
        "    else\n"
        "        st = p.z >= 0.0 ? vec2(p.x, -p.y) : vec2(-p.x, -p.y);\n"
        "\n"
        "    return (st / max(m, 1e-8) + 1.0) * (0.5 * size);\n"
        "}\n"
        "highp vec2 v2n_textureQueryLOD(highp samplerCube s, highp vec3 p)\n"
        "{\n"
        "    highp float size = float(textureSize(s, 0).x);\n"
        "    highp vec2 uv = v2n_cube_uv(p, size);\n"
        "\n"
        "    return v2n_query_lod(dFdx(uv), dFdy(uv), log2(size));\n"
        "}\n"
        "highp vec2 v2n_textureQueryLOD(highp sampler2DArray s, highp vec3 p)\n"
        "{\n"
        "    highp vec2 size = vec2(textureSize(s, 0).xy);\n"
        "    return v2n_query_lod(dFdx(p.xy * size), dFdy(p.xy * size), log2(max(size.x, size.y)));\n"
        "}\n"
        "#define textureQueryLOD v2n_textureQueryLOD\n"
        "#endif\n";

    /* Extension directives must precede every other statement, so the helpers
       go right after the last #extension line (or the #version line). */
    size_t insert_at = std::string::npos;
    size_t line_start = 0;

    while (line_start < glsl.size()) {
        size_t line_end = glsl.find('\n', line_start);

        if (line_end == std::string::npos)
            line_end = glsl.size();
        else
            line_end++;

        const std::string line = glsl.substr(line_start, line_end - line_start);

        if (line.compare(0, 11, "#extension ") == 0 ||
            line.compare(0, 8, "#version") == 0)
            insert_at = line_end;

        line_start = line_end;
    }

    if (insert_at == std::string::npos)
        insert_at = 0;

    glsl.insert(insert_at, helpers);
}

extern "C" char *glsl_lower_texture_query_lod(const char *source)
{
    if (!source || !strstr(source, "textureQueryLOD("))
        return nullptr;

    std::string glsl(source);

    lower_texture_query_lod(glsl);

    char *copy = static_cast<char *>(malloc(glsl.size() + 1));

    if (!copy)
        return nullptr;
    memcpy(copy, glsl.c_str(), glsl.size() + 1);
    return copy;
}
