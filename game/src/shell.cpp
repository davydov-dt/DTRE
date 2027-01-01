#include "shell.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <future>
#include <iostream>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/activity.hpp>
#include <openrts/net/connection.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/ui/fonts.hpp>
#include <openrts/ui/text.hpp>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#endif

#include "key_layout.hpp"
#include "hud_style.hpp"
#include "menu/ui_image.hpp"
#include "menu/ui_sound.hpp"
#include "net_join.hpp"
#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::game {
namespace {

namespace fs = std::filesystem;

constexpr int stage_count = 5;
constexpr const char* stage_names[stage_count] = {
    "Подготовка окружения",
    "Чтение путей и объектов",
    "Подготовка поезда",
    "Загрузка кабины",
    "Финальная проверка",
};

// One fact of the fifty is shown on every launch (the timestamp seeds the
// choice), so the loading screen does not repeat itself.
constexpr const char* launch_facts[] = {
    "Первая железная дорога в России официально открылась 30 октября (11 ноября) 1837 года и соединила Санкт-Петербург с Царским Селом.",
    "Ширина колеи первой Царскосельской дороги составляла 1829 мм (6 футов) — так увеличивали вместимость вагонов и перевозили громоздкие грузы.",
    "Первый паровоз в России построили крепостные умельцы Ефим и Мирон Черепановы в 1834 году на Нижнетагильском заводе; он развивал скорость 13–16 км/ч.",
    "Изначально железные дороги в России не признавали: в 1835 году комиссия решила, что паровые двигатели нужны только для пассажиров, а для торговых путей сохранить лошадиную тягу.",
    "Министр финансов Егор Канкрин считал строительство железной дороги от Казани до Петербурга «на несколько веков преждевременным».",
    "Император Николай I, чтобы побороть страх публики перед новым транспортом, поставил свой экипаж на грузовую платформу и проехал так до Царского Села во время первого рейса.",
    "Транссибирская магистраль — самая длинная железная дорога в мире, её протяжённость составляет 9288,2 км.",
    "Транссиб проходит через 8 часовых поясов и пересекает две части света: Европу (19,1% длины) и Азию (80,9%).",
    "Строительство Транссиба началось в 1891 году с двух сторон — от Владивостока и от Челябинска, а первый камень в фундамент заложил будущий император Николай II.",
    "Амурский мост в Хабаровске длиной 2568 м на момент открытия в 1916 году был крупнейшим мостом Евразии и получил название «Амурское чудо».",
    "Поезд № 1/2 «Россия» преодолевает расстояние от Москвы до Владивостока за 6 суток и 10 минут.",
    "БАМ (Байкало-Амурская магистраль) имеет протяжённость 4287 км и обеспечивает второй выход к Тихому океану.",
    "Северомуйский тоннель на БАМе — самый длинный железнодорожный тоннель в России, его длина составляет 15 343 метра.",
    "Северомуйский тоннель строили дольше всего — его сдали только в 2003 году, а до этого дорога шла в обход.",
    "При строительстве БАМа ворота Северомуйского тоннеля были созданы с применением технологий из ракетостроения.",
    "БАМ строили представители 108 национальностей СССР, что нашло отражение в архитектуре вокзалов.",
    "Почти 60% строителей БАМа были моложе 30 лет; всего в строительстве участвовало около 2 миллионов человек.",
    "За сутки строители БАМа прокладывали по пять километров путей, работая в три смены.",
    "Самая северная действующая железная дорога в мире — линия Обская — Бованенково — Карская протяжённостью 573 км.",
    "На этой северной линии находится самый длинный мост в мире за полярным кругом.",
    "Кругобайкальская железная дорога (КБЖД) — самая короткая по протяжённости, но самая сложная по условиям строительства; её называют «главной рукотворной достопримечательностью Байкала».",
    "На КБЖД на участке протяжённостью 161 км было построено 40 тоннелей, 16 галерей и 470 виадуков и мостов.",
    "Ледокол-паром «Байкал», курсировавший с 1900 года, был самым мощным в мире ледокольным железнодорожным паромом и обеспечивал сквозное сообщение через Байкал.",
    "Первые железнодорожные билеты в России были выполнены из латуни, имели прямоугольную форму и использовались многократно; в народе их называли «жестянками».",
    "Бумажные одноразовые билеты в России были введены только в 1860 году.",
    "Плацкарт появился на первых отечественных вагонах в связи со строительством дороги Санкт-Петербург — Москва; в первых вагонах третьего класса были деревянные скамьи на 90 человек.",
    "Тепловоз ТЭП80 в 1992 году установил неофициальный мировой рекорд скорости для дизельных поездов — 262 км/ч (по некоторым данным, 271 км/ч) на обычной линии Москва — Петербург.",
    "Электропоезд ЭР200 был разработан в 1960-х годах и стал первым советским скоростным электропоездом с конструкционной скоростью 200 км/ч.",
    "Поезд «Сапсан» за 16 лет эксплуатации перевёз более 68 млн пассажиров, а парк вырос с 8 до 20 составов.",
    "Поезд «Аврора» в 2025 году вошёл в Книгу рекордов России как регулярный поезд с наибольшим количеством пассажирских мест — 1504 места в 18-вагонном двухэтажном составе.",
    "Крупнейшая сортировочная станция в России — Екатеринбург-Сортировочный.",
    "Крупнейшая грузовая железнодорожная станция в России и СНГ — Лужская, обслуживающая порт Усть-Луга; на ней работает единственная в России уникальная сортировочная горка.",
    "РЖД проводила поезд весом свыше 100 тысяч тонн: тягу 1028 вагонов обеспечивали 10 двухсекционных локомотивов, распределённых по длине состава.",
    "Регулярное тяжеловесное движение предполагает пропуск поездов массой 7100 тонн и выше, тогда как ещё недавно максимальная масса составляла 6300 тонн.",
    "Первая единая форма одежды для железнодорожников была утверждена в 1878 году и разрабатывалась для разных категорий служащих в зависимости от разрядов.",
    "В СССР первая форменная одежда железнодорожников была введена в 1932 году, а с 2010 года началось поэтапное внедрение новой формы РЖД.",
    "Музей железных дорог России в Санкт-Петербурге — один из крупнейших железнодорожных музеев мира; его площадь составляет 57 тыс. кв. м.",
    "Музейный комплекс состоит из реконструированного паровозного депо XIX века и нового блока, соединённых стеклянной галереей и подвесным мостом.",
    "Первая детская железная дорога была открыта 1 августа 1936 года; сегодня в России действует 27 детских железных дорог, где обучается более 18 тысяч учеников.",
    "Более 60% выпускников детских железных дорог остаются работать в РЖД.",
    "Старейшая детская железная дорога в России находится в Красноярске; она была первой в стране и второй в мире.",
    "Железнодорожные войска России отмечают день создания 6 августа; в 2026 году им исполнилось 175 лет.",
    "Девиз Железнодорожных войск — «Стальные с 1851 года».",
    "Самая высокогорная точка железных дорог России — перевал Мурурин на БАМе, 1323 метра над уровнем моря (по некоторым данным, высшая точка находится на отметке 1624 метра).",
    "Железнодорожный мост через Енисей в Красноярске длиной 907 метров считается самым длинным железнодорожным мостом в России (исключая Крымский мост).",
    "Крымский мост является самым протяжённым в России, его длина — 19 километров, включая железнодорожную часть.",
    "Самое длинное однословное название железнодорожной станции в России — Энгельгардтовская в Смоленской области (40 знаков).",
    "Станция Мариинск на Транссибе уникальна тем, что на ней происходит смена рода тяги с постоянного тока (3 тыс. вольт) на переменный (27 тыс. вольт), что требует смены локомотивов всех транзитных поездов.",
    "Двухсистемные электровозы позволяют сократить стоянку на станциях смены рода тока с 30–40 минут до нескольких минут.",
    "Железнодорожные паромы работают на линии Усть-Луга — Балтийск (Калининградская область); в 2024 году были заказаны два новых парома длиной почти 200 метров.",
};

struct BuildResult {
    std::unique_ptr<viewer::ViewerScene> scene;
    std::string error;
    // A network game's clock, season and weather as the server gave them.
    int minutes = -1;
    int season = -1;
    int weather = -1;
};

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}


