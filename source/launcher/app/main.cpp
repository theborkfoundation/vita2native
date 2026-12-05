#include <SDL.h>
#include <stb_image_write.h>

#include "../config.h"
#include "model.h"
#include "ui.h"
#ifdef __APPLE__
#include "../macos_activate.h"
#endif

#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

extern char **environ;

namespace
{
namespace fs = std::filesystem;
using launcher::next::Key;
using launcher::next::Model;
using launcher::next::Screen;
using launcher::next::Modal;

struct Options {
    bool screenshots = false;
    bool demo = false;
    float scale = 0.0f;
    fs::path output = "mockups";
};

Options parse_args(int argc, char **argv)
{
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--screenshots" && i + 1 < argc) {
            options.screenshots = true;
            options.output = argv[++i];
        } else if (arg == "--demo") {
            options.demo = true;
        } else if (arg == "--scale" && i + 1 < argc) {
            options.scale = std::strtof(argv[++i], nullptr);
        } else if (arg == "--help" || arg == "-h") {
            std::printf("launcher [--screenshots <dir>] [--demo] [--scale <n>]\n"
                        "  --screenshots  render every prototype screen to PNG and exit\n"
                        "  --demo         use the sample games and catalog\n"
                        "  --scale        override the LVGL pixel scale (auto, screenshots use 2x)\n");
            std::exit(0);
        }
    }
    return options;
}

bool save_png(const fs::path &path, const uint8_t *framebuffer, int width, int height)
{
    std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
    for (int i = 0; i < width * height; ++i) {
        rgb[static_cast<size_t>(i) * 3 + 0] = framebuffer[static_cast<size_t>(i) * 4 + 2];
        rgb[static_cast<size_t>(i) * 3 + 1] = framebuffer[static_cast<size_t>(i) * 4 + 1];
        rgb[static_cast<size_t>(i) * 3 + 2] = framebuffer[static_cast<size_t>(i) * 4 + 0];
    }
    return stbi_write_png(path.string().c_str(), width, height, 3, rgb.data(), width * 3) != 0;
}

Key key_from_keyboard(SDL_Keycode key, bool &handled)
{
    handled = true;
    switch (key) {
    case SDLK_UP:
        return Key::Up;
    case SDLK_DOWN:
        return Key::Down;
    case SDLK_LEFT:
        return Key::Left;
    case SDLK_RIGHT:
        return Key::Right;
    case SDLK_RETURN:
    case SDLK_SPACE:
    case SDLK_KP_ENTER:
        return Key::Accept;
    case SDLK_ESCAPE:
    case SDLK_BACKSPACE:
        return Key::Back;
    case SDLK_x:
    case SDLK_TAB:
        return Key::Context;
    case SDLK_PAGEUP:
    case SDLK_q:
    case SDLK_LEFTBRACKET:
        return Key::PageUp;
    case SDLK_PAGEDOWN:
    case SDLK_e:
    case SDLK_RIGHTBRACKET:
        return Key::PageDown;
    default:
        handled = false;
        return Key::Accept;
    }
}

Key key_from_controller(Uint8 button, bool &handled)
{
    handled = true;
    switch (button) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP:
        return Key::Up;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
        return Key::Down;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
        return Key::Left;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
        return Key::Right;
    case SDL_CONTROLLER_BUTTON_A:
        return Key::Accept;
    case SDL_CONTROLLER_BUTTON_B:
        return Key::Back;
    case SDL_CONTROLLER_BUTTON_X:
    case SDL_CONTROLLER_BUTTON_Y:
        return Key::Context;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
        return Key::PageUp;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
        return Key::PageDown;
    default:
        handled = false;
        return Key::Accept;
    }
}

Key key_from_joystick(Uint8 button, bool &handled)
{
    handled = true;
    switch (button) {
    case 0:
        return Key::Accept;
    case 1:
        return Key::Back;
    case 2:
    case 3:
        return Key::Context;
    case 4:
        return Key::PageUp;
    case 5:
        return Key::PageDown;
    default:
        handled = false;
        return Key::Accept;
    }
}

void present(SDL_Renderer *renderer, SDL_Texture *texture)
{
    SDL_UpdateTexture(texture, nullptr, launcher::next::ui::framebuffer(),
                      launcher::next::ui::framebuffer_width() * 4);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, nullptr, nullptr);
    SDL_RenderPresent(renderer);
}

Model make_model(const launcher::ConfigResult &config, bool demo, uint32_t now)
{
    Model model;
    if (demo)
        model.load_demo();
    else
        model.load_games(config.config.games_path);
    model.started_at = now;
    model.entered_at = now;
    return model;
}

