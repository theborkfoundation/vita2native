/*
 * Checks the modern overlay's asset discovery and fallback behavior.
 *
 * A scratch title directory beside a fake eboot.bin is populated with a
 * minimal param.sfo, the fixture PNG as icon0.png and the same PNG as the
 * livearea background. Removing any one asset must switch the mode back to
 * default and leave no modern image to present.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "overlay.h"
#include "test.h"

static void put_u16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void put_u32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static bool write_file(const char *path, const void *data, size_t size)
{
    FILE *file = fopen(path, "wb");
    bool ok;

    if (!file)
        return false;
    ok = fwrite(data, 1, size, file) == size;
    if (fclose(file) != 0)
        ok = false;
    return ok;
}

static bool read_file(const char *path, uint8_t **out, size_t *size_out)
{
    FILE *file = fopen(path, "rb");
    long length;
    uint8_t *data;

    if (!file)
        return false;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    data = malloc((size_t)length);
    if (!data) {
        fclose(file);
        return false;
    }
    if (fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return false;
    }
    fclose(file);
    *out = data;
    *size_out = (size_t)length;
    return true;
}

static bool write_test_sfo(const char *path)
{
    static const char title[] = "Overlay Smoke Test";
    static const char title_id[] = "PCSE99999";
    enum { KEYS_OFFSET = 52, KEYS_SIZE = 15, VALUES_OFFSET = 68 };
    const size_t title_size = sizeof(title);
    const size_t id_size = sizeof(title_id);
    const size_t total = VALUES_OFFSET + title_size + id_size;
    uint8_t *data = calloc(1, total);
    bool ok;

    if (!data)
        return false;
    memcpy(data, "\0PSF", 4);
    put_u32(data + 4, 0x00000101u);
    put_u32(data + 8, KEYS_OFFSET);
    put_u32(data + 12, VALUES_OFFSET);
    put_u32(data + 16, 2);
    /* TITLE entry. */
    put_u16(data + 20, 0);
    put_u16(data + 22, 0x0204);
    put_u32(data + 24, (uint32_t)(title_size - 1));
    put_u32(data + 28, (uint32_t)title_size);
    put_u32(data + 32, 0);
    /* TITLE_ID entry. */
    put_u16(data + 36, 6);
    put_u16(data + 38, 0x0204);
    put_u32(data + 40, (uint32_t)(id_size - 1));
    put_u32(data + 44, (uint32_t)id_size);
    put_u32(data + 48, (uint32_t)title_size);
    memcpy(data + KEYS_OFFSET, "TITLE\0TITLE_ID\0", KEYS_SIZE);
    memcpy(data + VALUES_OFFSET, title, title_size);
    memcpy(data + VALUES_OFFSET + title_size, title_id, id_size);
    ok = write_file(path, data, total);
    free(data);
    return ok;
}

static void check_banner_pixels(const uint32_t *image, int width, int height)
{
    const uint8_t *bytes = (const uint8_t *)(const void *)image;
    size_t count = (size_t)width * (size_t)height;
    bool opaque = true;
    bool varied = false;
    uint32_t first = image[0];

    for (size_t i = 0; i < count; i++) {
        if (bytes[i * 4 + 3] != 255)
            opaque = false;
        if (image[i] != first)
            varied = true;
    }
    CHECK(opaque, "modern banner has transparent pixels");
    CHECK(varied, "modern banner is a single flat colour");
}

int main(int argc, char **argv)
{
    char root[] = "/tmp/v2n-overlay-XXXXXX";
    char sce_sys[PATH_MAX], livearea[PATH_MAX], contents[PATH_MAX];
    char sfo[PATH_MAX], icon[PATH_MAX], bg[PATH_MAX], eboot[PATH_MAX], other[PATH_MAX];
    uint8_t *fixture = NULL;
    size_t fixture_size = 0;
    const uint32_t *image;
    int width = 0, height = 0;

    REQUIRE(argc > 1, "usage: overlay_smoke <fixture.png>");
    REQUIRE(read_file(argv[1], &fixture, &fixture_size), "cannot read fixture %s", argv[1]);
    REQUIRE(mkdtemp(root) != NULL, "cannot create temporary directory");

    snprintf(sce_sys, sizeof(sce_sys), "%s/sce_sys", root);
    snprintf(livearea, sizeof(livearea), "%s/livearea", sce_sys);
    snprintf(contents, sizeof(contents), "%s/contents", livearea);
    snprintf(sfo, sizeof(sfo), "%s/param.sfo", sce_sys);
    snprintf(icon, sizeof(icon), "%s/icon0.png", sce_sys);
    snprintf(bg, sizeof(bg), "%s/bg.png", contents);
    snprintf(eboot, sizeof(eboot), "%s/eboot.bin", root);
    snprintf(other, sizeof(other), "%s/game.bin", root);
    REQUIRE(mkdir(sce_sys, 0755) == 0 && mkdir(livearea, 0755) == 0 &&
                mkdir(contents, 0755) == 0,
            "cannot create test title directories");
    REQUIRE(write_test_sfo(sfo), "cannot write param.sfo");
    REQUIRE(write_file(icon, fixture, fixture_size), "cannot write icon0.png");
    REQUIRE(write_file(bg, fixture, fixture_size), "cannot write bg.png");
    REQUIRE(write_file(eboot, "", 0) && write_file(other, "", 0), "cannot write eboot files");

    REQUIRE(setenv("VITA2NATIVE_VIDEO_OVERLAY", "modern", 1) == 0, "setenv failed");

    v2n_overlay_init(eboot);
    CHECK(v2n_overlay_mode() == V2N_OVERLAY_MODERN, "modern overlay did not activate");
    image = v2n_overlay_modern_image(&width, &height);
    REQUIRE(image != NULL, "modern banner was not generated");
    CHECK(width == 640 && height == 117, "modern banner size is %dx%d", width, height);
    check_banner_pixels(image, width, height);

    /* Missing metadata, icon or artwork each fall back to the default border. */
    REQUIRE(unlink(sfo) == 0, "cannot remove param.sfo");
    v2n_overlay_init(eboot);
    CHECK(v2n_overlay_mode() == V2N_OVERLAY_DEFAULT, "missing param.sfo did not fall back");
    CHECK(v2n_overlay_modern_image(NULL, NULL) == NULL, "missing param.sfo left an image");
    REQUIRE(write_test_sfo(sfo), "cannot restore param.sfo");

    REQUIRE(unlink(icon) == 0, "cannot remove icon0.png");
    v2n_overlay_init(eboot);
    CHECK(v2n_overlay_mode() == V2N_OVERLAY_DEFAULT, "missing icon0.png did not fall back");
    REQUIRE(write_file(icon, fixture, fixture_size), "cannot restore icon0.png");

    REQUIRE(unlink(bg) == 0, "cannot remove bg.png");
    v2n_overlay_init(eboot);
    CHECK(v2n_overlay_mode() == V2N_OVERLAY_DEFAULT, "missing artwork did not fall back");
    REQUIRE(write_file(bg, fixture, fixture_size), "cannot restore bg.png");

    /* The loader only discovers assets from an eboot.bin path. */
    v2n_overlay_init(other);
    CHECK(v2n_overlay_mode() == V2N_OVERLAY_DEFAULT, "non-eboot path did not fall back");

    free(fixture);
    test_remove_tree(root);
    return test_status("overlay_smoke");
}
