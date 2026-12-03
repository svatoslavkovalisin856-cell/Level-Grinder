// Level Grinder: автоматично проходить рівні зі списку (сторінка за сторінкою).
//
// Схема роботи:
//   LevelBrowserLayer (список)  --[кнопка Grind]-->  LevelInfoLayer (сторінка рівня)
//   LevelInfoLayer: натискає Play (рівень сам завантажується) --> PlayLayer
//   PlayLayer: чекає levelComplete, після паузи виходить (onQuit)
//   Назад на LevelInfoLayer: відкриває наступний рівень (replaceScene)
//   Черга порожня: повертається у список, гортає сторінку, бере нові рівні.
//
// Мод НЕ викликає levelComplete сам. Він чекає, поки рівень пройдеться природно.

#include <Geode/Geode.hpp>
#include <Geode/modify/LevelBrowserLayer.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include <deque>
#include <set>
#include <string>

using namespace geode::prelude;

namespace grinder {

	enum class Phase {
		None,       // нічого не робимо
		WaitInfo,   // чекаємо, поки відкриється сторінка рівня
		Launching,  // натиснули Play, чекаємо завантаження й старт гри
		InPlay,     // рівень запущено
		Returned,   // вийшли з рівня назад на сторінку рівня
		WaitPage    // повернулись у список, чекаємо наступну сторінку
	};

	struct Data {
		bool active = false;
		Phase phase = Phase::None;
		std::deque<Ref<GJGameLevel>> queue;
		std::set<std::string> seen;  // імена рівнів, які вже були в черзі
		std::string currentName;
		int completed = 0;
		int skipped = 0;
		bool levelDone = false;
		bool selfQuit = false;
		bool pageRequested = false;
	};

	inline Data& data() {
		static Data d;
		return d;
	}

	inline bool active() {
		return data().active;
	}

	inline int64_t maxLevels() {
		return Mod::get()->getSettingValue<int64_t>("max-levels");
	}
	inline float exitDelay() {
		return static_cast<float>(Mod::get()->getSettingValue<double>("exit-delay"));
	}
	inline float playTimeout() {
		return static_cast<float>(Mod::get()->getSettingValue<int64_t>("play-timeout"));
	}
	inline float downloadTimeout() {
		return static_cast<float>(Mod::get()->getSettingValue<int64_t>("download-timeout"));
	}

	inline void notify(std::string const& text, NotificationIcon icon = NotificationIcon::None, float time = 1.f) {
		Notification::create(text, icon, time)->show();
	}

	// Додає у чергу рівні, яких ще не було.
	inline void fill(CCArray* levels) {
		if (!levels) return;
		auto& d = data();
		for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
			std::string name = level->m_levelName.c_str();
			if (d.seen.insert(name).second) {
				d.queue.push_back(Ref<GJGameLevel>(level));
			}
		}
	}

	inline void start(CCArray* levels) {
		auto& d = data();
		d = Data();
		d.active = true;
		fill(levels);
	}

	inline void end(std::string const& msg, NotificationIcon icon = NotificationIcon::Info) {
		auto& d = data();
		std::string full = msg + " (пройдено: " + std::to_string(d.completed) +
			", пропущено: " + std::to_string(d.skipped) + ")";
		d.active = false;
		d.phase = Phase::None;
		d.queue.clear();
		d.pageRequested = false;
		notify(full, icon, 4.f);
	}

	inline void openNext(bool replace) {
		auto& d = data();
		if (d.queue.empty()) return;

		Ref<GJGameLevel> level = d.queue.front();
		d.queue.pop_front();

		d.currentName = level->m_levelName.c_str();
		d.phase = Phase::WaitInfo;
		d.levelDone = false;

		notify(
			"Level Grinder: " + std::to_string(d.completed + d.skipped + 1) + " - " + d.currentName
		);

		auto scene = LevelInfoLayer::scene(level.data(), false);
		auto fade = CCTransitionFade::create(0.25f, scene);
		if (replace) {
			CCDirector::get()->replaceScene(fade);
		}
		else {
			CCDirector::get()->pushScene(fade);
		}
	}

}  // namespace grinder