int launch_game(const launcher::ConfigResult &settings,
                const launcher::next::LaunchRequest &request)
{
    std::string loader = settings.config.loader_path.string();
    std::string eboot = request.eboot.string();
    char *args[] = { loader.data(), eboot.data(), nullptr };
    const pid_t pid = fork();
    if (pid < 0) {
        std::fprintf(stderr, "Failed to fork for %s: %s\n", loader.c_str(), std::strerror(errno));
        return 1;
    }
    if (pid == 0) {
        if (request.settings.auto_frame_skip)
            setenv("VITA2NATIVE_VIDEO_FRAME_SKIP", "auto", 1);
        if (request.settings.auto_render_scale)
            setenv("VITA2NATIVE_VIDEO_RENDER_SCALE", "auto", 1);
        if (request.settings.stats_overlay)
            setenv("VITA2NATIVE_DEBUG_STATS_OVERLAY", "1", 1);
        if (request.settings.msaa != launcher::MsaaMode::Auto)
            setenv("VITA2NATIVE_GFX_MSAA", launcher::msaa_mode_name(request.settings.msaa), 1);
        execve(loader.c_str(), args, environ);
        std::fprintf(stderr, "Failed to launch %s: %s\n", loader.c_str(), std::strerror(errno));
        _exit(127);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            std::fprintf(stderr, "waitpid failed: %s\n", std::strerror(errno));
            return 1;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

void render_case(Model &model, const char *name, bool splash, const fs::path &dir)
{
    const uint32_t now = SDL_GetTicks();
    model.splash = splash;
    model.started_at = now - 1500;
    model.entered_at = now - 1000;
    model.modal_at = now - 1000;
    model.update(now);

    launcher::next::ui::sync(model);
    launcher::next::ui::render(true);

    const fs::path path = dir / (std::string(name) + ".png");
    if (!save_png(path, launcher::next::ui::framebuffer(),
                  launcher::next::ui::framebuffer_width(),
                  launcher::next::ui::framebuffer_height())) {
        std::fprintf(stderr, "Could not write %s\n", path.string().c_str());
        return;
    }
    std::printf("%s\n", path.string().c_str());
}

int run_screenshots(const Options &options)
{
    const launcher::ConfigResult config = launcher::load_config();
    if (SDL_Init(SDL_INIT_TIMER) < 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }

    std::string error;
    const float screenshot_scale = options.scale > 1.0f ? options.scale : 2.0f;
    if (!launcher::next::ui::initialize(screenshot_scale, error)) {
        std::fprintf(stderr, "UI: %s\n", error.c_str());
        SDL_Quit();
        return 1;
    }

    std::error_code ec;
    fs::create_directories(options.output, ec);
    if (ec) {
        std::fprintf(stderr, "Could not create %s: %s\n", options.output.string().c_str(),
                     ec.message().c_str());
        launcher::next::ui::shutdown();
        SDL_Quit();
        return 1;
    }

    {
        Model model = make_model(config, true, SDL_GetTicks());
        render_case(model, "01-splash", true, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Home;
        model.home_index = 1;
        render_case(model, "02-home", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.games.clear();
        ++model.games_revision;
        model.home_index = 0;
        model.home_scroll = 0;
        render_case(model, "03-home-empty", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.home_index = 2;
        model.menu_game = 2;
        model.modal = Modal::GameMenu;
        model.menu_focus = 0;
        render_case(model, "04-game-menu", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.home_index = 2;
        model.settings_game = 2;
        model.settings_focus = 0;
        model.games[2].settings.msaa = launcher::MsaaMode::On;
        model.games[2].settings.stats_overlay = true;
        model.modal = Modal::Settings;
        render_case(model, "14-game-settings", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.home_index = 2;
        model.menu_game = 2;
        model.modal = Modal::DeleteGame;
        model.confirm_focus = 1;
        render_case(model, "05-delete-confirm", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Home;
        model.modal = Modal::Quit;
        model.confirm_focus = 0;
        render_case(model, "06-quit-confirm", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Download;
        model.download_index = 1;
        render_case(model, "07-download", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Download;
        model.download_index = 1;
        const int catalog_index = static_cast<int>(model.filtered[1]);
        model.download_game = catalog_index;
        model.download_progress = 0.46f;
        model.download_done = false;
        model.catalog[catalog_index].state = launcher::next::CatalogItem::State::Installing;
        model.catalog[catalog_index].progress = 0.46f;
        model.modal = Modal::Downloading;
        render_case(model, "08-download-progress", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Download;
        model.download_index = 1;
        const int catalog_index = static_cast<int>(model.filtered[1]);
        model.download_game = catalog_index;
        model.download_progress = 1.0f;
        model.download_done = true;
        model.catalog[catalog_index].state = launcher::next::CatalogItem::State::Installed;
        model.catalog[catalog_index].progress = 1.0f;
        model.modal = Modal::Downloading;
        render_case(model, "13-download-complete", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Download;
        model.download_index = 1;
        const int catalog_index = static_cast<int>(model.filtered[1]);
        model.download_game = catalog_index;
        model.download_progress = 0.0f;
        model.download_cancelled = true;
        model.catalog[catalog_index].state = launcher::next::CatalogItem::State::Available;
        model.catalog[catalog_index].progress = 0.0f;
        model.modal = Modal::Downloading;
        render_case(model, "15-download-cancelled", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Options;
        model.options_index = 0;
        model.web_ui = true;
        model.web_url = "http://192.168.1.42:8080";
        render_case(model, "09-options", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Options;
        model.modal = Modal::About;
        render_case(model, "10-about", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Download;
        model.download_query = "gravity";
        model.rebuild_filter();
        model.download_index = 0;
        model.download_focus = launcher::next::DownloadFocus::Search;
        render_case(model, "11-download-search", false, options.output);
    }
    {
        Model model = make_model(config, true, SDL_GetTicks());
        model.splash = false;
        model.screen = Screen::Options;
        model.options_index = 1;
        model.web_ui = false;
        render_case(model, "12-options-about-row", false, options.output);
    }

    launcher::next::ui::shutdown();
    SDL_Quit();
    return 0;
}

int run_interactive(const Options &options)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK |
                 SDL_INIT_TIMER) < 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *window = SDL_CreateWindow(
        "Vita2Native Launcher (Prototype)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640,
        480, SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        std::fprintf(stderr, "SDL window: %s\n", SDL_GetError());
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
        std::fprintf(stderr, "SDL renderer: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    float scale = options.scale > 0.0f ? options.scale : 0.0f;
    if (scale <= 0.0f) {
        int out_w = 640, out_h = 480;
        if (SDL_GetRendererOutputSize(renderer, &out_w, &out_h) != 0 || out_w <= 0 ||
            out_h <= 0) {
            out_w = 640;
            out_h = 480;
        }
        scale = std::clamp(std::floor(std::min(out_w / 640.0f, out_h / 480.0f)), 1.0f, 2.0f);
    }

    std::string error;
    if (!launcher::next::ui::initialize(scale, error)) {
        std::fprintf(stderr, "UI: %s\n", error.c_str());
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    SDL_RenderSetLogicalSize(renderer, launcher::next::ui::framebuffer_width(),
                             launcher::next::ui::framebuffer_height());
    SDL_Texture *texture = SDL_CreateTexture(
        renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
        launcher::next::ui::framebuffer_width(), launcher::next::ui::framebuffer_height());
    if (!texture) {
        std::fprintf(stderr, "SDL texture: %s\n", SDL_GetError());
        launcher::next::ui::shutdown();
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    const launcher::ConfigResult config = launcher::load_config();
    if (!config.error.empty())
        std::fprintf(stderr, "%s\n", config.error.c_str());
    Model model = make_model(config, options.demo, SDL_GetTicks());
    if (!options.demo)
        model.enable_services(config.config.games_path, config.config.storage_path);
    if (const char *start_screen = std::getenv("V2N_LAUNCHER_SCREEN")) {
        if (std::strcmp(start_screen, "download") == 0)
            model.screen = launcher::next::Screen::Download;
        else if (std::strcmp(start_screen, "options") == 0)
            model.screen = launcher::next::Screen::Options;
    }

    SDL_GameController *controller = nullptr;
    SDL_Joystick *joystick = nullptr;
    auto open_pad = [&](int index) {
        if (controller || joystick)
            return;
        if (SDL_IsGameController(index))
            controller = SDL_GameControllerOpen(index);
        else
            joystick = SDL_JoystickOpen(index);
    };
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        open_pad(i);

    SDL_StartTextInput();

    bool need_present = true;
    uint64_t seen_revision = 0;
    while (!model.quit_requested) {
        const uint32_t now = SDL_GetTicks();
        model.update(now);

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                model.quit_requested = true;
                break;
            }
            if (event.type == SDL_WINDOWEVENT &&
                (event.window.event == SDL_WINDOWEVENT_EXPOSED ||
                 event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                 event.window.event == SDL_WINDOWEVENT_SHOWN))
                need_present = true;

            switch (event.type) {
            case SDL_KEYDOWN: {
                const SDL_Keycode sym = event.key.keysym.sym;
                if (model.text_input_active()) {
                    if (sym == SDLK_BACKSPACE)
                        model.text_backspace();
                    else if (sym == SDLK_ESCAPE)
                        model.handle(Key::Back, now);
                    else if (sym == SDLK_UP)
                        model.handle(Key::Up, now);
                    else if (sym == SDLK_DOWN)
                        model.handle(Key::Down, now);
                    else if (sym == SDLK_LEFT)
                        model.handle(Key::Left, now);
                    else if (sym == SDLK_RIGHT)
                        model.handle(Key::Right, now);
                    else if (sym == SDLK_PAGEUP)
                        model.handle(Key::PageUp, now);
                    else if (sym == SDLK_PAGEDOWN)
                        model.handle(Key::PageDown, now);
                    else if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER)
                        model.handle(Key::Accept, now);
                    /* Every other key is delivered through SDL_TEXTINPUT. */
                    break;
                }
                bool handled = false;
                const Key key = key_from_keyboard(sym, handled);
                if (handled)
                    model.handle(key, now);
                break;
            }
            case SDL_TEXTINPUT:
                if (model.text_input_active())
                    model.text_input(event.text.text);
                break;
            case SDL_CONTROLLERDEVICEADDED:
                open_pad(event.cdevice.which);
                break;
            case SDL_JOYDEVICEADDED:
                open_pad(event.jdevice.which);
                break;
            case SDL_CONTROLLERDEVICEREMOVED:
                if (controller && !SDL_GameControllerGetAttached(controller)) {
                    SDL_GameControllerClose(controller);
                    controller = nullptr;
                }
                break;
            case SDL_JOYDEVICEREMOVED:
                if (joystick && !SDL_JoystickGetAttached(joystick)) {
                    SDL_JoystickClose(joystick);
                    joystick = nullptr;
                }
                break;
            case SDL_CONTROLLERBUTTONDOWN: {
                bool handled = false;
                const Key key = key_from_controller(event.cbutton.button, handled);
                if (handled)
                    model.handle(key, now);
                break;
            }
            case SDL_JOYBUTTONDOWN: {
                bool handled = false;
                const Key key = key_from_joystick(event.jbutton.button, handled);
                if (handled)
                    model.handle(key, now);
                break;
            }
            case SDL_CONTROLLERAXISMOTION:
                if (event.caxis.axis <= 1) {
                    static int axis_x = 0;
                    static int axis_y = 0;
                    int &previous = event.caxis.axis == 0 ? axis_x : axis_y;
                    const int next = event.caxis.value > 16000 ? 1
                                     : event.caxis.value < -16000 ? -1
                                                                  : 0;
                    if (next && next != previous) {
                        if (event.caxis.axis == 0)
                            model.handle(next < 0 ? Key::Left : Key::Right, now);
                        else
                            model.handle(next < 0 ? Key::Up : Key::Down, now);
                    }
                    previous = next;
                }
                break;
            case SDL_JOYHATMOTION: {
                static Uint8 previous_hat = SDL_HAT_CENTERED;
                const Uint8 hat = event.jhat.value;
                if ((hat & SDL_HAT_UP) && !(previous_hat & SDL_HAT_UP))
                    model.handle(Key::Up, now);
                if ((hat & SDL_HAT_DOWN) && !(previous_hat & SDL_HAT_DOWN))
                    model.handle(Key::Down, now);
                if ((hat & SDL_HAT_LEFT) && !(previous_hat & SDL_HAT_LEFT))
                    model.handle(Key::Left, now);
                if ((hat & SDL_HAT_RIGHT) && !(previous_hat & SDL_HAT_RIGHT))
                    model.handle(Key::Right, now);
                previous_hat = hat;
                break;
            }
            case SDL_JOYAXISMOTION:
                if (event.jaxis.axis <= 1) {
                    static int joy_x = 0;
                    static int joy_y = 0;
                    int &previous = event.jaxis.axis == 0 ? joy_x : joy_y;
                    const int next = event.jaxis.value > 16000 ? 1
                                     : event.jaxis.value < -16000 ? -1
                                                                  : 0;
                    if (next && next != previous) {
                        if (event.jaxis.axis == 0)
                            model.handle(next < 0 ? Key::Left : Key::Right, now);
                        else
                            model.handle(next < 0 ? Key::Up : Key::Down, now);
                    }
                    previous = next;
                }
                break;
            default:
                break;
            }
        }

        if (model.quit_requested)
            break;

        const bool dirty = model.revision != seen_revision || model.busy(now) || need_present;
        if (dirty) {
            seen_revision = model.revision;
            need_present = false;
            launcher::next::ui::sync(model);
            if (launcher::next::ui::render())
                present(renderer, texture);
            else
                present(renderer, texture);
        }
        SDL_Delay(16);
    }

    if (controller)
        SDL_GameControllerClose(controller);
    if (joystick)
        SDL_JoystickClose(joystick);
    SDL_StopTextInput();
    SDL_DestroyTexture(texture);
    launcher::next::ui::shutdown();
    const std::optional<launcher::next::LaunchRequest> launch = model.launch_request;

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();

    if (launch.has_value())
        return launch_game(config, *launch);
    return 0;
}
} // namespace

int main(int argc, char **argv)
{
    const Options options = parse_args(argc, argv);
    if (options.screenshots)
        return run_screenshots(options);
    return run_interactive(options);
}