// The scene's CPU part on a worker: the VFS over the installation, the
// scenario (if one is chosen) and the route scene itself. No GPU, no window.
BuildResult build_session(const SessionRequest& request, std::atomic<int>& stage, std::atomic<float>& progress,
                          const std::atomic<bool>& cancel) {
    try {
        stage = 0;
        progress = 0.03f;
        auto vfs = std::make_shared<core::Vfs>();
        const auto config = core::load_installation_config(request.root);
        core::mount_installation(*vfs, request.root, config);
        int mount_order = 1000;
        for (const auto& extra : request.mounts) {
            vfs->mount_directory(extra, {.layer = core::VfsLayer::mod, .priority = mount_order++});
        }
        vfs->build_index();
        progress = 0.13f;

        std::optional<core::VirtualPath> route;
        std::shared_ptr<net::RtsConnection> connection;
        std::vector<net::ReceivedPackage> early;
        std::shared_ptr<const net::Snapshot> snapshot;
        int server_minutes = -1, server_season = -1, server_weather = -1;
        if (request.network) {
            connection = std::make_shared<net::RtsConnection>();
            std::string error;
            const auto reply = viewer::login_server(*connection, request.address, request.nick, request.console, &error,
                                                    request.password, request.relay_room, request.relay_ticket);
            if (!reply) return {nullptr, error.empty() ? std::string(viewer::tr("The server did not answer.")) : error};
            if (reply->season < 4) server_season = reply->season;
            if (reply->weather < 3) server_weather = reply->weather;
            progress = 0.25f;
            const auto server_route = net::to_utf8(reply->route);
            const auto bytes = viewer::wait_for_world(*connection, request.address, request.nick, server_route, early,
                                                       request.console, &error, &cancel, request.host, !request.relay_room.empty());
            if (!bytes) {
                connection->close();
                return {nullptr, error.empty() ? std::string(viewer::tr("The server did not send the world.")) : error};
            }
            progress = 0.45f;
            if (const auto folder = viewer::user_data_directory(); !folder.empty()) {
                std::ofstream file(folder / "last_server_snapshot.bin", std::ios::binary);
                if (file)
                    file.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
            }
            auto read = net::read_snapshot(*bytes);
            for (const auto& problem : read.problems) std::cout << viewer::trf("snapshot: %s", problem.c_str()) << '\n';
            if (read.snapshot.time) {
                auto minutes = static_cast<long long>(std::llround(static_cast<double>(*read.snapshot.time) / 60.0));
                minutes %= 24 * 60;
                if (minutes < 0) minutes += 24 * 60;
                server_minutes = static_cast<int>(minutes);
            }
            snapshot = std::make_shared<const net::Snapshot>(std::move(read.snapshot));
            if (const auto folder = core::VirtualPath::parse("ROUTES")) {
                bool found = false;
                for (const auto& entry : vfs->list(*folder)) {
                    if (entry.directory && entry.path.key() == server_route) {
                        route = entry.path;
                        found = true;
                    }
                }
                for (const auto& entry : vfs->list(*folder)) {
                    if (found) break;
                    if (!entry.directory) continue;
                    try {
                        const auto definition = formats::load_route_definition(*vfs, entry.path);
                        if (!definition.route_id.empty() && core::fold_case(definition.route_id) == core::fold_case(server_route)) {
                            route = entry.path;
                            found = true;
                        }
                    } catch (const std::exception&) {
                    }
                }
                if (!found || !vfs->is_directory(*route))
                    return {nullptr, viewer::trf("The server plays route %s, and it is not in the RTS folder.", server_route.c_str())};
            }
            stage = 1;
            progress = 0.55f;
        } else {
            route = core::VirtualPath::parse("ROUTES/" + request.route);
        }
        if (!route) return {nullptr, "Не найден маршрут " + request.route};
        if (!vfs->is_directory(*route)) return {nullptr, "Маршрут " + request.route + " отсутствует в папке игры"};
        if (!request.network) {
            stage = 1;
            progress = 0.2f;
        }

        std::shared_ptr<const formats::Activity> activity;
        core::VirtualPath activity_folder;
        if (!request.activity.empty()) {
            auto file = formats::load_activity(*vfs, *route, request.activity);
            if (!file) return {nullptr, "Не найден сценарий " + request.activity};
            if (!file->activity.ok()) return {nullptr, file->path.str() + ": " + file->activity.error};
            activity_folder = formats::activity_folder(*route, file->file).value_or(core::VirtualPath{});
            activity = std::make_shared<const formats::Activity>(std::move(file->activity));
        }

        viewer::SceneContent content;
        content.vfs = vfs;
        content.consist = request.consist;
        content.path = request.path;
        content.start_state = request.start_state;
        content.situation = request.situation;
        content.start_view = request.start_view;
        content.realistic_air = request.realistic_air;
        content.brakes = request.brakes;
        content.root = request.root;
        content.activity = activity;
        content.activity_folder = activity_folder;
        content.load_game = request.save;
        content.activity_name = request.activity;
        content.snapshot = snapshot;
        content.connection = connection;
        content.server_address = request.address;
        content.early = std::move(early);
        content.console = request.console;
        content.host = request.host;

        auto loaded = viewer::load_route_scene(std::move(content), *route);
        if (!loaded.error.empty()) return {nullptr, loaded.error};
        stage = 2;
        progress = 0.62f;
        BuildResult result;
        result.scene = std::move(loaded.scene);
        result.minutes = server_minutes;
        result.season = server_season;
        result.weather = server_weather;
        return result;
    } catch (const std::exception& error) {
        return {nullptr, std::string("Ошибка загрузки: ") + error.what()};
    } catch (...) {
        return {nullptr, "Неизвестная ошибка загрузки"};
    }
}

#ifdef OPENRTS_HAS_IMGUI
[[nodiscard]] float menu_scale() {
    const auto size = ImGui::GetIO().DisplaySize;
    return (std::min)(size.x / 1920.0f, size.y / 1080.0f);
}

