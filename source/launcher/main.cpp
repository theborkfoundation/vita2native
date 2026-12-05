#include <SDL.h>

#include "input.h"
#include "state.h"
#include "ui.h"
#ifdef __APPLE__
#include "macos_activate.h"
#endif
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace
{
using namespace launcher;

// Snapshot mode makes it possible to inspect each screen without input devices.
void configure_snapshot(State &state)
{
    state.start = SDL_GetTicks() - 2000;
    const char *screen = getenv("V2N_LAUNCHER_SCREEN");
    if (screen && (strcmp(screen, "webui") == 0 || strcmp(screen, "import") == 0))
        state.screen = Screen::WebUI;
    if (screen && strcmp(screen, "all") == 0)
        state.screen = Screen::AllGames;
    if (screen && strcmp(screen, "downloader") == 0) {
        state.screen = Screen::Downloader;
        state.catalog = {
            { "PCSA00001", "US", "ModNation Racers: Road Trip", "http://example.com/1.pkg", "z1", "", 1566749952 },
            { "PCSA00003", "US", "Sound Shapes", "http://example.com/3.pkg", "z3", "", 1015856544 },
            { "PCSB00041", "EU", "Gravity Rush", "http://example.com/4.pkg", "z4", "", 1450000000 },
            { "PCSE01177", "US", "Iconoclasts", "http://example.com/5.pkg", "z5", "", 512000000 },
            { "PCSG00312", "JP", "J-STARS Victory VS AR Appli", "http://example.com/6.pkg", "z6", "", 229297056 },
        };
        state.catalog_loaded = true;
        ++state.catalog_revision;
        state.rebuild_catalog_filter();
        state.dl_focus = DownloadFocus::List;
    }
    if (screen && strcmp(screen, "downloader-osk") == 0) {
        state.screen = Screen::Downloader;
        state.catalog = {
            { "PCSA00003", "US", "Sound Shapes", "http://example.com/3.pkg", "z3", "", 1015856544 },
        };
        state.catalog_loaded = true;
        ++state.catalog_revision;
        state.dl_query = "sound";
        state.rebuild_catalog_filter();
        state.dl_focus = DownloadFocus::Search;
        state.dl_osk_open = true;
        state.dl_osk_row = 1;
        state.dl_osk_col = 2;
    }
    if (screen && strcmp(screen, "downloader-confirm") == 0) {
        state.screen = Screen::Downloader;
        NpsEntry sample{ "PCSA00003", "US", "Sound Shapes", "http://example.com/3.pkg", "z3", "", 1015856544 };
        state.catalog = { sample };
        state.catalog_loaded = true;
        ++state.catalog_revision;
        state.rebuild_catalog_filter();
        state.dl_focus = DownloadFocus::List;
        state.dl_target = sample;
        state.dl_modal = DownloadModal::Confirm;
    }
    if (screen && strcmp(screen, "downloader-progress") == 0) {
        state.screen = Screen::Downloader;
        NpsEntry sample{ "PCSA00003", "US", "Sound Shapes", "http://example.com/3.pkg", "z3", "", 1015856544 };
        state.catalog = { sample };
        state.catalog_loaded = true;
        ++state.catalog_revision;
        state.rebuild_catalog_filter();
        state.dl_focus = DownloadFocus::List;
        state.dl_target = sample;
        state.dl_modal = DownloadModal::Progress;
        state.dl_progress = 0.45f;
        state.dl_status_text = "Downloading 432.5 / 968.8 MB (45%)";
    }
    if (screen && strcmp(screen, "game-info") == 0 && !state.games.empty())
        state.open_game_info(0, Screen::Home);
    if (screen && strcmp(screen, "game-info-settings") == 0 && !state.games.empty()) {
        state.open_game_info(0, Screen::Home);
        state.info_focus = GameInfoFocus::Settings;
    }
    if (screen && strcmp(screen, "game-settings") == 0 && !state.games.empty()) {
        state.open_game_info(0, Screen::Home);
        state.open_game_settings();
    }
    /*
     * The mode pill cannot be driven without a keyboard, so the snapshot can
     * step it the way Select does: each step cycles Auto -> On -> Off and saves
     * v2n.toml, which is the part worth checking.
     */
    if (screen && strcmp(screen, "game-settings-msaa") == 0 && !state.games.empty()) {
        const char *steps = getenv("V2N_LAUNCHER_MSAA_STEPS");
        const int count = steps && *steps ? atoi(steps) : 1;

        state.open_game_info(0, Screen::Home);
        state.open_game_settings();
        state.game_settings_focus = 2;
        for (int i = 0; i < count; i++)
            state.set_game_setting(2, std::nullopt);
    }
    /* And the launch flag: Select on Play is the only way to reach it. */
    if (screen && strcmp(screen, "game-info-launch") == 0 && !state.games.empty()) {
        state.open_game_info(0, Screen::Home);
        state.action(Action::Select);
    }
    if (screen && strcmp(screen, "game-info-toast") == 0 && !state.games.empty()) {
        state.open_game_info(0, Screen::Home);
        const char *kind = getenv("V2N_LAUNCHER_TOAST_KIND");
        if (kind && strcmp(kind, "success") == 0)
            state.show_toast("Title imported and ready to play.", ToastKind::Success);
        else if (kind && strcmp(kind, "warning") == 0)
            state.show_toast("Import is running; please wait.", ToastKind::Warning);
        else if (kind && strcmp(kind, "error") == 0)
            state.show_toast("Could not launch eboot.bin.", ToastKind::Error);
        else
            state.action(Action::Select);
        state.toast_start = SDL_GetTicks() - 500;
    }
    if (screen && strcmp(screen, "home-focus") == 0)
        state.home_focus = state.previous_home_focus = HomeFocus::AllGames;
    state.screen_start = SDL_GetTicks() - 1000;
    if (screen && strcmp(screen, "motion-right") == 0) {
        state.move_game(1);
        state.motion_start = SDL_GetTicks() - 100;
    }
    if (screen && strcmp(screen, "motion-left") == 0) {
        state.move_game(-1);
        state.motion_start = SDL_GetTicks() - 100;
    }
    if (screen && strcmp(screen, "confirm-quit") == 0) {
        state.set_confirm(ConfirmKind::Quit);
        state.confirm_start = SDL_GetTicks() - 1000;
    }
}

void save_snapshot(const char *path, const uint8_t *xrgb_pixels, int width, int height)
{
    FILE *file = fopen(path, "wb");
    if (!file) {
        fprintf(stderr, "Could not save screenshot\n");
        return;
    }
    fprintf(file, "P6\n%d %d\n255\n", width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const uint8_t *px = &xrgb_pixels[(static_cast<size_t>(y) * width + x) * 4];
            const uint8_t rgb_px[3] = { px[2], px[1], px[0] };
            fwrite(rgb_px, 1, 3, file);
        }
    }
    fclose(file);
}

