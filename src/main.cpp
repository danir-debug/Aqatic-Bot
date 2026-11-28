#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace geode::prelude;

// ---------------------------------------------------------------------------
//  Состояние бота
// ---------------------------------------------------------------------------
namespace bot {
    enum class Mode { Idle, Record, Play };

    // Одно действие: на каком физическом шаге (frame) какая кнопка нажата/отпущена
    struct Action {
        uint32_t frame;
        uint8_t down;
        uint8_t button;
        uint8_t player1;
    };

    inline Mode mode = Mode::Idle;
    inline uint32_t frame = 0;   // счётчик физических шагов с начала попытки
    inline size_t index = 0;     // позиция воспроизведения
    inline std::vector<Action> macro;

    inline bool isMainPlayLayer(GJBaseGameLayer* layer) {
        auto pl = PlayLayer::get();
        return pl && static_cast<GJBaseGameLayer*>(pl) == layer;
    }

    // ---- настройки ----
    inline double getSpeed() {
        return Mod::get()->getSettingValue<double>("speed");
    }

    inline void applySpeed() {
        CCDirector::get()->getScheduler()->setTimeScale(static_cast<float>(getSpeed()));
    }

    inline void resetSpeed() {
        CCDirector::get()->getScheduler()->setTimeScale(1.f);
    }

    // ---- файлы ----
    inline std::string macroName() {
        auto name = Mod::get()->getSettingValue<std::string>("macro-name");
        std::string clean;
        for (char c : name) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') clean += c;
        }
        return clean.empty() ? "macro" : clean;
    }

    inline std::filesystem::path macroPath() {
        return Mod::get()->getSaveDir() / "macros" / (macroName() + ".mbot");
    }

    inline bool save() {
        auto path = macroPath();
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);

        std::ofstream f(path, std::ios::binary);
        if (!f) return false;

        uint32_t version = 1;
        uint32_t count = static_cast<uint32_t>(macro.size());
        f.write("MBOT", 4);
        f.write(reinterpret_cast<char const*>(&version), sizeof(version));
        f.write(reinterpret_cast<char const*>(&count), sizeof(count));
        for (auto const& a : macro) {
            f.write(reinterpret_cast<char const*>(&a.frame), sizeof(a.frame));
            f.write(reinterpret_cast<char const*>(&a.down), 1);
            f.write(reinterpret_cast<char const*>(&a.button), 1);
            f.write(reinterpret_cast<char const*>(&a.player1), 1);
        }
        return static_cast<bool>(f);
    }

    inline bool load() {
        std::ifstream f(macroPath(), std::ios::binary);
        if (!f) return false;

        char magic[4];
        uint32_t version = 0, count = 0;
        f.read(magic, 4);
        f.read(reinterpret_cast<char*>(&version), sizeof(version));
        f.read(reinterpret_cast<char*>(&count), sizeof(count));
        if (!f || std::string(magic, 4) != "MBOT" || version != 1 || count > 10'000'000) return false;

        std::vector<Action> loaded;
        loaded.reserve(count);
        for (uint32_t i = 0; i < count; i++) {
            Action a{};
            f.read(reinterpret_cast<char*>(&a.frame), sizeof(a.frame));
            f.read(reinterpret_cast<char*>(&a.down), 1);
            f.read(reinterpret_cast<char*>(&a.button), 1);
            f.read(reinterpret_cast<char*>(&a.player1), 1);
            if (!f) return false;
            loaded.push_back(a);
        }
        macro = std::move(loaded);
        return true;
    }

    // ---- индикатор в уровне ----
    inline void refreshLabel() {
        auto pl = PlayLayer::get();
        if (!pl) return;
        auto label = typeinfo_cast<CCLabelBMFont*>(pl->getChildByID("aqaticbot-label"));
        if (!label) return;
        switch (mode) {
            case Mode::Record: label->setString("REC"); break;
            case Mode::Play: label->setString("PLAY"); break;
            default: label->setString(""); break;
        }
    }

    inline void notify(std::string const& text, NotificationIcon icon = NotificationIcon::Success) {
        Notification::create(text, icon)->show();
    }
}