// The exact filled arrow of the mockup's 13x13 SVG.
void arrow_up_right(ImDrawList* draw, const ImVec2 centre, const float size, const ImU32 colour) {
    constexpr ImVec2 outline[] = {
        {1.248f, 12.0478f}, {0.0f, 10.7998f}, {8.856f, 1.9438f}, {1.32f, 2.7598f}, {1.176f, 0.983804f},
        {12.048f, -0.000196457f}, {11.064f, 10.8958f}, {9.288f, 10.7278f}, {10.104f, 3.1918f},
    };
    ImVec2 points[9];
    const auto scale = size / 13.0f;
    const auto origin = ImVec2{centre.x - 6.024f * scale, centre.y - 6.024f * scale};
    for (int i = 0; i < 9; ++i) points[i] = {origin.x + outline[i].x * scale, origin.y + outline[i].y * scale};
    draw->AddConcavePolyFilled(points, 9, colour);
}


void cover(ImDrawList* draw, const WGPUTextureView view, const std::pair<int, int> pixels, const ImVec2 min, const ImVec2 max,
           const float rounding = 0.0f, const ImU32 tint = IM_COL32_WHITE) {
    if (!view || pixels.first <= 0 || pixels.second <= 0) {
        draw->AddRectFilled(min, max, IM_COL32(18, 20, 25, 255), rounding);
        return;
    }
    const auto width = max.x - min.x;
    const auto height = max.y - min.y;
    const auto source = static_cast<float>(pixels.first) / static_cast<float>(pixels.second);
    const auto target = width / (std::max)(height, 1.0f);
    ImVec2 uv0{0.0f, 0.0f}, uv1{1.0f, 1.0f};
    if (target > source) {
        const auto share = source / target;
        uv0.y = (1.0f - share) * 0.5f;
        uv1.y = 1.0f - uv0.y;
    } else {
        const auto share = target / source;
        uv0.x = (1.0f - share) * 0.5f;
        uv1.x = 1.0f - uv0.x;
    }
    draw->AddImageRounded(reinterpret_cast<ImTextureID>(view), min, max, uv0, uv1, tint, rounding);
}

void label(ImDrawList* draw, ImFont* font, const float size, const ImVec2 at, const ImU32 colour, const std::string& text) {
    if (!font) return;
    draw->AddText(font, size, at, colour, text.c_str());
}

[[nodiscard]] ImVec2 label_size(ImFont* font, const float size, const std::string& text) {
    if (!font) return {0.0f, 0.0f};
    return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
}

void label_right(ImDrawList* draw, ImFont* font, const float size, const float right, const float y, const ImU32 colour,
                 const std::string& text) {
    const auto measured = label_size(font, size, text);
    label(draw, font, size, {right - measured.x, y}, colour, text);
}

[[nodiscard]] std::string percent_text(const float value) {
    char text[16]{};
    std::snprintf(text, sizeof text, "%d%%", static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 100.0f)));
    return text;
}

[[nodiscard]] std::string save_name() {
    const auto now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char name[64]{};
    std::strftime(name, sizeof name, "quick-%Y%m%d-%H%M%S", &local);
    return name;
}
#endif

} // namespace

struct GameShell::State {
    explicit State(fs::path directory) : exe_dir(std::move(directory)), menu(exe_dir) {}

    fs::path exe_dir;
    Launcher menu;

    std::unique_ptr<viewer::ViewerScene> session;
    SessionRequest request;
    std::future<BuildResult> build;
    std::shared_ptr<std::atomic<bool>> build_cancel;
    bool building = false;
    bool session_attached = false;
    float build_started = 0.0f;
    std::chrono::steady_clock::time_point load_started{};
    std::size_t loading_tip = 0;
    int frames_in_session = 0;
    bool clock_pending = false;

    std::atomic<int> build_stage{0};
    std::atomic<float> build_progress{0.0f};

    bool paused = false;
    bool pause_settings = false;
    bool pause_full_settings = false;
    bool pause_next = false;
    bool pause_settings_next = false;
    // The close button, Alt+F4 or the pause menu's "leave": asked here, not
    // acted on, so a long trip is never lost to a stray click.
    bool close_prompt = false;
    bool close_app = true;        // false: back to the main menu
    bool close_was_paused = false;
    bool close_confirmed = false;
    // F1: the world stands, the HUD goes, the camera still flies.
    bool photo_mode = false;
    int resume_frames = 0;
    bool resume_requested = false;
    std::string pause_note;
    float pause_hover[6]{};
    float volume = 0.5f;
    float sensitivity = 1.0f;
    float head_motion = 1.0f;

    WGPUDevice device = nullptr;
    WGPUTextureFormat target_format = WGPUTextureFormat_Undefined;
    renderer::ModelRenderer* models = nullptr;
    viewer::ViewerCamera* camera = nullptr;
    audio::AudioEngine* audio = nullptr;

    menu::ImageCache images;
    menu::UiSound ui_sound;
    std::string image_dir;

    [[nodiscard]] int loading_stage() const {
        if (!session) return std::clamp(build_stage.load(), 0, stage_count - 1);
        const auto state = session->loading();
        const std::string_view text = state.stage ? state.stage : "";
        if (text.find("cab") != std::string_view::npos) return 3;
        if (text.find("train") != std::string_view::npos) return 2;
        // The viewer streams the world last, so its "Loading the route" is
        // the tail of the load, not the route reading the CPU part did.
        // Take the stage from the very progress the bar shows: mapping the
        // stage text kept the counter at 02 / 05 for that whole tail.
        const auto value = loading_progress();
        return std::clamp(static_cast<int>(value * static_cast<float>(stage_count)), 1, stage_count - 1);
    }

    [[nodiscard]] float loading_progress() const {
        float value = build_progress.load();
        if (session && session_attached) {
            const auto state = session->loading();
            value = 0.62f + 0.37f * std::clamp(state.progress, 0.0f, 1.0f);
            if (state.done && frames_in_session > 2) value = 1.0f;
        }
        return std::clamp(value, 0.0f, 1.0f);
    }

    [[nodiscard]] bool loading() const {
        if (building) return true;
        if (!session) return false;
        if (!session->loading().done || frames_in_session <= 2) return true;
        // Let the mockup's screen be seen even when a small route loads in
        // one frame: the check screen is part of the game, not a flicker.
        return std::chrono::steady_clock::now() - load_started < std::chrono::milliseconds(2000);
    }