void present(SDL_Renderer *renderer, SDL_Texture *texture, bool upload)
{
    if (upload)
        SDL_UpdateTexture(texture, nullptr, ui::framebuffer(), ui::render_width() * 4);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, nullptr, nullptr);
    SDL_RenderPresent(renderer);
}

std::optional<LaunchRequest> run(SDL_Renderer *renderer, SDL_Texture *texture,
                                   const ConfigResult &settings, const std::string &warning)
{
    State state(settings.config, settings.error);
    state.message = warning;
    const char *capture = getenv("V2N_LAUNCHER_SCREENSHOT");
    if (capture)
        configure_snapshot(state);
    Input input;
    bool dirty = true;
    bool need_present = true;
    bool was_splash = true;
    bool was_animating = false;
    bool text_input_on = false;
    while (state.running) {
        const auto before = state.visible_state();
        const bool want_text = state.text_input_active();
        if (want_text != text_input_on) {
            if (want_text)
                SDL_StartTextInput();
            else
                SDL_StopTextInput();
            text_input_on = want_text;
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_WINDOWEVENT &&
                (event.window.event == SDL_WINDOWEVENT_EXPOSED ||
                 event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                 event.window.event == SDL_WINDOWEVENT_SHOWN))
                need_present = true;
            if (event.type == SDL_QUIT && !state.import_running())
                state.running = false;
            input.handle(event, state);
        }
        state.poll();
        state.update_motion();
        if (before != state.visible_state())
            dirty = true;
        const bool splash = SDL_GetTicks() - state.start < splash_duration;
        const bool animating = state.animating();
        if (splash || was_splash != splash || animating || was_animating)
            dirty = true;
        was_splash = splash;
        was_animating = animating;

        if (dirty) {
            dirty = false;
            ui::sync(state);
            const bool flushed = ui::render(capture != nullptr);
            if (capture) {
                save_snapshot(capture, ui::framebuffer(), ui::render_width(), ui::render_height());
                state.running = false;
            }
            if (flushed)
                present(renderer, texture, true);
            else if (need_present)
                present(renderer, texture, false);
            need_present = false;
        } else if (need_present) {
            need_present = false;
            present(renderer, texture, false);
        }
        SDL_Delay(16);
    }
    if (text_input_on)
        SDL_StopTextInput();
    return state.launch_request;
}
} // namespace