// ---------------------------------------------------------------------------
// Список рівнів
// ---------------------------------------------------------------------------
class $modify(GrindBrowser, LevelBrowserLayer) {
	void addGrindButton() {
		if (this->getChildByID("grind-menu"_spr)) return;

		auto winSize = CCDirector::get()->getWinSize();

		auto spr = ButtonSprite::create("Grind");
		spr->setScale(0.8f);
		auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(GrindBrowser::onGrind));
		btn->setID("grind-button"_spr);

		auto menu = CCMenu::create();
		menu->setID("grind-menu"_spr);
		menu->addChild(btn);
		menu->setPosition({ 60.f, winSize.height * 0.30f });
		this->addChild(menu, 100);

		log::info("Level Grinder: Grind button added");
	}

	bool init(GJSearchObject* object) {
		if (!LevelBrowserLayer::init(object)) return false;
		log::info("Level Grinder: LevelBrowserLayer::init");
		this->addGrindButton();
		return true;
	}

	void onGrind(CCObject*) {
		if (grinder::active()) {
			grinder::end("Level Grinder зупинено");
			return;
		}
		if (!m_levels || m_levels->count() == 0) {
			grinder::notify("Немає рівнів на цій сторінці", NotificationIcon::Error, 2.f);
			return;
		}
		grinder::start(m_levels);
		if (grinder::data().queue.empty()) {
			grinder::end("Немає рівнів для проходження");
			return;
		}
		grinder::openNext(false);
	}

	// Коли повернулись зі сторінки рівня й черга закінчилась: гортаємо сторінку.
	void onEnterTransitionDidFinish() {
		LevelBrowserLayer::onEnterTransitionDidFinish();
		this->addGrindButton();

		auto& d = grinder::data();
		if (grinder::active() && d.phase == grinder::Phase::WaitPage && !d.pageRequested) {
			this->scheduleOnce(schedule_selector(GrindBrowser::grindNextPage), 0.7f);
		}
	}

	void grindNextPage(float) {
		auto& d = grinder::data();
		if (!grinder::active() || d.phase != grinder::Phase::WaitPage || d.pageRequested) return;

		// Якщо стрілка "далі" прихована, це остання сторінка.
		if (m_rightArrow && !m_rightArrow->isVisible()) {
			grinder::end("Дійшли до кінця списку", NotificationIcon::Success);
			return;
		}

		d.pageRequested = true;
		this->onNextPage(nullptr);
		this->scheduleOnce(schedule_selector(GrindBrowser::grindPageTimeout), 20.f);
	}

	void grindPageTimeout(float) {
		auto& d = grinder::data();
		if (grinder::active() && d.phase == grinder::Phase::WaitPage && d.pageRequested) {
			grinder::end("Наступна сторінка не завантажилась", NotificationIcon::Error);
		}
	}

	// Нова сторінка завантажилась: беремо її рівні й продовжуємо.
	void loadLevelsFinished(CCArray* levels, char const* key, int type) {
		LevelBrowserLayer::loadLevelsFinished(levels, key, type);

		auto& d = grinder::data();
		if (!grinder::active() || d.phase != grinder::Phase::WaitPage || !d.pageRequested) return;

		d.pageRequested = false;
		this->unschedule(schedule_selector(GrindBrowser::grindPageTimeout));

		grinder::fill(levels);
		if (d.queue.empty()) {
			grinder::end("Нових рівнів немає, готово", NotificationIcon::Success);
			return;
		}
		grinder::openNext(false);
	}
};

// ---------------------------------------------------------------------------
// Сторінка рівня
// ---------------------------------------------------------------------------
class $modify(GrindInfoLayer, LevelInfoLayer) {
	struct Fields {
		float waited = 0.f;
	};