    void start_build(const SessionRequest& next) {
        request = next;
        volume = next.volume;
        if (audio) audio->set_volume(next.volume);
        clock_pending = true;
        load_started = std::chrono::steady_clock::now();
        // The steady clock's ticks are multiples of fifty here, so its
        // count modulo the facts' number was always zero: the same fact on
        // every launch. Draw from random_device and never repeat the last.
        std::random_device random;
        std::uniform_int_distribution<std::size_t> pick(0, std::size(launch_facts) - 1);
        const auto previous_tip = loading_tip;
        loading_tip = pick(random);
        if (loading_tip == previous_tip && std::size(launch_facts) > 1) {
            loading_tip = (loading_tip + 1) % std::size(launch_facts);
        }
        paused = false;
        photo_mode = false;
        pause_settings = false;
        pause_full_settings = false;
        pause_note.clear();
        build_stage = 0;
        build_progress = 0.02f;
        building = true;
        frames_in_session = 0;
        const auto captured = next;
        auto* stage = &build_stage;
        auto* progress = &build_progress;
        build_cancel = std::make_shared<std::atomic<bool>>(false);
        const auto cancelled = build_cancel;
        build = std::async(std::launch::async, [captured, stage, progress, cancelled] {
            return build_session(captured, *stage, *progress, *cancelled);
        });
    }

    void end_session(const std::string& note) {
        if (session) session->detach();
        session.reset();
        session_attached = false;
        paused = false;
        photo_mode = false;
        pause_settings = false;
        pause_full_settings = false;
        clock_pending = false;
        building = false;
        frames_in_session = 0;
        menu.session_finished(note);
    }

    void attach_session() {
        if (!session || session_attached || !device || !models || !camera) return;
        const auto error = session->attach({.device = device, .target_format = target_format, .models = *models, .audio = audio}, *camera);
        if (!error.empty()) {
            session.reset();
            session_attached = false;
            building = false;
            menu.session_failed(error);
            return;
        }
        session_attached = true;
        frames_in_session = 0;
    }
};

GameShell::GameShell(fs::path exe_dir) : state_(std::make_unique<State>(std::move(exe_dir))) {
    state_->image_dir = utf8(state_->exe_dir / "menu");
}

GameShell::~GameShell() {
    // A network join waiting for a train stops as the window closes.
    if (state_->build_cancel) state_->build_cancel->store(true);
    if (state_->build.valid()) {
        try {
            state_->build.wait();
        } catch (...) {
        }
    }
    if (state_->session) state_->session->detach();
}

std::string_view GameShell::title() const {
    if (state_->session) return state_->session->title();
    return "DTRE";
}

bool GameShell::play(std::string route, std::string consist) {
    if (route.empty()) return false;
    const auto root_text = viewer::remembered("root");
    if (!root_text || root_text->empty()) return false;
    SessionRequest request;
    request.root = fs::path(std::u8string(root_text->begin(), root_text->end()));
    request.route = std::move(route);
    request.consist = std::move(consist);
    request.start_view = 1;
    request.sound = true;
    request.volume = state_->volume;
    request.title = request.route;
    if (!request.consist.empty()) request.title += " — " + request.consist;
    state_->start_build(request);
    return true;
}

void GameShell::pause_when_loaded(const bool settings) {
    state_->pause_next = true;
    state_->pause_settings_next = settings;
}

void GameShell::apply_window_options(viewer::WindowOptions& options) const { state_->menu.apply_window_options(options); }

std::string GameShell::attach(const viewer::SceneGpu& gpu, viewer::ViewerCamera& camera) {
    state_->device = gpu.device;
    state_->target_format = gpu.target_format;
    state_->models = &gpu.models;
    state_->camera = &camera;
    state_->audio = gpu.audio;
    state_->images.set_device(gpu.device);
    state_->ui_sound.load(state_->image_dir);
    const auto error = state_->menu.attach(gpu, camera);
    if (!error.empty()) return error;
    if (state_->building || state_->session) state_->load_started = std::chrono::steady_clock::now();
    if (state_->audio) {
        state_->audio->set_volume(state_->volume);
    }
    return {};
}

void GameShell::detach() {
    if (state_->session) {
        state_->session->detach();
        state_->session.reset();
    }
    state_->session_attached = false;
    state_->menu.detach();
    state_->images.clear();
}

void GameShell::update(renderer::ModelRenderer& renderer, viewer::ViewerCamera& camera, const viewer::SceneClock& clock,
                       const viewer::SceneInput& input) {
    auto& s = *state_;
    s.menu.update(renderer, camera, clock, input);
    if (s.resume_frames > 0) {
        // The pause overlay's click lands after update; keep the next frame
        // unpaused even if the scene reports a scenario hold for one tick.
        s.paused = false;
        s.pause_next = false;
        --s.resume_frames;
    }

    if (!s.session && !s.building) {
        if (auto request = s.menu.take_session_request()) s.start_build(*request);
    }

    if (s.building && s.build.valid() && s.build.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        BuildResult result;
        try {
            result = s.build.get();
        } catch (const std::exception& error) {
            result.error = std::string("Ошибка загрузки: ") + error.what();
        } catch (...) {
            result.error = "Неизвестная ошибка загрузки";
        }
        s.building = false;
        if (!result.scene) {
            s.menu.session_failed(result.error.empty() ? "Не удалось загрузить маршрут" : result.error);
        } else {
            if (result.minutes >= 0) s.request.minutes = result.minutes;
            if (result.season >= 0) s.request.season = result.season;
            if (result.weather >= 0) s.request.weather = result.weather;
            // The loading screen took the local choices; the server's now
            // replace them once its scene is here.
            if (s.request.network) s.clock_pending = true;
            s.session = std::move(result.scene);
            s.session_attached = false;
            s.build_progress = 0.62f;
            s.attach_session();
        }
    }

    if (!s.session) return;
    if (s.session->wants_close()) {
        s.end_session("Поездка завершена");
        return;
    }

    viewer::SceneClock session_clock = clock;
    viewer::SceneInput session_input = input;
    if (s.paused || s.photo_mode) {
        session_clock.time_speed = 0.0f;
        session_clock.elapsed = 0.0f;
        session_input = viewer::SceneInput{};
    }
    s.session->update(renderer, camera, session_clock, session_input);
    ++s.frames_in_session;

    if (s.pause_next && s.session->loading().done) {
        s.paused = true;
        s.pause_next = false;
        if (s.pause_settings_next) {
            s.pause_settings_next = false;
            s.menu.open_embedded_settings();
            s.pause_full_settings = true;
        }
    }
    if (s.session->loading().done && s.frames_in_session > 2) s.build_progress = 0.99f;
}

viewer::SceneEnvironment GameShell::environment() const {
    if (state_->session) return state_->session->environment();
    return state_->menu.environment();
}

void GameShell::draw_background(WGPURenderPassEncoder pass, const viewer::FrameView& frame) {
    if (state_->session) state_->session->draw_background(pass, frame);
    else state_->menu.draw_background(pass, frame);
}

void GameShell::submit(renderer::ModelRenderer& renderer, const viewer::FrameView& frame) {
    if (state_->session) state_->session->submit(renderer, frame);
    else state_->menu.submit(renderer, frame);
}

void GameShell::draw_foreground(WGPURenderPassEncoder pass, const viewer::FrameView& frame) {
    if (state_->session) state_->session->draw_foreground(pass, frame);
}

void GameShell::draw_before_translucent(WGPURenderPassEncoder pass, const viewer::FrameView& frame) {
    if (state_->session) state_->session->draw_before_translucent(pass, frame);
}

