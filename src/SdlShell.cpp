#include "SdlShell.h"
#include "Strings.h"
#include "WeatherWorker.h"

#include <SDL.h>
#include <memory>
#include <stdexcept>
#include <utility>

namespace clockdisplay {
namespace {
[[noreturn]] void fail(const char* operation) { throw std::runtime_error(std::string(operation) + ": " + SDL_GetError()); }
void checked(int status, const char* operation) { if (status < 0) fail(operation); }
struct Sdl {
    Sdl() { checked(SDL_Init(SDL_INIT_VIDEO), "SDL_Init(SDL_INIT_VIDEO)"); }
    ~Sdl() { SDL_Quit(); }
};
using Surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;
using Cairo = std::unique_ptr<cairo_t, decltype(&cairo_destroy)>;
using Texture = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>;
class Frame {
public:
    explicit Frame(SDL_Renderer* renderer) : renderer_(renderer) {}
    bool sync_size(bool reset = false) {
        int w = 0, h = 0;
        checked(SDL_GetRendererOutputSize(renderer_, &w, &h), "SDL_GetRendererOutputSize");
        if (w <= 0 || h <= 0) { drawable_ = false; return false; }
        const bool restored = !drawable_;
        drawable_ = true;
        if (!reset && texture_ && w == viewport_.w && h == viewport_.h) return restored;
        // Keep one surface and one texture; release previous geometry before allocation.
        texture_.reset(); surface_.reset();
        surface_.reset(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h));
        if (cairo_surface_status(surface_.get()) != CAIRO_STATUS_SUCCESS)
            throw std::runtime_error(cairo_status_to_string(cairo_surface_status(surface_.get())));
        texture_.reset(SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h));
        if (!texture_) fail("SDL_CreateTexture");
        checked(SDL_SetTextureBlendMode(texture_.get(), SDL_BLENDMODE_NONE), "SDL_SetTextureBlendMode");
        viewport_ = {0, 0, w, h};
        return true;
    }
    Rect viewport() const { return viewport_; }
    void present(const ClockView& view, const ClockWeatherEngine& engine, DirtyRegion dirty) const {
        if (dirty == DirtyRegion::None || !drawable_) return;
        const auto regions = dirty_rects(viewport_, engine.state(), engine.config(), dirty);
        Cairo cr(cairo_create(surface_.get()), cairo_destroy);
        for (const auto& r : regions) {
            if (r.w <= 0 || r.h <= 0) continue;
            cairo_save(cr.get());
            cairo_rectangle(cr.get(), r.x, r.y, r.w, r.h);
            cairo_clip(cr.get());
            view.render(cr.get(), viewport_, engine.state(), engine.config());
            cairo_restore(cr.get());
            if (cairo_status(cr.get()) != CAIRO_STATUS_SUCCESS) throw std::runtime_error(cairo_status_to_string(cairo_status(cr.get())));
            cairo_surface_flush(surface_.get());
            const int stride = cairo_image_surface_get_stride(surface_.get());
            const auto pixels = cairo_image_surface_get_data(surface_.get()) + static_cast<std::size_t>(r.y) * stride + r.x * 4;
            const SDL_Rect upload{r.x, r.y, r.w, r.h};
            checked(SDL_UpdateTexture(texture_.get(), &upload, pixels, stride), "SDL_UpdateTexture");
        }
        checked(SDL_RenderCopy(renderer_, texture_.get(), nullptr, nullptr), "SDL_RenderCopy");
        SDL_RenderPresent(renderer_);
    }
private:
    SDL_Renderer* renderer_;
    Rect viewport_{};
    Surface surface_{nullptr, cairo_surface_destroy};
    Texture texture_{nullptr, SDL_DestroyTexture};
    bool drawable_ = false;
};
}
int run_sdl(const ConfigSource& source, ConfigSet presets, ClockWeatherEngine& engine, ClockView& view,
            std::shared_ptr<const IWeatherProvider> provider, std::function<void()> after_first_frame,
            std::function<std::shared_ptr<const IWeatherProvider>(const Config&)> factory) {
    const Sdl sdl;
    const auto& cfg = engine.config();
    const auto flags = static_cast<Uint32>(SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE |
                             (cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Clock Kiosk Display", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, cfg.width, cfg.height, flags), SDL_DestroyWindow);
    if (!window) fail("SDL_CreateWindow");
    SDL_SetWindowMinimumSize(window.get(), 240, 160);
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(SDL_CreateRenderer(window.get(), -1, 0), SDL_DestroyRenderer);
    if (!renderer) fail("SDL_CreateRenderer");
    Frame frame(renderer.get());
    frame.sync_size();
    view.replace_fonts(prepare_fonts(cfg, frame.viewport()));
    checked(SDL_ShowCursor(SDL_DISABLE), "SDL_ShowCursor");
    SDL_DisableScreenSaver();
    const auto result_event = SDL_RegisterEvents(1);
    if (result_event == static_cast<Uint32>(-1)) fail("SDL_RegisterEvents");
    struct PendingReload {
        ConfigSet presets;
        ReloadCandidate candidate;
        std::shared_ptr<const IWeatherProvider> provider;
        std::exception_ptr error;
    };
    std::shared_ptr<PendingReload> pending;
    WeatherWorker worker([result_event] {
        SDL_Event wake{};
        wake.type = result_event;
        // If queue is full the loop is already due to wake; it always drains the result slot.
        SDL_PushEvent(&wake);
    });
    worker.configure(std::move(provider), cfg.poll_seconds, engine.generation());
    SDL_ShowWindow(window.get());
    if (frame.sync_size()) engine.invalidate();
    engine.tick();
    frame.present(view, engine, engine.take_dirty());
    if (after_first_frame) after_first_frame();
    const auto process = [&](const SDL_Event& event) {
        if (event.type == SDL_QUIT || (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE)) return false;
        if (event.type == SDL_RENDER_DEVICE_RESET || event.type == SDL_RENDER_TARGETS_RESET) {
            frame.sync_size(true); engine.invalidate();
        } else if (event.type == SDL_WINDOWEVENT) {
            if (frame.sync_size() || event.window.event == SDL_WINDOWEVENT_EXPOSED) engine.invalidate();
        } else if (event.type == SDL_KEYDOWN && !event.key.repeat) {
            switch (event.key.keysym.sym) {
            case SDLK_q: case SDLK_ESCAPE: return false;
            case SDLK_F1: engine.toggle_overlay(); break;
            case SDLK_i: engine.toggle_compact(); break;
            case SDLK_w:
                if (worker.backing_off()) engine.post_toast(en::cooldown);
                else if (engine.request_weather()) worker.request();
                break;
            case SDLK_f: {
                const auto fullscreen = SDL_GetWindowFlags(window.get()) & SDL_WINDOW_FULLSCREEN;
                if (SDL_SetWindowFullscreen(window.get(), fullscreen ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP) != 0)
                    engine.post_toast(en::fullscreen_failed);
                else { frame.sync_size(); engine.invalidate(); }
                break;
            }
            case SDLK_p: {
                FontMap next;
                if (engine.cycle_preset(presets, [&](const Config& c) { next = prepare_fonts(c, frame.viewport()); }))
                    view.replace_fonts(std::move(next));
                break;
            }
            case SDLK_r: {
                if (pending) break;
                try {
                    auto next = std::make_shared<PendingReload>();
                    next->presets = load_config(source);
                    next->candidate.config = next->presets.select(next->presets.initial);
                    prepare_fonts(next->candidate.config, frame.viewport());
                    next->provider = factory(next->candidate.config);
                    worker.stage([next](const std::atomic<bool>& cancel) {
                        try {
                            if (next->provider) {
                                next->candidate.snapshot = next->provider->prepare_reload(cancel);
                                next->candidate.location = next->provider->location();
                            }
                        } catch (...) { next->error = std::current_exception(); }
                    });
                    pending = std::move(next);
                } catch (...) {
                    const auto error = std::current_exception();
                    engine.reload([&]() -> ReloadCandidate { std::rethrow_exception(error); });
                }
                break;
            }
            default: break;
            }
        }
        return true;
    };
    while (true) {
        SDL_Event event{};
        SDL_ClearError();
        const int received = SDL_WaitEventTimeout(&event, engine.next_wakeup_ms());
        if (received == 0 && *SDL_GetError()) fail("SDL_WaitEventTimeout");
        if (received && !process(event)) break;
        for (int i = 0; i < 64 && SDL_PollEvent(&event); ++i) if (!process(event)) return 0;
        if (auto completion = worker.take())
            engine.weather_result(completion->generation, std::move(completion->snapshot), std::move(completion->location));
        if (worker.staged()) {
            FontMap fonts;
            if (engine.reload([&] {
                if (pending->error) std::rethrow_exception(pending->error);
                fonts = prepare_fonts(pending->candidate.config, frame.viewport());
                return std::move(pending->candidate);
            })) {
                presets = std::move(pending->presets);
                view.replace_fonts(std::move(fonts));
                worker.configure(std::move(pending->provider), engine.config().poll_seconds, engine.generation());
            }
            pending.reset();
        }
        engine.tick();
        frame.present(view, engine, engine.take_dirty());
    }
    return 0;
}
}