	bool init(GJGameLevel* level, bool challenge) {
		if (!LevelInfoLayer::init(level, challenge)) return false;

		if (grinder::active() && grinder::data().phase == grinder::Phase::WaitInfo) {
			auto winSize = CCDirector::get()->getWinSize();

			auto spr = ButtonSprite::create("Stop");
			spr->setScale(0.7f);
			auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(GrindInfoLayer::onStopGrind));
			btn->setID("stop-button"_spr);

			auto menu = CCMenu::create();
			menu->setID("stop-menu"_spr);
			menu->addChild(btn);
			menu->setPosition({ 55.f, winSize.height * 0.5f });
			this->addChild(menu, 10);

			this->schedule(schedule_selector(GrindInfoLayer::grindTick), 0.25f);
		}
		return true;
	}

	void onStopGrind(CCObject*) {
		grinder::end("Level Grinder зупинено");
		this->onBack(nullptr);
	}

	// Esc на сторінці рівня зупиняє grinder.
	void keyBackClicked() {
		if (grinder::active()) {
			grinder::end("Level Grinder зупинено");
		}
		LevelInfoLayer::keyBackClicked();
	}

	void grindTick(float dt) {
		auto& d = grinder::data();
		if (!grinder::active()) {
			this->unschedule(schedule_selector(GrindInfoLayer::grindTick));
			return;
		}

		switch (d.phase) {
			case grinder::Phase::WaitInfo: {
				m_fields->waited += dt;
				bool ready = (m_enterTransitionFinished && m_fields->waited > 0.4f) || m_fields->waited > 2.f;
				if (!ready) return;

				m_fields->waited = 0.f;
				d.phase = grinder::Phase::Launching;
				// Play сам завантажує рівень і запускає гру, як при ручному кліку.
				this->onPlay(nullptr);
				break;
			}
			case grinder::Phase::Launching: {
				// Чекаємо, поки PlayLayer переведе нас у InPlay.
				m_fields->waited += dt;
				if (m_fields->waited > grinder::downloadTimeout()) {
					d.phase = grinder::Phase::Returned;  // пропускаємо рівень
				}
				break;
			}
			case grinder::Phase::Returned: {
				this->unschedule(schedule_selector(GrindInfoLayer::grindTick));

				if (d.levelDone) d.completed++;
				else d.skipped++;

				if (d.completed >= grinder::maxLevels()) {
					grinder::end("Досягнуто ліміт рівнів", NotificationIcon::Success);
					this->onBack(nullptr);
				}
				else if (d.queue.empty()) {
					// Сторінка закінчилась: назад у список, там перегорнемо.
					d.phase = grinder::Phase::WaitPage;
					d.pageRequested = false;
					this->onBack(nullptr);
				}
				else {
					grinder::openNext(true);
				}
				break;
			}
			default:
				break;
		}
	}
};

// ---------------------------------------------------------------------------
// Гра
// ---------------------------------------------------------------------------
class $modify(GrindPlayLayer, PlayLayer) {
	bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
		if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;

		auto& d = grinder::data();
		if (grinder::active() && d.phase == grinder::Phase::Launching) {
			d.phase = grinder::Phase::InPlay;
			d.levelDone = false;

			// Якщо рівень не пройшовся за тайм-аут, виходимо й пропускаємо.
			this->runAction(CCSequence::create(
				CCDelayTime::create(grinder::playTimeout()),
				CCCallFunc::create(this, callfunc_selector(GrindPlayLayer::grindExit)),
				nullptr
			));
		}
		return true;
	}

	void levelComplete() {
		PlayLayer::levelComplete();

		auto& d = grinder::data();
		if (!grinder::active() || d.phase != grinder::Phase::InPlay || d.levelDone) return;

		d.levelDone = true;
		this->runAction(CCSequence::create(
			CCDelayTime::create(grinder::exitDelay()),
			CCCallFunc::create(this, callfunc_selector(GrindPlayLayer::grindExit)),
			nullptr
		));
	}

	void grindExit() {
		auto& d = grinder::data();
		if (!grinder::active() || d.phase != grinder::Phase::InPlay) return;

		d.selfQuit = true;
		this->onQuit();
		d.selfQuit = false;
	}

	void onQuit() {
		auto& d = grinder::data();
		bool tracked = grinder::active() &&
			(d.phase == grinder::Phase::InPlay || d.phase == grinder::Phase::Launching);

		PlayLayer::onQuit();

		if (!tracked) return;
		if (d.selfQuit) {
			d.phase = grinder::Phase::Returned;
		}
		else {
			// Ти вийшов із рівня вручну: зупиняємось.
			grinder::end("Level Grinder зупинено (ручний вихід)");
		}
	}
};

// ---------------------------------------------------------------------------
// Головне меню: показує, що мод завантажився
// ---------------------------------------------------------------------------
class $modify(GrindMenuLayer, MenuLayer) {
	bool init() {
		if (!MenuLayer::init()) return false;

		static bool shown = false;
		if (!shown) {
			shown = true;
			log::info("Level Grinder: MenuLayer::init, mod is running");
			Notification::create("Level Grinder v1.0.1 працює", NotificationIcon::Success, 3.f)->show();
		}
		return true;
	}
};