void GameShell::draw_depth(WGPURenderPassEncoder pass, const std::uint32_t slot, const glm::mat4& view_projection,
                           const renderer::DepthPassKind kind) {
    if (state_->session) state_->session->draw_depth(pass, slot, view_projection, kind);
}

void GameShell::prepare_depth() {
    if (state_->session) state_->session->prepare_depth();
}

void GameShell::before_main_pass(WGPUCommandEncoder encoder, const viewer::FrameView& frame) {
    if (state_->session) state_->session->before_main_pass(encoder, frame);
    else state_->menu.before_main_pass(encoder, frame);
}

void GameShell::draw_after_translucent(WGPURenderPassEncoder pass, const viewer::FrameView& frame) {
    if (state_->session) state_->session->draw_after_translucent(pass, frame);
}

void GameShell::draw_bloom_sources(WGPURenderPassEncoder pass, const viewer::FrameView& frame) {
    if (state_->session) state_->session->draw_bloom_sources(pass, frame);
}

WGPUQuerySet GameShell::occlusion_query_set() const {
    return state_->session ? state_->session->occlusion_query_set() : nullptr;
}

void GameShell::after_main_pass(WGPUCommandEncoder encoder) {
    if (state_->session) state_->session->after_main_pass(encoder);
}

void GameShell::frame_submitted() {
    if (state_->session) state_->session->frame_submitted();
}

std::optional<formats::RoutePosition> GameShell::origin() const {
    return state_->session ? state_->session->origin() : std::nullopt;
}

void GameShell::draw_overlay(const viewer::ViewerCamera& camera) const {
#ifdef OPENRTS_HAS_IMGUI
    auto& s = *state_;
    // The menu's own sounds ring after every window of this frame is drawn:
    // any hovered button plays select, any click plays click.
    const bool ui_sound_active = (!s.session && !s.building) || s.paused;
    // A close request dims everything and owns the input until answered.
    if (s.close_prompt) {
        draw_close_overlay();
        return;
    }
    struct UiSoundTick {
        menu::UiSound& sound;
        bool active;
        ~UiSoundTick() {
            if (active) sound.tick();
        }
    } ui_sound_tick{s.ui_sound, ui_sound_active};

    if (s.session && s.paused && s.pause_full_settings && !s.loading()) {
        // A full-screen settings page owns the whole overlay. Do not submit
        // the driving HUD or route windows above it; resume them on Back.
        draw_pause_settings_overlay();
        return;
    }

    if (s.session) {
        // The route scene's own overlay is its debug page (positions, tile
        // counts, checkboxes): the viewer keeps it in an off-screen window and
        // so does the shell. The train's HUD and the scene's own windows are
        // separate windows and still show.
        ImGui::SetNextWindowPos({-200.0f, -200.0f});
        ImGui::SetNextWindowSize({1.0f, 1.0f});
        ImGui::Begin("##session_unseen", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground
                         | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing
                         | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
        s.session->draw_overlay(camera);
        ImGui::End();
        if (s.loading()) {
            draw_loading_overlay();
            return;
        }

        if (s.paused) {
            if (s.pause_full_settings) draw_pause_settings_overlay();
            else draw_pause_overlay();
            return;
        }

        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !s.session->escape_taken()) {
            s.paused = true;
            s.pause_settings = false;
            s.pause_note.clear();
        }
        return;
    }

    if (s.building) {
        // A network join waiting for a train can be given up with Esc; the
        // menu then says the connection was cancelled.
        if (s.request.network && s.build_cancel && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) s.build_cancel->store(true);
        draw_loading_overlay();
        return;
    }

    s.menu.draw_overlay(camera);
#endif
}