int main(int, char **)
{
    const launcher::ConfigResult settings = launcher::load_config();
    if (!settings.error.empty())
        fprintf(stderr, "%s\n", settings.error.c_str());
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK | SDL_INIT_TIMER) <
        0) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *window = SDL_CreateWindow(
        "V2N Launcher", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, screen_width, screen_height,
        SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        fprintf(stderr, "SDL window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_RaiseWindow(window);
#ifdef __APPLE__
    launcher::activate_macos_app();
#endif
    SDL_Renderer *renderer =
        SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer)
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        fprintf(stderr, "SDL renderer: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    int out_w = screen_width;
    int out_h = screen_height;
    if (SDL_GetRendererOutputSize(renderer, &out_w, &out_h) != 0 || out_w <= 0 || out_h <= 0) {
        out_w = screen_width;
        out_h = screen_height;
    }
    int result = 0;
    std::optional<launcher::LaunchRequest> launch;
    std::string logo_warning;
    if (!launcher::ui::initialize(settings.error.empty() ? settings.config.logo_path :
                                                          std::filesystem::path{},
                                  out_w, out_h, logo_warning)) {
        fprintf(stderr, "Failed to initialize LVGL or font\n");
        result = 1;
    } else {
        SDL_RenderSetLogicalSize(renderer, launcher::ui::render_width(),
                                 launcher::ui::render_height());
        SDL_Texture *texture =
            SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                              launcher::ui::render_width(), launcher::ui::render_height());
        if (!texture) {
            fprintf(stderr, "SDL texture: %s\n", SDL_GetError());
            result = 1;
        } else {
            launch = run(renderer, texture, settings, logo_warning);
            SDL_DestroyTexture(texture);
        }
        launcher::ui::shutdown();
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    if (launch.has_value()) {
        std::string loader = settings.config.loader_path.string();
        std::string eboot = launch->eboot.string();
        char *args[] = { loader.data(), eboot.data(), nullptr };
        const pid_t pid = fork();
        if (pid < 0) {
            fprintf(stderr, "Failed to fork for %s: %s\n", loader.c_str(), strerror(errno));
            return 1;
        }
        if (pid == 0) {
            if (launch->settings.auto_frame_skip)
                setenv("VITA2NATIVE_VIDEO_FRAME_SKIP", "auto", 1);
            if (launch->settings.auto_render_scale)
                setenv("VITA2NATIVE_VIDEO_RENDER_SCALE", "auto", 1);
            if (launch->settings.stats_overlay)
                setenv("VITA2NATIVE_DEBUG_STATS_OVERLAY", "1", 1);
            /* Auto sets nothing: the loader picks from the renderer. */
            if (launch->settings.msaa != MsaaMode::Auto)
                setenv("VITA2NATIVE_GFX_MSAA", msaa_mode_name(launch->settings.msaa), 1);
            execve(loader.c_str(), args, environ);
            fprintf(stderr, "Failed to launch %s: %s\n", loader.c_str(), strerror(errno));
            _exit(127);
        }
        int status = 0;
        while (waitpid(pid, &status, 0) < 0) {
            if (errno != EINTR) {
                fprintf(stderr, "waitpid failed: %s\n", strerror(errno));
                return 1;
            }
        }
        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    return result;
}