// ---------------------------------------------------------------------------
//  Запись и воспроизведение
// ---------------------------------------------------------------------------
class $modify(BotGJBaseGameLayer, GJBaseGameLayer) {
    // Нажатие / отпускание кнопки
    void handleButton(bool down, int button, bool isPlayer1) {
        if (bot::isMainPlayLayer(this)) {
            // Во время воспроизведения игнорируем реальный ввод
            if (bot::mode == bot::Mode::Play) return;

            if (bot::mode == bot::Mode::Record) {
                bot::macro.push_back({
                    bot::frame,
                    static_cast<uint8_t>(down),
                    static_cast<uint8_t>(button),
                    static_cast<uint8_t>(isPlayer1)
                });
            }
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    // Вызывается на каждый физический шаг
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (bot::isMainPlayLayer(this)) {
            if (bot::mode == bot::Mode::Play) {
                while (bot::index < bot::macro.size() && bot::macro[bot::index].frame <= bot::frame) {
                    auto const& a = bot::macro[bot::index++];
                    // Вызов оригинала напрямую, минуя наш хук
                    GJBaseGameLayer::handleButton(a.down != 0, a.button, a.player1 != 0);
                }
            }
            GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
            bot::frame++;
            return;
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(BotPlayLayer, PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();

        auto win = CCDirector::get()->getWinSize();
        auto label = CCLabelBMFont::create("", "bigFont.fnt");
        label->setID("aqaticbot-label");
        label->setScale(.4f);
        label->setOpacity(170);
        label->setAnchorPoint({0.f, 1.f});
        label->setPosition({6.f, win.height - 6.f});
        label->setZOrder(100);
        this->addChild(label);

        bot::frame = 0;
        bot::index = 0;
        bot::applySpeed();
        bot::refreshLabel();
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        bot::frame = 0;
        bot::index = 0;
        // Новая попытка -> запись начинается заново
        if (bot::mode == bot::Mode::Record) bot::macro.clear();
    }

    void levelComplete() {
        PlayLayer::levelComplete();
        if (bot::mode != bot::Mode::Idle) {
            bot::mode = bot::Mode::Idle;
            bot::refreshLabel();
        }
    }

    void onQuit() {
        PlayLayer::onQuit();
        bot::mode = bot::Mode::Idle;
        bot::resetSpeed();
    }
};

// ---------------------------------------------------------------------------
//  Меню в паузе
// ---------------------------------------------------------------------------
class $modify(BotPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("aqaticbot-menu");
        menu->setPosition({0.f, 0.f});

        float x = 60.f;
        float y = win.height / 2 + 100.f;

        auto title = CCLabelBMFont::create("Aqatic Bot", "goldFont.fnt");
        title->setScale(.55f);
        title->setPosition({x, y + 24.f});
        menu->addChild(title);

        auto speedLabel = CCLabelBMFont::create("", "bigFont.fnt");
        speedLabel->setScale(.4f);
        speedLabel->setPosition({x, y - 8 * 30.f + 6.f});
        speedLabel->setString(fmt::format("Speed: x{:.2f}", bot::getSpeed()).c_str());
        menu->addChild(speedLabel);

        auto addButton = [&](char const* text, std::function<void()> cb) {
            auto spr = ButtonSprite::create(text, 80, true, "bigFont.fnt", "GJ_button_01.png", 28.f, .6f);
            auto btn = CCMenuItemExt::createSpriteExtra(spr, [cb](CCMenuItemSpriteExtra*) { cb(); });
            btn->setPosition({x, y});
            menu->addChild(btn);
            y -= 30.f;
        };

        auto self = this;

        addButton("Record", [self]() {
            bot::macro.clear();
            bot::mode = bot::Mode::Record;
            bot::notify("Запись началась");
            self->onRestart(nullptr);
        });

        addButton("Play", [self]() {
            if (bot::macro.empty()) {
                bot::notify("Макрос пуст", NotificationIcon::Error);
                return;
            }
            bot::mode = bot::Mode::Play;
            bot::notify("Воспроизведение");
            self->onRestart(nullptr);
        });

        addButton("Stop", []() {
            bot::mode = bot::Mode::Idle;
            bot::refreshLabel();
            bot::notify(fmt::format("Остановлено ({} действий)", bot::macro.size()), NotificationIcon::Info);
        });

        addButton("Save", []() {
            if (bot::macro.empty()) {
                bot::notify("Нечего сохранять", NotificationIcon::Error);
            } else if (bot::save()) {
                bot::notify("Сохранено: " + bot::macroName());
            } else {
                bot::notify("Ошибка сохранения", NotificationIcon::Error);
            }
        });

        addButton("Load", []() {
            if (bot::load()) {
                bot::notify(fmt::format("Загружено: {} ({} действий)", bot::macroName(), bot::macro.size()));
            } else {
                bot::notify("Не удалось загрузить", NotificationIcon::Error);
            }
        });

        auto changeSpeed = [speedLabel](double delta) {
            double s = std::clamp(bot::getSpeed() + delta, 0.1, 10.0);
            s = std::round(s * 100.0) / 100.0;
            Mod::get()->setSettingValue<double>("speed", s);
            bot::applySpeed();
            speedLabel->setString(fmt::format("Speed: x{:.2f}", s).c_str());
        };

        addButton("Speed +", [changeSpeed]() { changeSpeed(0.25); });
        addButton("Speed -", [changeSpeed]() { changeSpeed(-0.25); });

        this->addChild(menu);
    }
};