void GameShell::draw_loading_overlay() const {
#ifdef OPENRTS_HAS_IMGUI
    auto& s = *state_;
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();
    const auto margin = 72.0f * scale;

    // The loading screen outranks everything the running scene draws: its
    // content goes to the foreground list, above every window, and the
    // full-screen window keeps the hidden UI from taking the mouse.
    ImGui::SetNextWindowFocus();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
    ImGui::Begin("##loading", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    auto* draw = ImGui::GetForegroundDrawList();

    const auto background = fs::path(s.image_dir) / "emu.png";
    cover(draw, s.images.load(background), s.images.size(background), {0, 0}, display);
    draw->AddRectFilledMultiColor({0, 0}, display, IM_COL32(7, 9, 13, 60), IM_COL32(7, 9, 13, 70), IM_COL32(7, 9, 13, 200),
                                  IM_COL32(7, 9, 13, 180));

    const auto white = IM_COL32(247, 248, 250, 255);
    const auto grey = IM_COL32(168, 174, 185, 255);
    const auto dim = IM_COL32(112, 118, 130, 255);

    label(draw, ui::brand_font(), 34.0f * scale, {margin, 42.0f * scale}, white, "DARK TEAM RAILWAY ENGINE");
    label(draw, ui::body_font(), 14.0f * scale, {margin + 1.0f * scale, 86.0f * scale}, grey, "Инновации в движении");

    const auto panel_height = 227.0f * scale;
    const auto panel_bottom = display.y - 87.0f * scale;
    const auto panel_top = panel_bottom - panel_height;
    const ImVec2 panel_min{margin, panel_top};
    const ImVec2 panel_max{display.x - margin, panel_bottom};
    // The mockup's glass: the train stays visible through the panel, which is
    // a faint dark tint under a soft outline, with a light top sheen and a
    // shadow that lifts it off the picture.
    const auto radius = 24.0f * scale;
    for (int i = 3; i >= 1; --i) {
        const auto grow = static_cast<float>(i) * 3.0f * scale;
        draw->AddRectFilled({panel_min.x - grow, panel_min.y - grow + 2.0f * scale},
                            {panel_max.x + grow, panel_max.y + grow + 2.0f * scale}, IM_COL32(0, 0, 0, 12), radius + grow);
    }
    draw->AddRectFilled(panel_min, panel_max, IM_COL32(10, 14, 22, 58), radius);
    draw->AddRect(panel_min, panel_max, IM_COL32(255, 255, 255, 84), radius, 0, 1.0f * scale);
    // The mockup's inner separator and its progress track.
    draw->AddLine({panel_min.x + 33.0f * scale, panel_min.y + 116.0f * scale},
                  {panel_max.x - 33.0f * scale, panel_min.y + 116.0f * scale}, IM_COL32(255, 255, 255, 40), 1.0f);

    const auto pad = 36.0f * scale;
    label(draw, ui::heading_font(), 26.0f * scale, {panel_min.x + pad, panel_min.y + 32.0f * scale}, white, "Знаете ли вы?");
    const auto tip = std::string(launch_facts[s.loading_tip % std::size(launch_facts)]);
    draw->AddText(ui::body_font(), 17.0f * scale, {panel_min.x + pad, panel_min.y + 70.0f * scale}, grey, tip.c_str(),
                  nullptr, panel_max.x - panel_min.x - pad * 2.0f);

    const auto stage = std::clamp(s.loading_stage(), 0, stage_count - 1);
    char counter[32]{};
    std::snprintf(counter, sizeof counter, "%02d / %02d", stage + 1, stage_count);
    label_right(draw, ui::clock_font(), 29.0f * scale, panel_max.x - pad, panel_min.y + 30.0f * scale, white, counter);

    const auto heading_y = panel_min.y + 144.0f * scale;
    const auto heading_width = label_size(ui::heading_font(), 18.0f * scale, "Загрузка маршрута").x;
    label(draw, ui::heading_font(), 18.0f * scale, {panel_min.x + pad, heading_y}, white, "Загрузка маршрута");
    label(draw, ui::body_font(), 16.0f * scale, {panel_min.x + pad + heading_width + 16.0f * scale, panel_min.y + 146.0f * scale},
          grey, stage_names[stage]);

    const auto progress = s.loading_progress();
    label_right(draw, ui::clock_font(), 32.0f * scale, panel_max.x - pad, panel_min.y + 144.0f * scale, white, percent_text(progress));
    const auto bar_min = ImVec2{panel_min.x + 33.0f * scale, panel_max.y - 35.0f * scale};
    const auto bar_max = ImVec2{panel_max.x - 33.0f * scale, panel_max.y - 32.0f * scale};
    draw->AddRectFilled(bar_min, bar_max, IM_COL32(255, 255, 255, 40), 3.0f * scale);
    draw->AddRectFilled(bar_min, {bar_min.x + (bar_max.x - bar_min.x) * progress, bar_max.y}, white, 3.0f * scale);

    const auto footer_y = display.y - 60.0f * scale;
    label(draw, ui::small_font(), 11.0f * scale, {margin, footer_y}, dim,
          "DARK TEAM  /  Инновации в движении");
    label_right(draw, ui::small_font(), 11.0f * scale, display.x - margin, footer_y, dim, "dark-team.ru");

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
#endif
}

void GameShell::draw_pause_overlay() const {
#ifdef OPENRTS_HAS_IMGUI
    auto& s = *state_;
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();

    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
    ImGui::Begin("##pause", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    auto* draw = ImGui::GetWindowDrawList();
    const auto close_overlay = [&] {
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    };

    draw->AddRectFilled({0, 0}, display, IM_COL32(4, 6, 10, 188));

    const auto width = 470.0f * scale;
    // One interval between every button; the plate hugs them, and a save
    // note gets a line of its own below the last one.
    const auto height = (s.pause_settings ? 430.0f : (s.pause_note.empty() ? 388.0f : 412.0f)) * scale;
    const ImVec2 min{(display.x - width) * 0.5f, (display.y - height) * 0.5f};
    const ImVec2 max{(display.x + width) * 0.5f, (display.y + height) * 0.5f};
    viewer::hud::plate(draw, min, {width, height}, 24.0f * scale);

    const auto pad = 30.0f * scale;
    viewer::hud::text(draw, ui::hud_label_font(), 11.0f * scale, {min.x + pad, min.y + 24.0f * scale}, viewer::hud::dim_colour,
                      "ПАУЗА", 1.6f);
    const bool networked = s.session && s.session->networked();
    viewer::hud::text(draw, ui::hud_title_font(), 28.0f * scale, {min.x + pad, min.y + 44.0f * scale}, viewer::hud::text_colour,
                      viewer::hud::upper(s.pause_settings ? "Настройки" : networked ? "Сетевая игра" : "Одиночная игра"), 0.6f);

    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (s.pause_settings) {
            s.pause_settings = false;
        } else {
            s.paused = false;
            s.pause_next = false;
            s.resume_frames = 2;
            s.resume_requested = true;
            close_overlay();
            return;
        }
    }

    if (s.pause_settings) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{0.22f, 0.22f, 0.22f, 0.9f});
        ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4{0.84f, 0.84f, 0.84f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.84f, 0.84f, 0.84f, 1.0f});
        ImGui::PushFont(ui::hud_text_font());
        ImGui::SetCursorScreenPos({min.x + pad, min.y + 102.0f * scale});
        ImGui::BeginGroup();
        ImGui::SetNextItemWidth(width - pad * 2.0f);
        if (ImGui::SliderFloat("Громкость", &s.volume, 0.0f, 1.0f, "%.2f")) {
            if (s.audio) s.audio->set_volume(s.volume);
            viewer::remember("volume", std::to_string(s.volume));
            s.request.volume = s.volume;
        }
        ImGui::SetNextItemWidth(width - pad * 2.0f);
        if (ImGui::SliderFloat("Чувствительность мыши", &s.sensitivity, 0.1f, 3.0f, "%.2f")) {
            viewer::set_mouse_sensitivity(s.sensitivity);
            viewer::remember("mouse_sensitivity", std::to_string(s.sensitivity));
        }
        ImGui::SetNextItemWidth(width - pad * 2.0f);
        if (ImGui::SliderFloat("Движение головы", &s.head_motion, 0.0f, 1.0f, "%.2f")) {
            viewer::set_head_motion(s.head_motion);
            viewer::remember("head_motion", std::to_string(s.head_motion));
        }
        ImGui::EndGroup();
        ImGui::PopFont();
        ImGui::PopStyleColor(3);

        label(draw, ui::small_font(), 12.0f * scale, {min.x + pad, min.y + height - 78.0f * scale},
              IM_COL32(120, 126, 138, 255), "Остальные настройки — в главном меню.");
    } else {
        constexpr const char* items[4] = {"Продолжить", "Карта маршрута", "Сохранить игру", "Настройки"};
        const auto top = min.y + 104.0f * scale;
        const auto item_height = 44.0f * scale;
        const auto item_gap = 8.0f * scale;
        const auto item_pitch = item_height + item_gap;
        for (int i = 0; i < 4; ++i) {
            const ImVec2 item_min{min.x + pad, top + item_pitch * static_cast<float>(i)};
            const ImVec2 item_max{max.x - pad, item_min.y + item_height};
            ImGui::SetCursorScreenPos(item_min);
            ImGui::PushID(500 + i);
            const bool pressed = ImGui::InvisibleButton("##pause_item", {item_max.x - item_min.x, item_max.y - item_min.y});
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            s.pause_hover[i] += ((hovered ? 1.0f : 0.0f) - s.pause_hover[i]) * (std::min)(1.0f, ImGui::GetIO().DeltaTime * 12.0f);
            const auto h = s.pause_hover[i];
            // The F4 panel's rows: a separator, a faint hover wash, upper-case
            // tracked text and a white highlight instead of a filled button.
            draw->AddLine({min.x + pad, item_min.y - item_gap * 0.5f}, {max.x - pad, item_min.y - item_gap * 0.5f},
                          viewer::hud::separator_colour, 1.0f);
            if (h > 0.01f)
                draw->AddRectFilled(item_min, item_max, IM_COL32(255, 255, 255, static_cast<int>(8 + 10 * h)),
                                    6.0f * scale);
            const auto text_colour = h > 0.35f ? IM_COL32(255, 255, 255, 255)
                                               : (i == 0 ? viewer::hud::text_colour : viewer::hud::label_colour);
            viewer::hud::text(draw, ui::hud_text_font(), 15.0f * scale,
                              {item_min.x + 4.0f * scale, item_min.y + 13.0f * scale}, text_colour,
                              viewer::hud::upper(items[i]), 1.2f);
            const auto arrow_centre = ImVec2{item_max.x - 20.0f * scale, (item_min.y + item_max.y) * 0.5f};
            arrow_up_right(draw, arrow_centre, 12.0f * scale, h > 0.35f ? IM_COL32(255, 255, 255, 255) : viewer::hud::dim_colour);
            if (!pressed) continue;
            switch (i) {
            case 0:
                s.paused = false;
                s.pause_next = false;
                s.pause_settings = false;
                s.resume_frames = 2;
                s.resume_requested = true;
                if (s.session && s.session->paused()) s.session->close_activity_message();
                close_overlay();
                return;
            case 1:
                if (s.session) s.session->open_track_map();
                s.paused = false;
                s.pause_next = false;
                s.resume_frames = 2;
                s.resume_requested = true;
                close_overlay();
                return;
            case 2: {
                const auto name = save_name();
                const auto result = s.session ? s.session->save_game(name) : std::string("nothing to save");
                s.pause_note = result.empty() ? "Игра сохранена: " + name : result;
                break;
            }
            case 3:
                s.menu.open_embedded_settings();
                s.pause_full_settings = true;
                s.sensitivity = viewer::mouse_sensitivity();
                s.head_motion = viewer::head_motion();
                break;
            }
        }

        const ImVec2 exit_min{min.x + pad, top + item_pitch * 4.0f};
        const ImVec2 exit_max{max.x - pad, exit_min.y + item_height};
        ImGui::SetCursorScreenPos(exit_min);
        const bool exit_pressed = ImGui::InvisibleButton("##leave", {exit_max.x - exit_min.x, exit_max.y - exit_min.y});
        const bool exit_hovered = ImGui::IsItemHovered();
        draw->AddLine({min.x + pad, exit_min.y - item_gap * 0.5f}, {max.x - pad, exit_min.y - item_gap * 0.5f},
                      viewer::hud::separator_colour, 1.0f);
        if (exit_hovered)
            draw->AddRectFilled(exit_min, exit_max, IM_COL32(255, 255, 255, 12), 6.0f * scale);
        viewer::hud::text(draw, ui::hud_text_font(), 15.0f * scale, {exit_min.x + 4.0f * scale, exit_min.y + 13.0f * scale},
                          exit_hovered ? IM_COL32(255, 255, 255, 255) : viewer::hud::dim_colour,
                          viewer::hud::upper("Выйти в меню"), 1.2f);
        if (exit_pressed) {
            s.close_prompt = true;
            s.close_app = false;
            s.close_was_paused = true;
            close_overlay();
            return;
        }

        if (!s.pause_note.empty()) {
            label(draw, ui::small_font(), 12.0f * scale, {min.x + pad, max.y - 30.0f * scale},
                  IM_COL32(150, 156, 168, 255), s.pause_note);
        }
    }

    // The full-screen window takes the clicks and keys behind the buttons.
    close_overlay();
#endif
}

void GameShell::draw_pause_settings_overlay() const {
#ifdef OPENRTS_HAS_IMGUI
    auto& s = *state_;
    const auto display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
    ImGui::Begin("##pause_settings", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollWithMouse |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    const bool back = s.menu.draw_embedded_settings();
    // The settings page shares the launcher's persisted master-volume
    // control. Also apply it to the currently running session.
    if (const float volume = s.menu.embedded_volume(); volume != s.volume) {
        s.volume = volume;
        s.request.volume = volume;
        if (s.audio) s.audio->set_volume(volume);
    }
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (back || escape) {
        s.pause_full_settings = false;
        s.pause_settings = false;
    }
#endif
}

bool GameShell::request_close() {
    auto& s = *state_;
    if (s.close_confirmed || s.close_prompt) return true;
    s.close_prompt = true;
    s.close_app = true;
    s.close_was_paused = s.paused;
    s.paused = true;
    s.pause_settings = false;
    s.pause_full_settings = false;
    return true;
}

bool GameShell::wants_close() const { return state_->close_confirmed; }

bool GameShell::photo_mode() const { return state_->photo_mode; }

void GameShell::toggle_photo_mode() {
    auto& s = *state_;
    if (!s.session || s.building || s.session->networked() || s.loading()) return;
    s.photo_mode = !s.photo_mode;
    if (s.photo_mode) {
        s.paused = false;
        s.pause_settings = false;
        s.pause_full_settings = false;
    }
}

std::filesystem::path GameShell::screenshot_folder() const {
    const auto& s = *state_;
    if (s.request.root.empty()) return {};
    return s.request.root / "DTRE_SCREENSHOTS";
}

void GameShell::draw_close_overlay() const {
#ifdef OPENRTS_HAS_IMGUI
    auto& s = *state_;
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();

    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
    ImGui::Begin("##close_confirm", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled({0, 0}, display, IM_COL32(4, 6, 10, 210));

    const auto width = 470.0f * scale;
    const auto height = 176.0f * scale;
    const ImVec2 min{(display.x - width) * 0.5f, (display.y - height) * 0.5f};
    const ImVec2 max{(display.x + width) * 0.5f, (display.y + height) * 0.5f};
    viewer::hud::plate(draw, min, {width, height}, 24.0f * scale);

    const auto pad = 30.0f * scale;
    viewer::hud::text(draw, ui::hud_label_font(), 12.0f * scale, {min.x + pad, min.y + 22.0f * scale},
                      viewer::hud::dim_colour, "ВЫХОД", 1.6f);
    viewer::hud::text(draw, ui::hud_title_font(), 27.0f * scale, {min.x + pad, min.y + 40.0f * scale},
                      viewer::hud::text_colour, s.close_app ? "ЗАКРЫТЬ ИГРУ?" : "ВЫЙТИ В ГЛАВНОЕ МЕНЮ?", 0.6f);

    ImGui::PushFont(ui::hud_text_font());
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.22f, 0.22f, 0.22f, 0.95f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.35f, 0.35f, 0.35f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.45f, 0.45f, 0.45f, 1.0f});
    const auto button_gap = 12.0f * scale;
    const auto button_width = (width - pad * 2.0f - button_gap) * 0.5f;
    const auto button_height = 40.0f * scale;
    const auto buttons_y = min.y + height - 64.0f * scale;
    ImGui::SetCursorScreenPos({min.x + pad, buttons_y});
    if (ImGui::Button("Да", {button_width, button_height})) {
        s.close_prompt = false;
        if (s.close_app) {
            s.close_confirmed = true;
        } else {
            s.end_session("Вы вышли в главное меню");
        }
        ImGui::PopStyleColor(3);
        ImGui::PopFont();
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }
    ImGui::SameLine(0.0f, button_gap);
    if (ImGui::Button("Нет", {button_width, button_height}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        s.close_prompt = false;
        if (!s.close_was_paused) s.paused = false;
    }
    ImGui::PopStyleColor(3);
    ImGui::PopFont();

    if (s.close_app)
        viewer::hud::text(draw, ui::hud_text_font(), 15.0f * scale, {min.x + pad, min.y + 78.0f * scale},
                          IM_COL32(168, 174, 186, 255), "Несохранённая поездка будет потеряна.", 0.3f);
    else
        viewer::hud::text(draw, ui::hud_text_font(), 15.0f * scale, {min.x + pad, min.y + 78.0f * scale},
                          IM_COL32(168, 174, 186, 255), "Поездка завершится, состав и время сохранятся в меню.", 0.3f);

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
#endif
}

bool GameShell::keyboard_captured() const { return state_->session ? state_->session->keyboard_captured() : true; }

void GameShell::open_track_map() {
    if (state_->session) state_->session->open_track_map();
}

bool GameShell::engineer_on_foot() const { return state_->session ? state_->session->engineer_on_foot() : false; }

int GameShell::close_code() const { return state_->session ? state_->session->close_code() : 0; }

bool GameShell::escape_taken() const { return state_->paused || (state_->session && state_->session->escape_taken()); }

bool GameShell::takes_scroll() const { return state_->session && state_->session->takes_scroll(); }

void GameShell::restore_screen_focus() {
    if (state_->session) state_->session->restore_screen_focus();
}

void GameShell::set_cab_switch(const std::uint32_t id, const std::uint32_t value) {
    if (state_->session) state_->session->set_cab_switch(id, value);
}

std::optional<std::pair<std::uint32_t, std::uint32_t>> GameShell::cab_switch_state(const std::uint32_t id) const {
    return state_->session ? state_->session->cab_switch_state(id) : std::nullopt;
}

std::string GameShell::world_report() const { return state_->session ? state_->session->world_report() : std::string(); }

std::optional<double> GameShell::take_time_of_day() {
    return state_->session ? state_->session->take_time_of_day() : std::nullopt;
}

std::optional<viewer::ViewerScene::ServerClock> GameShell::server_clock() const {
    return state_->session ? state_->session->server_clock() : std::nullopt;
}

bool GameShell::networked() const { return state_->session && state_->session->networked(); }

bool GameShell::networked_without_train() const { return state_->session && state_->session->networked_without_train(); }

fs::path GameShell::saves_folder() const { return state_->session ? state_->session->saves_folder() : fs::path(); }

std::vector<std::string> GameShell::saved_games() const { return state_->session ? state_->session->saved_games() : std::vector<std::string>(); }

std::string GameShell::save_game(const std::string& name) {
    return state_->session ? state_->session->save_game(name) : std::string("nothing to save");
}

std::string GameShell::load_game(const fs::path& file, const bool none_allowed) {
    return state_->session ? state_->session->load_game(file, none_allowed) : std::string("nothing to load into");
}

std::optional<viewer::ViewerScene::SavedClock> GameShell::take_saved_clock() {
    auto& s = *state_;
    if (s.session) {
        if (auto clock = s.session->take_saved_clock()) return clock;
    }
    if (!s.clock_pending) return std::nullopt;
    s.clock_pending = false;
    if (!s.request.save.empty()) return std::nullopt;
    viewer::ViewerScene::SavedClock clock;
    clock.time_of_day = static_cast<double>(std::clamp(s.request.minutes, 0, 24 * 60 - 1)) * 60.0;
    clock.season = std::clamp(s.request.season, 0, 3);
    clock.weather = std::clamp(s.request.weather, 0, 2);
    clock.storm = s.request.weather == 3;
    if (clock.storm) clock.weather = 2;
    return clock;
}

bool GameShell::paused() const { return state_->paused || (state_->session && state_->session->paused()); }

bool GameShell::take_resume_request() {
    const bool requested = state_->resume_requested;
    state_->resume_requested = false;
    return requested;
}

viewer::SceneLoading GameShell::loading() const {
    viewer::SceneLoading state;
    state.done = !state_->loading();
    state.progress = state_->loading_progress();
    state.stage = "";
    state.title = state_->request.title;
    return state;
}

std::optional<viewer::ScenePresence> GameShell::presence() const {
    if (state_->session) return state_->session->presence();
    return state_->menu.presence();
}

std::optional<glm::mat4> GameShell::train_car_transform(const std::size_t car) const {
    return state_->session ? state_->session->train_car_transform(car) : std::nullopt;
}

void GameShell::enter_cab() {
    if (state_->session) state_->session->enter_cab();
}

bool GameShell::seated_in_cab() const { return state_->session ? state_->session->seated_in_cab() : false; }

bool GameShell::has_train_panel() const { return state_->session ? state_->session->has_train_panel() : false; }

void GameShell::draw_train_panel() const {
    if (state_->session) state_->session->draw_train_panel();
}

void GameShell::choose_car_menu_item(const int item) {
    if (state_->session) state_->session->choose_car_menu_item(item);
}

void GameShell::uncouple_driven(const std::size_t car) {
    if (state_->session) state_->session->uncouple_driven(car);
}

void GameShell::couple_driven(const bool front) {
    if (state_->session) state_->session->couple_driven(front);
}

void GameShell::drive_unit(const std::size_t unit) {
    if (state_->session) state_->session->drive_unit(unit);
}

void GameShell::stand_at_cab_door(const std::size_t car) {
    if (state_->session) state_->session->stand_at_cab_door(car);
}

void GameShell::stand_at_hand_switch() {
    if (state_->session) state_->session->stand_at_hand_switch();
}

void GameShell::report_hand_switch() const {
    if (state_->session) state_->session->report_hand_switch();
}

void GameShell::stand_at_passage(const std::size_t car) {
    if (state_->session) state_->session->stand_at_passage(car);
}

std::string GameShell::car_menu_report() const {
    return state_->session ? state_->session->car_menu_report() : std::string();
}

void GameShell::close_activity_message() {
    if (state_->session) state_->session->close_activity_message();
}

void GameShell::report_activity() {
    if (state_->session) state_->session->report_activity();
}

std::string GameShell::inspector_report() const {
    return state_->session ? state_->session->inspector_report() : std::string();
}

std::string GameShell::tape_report() const { return state_->session ? state_->session->tape_report() : std::string(); }

std::string GameShell::timetable_report() const {
    return state_->session ? state_->session->timetable_report() : std::string();
}

std::optional<renderer::ShadowFocus> GameShell::shadow_focus() const {
    return state_->session ? state_->session->shadow_focus() : std::nullopt;
}

std::optional<renderer::LightShaftRoom> GameShell::light_shaft_room() const {
    return state_->session ? state_->session->light_shaft_room() : std::nullopt;
}

std::optional<renderer::ShadowFocus> GameShell::lamp_shadow_focus(const viewer::ViewerCamera& camera) const {
    return state_->session ? state_->session->lamp_shadow_focus(camera) : std::nullopt;
}

std::string GameShell::command() const { return state_->menu.command(); }
std::string GameShell::network_command() const { return state_->menu.network_command(); }
std::string GameShell::summary() const { return state_->menu.summary(); }

void GameShell::show_tab(const std::string_view key) { state_->menu.show_tab(key); }

} // namespace openrts::game

