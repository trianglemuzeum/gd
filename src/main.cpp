// Autopilot 2: solve first, then play (GD 2.2091, Geode v6).
//
// Solve: the bot runs the level with the game's own engine, one physics tick at a time, behind
// a black screen with the sound muted. It saves the full game state the way practice
// checkpoints do, tries inputs, and rewinds when one dies (a depth-first search). Moving
// objects, triggers and portals all behave exactly as they do in a real attempt.
// Check: every path found this way is replayed from a real level restart. If that replay
// dies anywhere, the search starts again a bit before that spot.
// Human timing: copies of the run get clicks moved earlier and held longer, but only where the
// game state comes back to exactly the same place afterwards. Each copy is checked again.
// Play: a real attempt then replays one of the checked runs tick by tick. Solve and play drive
// the engine the same way (one 1/240 s step per call, buttons pressed between steps), so the
// replay does what the check did.

#include <Geode/Geode.hpp>
#if defined(GEODE_IS_WINDOWS)
// just the one Windows call needed (no <Windows.h>, so none of its macros)
extern "C" __declspec(dllimport) short __stdcall GetAsyncKeyState(int vKey);
#endif
#include <Geode/fmod/fmod.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/HardStreak.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/RingObject.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/ui/Notification.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;

namespace ap {

using Clock = std::chrono::steady_clock;
constexpr float kTick = 1.f / 240.f;

// =============================================================================== settings

struct Settings {
    bool startOn = true;
    bool popup = true;
    bool blockClicks = true;
    bool human = true;
    bool saveRuns = true;
    int spread = 12;
    int minHold = 8;
    int holdExtra = 12;
    int fakeGrind = 0;
    int step = 2;
    int variants = 3;
    double sliceMs = 60.0;
    // assists
    bool showStatus = true;
    int hitboxScale = 100;
    double slowSpeed = 0.5;
    bool showHitboxes = false;
    bool hitboxesOnDeath = false;
    int waveStyle = 2; // 0 off, 1 60fps snap, 2 wave control
    int snapFps = 60;
    int waveZig = 0;       // zig-zag size in ticks, 0: match how fast you spam
    int waveCps = 10;      // Wave control only takes over when you spam at least this fast (0: always)
    int waveLook = 0;      // Wave control look: 0 even, 1 human (uneven, slight drift), 2 tiny
    bool tunnelGuide = true;
    int shipFeel = 4; // 0 off, else feels like 2x, 3x or 4x speed
    int ufoFeel = 4;
    int swingFeel = 4;
    bool miniShipCalm = true;
    bool swingControl = true;
    int lateClicks = 6;
    int doubleGuard = 8;
    bool shipSpam = true;
    int leniency = 6;
    // click sounds
    bool clickSounds = true;
    bool clickYours = false;
    int clickVolume = 80;
    bool pauseOthers = true;
};

static Settings S;

static void loadSettings() {
    auto mod = Mod::get();
    S.startOn = mod->getSettingValue<bool>("autopilot-on-start");
    S.popup = mod->getSettingValue<bool>("show-popup");
    S.blockClicks = mod->getSettingValue<bool>("block-clicks");
    S.human = mod->getSettingValue<bool>("human-timing");
    S.saveRuns = mod->getSettingValue<bool>("save-runs");
    S.spread = std::clamp((int)mod->getSettingValue<int64_t>("timing-spread"), 0, 60);
    S.minHold = std::clamp((int)mod->getSettingValue<int64_t>("min-hold"), 1, 48);
    S.holdExtra = std::clamp((int)mod->getSettingValue<int64_t>("hold-variation"), 0, 60);
    S.fakeGrind = std::clamp((int)mod->getSettingValue<int64_t>("fake-grind"), 0, 100);
    S.step = std::clamp((int)mod->getSettingValue<int64_t>("decision-step"), 1, 8);
    S.variants = std::clamp((int)mod->getSettingValue<int64_t>("variants"), 0, 10);
    S.sliceMs = std::clamp(mod->getSettingValue<double>("solve-speed"), 5.0, 500.0);
    S.showStatus = mod->getSettingValue<bool>("show-status");
    S.hitboxScale = std::clamp((int)mod->getSettingValue<int64_t>("hitbox-size"), 10, 100);
    S.slowSpeed = std::clamp(mod->getSettingValue<double>("slowmo-speed"), 0.05, 1.0);
    S.showHitboxes = mod->getSettingValue<bool>("show-hitboxes");
    S.hitboxesOnDeath = mod->getSettingValue<bool>("hitboxes-on-death");
    auto waveStyle = mod->getSettingValue<std::string>("wave-assist");
    S.waveStyle = waveStyle == "Off" ? 0 : waveStyle == "60fps snap" ? 1 : 2;
    S.snapFps = std::clamp((int)mod->getSettingValue<int64_t>("wave-snap-fps"), 30, 120);
    S.waveZig = std::clamp((int)mod->getSettingValue<int64_t>("wave-zig-size"), 0, 12);
    S.waveCps = std::clamp((int)mod->getSettingValue<int64_t>("wave-control-cps"), 0, 30);
    auto waveLook = mod->getSettingValue<std::string>("wave-look");
    S.waveLook = waveLook == "Human" ? 1 : waveLook == "Tiny" ? 2 : 0;
    S.tunnelGuide = mod->getSettingValue<bool>("tunnel-guide");
    auto feelOf = [&](char const* key) {
        auto v = mod->getSettingValue<std::string>(key);
        return v == "2x" ? 2 : v == "3x" ? 3 : v == "4x" ? 4 : 0;
    };
    S.shipFeel = feelOf("ship-feel");
    S.ufoFeel = feelOf("ufo-feel");
    S.swingFeel = feelOf("swing-feel");
    S.miniShipCalm = mod->getSettingValue<bool>("mini-ship-calm");
    S.swingControl = mod->getSettingValue<bool>("swing-control");
    S.lateClicks = std::clamp((int)mod->getSettingValue<int64_t>("late-clicks"), 0, 12);
    S.doubleGuard = std::clamp((int)mod->getSettingValue<int64_t>("double-click-guard"), 0, 20);
    S.shipSpam = mod->getSettingValue<bool>("ship-spam-assist");
    S.leniency = std::clamp((int)mod->getSettingValue<int64_t>("click-leniency"), 0, 12);
    S.clickSounds = mod->getSettingValue<bool>("click-sounds");
    S.clickYours = mod->getSettingValue<bool>("click-sounds-yours");
    S.clickVolume = std::clamp((int)mod->getSettingValue<int64_t>("click-volume"), 0, 100);
    S.pauseOthers = mod->getSettingValue<bool>("pause-other-mods");
}

// ================================================================================== state

enum class Mode { Idle, Solving, Playing };

static Mode g_mode = Mode::Idle;
static bool g_active = true;          // flipped by the toggle key
static bool g_gaveUp = false;         // the solve failed in this level; wait for the toggle key
static int g_resolves = 0;            // solves started again here because the run didn't play back
static bool g_inStep = false;         // inside one of our own engine steps
static int g_stepCalls = 0;           // processCommands calls, to tell whether a step happened
static bool g_died = false;           // the player died during a solve step
static bool g_finished = false;       // the level end was reached during a solve step
static bool g_ourReset = false;       // resetLevel was called by the bot
static bool g_externalReset = false;  // something else restarted the level during a solve
static bool g_skipVisibility = false; // fast search: skip the game's per-step object culling

static std::mt19937 g_rng{ std::random_device{}() };

static float rnd01() {
    return std::uniform_real_distribution<float>(0.f, 1.f)(g_rng);
}

// A solved level: the random seed it was solved with, then the input of every tick
// (bit 0 = player 1 holding, bit 1 = player 2 in two-player levels). lines[0] is the plain run,
// the rest are copies with human timing.
struct Run {
    uint64_t seed = 0;
    std::vector<std::vector<uint8_t>> lines;
};

static Run g_run;
static bool g_haveRun = false;
static std::string g_key;

// ================================================================================= engine

static bool isHolding(PlayerObject* p) {
    auto it = p->m_holdingButtons.find(1);
    return it != p->m_holdingButtons.end() && it->second;
}

static bool twoPlayer(PlayLayer* pl) {
    return pl->m_levelSettings && pl->m_levelSettings->m_twoPlayerMode;
}

static bool dualOn(PlayLayer* pl) {
    return pl->m_gameState.m_isDualMode;
}

static void setButton(PlayerObject* p, bool down) {
    if (!p || isHolding(p) == down) return;
    if (down) p->pushButton(PlayerButton::Jump);
    else p->releaseButton(PlayerButton::Jump);
}

// Buttons are pressed directly between steps, never through the game's timestamped input
// queue, so where a click lands inside a step can't depend on the wall clock.
static void applyInput(PlayLayer* pl, uint8_t in) {
    bool a = (in & 1) != 0;
    bool b = twoPlayer(pl) ? (in & 2) != 0 : a;
    setButton(pl->m_player1, a);
    if (dualOn(pl) || twoPlayer(pl)) setButton(pl->m_player2, b);
}

// One physics step through the game's own update. Returns false when the game didn't step
// (not started yet, or still counting down after an unpause).
// One physics step. Right after a restart the game holds still for a couple of updates (its
// resume timer), so that's cleared, and an update that still didn't step is tried again.
static bool stepTick(PlayLayer* pl) {
    for (int tries = 0; tries < 8; ++tries) {
        int before = g_stepCalls;
        pl->m_extraDelta = 0.0;
        pl->m_resumeTimer = 0;
        g_inStep = true;
        pl->GJBaseGameLayer::update(kTick);
        g_inStep = false;
        if (g_stepCalls != before) return true;
        if (pl->m_playerDied || pl->m_levelEndAnimationStarted || !pl->m_started) return false;
    }
    return false;
}

static float percentOf(PlayLayer* pl) {
    if (pl->m_levelLength <= 0.f) return 0.f;
    return std::clamp(pl->m_player1->getPositionX() / pl->m_levelLength * 100.f, 0.f, 100.f);
}

// ---------------------------------------------------------------------------- player state

struct PState {
    float x = 0.f, y = 0.f;
    double vy = 0.0;
    uint32_t bits = 0;
};

struct TickState {
    PState a, b;
};

static uint32_t playerBits(PlayerObject* p) {
    return (uint32_t)p->m_isOnGround | ((uint32_t)p->m_isUpsideDown << 1) | ((uint32_t)p->m_isShip << 2) |
        ((uint32_t)p->m_isBird << 3) | ((uint32_t)p->m_isBall << 4) | ((uint32_t)p->m_isDart << 5) |
        ((uint32_t)p->m_isRobot << 6) | ((uint32_t)p->m_isSpider << 7) | ((uint32_t)p->m_isSwing << 8) |
        ((uint32_t)(p->m_vehicleSize < 1.f) << 9) | ((uint32_t)p->m_isDashing << 10) |
        ((uint32_t)isHolding(p) << 11);
}

static PState pstate(PlayerObject* p) {
    auto pos = p->getPosition();
    return { pos.x, pos.y, p->m_yVelocity, playerBits(p) };
}

static TickState tickState(PlayLayer* pl) {
    TickState s;
    s.a = pstate(pl->m_player1);
    if (dualOn(pl)) s.b = pstate(pl->m_player2);
    return s;
}

static bool samePlayer(PState const& u, PState const& v) {
    return u.bits == v.bits && std::abs(u.x - v.x) < 0.001f && std::abs(u.y - v.y) < 0.001f &&
        std::abs(u.vy - v.vy) < 0.001;
}

static bool sameState(TickState const& u, TickState const& v) {
    return samePlayer(u.a, v.a) && samePlayer(u.b, v.b);
}

// grain 0 is coarse (states within a few units count as the same), 2 is fine
static uint64_t stateHash(PlayLayer* pl, int tick, uint8_t in, int grain) {
    static constexpr double kPos[3] = { 0.25, 1.0, 8.0 };
    static constexpr double kVel[3] = { 8.0, 32.0, 64.0 };
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t v) {
        h ^= (uint64_t)v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    };
    mix(tick);
    mix(in);
    PlayerObject* ps[2] = { pl->m_player1, pl->m_player2 };
    int count = dualOn(pl) ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        auto p = ps[i];
        auto pos = p->getPosition();
        mix(std::llround(pos.x * kPos[grain]));
        mix(std::llround(pos.y * kPos[grain]));
        mix(std::llround(p->m_yVelocity * kVel[grain]));
        mix(playerBits(p));
    }
    return h;
}

// --------------------------------------------------------------------------- saved states

// A practice-style checkpoint plus what it leaves out: the random seed and held buttons.
struct Save {
    Ref<CheckpointObject> cp;
    uint64_t seed = 0;
    std::map<int, bool> held1, held2;
    int tick = 0;
    int gen = 0; // which restart it was made after
};

static int g_resetGen = 0; // counts the bot's restarts

using SaveP = std::shared_ptr<Save>;

// How saved states are made and loaded. The physics check tries each way on the level and keeps
// the first one that gives back exactly the same game. "Practice" makes the checkpoint with
// practice mode on, the way the game makes its own. "Players" also puts both players back from
// the checkpoint after loading it, since loading a checkpoint on its own can leave the player
// where it was.
static bool g_createPractice = false;
static bool g_loadPlayers = false;

static SaveP makeSave(PlayLayer* pl, int tick) {
    bool was = pl->m_isPracticeMode;
    if (g_createPractice) pl->m_isPracticeMode = true;
    CheckpointObject* cp = pl->createCheckpoint();
    if (!cp && !g_createPractice) {
        pl->m_isPracticeMode = true;
        cp = pl->createCheckpoint();
    }
    pl->m_isPracticeMode = was;
    if (!cp) return nullptr;
    auto s = std::make_shared<Save>();
    s->cp = cp;
    s->seed = pl->m_randomSeed;
    s->held1 = pl->m_player1->m_holdingButtons;
    s->held2 = pl->m_player2->m_holdingButtons;
    s->tick = tick;
    s->gen = g_resetGen;
    return s;
}

static void loadSave(PlayLayer* pl, Save const& s) {
    pl->loadFromCheckpoint(s.cp.data());
    if (g_loadPlayers) {
        if (s.cp->m_player1Checkpoint) pl->m_player1->loadFromCheckpoint(s.cp->m_player1Checkpoint);
        if (s.cp->m_player2Checkpoint) pl->m_player2->loadFromCheckpoint(s.cp->m_player2Checkpoint);
    }
    pl->m_randomSeed = s.seed;
    pl->m_player1->m_holdingButtons = s.held1;
    pl->m_player2->m_holdingButtons = s.held2;
    pl->m_extraDelta = 0.0;
    pl->m_levelEndAnimationStarted = false;
    g_died = false;
    g_finished = false;
}

// After any restart the bot makes (solve check, human-timing check, real attempt): same seed,
// nothing held. Solve and play both go through here, so they start identically.
static void normalizeAfterReset(PlayLayer* pl) {
    pl->m_randomSeed = g_run.seed;
    pl->m_extraDelta = 0.0;
    setButton(pl->m_player1, false);
    setButton(pl->m_player2, false);
    g_died = false;
    g_finished = false;
}

static void botReset(PlayLayer* pl) {
    ++g_resetGen;
    g_ourReset = true;
    pl->resetLevel();
    g_ourReset = false;
    normalizeAfterReset(pl);
}

// ================================================================================ sound, UI

static void setMuted(bool muted) {
    auto fm = FMODAudioEngine::sharedEngine();
    if (!fm || !fm->m_system) return;
    FMOD::ChannelGroup* master = nullptr;
    if (fm->m_system->getMasterChannelGroup(&master) == FMOD_OK && master) master->setMute(muted);
}

static Ref<CCLayerColor> g_overlay;
static CCLabelBMFont* g_ovTitle = nullptr;
static CCLabelBMFont* g_ovInfo = nullptr;

static void hideOverlay() {
    if (g_overlay) g_overlay->removeFromParent();
    g_overlay = nullptr;
    g_ovTitle = nullptr;
    g_ovInfo = nullptr;
}

static void showOverlay() {
    hideOverlay();
    auto scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return;
    auto ws = CCDirector::sharedDirector()->getWinSize();
    auto layer = CCLayerColor::create({ 0, 0, 0, 255 });
    if (!layer) return;
    auto title = CCLabelBMFont::create("Autopilot is solving this level", "bigFont.fnt");
    auto info = CCLabelBMFont::create("Starting...", "goldFont.fnt");
    auto hint = CCLabelBMFont::create("Toggle key stops it. The game keeps solving in the background.", "chatFont.fnt");
    if (!title || !info || !hint) return;
    title->setScale(0.6f);
    title->setPosition({ ws.width / 2.f, ws.height / 2.f + 40.f });
    info->setScale(0.7f);
    info->setPosition({ ws.width / 2.f, ws.height / 2.f });
    hint->setScale(0.6f);
    hint->setPosition({ ws.width / 2.f, ws.height / 2.f - 40.f });
    layer->addChild(title);
    layer->addChild(info);
    layer->addChild(hint);
    scene->addChild(layer, 9);
    g_overlay = layer;
    g_ovTitle = title;
    g_ovInfo = info;
}

static void notify(std::string const& text, bool good) {
    if (!S.popup) return;
    Notification::create(text, good ? NotificationIcon::Success : NotificationIcon::Warning, 2.f)->show();
}

// ============================================================================== other mods
// Other mods' hooks on the game's physics make runs that worked in the solver fail for real:
// Click Between Frames splits steps by the wall clock, speed and TPS hacks change the step,
// noclip hides deaths, and practice fixes change what saved states put back. While Autopilot
// solves or plays, those hooks are switched off; they come back when it stops. Switching only
// ever happens at the start of a frame, outside the game's update, so no hook is changed while
// its function is running.

constexpr std::string_view kGameplayFns[] = {
    "GJBaseGameLayer::update",
    "GJBaseGameLayer::processCommands",
    "GJBaseGameLayer::processQueuedButtons",
    "GJBaseGameLayer::handleButton",
    "GJBaseGameLayer::checkCollisions",
    "GJBaseGameLayer::collisionCheckObjects",
    "PlayLayer::destroyPlayer",
    "PlayLayer::resetLevel",
    "PlayLayer::resetLevelFromStart",
    "PlayLayer::createCheckpoint",
    "PlayLayer::loadFromCheckpoint",
    "PlayLayer::removeCheckpoint",
    "PlayLayer::levelComplete",
    "PlayLayer::playEndAnimationToPos",
    "PlayLayer::updateVisibility",
    "PlayLayer::checkForEnd",
    "PlayerObject::update",
    "PlayerObject::pushButton",
    "PlayerObject::releaseButton",
    "PlayerObject::updateRotation",
    "PlayerObject::updateShipRotation",
    "PlayerObject::collidedWithObject",
};

// Globed switches its own hooks on and off as you join and leave levels, and doesn't change the
// physics, so it's left alone.
constexpr std::string_view kNeverPause[] = { "geode.loader", "dankmeme.globed2" };

static bool g_othersPaused = false;  // what is switched off right now
static bool g_othersWanted = false;  // what should be
static bool g_othersQueued = false;
static std::vector<Hook*> g_pausedHooks;

static bool isGameplayFn(std::string_view name) {
    return std::find(std::begin(kGameplayFns), std::end(kGameplayFns), name) != std::end(kGameplayFns);
}

// Other mods with switched-on hooks on the physics.
static std::vector<std::pair<Mod*, std::vector<Hook*>>> otherGameplayHooks() {
    std::vector<std::pair<Mod*, std::vector<Hook*>>> out;
    for (auto mod : Loader::get()->getAllMods()) {
        if (!mod || !mod->isLoaded()) continue;
        std::string id(mod->getID());
        if (id == GEODE_MOD_ID) continue;
        if (std::find(std::begin(kNeverPause), std::end(kNeverPause), id) != std::end(kNeverPause)) continue;
        std::vector<Hook*> hooks;
        for (auto h : mod->getHooks()) {
            if (h && h->isEnabled() && isGameplayFn(h->getDisplayName())) hooks.push_back(h);
        }
        if (!hooks.empty()) out.push_back({ mod, std::move(hooks) });
    }
    return out;
}

// Names of the mods (Globed included) that still hook the physics, for messages.
static std::string gameplayModNames() {
    std::vector<std::string> names;
    for (auto mod : Loader::get()->getAllMods()) {
        if (!mod || !mod->isLoaded()) continue;
        std::string id(mod->getID());
        if (id == GEODE_MOD_ID || id == "geode.loader") continue;
        for (auto h : mod->getHooks()) {
            if (h && h->isEnabled() && isGameplayFn(h->getDisplayName())) {
                names.push_back(std::string(mod->getName()));
                break;
            }
        }
    }
    std::string out;
    for (auto const& n : names) out += (out.empty() ? "" : ", ") + n;
    return out;
}

static void syncOthers() {
    g_othersQueued = false;
    if (g_othersWanted && !g_othersPaused) {
        std::string names;
        for (auto& [mod, hooks] : otherGameplayHooks()) {
            int n = 0;
            for (auto h : hooks) {
                if (h->disable().isOk()) {
                    g_pausedHooks.push_back(h);
                    ++n;
                }
            }
            if (n) names += fmt::format("{}{} ({})", names.empty() ? "" : ", ", std::string(mod->getName()), n);
        }
        g_othersPaused = true;
        log::info("switched off other mods' physics hooks while Autopilot runs: {}", names.empty() ? "none found" : names);
    }
    else if (!g_othersWanted && g_othersPaused) {
        int n = 0;
        for (auto h : g_pausedHooks) {
            if (!h->isEnabled() && h->enable().isOk()) ++n;
        }
        if (n) log::info("switched {} hooks of other mods back on", n);
        g_pausedHooks.clear();
        g_othersPaused = false;
    }
}

static void wantOthersPaused(bool want) {
    g_othersWanted = want;
    if (g_othersPaused != want && !g_othersQueued) {
        g_othersQueued = true;
        queueInMainThread([] { syncOthers(); });
    }
}

// True when Autopilot may run: other mods' physics hooks are off (or that setting is off).
static bool othersReady() {
    wantOthersPaused(S.pauseOthers);
    return !S.pauseOthers || g_othersPaused;
}

// =============================================================================== run files

static std::string levelKey(PlayLayer* pl) {
    uint64_t h = 1469598103934665603ull;
    int id = 0;
    if (auto lvl = pl->m_level) {
        for (unsigned char c : lvl->m_levelString) {
            h ^= c;
            h *= 1099511628211ull;
        }
        id = lvl->m_levelID.value();
    }
    int sx = pl->m_startPosObject ? (int)pl->m_startPosObject->getPositionX() : 0;
    return fmt::format("{}_{:016x}_{}", id, h, sx);
}

static std::filesystem::path runPath() {
    auto dir = Mod::get()->getSaveDir() / (g_key + ".aprun");
    return std::filesystem::path(dir.native());
}

static void saveRun() {
    std::ofstream f(runPath(), std::ios::binary | std::ios::trunc);
    if (!f) return;
    f.write("APR2", 4);
    f.write(reinterpret_cast<char const*>(&g_run.seed), sizeof(g_run.seed));
    uint32_t n = (uint32_t)g_run.lines.size();
    f.write(reinterpret_cast<char const*>(&n), sizeof(n));
    for (auto const& line : g_run.lines) {
        uint32_t len = (uint32_t)line.size();
        f.write(reinterpret_cast<char const*>(&len), sizeof(len));
        f.write(reinterpret_cast<char const*>(line.data()), len);
    }
}

static bool loadRun() {
    std::ifstream f(runPath(), std::ios::binary);
    if (!f) return false;
    char magic[4];
    Run run;
    uint32_t n = 0;
    if (!f.read(magic, 4) || std::string(magic, 4) != "APR2") return false;
    if (!f.read(reinterpret_cast<char*>(&run.seed), sizeof(run.seed))) return false;
    if (!f.read(reinterpret_cast<char*>(&n), sizeof(n)) || n == 0 || n > 64) return false;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t len = 0;
        if (!f.read(reinterpret_cast<char*>(&len), sizeof(len)) || len == 0 || len > 50'000'000) return false;
        std::vector<uint8_t> line(len);
        if (!f.read(reinterpret_cast<char*>(line.data()), len)) return false;
        run.lines.push_back(std::move(line));
    }
    g_run = std::move(run);
    return true;
}

static void deleteRun() {
    std::error_code ec;
    std::filesystem::remove(runPath(), ec);
}

// ================================================================================= solver

constexpr int kSaveGapNear = 24;           // ticks between saved states near the search head
constexpr uint64_t kStuckSteps = 3'000'000; // engine steps without progress before giving up
constexpr size_t kSeenCap = 2'000'000;

struct Node {
    int tick = 0;
    uint8_t opts[4]{};
    uint8_t count = 0;
    uint8_t next = 0;
    bool optsReady = true; // false until the engine has been at this node once
    SaveP save;
};

// A continuous run from a real restart.
struct Runner {
    std::vector<uint8_t> line;
    int t = 0;
    bool record = false;
    std::vector<TickState> states; // states[i]: right after tick i
    std::deque<SaveP> rolling;     // a saved state every 240 ticks, newest last
};

// Building one human-timing copy of the run.
struct Sweep {
    std::vector<uint8_t> line;
    std::vector<int> switches; // ticks where player 1's input changes in the plain run
    size_t k = 0;
    int t = 0;
    int moved = 0;
    // built without saved states: every click moved at once, then checked from a restart, and
    // the moves near wherever it dies are put back
    bool byRestarts = false;
    std::vector<std::pair<int, int>> edits; // [from, to) ticks whose bit 0 is flipped
    int window = 120;
    int repairs = 0;
};

enum class Phase { Check, Search, Verify, Sweep, VerifyVariant };

struct Solver {
    Phase phase = Phase::Search;
    std::vector<Node> path;
    std::vector<uint8_t> inputs;
    std::unordered_set<uint64_t> seen;
    int engineNode = -1;
    int seg = 2;
    int grain = 0;
    bool fast = true;
    bool exact = false; // last resort: rewind by restarting the level and replaying
    int pushes = 0;
    SaveP start;
    SaveP base;
    int bestTick = 0;       // furthest tick in the current search (for the stuck check)
    float bestPct = 0.f;    // furthest the bot has got overall (for the progress screen)
    float curPct = 0.f;
    uint64_t steps = 0;
    uint64_t stepsAtBest = 0;
    int checkStalls = 0;
    bool savesDieAtRestart = false; // saved states only work until the next restart
    struct {
        int node = -1; // the node a replay is bringing the engine to, across frames
        int t = 0;
    } restore;
    struct {
        int stage = 0;
        int pattern = 0;
        std::vector<TickState> a; // the reference run from a restart
        size_t bestLen = 0;
        int at = 0;
        SaveP save;
        std::vector<TickState> c;
        int madeDiff = -1, loadDiff = -1;
    } check;
    int verifyRounds = 0;
    int lastFailTick = -1000000;
    int backoff = 240;
    std::vector<uint8_t> solution;
    std::vector<TickState> baseStates;
    std::vector<std::vector<uint8_t>> variants;
    int variantTries = 0;
    Runner run;
    Sweep sweep;
    Clock::time_point began;
    Clock::time_point lastLog;
};

static std::unique_ptr<Solver> g_solver;

struct Play {
    int line = 0;
    int t = 0;
    double acc = 0.0;
    int attempt = 0;
    int throwAt = -1;
    int baseFails = 0;
    uint8_t lastIn = 0; // the input of the last tick, for the click sounds
};

static Play g_play;

static void finishSolve(PlayLayer* pl);
static void failSolve(PlayLayer* pl, std::string const& why);

// Which input to try first. Cube-like modes: don't click unless it's needed. Ship and wave:
// head back toward the middle of the current section.
static int makeOptions(PlayLayer* pl, uint8_t* opts) {
    auto natural = [&](PlayerObject* p) -> bool {
        if (p->m_isShip || p->m_isDart) {
            bool below = p->getPositionY() < pl->m_gameState.m_portalY;
            return below != p->m_isUpsideDown;
        }
        return false;
    };
    bool a = natural(pl->m_player1);
    if (!(twoPlayer(pl) && dualOn(pl))) {
        opts[0] = a ? 1 : 0;
        opts[1] = a ? 0 : 1;
        return 2;
    }
    bool b = natural(pl->m_player2);
    uint8_t A = a ? 1 : 0, nA = a ? 0 : 1, B = b ? 2 : 0, nB = b ? 0 : 2;
    opts[0] = A | B;
    opts[1] = A | nB;
    opts[2] = nA | B;
    opts[3] = nA | nB;
    return 4;
}

static void noteProgress(PlayLayer* pl, Solver& s, int tick) {
    s.curPct = percentOf(pl);
    if (tick > s.bestTick) {
        s.bestTick = tick;
        s.stepsAtBest = s.steps;
    }
    if (s.curPct > s.bestPct) {
        if ((int)(s.curPct / 5.f) > (int)(s.bestPct / 5.f)) {
            log::info("reached {:.0f}% after {} engine steps", s.curPct, s.steps);
        }
        s.bestPct = s.curPct;
    }
}

// Start (or restart) the search from a saved state, with the inputs that led there.
// Whether a saved state can be loaded: never when saves are off, and only until the next
// restart when the game spoils them at a restart.
static bool saveUsable(Solver const& s, SaveP const& sv) {
    // tick 0 is reached by restarting, never by a save made at the very start
    return sv && sv->tick > 0 && !s.exact && (!s.savesDieAtRestart || sv->gen == g_resetGen);
}

// Start a search at a saved spot. The engine gets there the next time the search runs, by
// loading a usable save or restarting and replaying, a little at a time so the game never
// freezes.
static void searchFrom(PlayLayer* pl, Solver& s, SaveP const& save, std::vector<uint8_t> prefix) {
    (void)pl;
    s.phase = Phase::Search;
    s.base = save;
    s.path.clear();
    s.seen.clear();
    s.inputs = std::move(prefix);
    s.inputs.resize(save->tick);
    Node b;
    b.tick = save->tick;
    b.save = save;
    b.optsReady = false;
    s.path.push_back(std::move(b));
    s.engineNode = -1;
    s.restore.node = -1;
    s.bestTick = save->tick;
    s.stepsAtBest = s.steps;
}

// Bring the engine to path node k: load the nearest usable saved state at or before it, or
// restart, then replay the recorded inputs (continueRestore does the replay).
static void beginRestore(PlayLayer* pl, Solver& s, int k) {
    int j = k;
    while (j >= 0 && !saveUsable(s, s.path[j].save)) --j;
    if (j >= 0) {
        loadSave(pl, *s.path[j].save);
        s.restore.t = s.path[j].tick;
    }
    else {
        botReset(pl);
        s.restore.t = 0;
    }
    s.restore.node = k;
}

// Replays toward the node beginRestore picked. False when the frame's time ran out first; it
// carries on from there next frame.
static bool continueRestore(PlayLayer* pl, Solver& s, Clock::time_point deadline) {
    int k = s.restore.node;
    int to = s.path[k].tick;
    bool replayed = s.restore.t < to;
    while (s.restore.t < to) {
        if ((s.restore.t & 127) == 0 && Clock::now() >= deadline) return false;
        applyInput(pl, s.inputs[s.restore.t]);
        stepTick(pl);
        ++s.steps;
        ++s.restore.t;
    }
    s.restore.node = -1;
    if (replayed && to > 0 && !g_died && !s.exact) s.path[k].save = makeSave(pl, to);
    if (!s.path[k].optsReady) {
        s.path[k].count = (uint8_t)makeOptions(pl, s.path[k].opts);
        s.path[k].optsReady = true;
    }
    s.engineNode = k;
    return true;
}

// Keep saved states dense near the head of the search and sparse further back.
static void thinSaves(Solver& s) {
    if (s.path.empty()) return;
    int head = s.path.back().tick;
    int lastKept = -1000000;
    for (size_t i = 0; i < s.path.size(); ++i) {
        auto& n = s.path[i];
        if (!n.save) continue;
        if (i == 0) {
            lastKept = n.tick;
            continue;
        }
        int age = head - n.tick;
        int gap = age < 480 ? kSaveGapNear : age < 2400 ? 240 : 960;
        if (n.tick - lastKept < gap) n.save.reset();
        else lastKept = n.tick;
    }
}

static void startRunner(PlayLayer* pl, Runner& r, std::vector<uint8_t> line, bool record) {
    r = Runner{};
    r.line = std::move(line);
    r.record = record;
    botReset(pl);
}

// 0 = still running, 1 = reached the end, 2 = died (r.t is the tick it died on)
static int runnerSlice(PlayLayer* pl, Runner& r, Clock::time_point deadline) {
    while (Clock::now() < deadline) {
        uint8_t in = r.t < (int)r.line.size() ? r.line[r.t] : 0;
        applyInput(pl, in);
        if (!stepTick(pl)) return 0;
        ++r.t;
        if (r.record) r.states.push_back(tickState(pl));
        if (g_died) return 2;
        if (g_finished) return 1;
        if (r.t > (int)r.line.size() + 240) return 2;
        if (r.t % 240 == 0) {
            if (auto sv = makeSave(pl, r.t)) {
                r.rolling.push_back(sv);
                if (r.rolling.size() > 12) r.rolling.pop_front();
            }
        }
    }
    return 0;
}

static void searchSucceeded(PlayLayer* pl, Solver& s) {
    s.solution = s.inputs;
    log::info("found a path to the end ({} ticks), checking it from a restart", s.solution.size());
    s.phase = Phase::Verify;
    startRunner(pl, s.run, s.solution, true);
}

// The search ran out of options from its current starting point.
static void searchExhausted(PlayLayer* pl, Solver& s) {
    if (s.base && s.base->tick > 0) {
        // start further back, from the restart if nothing older is saved
        int want = s.base->tick - 1200;
        SaveP older = s.start;
        for (auto const& sv : s.run.rolling) {
            if (sv && sv->tick <= want && sv->tick > older->tick) older = sv;
        }
        log::info("no way on from tick {}, searching again from tick {}", s.base->tick, older->tick);
        std::vector<uint8_t> prefix(s.run.line.begin(), s.run.line.begin() + std::min<size_t>(older->tick, s.run.line.size()));
        searchFrom(pl, s, older, std::move(prefix));
        return;
    }
    if (s.grain < 2) {
        ++s.grain;
        s.seg = std::min(s.seg, s.grain == 1 ? 1 : s.seg);
        log::info("no way found, searching again more finely (level {}, {}-tick decisions)", s.grain, s.seg);
        searchFrom(pl, s, s.start, {});
        return;
    }
    failSolve(pl, fmt::format("Autopilot couldn't get past {:.0f}%", s.bestPct));
}

static void searchSlice(PlayLayer* pl, Solver& s, Clock::time_point deadline) {
    while (Clock::now() < deadline) {
        if (s.path.empty()) {
            searchExhausted(pl, s);
            return;
        }
        int k = (int)s.path.size() - 1;
        if (s.path[k].optsReady && s.path[k].next >= s.path[k].count) {
            s.path.pop_back();
            if (s.engineNode >= k) s.engineNode = -1;
            continue;
        }
        if (s.engineNode != k) {
            if (s.restore.node != k) beginRestore(pl, s, k);
            if (!continueRestore(pl, s, deadline)) return;
            continue;
        }
        uint8_t o = s.path[k].opts[s.path[k].next++];
        int t0 = s.path[k].tick;
        s.inputs.resize(t0);
        bool dead = false, fin = false, stalled = false;
        for (int i = 0; i < s.seg; ++i) {
            applyInput(pl, o);
            if (!stepTick(pl)) {
                stalled = true;
                break;
            }
            s.inputs.push_back(o);
            ++s.steps;
            if (g_died) {
                dead = true;
                break;
            }
            if (g_finished) {
                fin = true;
                break;
            }
        }
        s.engineNode = -1;
        if (stalled) {
            s.path[k].next--;
            return;
        }
        if (fin) {
            searchSucceeded(pl, s);
            return;
        }
        int nt = (int)s.inputs.size();
        noteProgress(pl, s, nt);
        if (s.steps - s.stepsAtBest > (s.exact ? kStuckSteps * 10 : kStuckSteps)) {
            failSolve(pl, fmt::format("Autopilot got stuck at {:.0f}%", s.bestPct));
            return;
        }
        if (dead) continue;
        if (s.seen.size() > kSeenCap) s.seen.clear();
        if (!s.seen.insert(stateHash(pl, nt, o, s.grain)).second) continue;

        Node c;
        c.tick = nt;
        c.count = (uint8_t)makeOptions(pl, c.opts);
        bool needSave = true;
        for (int i = k; i >= 0 && i > k - 64; --i) {
            if (s.path[i].save) {
                needSave = nt - s.path[i].tick >= kSaveGapNear;
                break;
            }
        }
        if (needSave && !s.exact) c.save = makeSave(pl, nt);
        s.path.push_back(std::move(c));
        s.engineNode = k + 1;
        if (++s.pushes % 64 == 0) thinSaves(s);
    }
}

// A replay from a restart died at tick d: the saved states drifted from the real thing.
// Search again from a state saved during that replay, a little before the spot.
static void verifyFailed(PlayLayer* pl, Solver& s, int d) {
    if (++s.verifyRounds > 40) {
        failSolve(pl, fmt::format("Autopilot's run kept failing the check near {:.0f}%", s.bestPct));
        return;
    }
    if (s.fast && s.verifyRounds >= 2) {
        s.fast = false;
        log::info("turning off fast search for this level");
    }
    bool sameSpot = std::abs(d - s.lastFailTick) < 240;
    s.backoff = sameSpot ? std::min(s.backoff * 2, 7200) : 240;
    if (sameSpot && s.backoff >= 1920 && !s.exact) {
        s.exact = true;
        s.backoff = 480;
        log::info("saved states don't match real attempts here, rewinding by restarting instead (slower)");
    }
    s.lastFailTick = d;
    int want = d - s.backoff;
    SaveP from = s.start;
    for (auto const& sv : s.run.rolling) {
        if (sv && sv->tick <= want && sv->tick > from->tick) from = sv;
    }
    log::info("the check died at tick {}, searching again from tick {}", d, from->tick);
    s.grain = 0;
    std::vector<uint8_t> prefix(s.run.line.begin(), s.run.line.begin() + std::min<size_t>(from->tick, s.run.line.size()));
    s.seg = S.step;
    searchFrom(pl, s, from, std::move(prefix));
}

// ---------------------------------------------------------------------------- physics check
// Before solving, the bot checks how far it can trust the game, one short run per frame so the
// game never freezes. A run from a restart is the ground truth: two of them must match tick
// for tick, or nothing the solver finds would work for real. Then it tries each way of making
// and loading saved states (see makeSave) on a save made mid-run: playing on after making it,
// loading it, and loading it after another restart must all give the same game as the run from
// the restart. The first way that passes is used; if none does, the solver rewinds by
// restarting. Skipping object culling must also give the same run, or fast search stays off.

constexpr int kCheckTicks = 720;
constexpr int kCheckSaveAt = 120;
constexpr int kCheckPatterns = 3;
constexpr int kCheckWays = 4; // {normal, practice} make x {checkpoint only, checkpoint + players} load

static uint8_t checkInput(int pattern, int t) {
    switch (pattern) {
        case 0: return (t % 48) < 10 ? 1 : 0; // short jumps
        case 1: return 0;                      // nothing
        default: return 1;                     // holding
    }
}

// Plays a check pattern from tick `from` for up to n ticks, stopping at a death or the end.
// False if the game didn't step.
static bool checkPlay(PlayLayer* pl, Solver& s, int pattern, int from, int n, std::vector<TickState>& out) {
    for (int t = from; t < from + n; ++t) {
        applyInput(pl, checkInput(pattern, t));
        if (!stepTick(pl)) return false;
        ++s.steps;
        out.push_back(tickState(pl));
        if (g_died || g_finished) break;
    }
    return true;
}

// The first index where two runs differ, or -1.
static int firstDifference(std::vector<TickState> const& a, size_t aFrom, std::vector<TickState> const& b) {
    size_t n = a.size() > aFrom ? std::min(a.size() - aFrom, b.size()) : 0;
    for (size_t i = 0; i < n; ++i) {
        if (!sameState(a[aFrom + i], b[i])) return (int)i;
    }
    if (a.size() - std::min(a.size(), aFrom) != b.size()) return (int)n;
    return -1;
}

// What differs at index i, for the log.
static std::string describeDifference(std::vector<TickState> const& a, size_t aFrom, std::vector<TickState> const& b, int i) {
    size_t ia = aFrom + (size_t)i;
    if (ia >= a.size() || (size_t)i >= b.size()) return "one run ended before the other";
    auto const& u = a[ia].a;
    auto const& v = b[(size_t)i].a;
    return fmt::format("x {:.3f} vs {:.3f}, y {:.3f} vs {:.3f}, y speed {:.3f} vs {:.3f}, flags {:x} vs {:x}",
        u.x, v.x, u.y, v.y, u.vy, v.vy, u.bits, v.bits);
}

static void finishCheck(PlayLayer* pl, Solver& s) {
    searchFrom(pl, s, s.start, {});
}

// One stage of the check. False when the game didn't step and the stage has to run again.
static bool physicsCheck(PlayLayer* pl, Solver& s) {
    auto& c = s.check;
    auto tail = [&](int diff) { return diff < 0 ? -1 : diff + c.at; };
    auto verdict = [&](int diff, std::vector<TickState> const& other, size_t from) {
        return diff < 0 ? std::string("same")
                        : fmt::format("differ from tick {} ({})", diff + (int)from, describeDifference(c.a, from, other, diff));
    };
    // stages 0-2: pick the check pattern that survives longest
    if (c.stage < kCheckPatterns) {
        std::vector<TickState> run;
        botReset(pl);
        if (!checkPlay(pl, s, c.stage, 0, kCheckTicks, run)) return false;
        if (run.size() > c.bestLen) {
            c.bestLen = run.size();
            c.pattern = c.stage;
            c.a = std::move(run);
        }
        ++c.stage;
        return true;
    }
    // stage 3: restarts must repeat
    if (c.stage == kCheckPatterns) {
        std::vector<TickState> b;
        botReset(pl);
        if (!checkPlay(pl, s, c.pattern, 0, kCheckTicks, b)) return false;
        int diff = firstDifference(c.a, 0, b);
        log::info("physics check: restarts {}", verdict(diff, b, 0));
        if (diff >= 0) {
            auto names = gameplayModNames();
            failSolve(pl, names.empty()
                ? std::string("Autopilot can't solve this level: it doesn't play the same way twice")
                : fmt::format("Autopilot can't solve this: the game doesn't play the same way twice. Try turning off: {}", names));
            return true;
        }
        ++c.stage;
        return true;
    }
    // stage 4: skipping object culling
    if (c.stage == kCheckPatterns + 1) {
        std::vector<TickState> e;
        botReset(pl);
        g_skipVisibility = true;
        bool stepped = checkPlay(pl, s, c.pattern, 0, kCheckTicks, e);
        g_skipVisibility = false;
        if (!stepped) return false;
        int diff = firstDifference(c.a, 0, e);
        s.fast = diff < 0;
        log::info("physics check: fast search {}", verdict(diff, e, 0));
        c.at = std::min<int>(kCheckSaveAt, (int)c.a.size() / 2);
        if (c.at < 10) {
            s.exact = true;
            log::info("physics check: the level ends the check too early to test saved states, rewinding by restarting");
            finishCheck(pl, s);
            return true;
        }
        ++c.stage;
        return true;
    }
    // then three stages per way of making and loading saves
    int k = c.stage - (kCheckPatterns + 2);
    int way = k / 3;
    int part = k % 3;
    if (way >= kCheckWays) {
        g_createPractice = false;
        g_loadPlayers = false;
        s.exact = true;
        log::info("physics check: no way of loading saved states gives the same game, rewinding by restarting instead (slower)");
        finishCheck(pl, s);
        return true;
    }
    g_createPractice = way >= 2;
    g_loadPlayers = way % 2 == 1;
    auto wayName = fmt::format("{} make, {}", g_createPractice ? "practice" : "normal", g_loadPlayers ? "checkpoint and players load" : "checkpoint load");
    auto nextWay = [&] { c.stage = kCheckPatterns + 2 + (way + 1) * 3; };
    if (part == 0) {
        std::vector<TickState> pre;
        botReset(pl);
        if (!checkPlay(pl, s, c.pattern, 0, c.at, pre)) return false;
        c.save = makeSave(pl, c.at);
        if (!c.save) {
            log::info("physics check, saves ({}): couldn't make one", wayName);
            nextWay();
            return true;
        }
        c.c.clear();
        if (!checkPlay(pl, s, c.pattern, c.at, kCheckTicks - c.at, c.c)) return false;
        c.madeDiff = firstDifference(c.a, (size_t)c.at, c.c);
        ++c.stage;
        return true;
    }
    if (part == 1) {
        std::vector<TickState> f;
        loadSave(pl, *c.save);
        if (!checkPlay(pl, s, c.pattern, c.at, kCheckTicks - c.at, f)) return false;
        c.loadDiff = firstDifference(c.a, (size_t)c.at, f);
        log::info("physics check, saves ({}): making one {}, loading one {}", wayName,
            verdict(c.madeDiff, c.c, (size_t)c.at), verdict(c.loadDiff, f, (size_t)c.at));
        if (c.madeDiff >= 0 || c.loadDiff >= 0) nextWay();
        else ++c.stage;
        return true;
    }
    std::vector<TickState> d;
    botReset(pl);
    loadSave(pl, *c.save);
    if (!checkPlay(pl, s, c.pattern, c.at, kCheckTicks - c.at, d)) return false;
    int diff = firstDifference(c.a, (size_t)c.at, d);
    log::info("physics check, saves ({}): loading one after a restart {}", wayName, verdict(diff, d, (size_t)c.at));
    s.savesDieAtRestart = diff >= 0;
    log::info("using saved states ({}){}", wayName, s.savesDieAtRestart ? ", remade after each restart" : "");
    c.save.reset();
    (void)tail;
    finishCheck(pl, s);
    return true;
}

// --------------------------------------------------------------------------- human timing

static void buildCopyByRestarts(PlayLayer* pl, Solver& s);

static void startSweep(PlayLayer* pl, Solver& s) {
    s.phase = Phase::Sweep;
    s.sweep = Sweep{};
    s.sweep.line = s.solution;
    auto const& line = s.solution;
    for (int t = 1; t < (int)line.size(); ++t) {
        if ((line[t] ^ line[t - 1]) & 1) s.sweep.switches.push_back(t);
    }
    if (s.exact) {
        buildCopyByRestarts(pl, s);
        return;
    }
    botReset(pl);
}

static void nextVariantOrFinish(PlayLayer* pl, Solver& s) {
    if ((int)s.variants.size() >= S.variants || s.variantTries >= S.variants * 2) {
        finishSolve(pl);
        return;
    }
    ++s.variantTries;
    startSweep(pl, s);
}

static int triangular(int lo, int hi) {
    if (hi <= lo) return lo;
    float u = (rnd01() + rnd01()) * 0.5f;
    return lo + (int)std::floor(u * (hi - lo + 1));
}

// Move one click (or let go of one later) and keep the change only if the game state comes
// back to exactly the plain run's state before the next click.
static bool sweepOne(PlayLayer* pl, Solver& s) {
    auto& w = s.sweep;
    auto& line = w.line;
    int n = (int)line.size();
    int at = w.switches[w.k];
    bool press = (line[at] & 1) != 0;
    int next = w.k + 1 < w.switches.size() ? w.switches[w.k + 1] : n;

    int s0 = std::max(w.t, at - S.spread - 3);
    for (; w.t < s0; ++w.t) {
        applyInput(pl, line[w.t]);
        stepTick(pl);
        if (g_died) return false;
    }
    auto cp = makeSave(pl, s0);
    if (!cp) return false;

    // the change, as [from, to) ticks whose bit 0 flips
    std::vector<std::pair<int, int>> tries;
    if (press) {
        // where the previous hold really ends in the line (it may have been lengthened)
        int prevEnd = at - 1;
        while (prevEnd >= 0 && !(line[prevEnd] & 1)) --prevEnd;
        int room = at - (prevEnd + 1) - 2;
        int maxShift = std::min({ S.spread, room, at - s0 });
        if (maxShift >= 1) {
            int d = triangular(1, maxShift);
            tries.push_back({ at - d, at });
            if (d > 1) tries.push_back({ at - d / 2, at });
        }
    }
    else {
        int start = at - 1;
        while (start > 0 && (line[start - 1] & 1)) --start;
        int len = at - start;
        int room = next - at - 2;
        int want = (int)std::floor(S.holdExtra * rnd01());
        if (len < S.minHold) want += S.minHold - len;
        want = std::min(want, room);
        if (want >= 1) {
            tries.push_back({ at, at + want });
            if (want > 1) tries.push_back({ at, at + want / 2 });
        }
    }

    bool kept = false;
    for (auto [from, to] : tries) {
        loadSave(pl, *cp);
        for (int t = from; t < to; ++t) line[t] ^= 1;
        int limit = std::min({ n, next + 60, s0 + 600 });
        bool ok = false;
        for (int t = s0; t < limit; ++t) {
            applyInput(pl, line[t]);
            stepTick(pl);
            if (g_died || g_finished) break;
            if (t >= to && t < (int)s.baseStates.size() && sameState(tickState(pl), s.baseStates[t])) {
                ok = true;
                break;
            }
        }
        if (ok) {
            kept = true;
            ++w.moved;
            break;
        }
        for (int t = from; t < to; ++t) line[t] ^= 1;
    }
    loadSave(pl, *cp);
    w.t = s0;
    (void)kept;
    return true;
}

// Without usable saved states: move every click at once (a press a little earlier, a hold a
// little longer), then check the whole copy from a restart.
static void buildCopyByRestarts(PlayLayer* pl, Solver& s) {
    auto& w = s.sweep;
    w.byRestarts = true;
    auto& line = w.line;
    int n = (int)line.size();
    for (size_t k = 0; k < w.switches.size(); ++k) {
        int at = w.switches[k];
        int next = k + 1 < w.switches.size() ? w.switches[k + 1] : n;
        bool press = (line[at] & 1) != 0;
        int from = 0, to = 0;
        if (press) {
            int prevEnd = at - 1;
            while (prevEnd >= 0 && !(line[prevEnd] & 1)) --prevEnd;
            int room = at - (prevEnd + 1) - 2;
            int maxShift = std::min(S.spread, room);
            if (maxShift >= 1) {
                from = at - triangular(1, maxShift);
                to = at;
            }
        }
        else {
            int start = at - 1;
            while (start > 0 && (line[start - 1] & 1)) --start;
            int len = at - start;
            int room = next - at - 2;
            int want = (int)std::floor(S.holdExtra * rnd01());
            if (len < S.minHold) want += S.minHold - len;
            want = std::min(want, room);
            if (want >= 1) {
                from = at;
                to = at + want;
            }
        }
        if (to > from) {
            for (int t = from; t < to; ++t) line[t] ^= 1;
            w.edits.push_back({ from, to });
        }
    }
    w.moved = (int)w.edits.size();
    log::info("human-timing copy {}: moved {} of {} clicks, checking it from a restart", s.variantTries, w.moved, w.switches.size());
    s.phase = Phase::VerifyVariant;
    startRunner(pl, s.run, w.line, false);
}

// A copy built by restarts died at tick d: put back the moves near d (a wider stretch each
// time) and check it again. False when there's nothing left to put back.
static bool repairCopy(PlayLayer* pl, Solver& s, int d) {
    auto& w = s.sweep;
    if (!w.byRestarts || w.repairs >= 8 || w.edits.empty()) return false;
    int undone = 0;
    auto undo = [&](std::pair<int, int> e) {
        for (int t = e.first; t < e.second; ++t) w.line[t] ^= 1;
        ++undone;
    };
    for (auto it = w.edits.begin(); it != w.edits.end();) {
        if (it->first <= d && it->first >= d - w.window) {
            undo(*it);
            it = w.edits.erase(it);
        }
        else ++it;
    }
    if (!undone) {
        for (auto it = w.edits.rbegin(); it != w.edits.rend(); ++it) {
            if (it->first <= d) {
                undo(*it);
                w.edits.erase(std::next(it).base());
                break;
            }
        }
    }
    if (!undone) return false;
    w.window *= 2;
    ++w.repairs;
    w.moved = (int)w.edits.size();
    startRunner(pl, s.run, w.line, false);
    return true;
}

static void sweepSlice(PlayLayer* pl, Solver& s, Clock::time_point deadline) {
    auto& w = s.sweep;
    while (Clock::now() < deadline) {
        if (w.k >= w.switches.size()) {
            log::info("human-timing copy {}: moved {} of {} clicks, checking it", s.variantTries, w.moved, w.switches.size());
            s.phase = Phase::VerifyVariant;
            startRunner(pl, s.run, w.line, false);
            return;
        }
        if (!sweepOne(pl, s)) {
            log::info("human-timing copy {} broke, skipping it", s.variantTries);
            nextVariantOrFinish(pl, s);
            return;
        }
        ++w.k;
    }
}

// ------------------------------------------------------------------------------ lifecycle

static void endSolveUI() {
    setMuted(false);
    hideOverlay();
}

static void beginSolve(PlayLayer* pl) {
    g_mode = Mode::Solving;
    g_solver = std::make_unique<Solver>();
    auto& s = *g_solver;
    s.began = Clock::now();
    s.lastLog = s.began;
    s.seg = S.step;
    setMuted(true);
    showOverlay();
    g_ourReset = true;
    pl->resetLevel();
    g_ourReset = false;
    g_run = Run{};
    g_run.seed = pl->m_randomSeed;
    normalizeAfterReset(pl);
    g_createPractice = false;
    g_loadPlayers = false;
    s.start = makeSave(pl, 0);
    if (!s.start) {
        failSolve(pl, "Autopilot couldn't save the game state in this level");
        return;
    }
    auto others = gameplayModNames();
    log::info("solving level {} (other mods still on the physics: {})", g_key, others.empty() ? "none" : others);
    s.phase = Phase::Check;
}

static void finishSolve(PlayLayer* pl) {
    auto& s = *g_solver;
    g_run.lines.clear();
    g_run.lines.push_back(s.solution);
    for (auto& v : s.variants) g_run.lines.push_back(std::move(v));
    g_haveRun = true;
    if (S.saveRuns) saveRun();
    auto secs = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - s.began).count();
    log::info("solved in {} s ({} engine steps), {} human-timing copies", secs, s.steps, g_run.lines.size() - 1);
    notify(fmt::format("Autopilot solved it in {}:{:02}", secs / 60, secs % 60), true);
    g_solver.reset();
    endSolveUI();
    g_mode = Mode::Playing;
    g_play = Play{};
    pl->resetLevel(); // the hook starts the first real attempt
}

static void failSolve(PlayLayer* pl, std::string const& why) {
    log::warn("{}", why);
    notify(why, false);
    g_solver.reset();
    endSolveUI();
    g_mode = Mode::Idle;
    g_gaveUp = true;
    botReset(pl);
}

static void cancelSolve(PlayLayer* pl) {
    g_solver.reset();
    endSolveUI();
    g_mode = Mode::Idle;
    if (pl) botReset(pl);
}

static void updateOverlay(Solver& s) {
    if (!g_ovInfo) return;
    auto secs = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - s.began).count();
    std::string text;
    switch (s.phase) {
        case Phase::Check:
            text = fmt::format("Checking the game ({})", s.check.stage + 1);
            break;
        case Phase::Search:
            text = fmt::format("Searching: {:.0f}%   furthest {:.0f}%   {}:{:02}", s.curPct, s.bestPct, secs / 60, secs % 60);
            break;
        case Phase::Verify:
            text = fmt::format("Checking the run from the start: {:.0f}%   {}:{:02}", s.curPct, secs / 60, secs % 60);
            break;
        case Phase::Sweep:
        case Phase::VerifyVariant:
            text = fmt::format("Making human timing {}/{}   {}:{:02}", s.variantTries, S.variants, secs / 60, secs % 60);
            break;
    }
    g_ovInfo->setString(text.c_str());
}

static void solveFrame(PlayLayer* pl) {
    auto& s = *g_solver;
    auto deadline = Clock::now() + std::chrono::microseconds((int64_t)(S.sliceMs * 1000.0));
    if (g_externalReset) {
        g_externalReset = false;
        s.engineNode = -1;
        if (s.phase == Phase::Verify || s.phase == Phase::VerifyVariant) startRunner(pl, s.run, s.run.line, s.run.record);
        else if (s.phase == Phase::Sweep) startSweep(pl, s);
    }
    switch (s.phase) {
        case Phase::Check:
            if (!physicsCheck(pl, s) && ++s.checkStalls > 30) {
                log::info("physics check skipped: the game wouldn't step, rewinding by restarting to be safe");
                s.exact = true;
                s.fast = false;
                searchFrom(pl, s, s.start, {});
            }
            break;
        case Phase::Search:
            g_skipVisibility = s.fast;
            searchSlice(pl, s, deadline);
            g_skipVisibility = false;
            break;
        case Phase::Verify: {
            int res = runnerSlice(pl, s.run, deadline);
            s.curPct = percentOf(pl);
            if (res == 1) {
                s.solution.resize(std::min<size_t>(s.solution.size(), s.run.t));
                s.baseStates = std::move(s.run.states);
                log::info("the run checks out from a restart");
                if (S.human && S.variants > 0 && !twoPlayer(pl)) nextVariantOrFinish(pl, s);
                else finishSolve(pl);
            }
            else if (res == 2) verifyFailed(pl, s, s.run.t);
            break;
        }
        case Phase::Sweep:
            sweepSlice(pl, s, deadline);
            break;
        case Phase::VerifyVariant: {
            int res = runnerSlice(pl, s.run, deadline);
            if (res == 1) {
                s.variants.push_back(s.run.line);
                log::info("human-timing copy {} checks out", s.variantTries);
                nextVariantOrFinish(pl, s);
            }
            else if (res == 2) {
                int died = s.run.t;
                if (repairCopy(pl, s, died)) {
                    log::info("human-timing copy {} died at tick {}, putting back the moves near there ({} left)", s.variantTries,
                        died, s.sweep.moved);
                    break;
                }
                log::info("human-timing copy {} died at tick {}, skipping it", s.variantTries, s.run.t);
                nextVariantOrFinish(pl, s);
            }
            break;
        }
    }
    if (g_solver) {
        updateOverlay(*g_solver);
        if (Clock::now() - g_solver->lastLog > std::chrono::seconds(15)) {
            g_solver->lastLog = Clock::now();
            log::info("solving: furthest {:.1f}%, {} engine steps", g_solver->bestPct, g_solver->steps);
        }
    }
}

// =========================================================================== click sounds
// The astra click pack from Cadence (the Dashblox replay macro), played the way Cadence plays
// it: a random press sample when the button goes down and a release sample when it comes up,
// never the same one twice in a row, each with a tiny random pitch and volume change so no two
// clicks are exactly alike. The samples are WAV files in the mod's config folder, under
// "clicks" (geode/config/you.autopilot/clicks). Samples packed into the mod's resources are used
// if that folder has none.

struct ClickPack {
    std::vector<FMOD::Sound*> press, release;
    int lastPress = -1, lastRelease = -1;
    FMOD::System* system = nullptr; // the sound system the samples were made in
};

static ClickPack g_clicks;
static std::mt19937 g_clickRng{ std::random_device{}() };
constexpr float kClickVary = 0.02f; // up to +-2% pitch and about +-0.75 dB, like Cadence

// A WAV file (8/16/24/32-bit or float, mono or stereo, any rate) as 16-bit samples, with the
// silence before the click cut off (1 ms is kept) and anything past half a second faded out.
static bool readClickWav(std::filesystem::path const& path, std::vector<int16_t>& pcm, int& channels, int& rate) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) != 0 || std::memcmp(d.data() + 8, "WAVE", 4) != 0) return false;
    auto u16 = [&](size_t p) { return (uint32_t)d[p] | ((uint32_t)d[p + 1] << 8); };
    auto u32 = [&](size_t p) { return u16(p) | (u16(p + 2) << 16); };
    int tag = 0, ch = 0, bits = 0;
    rate = 0;
    size_t dataPos = 0, dataLen = 0;
    bool haveFmt = false, haveData = false;
    size_t pos = 12;
    while (pos + 8 <= d.size()) {
        uint32_t size = u32(pos + 4);
        size_t body = pos + 8;
        size_t avail = std::min<size_t>(size, d.size() - body);
        if (std::memcmp(d.data() + pos, "fmt ", 4) == 0 && avail >= 16) {
            tag = (int)u16(body);
            ch = (int)u16(body + 2);
            rate = (int)u32(body + 4);
            bits = (int)u16(body + 14);
            if (tag == 0xFFFE && avail >= 26) tag = (int)u16(body + 24); // extensible: real tag in the GUID
            haveFmt = true;
        }
        else if (std::memcmp(d.data() + pos, "data", 4) == 0) {
            dataPos = body;
            dataLen = avail;
            haveData = true;
        }
        pos = body + (size_t)size + (size & 1);
    }
    bool known = (tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (tag == 3 && (bits == 32 || bits == 64));
    if (!haveFmt || !haveData || !known || ch < 1 || rate < 1000) return false;
    size_t bytes = (size_t)bits / 8;
    size_t frames = dataLen / (bytes * (size_t)ch);
    if (frames == 0) return false;
    int outCh = std::min(ch, 2);
    std::vector<float> a(frames * outCh);
    for (size_t i = 0; i < frames; ++i) {
        for (int c = 0; c < outCh; ++c) {
            size_t p = dataPos + (i * (size_t)ch + (size_t)c) * bytes;
            float v;
            if (tag == 3 && bits == 32) {
                float x;
                std::memcpy(&x, &d[p], 4);
                v = x;
            }
            else if (tag == 3) {
                double x;
                std::memcpy(&x, &d[p], 8);
                v = (float)x;
            }
            else if (bits == 8) v = ((float)d[p] - 128.f) / 128.f;
            else if (bits == 16) v = (float)(int16_t)u16(p) / 32768.f;
            else if (bits == 24) {
                int32_t x = (int32_t)(d[p] | (d[p + 1] << 8) | (d[p + 2] << 16));
                if (x & 0x800000) x -= 0x1000000;
                v = (float)x / 8388608.f;
            }
            else v = (float)(int32_t)u32(p) / 2147483648.f;
            a[i * outCh + c] = std::isfinite(v) ? v : 0.f;
        }
    }
    float peak = 0.f;
    for (float v : a) peak = std::max(peak, std::abs(v));
    size_t start = 0;
    if (peak > 0.f) {
        size_t keep = (size_t)rate / 1000;
        for (size_t i = 0; i < frames; ++i) {
            float m = 0.f;
            for (int c = 0; c < outCh; ++c) m = std::max(m, std::abs(a[i * outCh + c]));
            if (m > peak * 0.05f) {
                start = i > keep ? i - keep : 0;
                break;
            }
        }
    }
    size_t n = frames - start;
    size_t cap = (size_t)rate / 2;
    size_t fade = 0;
    if (n > cap) {
        n = cap;
        fade = std::max<size_t>(2, (size_t)rate * 30 / 1000);
    }
    pcm.resize(n * outCh);
    for (size_t i = 0; i < n; ++i) {
        float g = 1.f;
        if (fade && i + fade >= n) g = 1.f - (float)(i + fade - n) / (float)(fade - 1);
        for (int c = 0; c < outCh; ++c) {
            float v = std::clamp(a[(start + i) * outCh + c] * g, -1.f, 1.f);
            pcm[i * outCh + c] = (int16_t)(v * 32767.f);
        }
    }
    channels = outCh;
    return true;
}

static std::string lowerStr(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// 0: a press sample (press*.wav, down*.wav), 1: a release sample (release*.wav, up*.wav), -1: neither.
static int clickKind(std::filesystem::path const& p) {
    if (lowerStr(p.extension().string()) != ".wav") return -1;
    auto name = lowerStr(p.stem().string());
    std::string id = lowerStr(GEODE_MOD_ID);
    if (name.rfind(id, 0) == 0) {
        name.erase(0, id.size());
        while (!name.empty() && (name[0] == '_' || name[0] == '.' || name[0] == '-' || name[0] == '/')) name.erase(0, 1);
    }
    auto starts = [&](char const* s) { return name.rfind(s, 0) == 0; };
    if (starts("press") || starts("down")) return 0;
    if (starts("release") || starts("up")) return 1;
    return -1;
}

static std::vector<std::filesystem::path> clickFiles(std::filesystem::path const& dir) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return out;
    std::filesystem::recursive_directory_iterator it(dir, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_regular_file(e2) && clickKind(it->path()) >= 0) out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

static FMOD::System* soundSystem() {
    auto fm = FMODAudioEngine::sharedEngine();
    return fm ? fm->m_system : nullptr;
}

static void loadClicks() {
    auto sys = soundSystem();
    // samples from a sound system the game has since replaced are already gone with it
    if (g_clicks.system && g_clicks.system == sys) {
        for (auto s : g_clicks.press) s->release();
        for (auto s : g_clicks.release) s->release();
    }
    g_clicks = ClickPack{};
    if (!sys) return;
    g_clicks.system = sys;
    auto custom = std::filesystem::path(Mod::get()->getConfigDir().native()) / "clicks";
    std::error_code ec;
    std::filesystem::create_directories(custom, ec);
    auto files = clickFiles(custom);
    bool own = std::any_of(files.begin(), files.end(), [](auto const& p) { return clickKind(p) == 0; });
    if (!own) files = clickFiles(std::filesystem::path(Mod::get()->getResourcesDir().native()));
    int skipped = 0;
    for (auto const& f : files) {
        std::vector<int16_t> pcm;
        int ch = 0, rate = 0;
        if (!readClickWav(f, pcm, ch, rate)) {
            ++skipped;
            continue;
        }
        FMOD_CREATESOUNDEXINFO ex;
        std::memset(&ex, 0, sizeof(ex));
        ex.cbsize = sizeof(ex);
        ex.length = (unsigned int)(pcm.size() * sizeof(int16_t));
        ex.numchannels = ch;
        ex.defaultfrequency = rate;
        ex.format = FMOD_SOUND_FORMAT_PCM16;
        FMOD::Sound* s = nullptr;
        auto mode = FMOD_OPENMEMORY | FMOD_OPENRAW | FMOD_CREATESAMPLE | FMOD_LOOP_OFF | FMOD_2D;
        if (sys->createSound(reinterpret_cast<char const*>(pcm.data()), mode, &ex, &s) != FMOD_OK || !s) {
            ++skipped;
            continue;
        }
        (clickKind(f) == 0 ? g_clicks.press : g_clicks.release).push_back(s);
    }
    log::info("click sounds: {} press + {} release samples ({}){}", g_clicks.press.size(), g_clicks.release.size(),
        own ? "from the config folder" : "from the mod's resources", skipped ? fmt::format(", {} files skipped", skipped) : "");
}

static void playClick(bool down) {
    if (S.clickVolume <= 0) return;
    auto sys = soundSystem();
    if (!sys) return;
    if (sys != g_clicks.system) loadClicks();
    auto& list = down ? g_clicks.press : g_clicks.release;
    if (list.empty()) return;
    int& last = down ? g_clicks.lastPress : g_clicks.lastRelease;
    int n = (int)list.size();
    int i = (int)(g_clickRng() % (uint32_t)n);
    if (n > 1 && i == last) i = (i + 1 + (int)(g_clickRng() % (uint32_t)(n - 1))) % n;
    last = i;
    std::uniform_real_distribution<float> u(-1.f, 1.f);
    float pitch = 1.f + u(g_clickRng) * kClickVary;
    float volume = (float)S.clickVolume / 100.f * std::pow(10.f, u(g_clickRng) * kClickVary * 37.5f / 20.f);
    FMOD::Channel* channel = nullptr;
    if (sys->playSound(list[i], nullptr, true, &channel) != FMOD_OK || !channel) return;
    channel->setVolume(std::min(volume, 1.f));
    channel->setPitch(pitch);
    channel->setPaused(false);
}

// Autopilot's clicks: a press or release sound whenever its input changes (both hands in
// two-player levels).
static void botClicks(PlayLayer* pl, uint8_t in) {
    uint8_t mask = twoPlayer(pl) ? 3 : 1;
    uint8_t now = in & mask;
    uint8_t changed = (uint8_t)(now ^ g_play.lastIn);
    g_play.lastIn = now;
    if (!S.clickSounds) return;
    for (uint8_t bit = 1; bit <= 2; bit <<= 1) {
        if (changed & bit) playClick((now & bit) != 0);
    }
}

// =============================================================================== playback


static void onPlaybackReset(PlayLayer* pl) {
    botClicks(pl, 0); // a button still down from the last attempt is let go
    normalizeAfterReset(pl);
    g_play.t = 0;
    g_play.acc = 0.0;
    int lines = (int)g_run.lines.size();
    g_play.line = lines > 1 ? 1 + (int)(g_rng() % (uint32_t)(lines - 1)) : 0;
    int len = (int)g_run.lines[g_play.line].size();
    g_play.throwAt = -1;
    if (g_play.attempt < S.fakeGrind && len > 240) {
        float pct = (g_play.attempt + 1.f) / (S.fakeGrind + 1.f) * 0.85f + (rnd01() - 0.5f) * 0.08f;
        g_play.throwAt = std::clamp((int)(pct * len), 60, len - 120);
    }
    ++g_play.attempt;
}

// Called when the real player dies during playback without the bot meaning to.
static void playbackDied(PlayLayer* pl) {
    log::warn("replay died at tick {} (copy {})", g_play.t, g_play.line);
    if (g_play.line > 0) {
        g_run.lines.erase(g_run.lines.begin() + g_play.line);
        if (S.saveRuns) saveRun();
        return;
    }
    if (++g_play.baseFails >= 2) {
        g_haveRun = false;
        deleteRun();
        if (++g_resolves > 1) {
            // it was solved again and still doesn't play back: stop instead of going round forever
            log::warn("the run doesn't play back the way it was solved, stopping");
            notify("Autopilot's run doesn't play back in this level, so it stopped", false);
            g_gaveUp = true;
            return;
        }
        log::warn("the saved run doesn't replay here any more, solving again");
        notify("Autopilot's run stopped working, solving again", false);
    }
}

static void playFrame(PlayLayer* pl, float dt) {
    auto const& line = g_run.lines[g_play.line];
    g_play.acc += dt;
    int n = 0;
    while (g_play.acc >= kTick && n < 48) {
        uint8_t in = g_play.t < (int)line.size() ? line[g_play.t] : 0;
        if (g_play.throwAt >= 0 && g_play.t >= g_play.throwAt) in = (uint8_t)(g_play.t < g_play.throwAt + 600 ? in ^ 1 : 0);
        applyInput(pl, in);
        botClicks(pl, in);
        if (!stepTick(pl)) {
            g_play.acc = 0.0;
            break;
        }
        g_play.acc -= kTick;
        ++g_play.t;
        ++n;
        if (pl->m_playerDied || pl->m_levelEndAnimationStarted) break;
    }
    if (g_play.acc > 0.25) g_play.acc = 0.0;
}

// ================================================================================ assists
// Everything here applies only while you are playing yourself (the bot is off or idle), so
// Autopilot's solved runs never change.

struct FlyState {
    int mode = -1;      // which flying mode the target was taken in (-1: take a new target)
    float target = 0.f; // the height to hold
    float prevY = 0.f;
    bool tapUp = false; // a tap was pressed last tick and has to be let go
    float hop = 0.f;    // UFO: how high one tap lifts it (learned from the last tap)
    float tapAt = 0.f;  // UFO: height (against gravity) where the last tap happened
    float peak = 0.f;   // UFO: highest point since that tap
};

// Wave control: your clicks set the path, the wave follows it with tiny even zig-zags.
struct WaveControl {
    bool active = false;
    int intent = 0;              // 0 clicking, 1 holding on purpose, -1 letting go on purpose
    float aimY = 0.f;            // the line the wave follows
    float duty = 0.5f;           // how much of each click you hold, averaged over recent clicks
    int pressLen = 0;            // length of the press of the click in progress
    float lastX = 0.f, lastY = 0.f;
    float speed = 0.f;           // how far the wave moves up or down per tick
    float dx = 0.f;              // how far it moves along per tick
    float avgPress = 10.f, avgGap = 10.f; // your usual press and let-go, kept between wave parts
    int clicks = 0;              // clicks since the line was last restarted
    int runStart = 0;            // tick your current press or let-go started
    bool lastUser = false;
    bool out = false;            // what the wave is getting
    int dwell = 0;               // ticks since the wave last changed direction
    // human look
    int toothLeft = 0;           // ticks left in the current zig or zag
    float cycle = 0.f;           // length of the current zig + zag
    float wander = 0.f;          // slow drift off the line, so it isn't laser straight
    float carry = 0.f;           // leftover part of a tick, so even zig-zags stay even
    float steer = 0.f;           // the angle you're steering, in steps of an eighth
    int intentRun = 0;           // how long the last hold or let-go on purpose lasted
    float zigLen = 0.f, zagLen = 0.f; // the planned lengths of the current zig and zag
    bool follow = false;         // just after a hold or let-go: follow your button until you click again
    bool followUser = false;     // what your button was when that started
    int toothLen = 0;            // length of the current zig or zag
    float midOff = 0.f;          // how far off the line it was halfway through the last one (in ticks)
    float lockTooth = 0.f;       // Even: the zig-zag size in use, steady until your speed clearly changes
    int lateTurn = 0;            // ticks a turn has been put off because it would hit a wall
    bool pass = false;           // Gap lock on your own clicks (slower than the spam setting)
    int save = -1;               // Gap lock nudging your press or let-go: the way it's going instead (1 holding)
    int saveRun = 0;             // how long it has been doing that
    bool nudged = false;         // already nudged since your button (or the zig-zag) last changed
    bool lastWant = false;
};

// Swing control: same idea for swing, on its up-and-down speed.
struct SwingControl {
    bool active = false;
    bool virtualUp = false;       // which way gravity would be from your clicks alone
    std::array<float, 128> raw{}; // the vertical speed your clicks steer, per tick
    int count = 0;
    float rawV = 0.f;
    float lastY = 0.f, lastV = 0.f;
    bool haveV = false;
    float accel = 0.f;            // how much one tick of gravity changes the speed
    int dwell = 0;
    int tapRelease = -1;          // tick to let go of a flip tap
};

// Late clicks, per player.
struct LateClick {
    int groundTick = -1000;       // last tick on the ground
    bool leftByJump = true;       // it left the ground by jumping, not by running off an edge
    bool wasGround = false;
    RingObject* ring = nullptr;   // an orb it touched but didn't use
    int ringTick = -1000;
    bool fresh = false;           // a press that no step has seen yet
    int pressTick = -1000;        // tick of that press
};

struct Assists {
    bool straightHeld = false;
    FlyState fly[2];
    bool userHeld[2] = { false, false };
    bool slowmo = false;
    float appliedSpeed = 1.f;
    bool frozen = false;
    int pendingSteps = 0;
    bool drewHitboxes = false;
    CCLabelBMFont* status = nullptr;
    CCDrawNode* boxes = nullptr;
    std::string lastStatus;
    // wave spam assist
    int tick = 1000;              // counts physics steps while you play
    std::array<bool, 128> held{}; // your own button, per tick
    std::deque<int> presses;      // ticks of your recent presses
    bool shipAssist = false;
    float shipCarry = 0.f;
    WaveControl wc;
    std::array<int, 3> wavePress{ -1000, -1000, -1000 }; // ticks of your last three presses
    bool waveFast = false;        // you're spamming fast enough for Wave control
    bool waveSeen = false;        // the wave's speed below was measured last tick too
    float waveLastX = 0.f, waveLastY = 0.f;
    float waveSpeed = 0.f, waveDx = 0.f; // how far the wave moves up/down and along per tick
    float waveVel = 0.f;          // up/down per tick, smoothed: where you're heading
    SwingControl sc;
    LateClick late[2];
    int guardPress[2] = { -1000, -1000 }; // last ball or spider press, for the double-click guard
    bool guardSwallow[2] = { false, false };
    bool lateLogged = false;
    float feelDv[2] = { 0.f, 0.f };   // usual change in vertical speed per tick, per player
    int feelSamples[2] = { 0, 0 };
    // 60fps wave
    bool snapActive = false;
    bool snapOn = false;  // what the wave is getting
    int snapChanges = 0;  // times your button changed since the last frame edge
    // 4x ship
    bool feelActive = false;
    bool feelLogged = false;
    std::string feelName;
    // click leniency, per player
    int pressTick[2] = { 0, 0 };
    int releaseTick[2] = { 0, 0 };
    bool pressUsed[2] = { true, true };
    bool wasGround[2] = { true, true };
    int letGoAt[2] = { 0, 0 };
};

static Assists A;

static bool userPlaying() {
    return g_mode == Mode::Idle;
}

static int flyMode(PlayerObject* p) {
    if (p->m_isShip) return 1;
    if (p->m_isDart) return 2;
    if (p->m_isBird) return 3;
    if (p->m_isSwing) return 4;
    return 0;
}

static bool anyFlying(PlayLayer* pl) {
    return flyMode(pl->m_player1) != 0 || (dualOn(pl) && flyMode(pl->m_player2) != 0);
}

// Straight fly: while the key is held, ship, wave, UFO and swing hold the height they were at
// when you pressed it (or entered the mode). Runs at the start of every physics step.
static void straightFlyStep(PlayLayer* pl) {
    if (!A.straightHeld || !userPlaying()) return;
    PlayerObject* ps[2] = { pl->m_player1, pl->m_player2 };
    int count = dualOn(pl) ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        auto p = ps[i];
        auto& f = A.fly[i];
        int m = flyMode(p);
        float y = p->getPositionY();
        if (m == 0) {
            if (f.mode > 0) setButton(p, A.userHeld[i]); // hand the button back outside flying modes
            f.mode = 0;
            continue;
        }
        if (m != f.mode) {
            f.mode = m;
            f.target = y;
            f.prevY = y;
            f.tapUp = false;
        }
        float dy = y - f.prevY;
        f.prevY = y;
        float g = p->m_isUpsideDown ? -1.f : 1.f; // clicking pushes against gravity
        float errG = (f.target - y) * g;          // > 0: needs to move against gravity
        float dyG = dy * g;
        switch (m) {
            case 1: // ship: hold when it would end up on the gravity side of the line
                setButton(p, errG - dyG * 10.f > 0.f);
                break;
            case 2: // wave: tight zig-zag around the line
                setButton(p, errG > 0.f);
                break;
            case 3: { // UFO: tap while falling, so each hop is centred on the line
                float yG = y * g;
                if (yG > f.peak) f.peak = yG;
                else if (f.peak > f.tapAt) f.hop = f.peak - f.tapAt; // past the top of the last hop
                if (f.tapUp) {
                    setButton(p, false);
                    f.tapUp = false;
                    break;
                }
                if (dyG <= 0.f && errG - f.hop * 0.5f - dyG * 4.f > 0.f) {
                    setButton(p, true);
                    f.tapUp = true;
                    f.tapAt = yG;
                    f.peak = yG;
                }
                break;
            }
            case 4: { // swing: flip gravity toward the line
                if (f.tapUp) {
                    setButton(p, false);
                    f.tapUp = false;
                    break;
                }
                float ahead = (f.target - y) - dy * 12.f; // > 0: it will end up below the line
                bool wantUpsideDown = ahead > 0.f;
                if (std::abs(ahead) > 1.5f && wantUpsideDown != p->m_isUpsideDown) {
                    setButton(p, true);
                    f.tapUp = true;
                }
                break;
            }
        }
    }
}

// Wave control takes over once your last two clicks average at least the speed in the settings,
// and lets go again when they drop below 4/5 of it, so spamming right at the limit doesn't flicker.
// It's only checked when you press: a hold or let-go after spamming stays with Wave control.
static void noteWavePress() {
    auto& t = A.wavePress;
    t[0] = t[1];
    t[1] = t[2];
    t[2] = A.tick;
    if (S.waveCps <= 0) {
        A.waveFast = true;
        return;
    }
    float perClick = (float)(t[2] - t[0]) * 0.5f; // ticks per click, 240 ticks a second
    float cps = perClick > 0.f ? 240.f / perClick : 0.f;
    if (cps >= (float)S.waveCps) A.waveFast = true;
    else if (cps < 0.8f * (float)S.waveCps) A.waveFast = false;
}

static void notePress() {
    A.presses.push_back(A.tick);
    while (A.presses.size() > 12) A.presses.pop_front();
    noteWavePress();
}

// Bookkeeping at the start of every step you play.
static void tickStep() {
    ++A.tick;
    A.held[A.tick % A.held.size()] = A.userHeld[0];
    while (!A.presses.empty() && A.tick - A.presses.front() > 84) A.presses.pop_front();
}

enum class Gm { Cube, Ship, Ball, Ufo, Wave, Robot, Spider, Swing };

static Gm gamemode(PlayerObject* p) {
    if (p->m_isShip) return Gm::Ship;
    if (p->m_isBird) return Gm::Ufo;
    if (p->m_isBall) return Gm::Ball;
    if (p->m_isDart) return Gm::Wave;
    if (p->m_isRobot) return Gm::Robot;
    if (p->m_isSpider) return Gm::Spider;
    if (p->m_isSwing) return Gm::Swing;
    return Gm::Cube;
}

// ------------------------------------------------------------------ walls (for the tunnel guide)
// Blocks, slopes and hazards of the level, sorted into strips along x so the walls around the
// wave can be found quickly.

constexpr float kStrip = 60.f;
static std::unordered_map<int, std::vector<GameObject*>> g_walls;

// The box a wall really hurts in: round hazards (saws) only within their hitbox circle.
static CCRect wallRect(GameObject* obj) {
    if (obj->m_objectRadius > 0.f) {
        float r = obj->getObjectRadius();
        auto c = obj->getPosition();
        return CCRect(c.x - r, c.y - r, 2.f * r, 2.f * r);
    }
    return obj->getObjectRect();
}

static void indexWalls(PlayLayer* pl) {
    g_walls.clear();
    if (!pl->m_objects) return;
    size_t kept = 0;
    for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
        if (!obj) continue;
        auto type = obj->m_objectType;
        if (type != GameObjectType::Solid && type != GameObjectType::Hazard && type != GameObjectType::Slope &&
            type != GameObjectType::AnimatedHazard && type != GameObjectType::Breakable)
            continue;
        if (obj->m_isPassable || obj->m_isNoTouch) continue;
        auto r = wallRect(obj);
        int from = (int)std::floor(r.getMinX() / kStrip), to = (int)std::floor(r.getMaxX() / kStrip);
        for (int b = from; b <= to && b - from < 64; ++b) g_walls[b].push_back(obj);
        ++kept;
    }
    log::info("walls: {} blocks, slopes and hazards indexed", kept);
}

struct Walls {
    float floor = -1e9f; // top of the nearest wall below
    float ceil = 1e9f;   // bottom of the nearest wall above
};

// The nearest walls below and above height y, for anything overlapping x +- half.
static Walls wallsAt(float x, float y, float half, float range) {
    Walls w;
    int strip = (int)std::floor(x / kStrip);
    for (int b = strip - 1; b <= strip + 1; ++b) {
        auto it = g_walls.find(b);
        if (it == g_walls.end()) continue;
        for (auto obj : it->second) {
            if (obj->m_isGroupDisabled) continue;
            auto r = wallRect(obj);
            if (r.getMaxX() < x - half || r.getMinX() > x + half) continue;
            float lo = r.getMinY(), hi = r.getMaxY();
            if (obj->m_objectType == GameObjectType::Slope) {
                // a slope's wall is its diagonal: below you it's a floor, above you a ceiling
                float sx = std::clamp(x, r.getMinX(), r.getMaxX());
                float sy = (float)obj->slopeYPos(sx);
                if (y > sy) hi = sy;
                else lo = sy;
            }
            if (hi <= y && y - hi < range) w.floor = std::max(w.floor, hi);
            else if (lo >= y && lo - y < range) w.ceil = std::min(w.ceil, lo);
        }
    }
    return w;
}

// ------------------------------------------------------------------ wave control
// Your clicks set an angle: how much of each click you hold (press vs let-go) says how steeply
// you want to climb or drop, and nearly even clicks mean flat. The wave flies a straight line at
// that angle with tiny even zig-zags, updated every click. A press or let-go longer than your
// usual click is a hold or let-go on purpose: the wave takes the diagonal right away.

static void stopWaveControl(PlayLayer* pl) {
    if (!A.wc.active) return;
    A.wc.active = false;
    setButton(pl->m_player1, A.userHeld[0]);
    if (dualOn(pl)) setButton(pl->m_player2, A.userHeld[1]);
}

// Tunnel guide: in a tight tunnel, pull the line toward the middle (looking a little ahead so it
// goes round bends and slopes) and never let the wave get closer to a wall than one zig-zag.
// Returns the aim; `line` (the steered line) is pulled along with it while you spam.
// `cap` gets the biggest zig-zag (in ticks) that fits the tunnel, or stays 0 outside one.
static float guideWave(PlayerObject* p, WaveControl& w, float aim, bool spamming, int* cap = nullptr) {
    if (g_walls.empty() || w.dx <= 0.f) return aim;
    constexpr float kTight = 150.f; // gaps narrower than 5 blocks count as a tunnel
    auto const& box = p->getObjectRect();
    float half = std::max(2.f, box.size.height * 0.5f);
    float x = p->getPositionX(), y = p->getPositionY();
    float dir = p->m_isGoingLeft ? -1.f : 1.f;
    auto now = wallsAt(x, y, half, kTight);
    auto ahead = wallsAt(x + dir * w.dx * 8.f, y, half, kTight);
    float gapNow = now.ceil - now.floor, gapAhead = ahead.ceil - ahead.floor;
    if (gapNow > kTight && gapAhead > kTight) return aim;
    if (cap && w.speed > 0.f) {
        // zig-zags must fit the free space, and stay small where the tunnel bends or slopes
        float freeSpace = std::min(gapNow, gapAhead) - 2.f * half;
        int fit = std::max(1, (int)std::floor(freeSpace * 0.35f / w.speed));
        float bend = std::abs((ahead.floor + ahead.ceil) * 0.5f - (now.floor + now.ceil) * 0.5f) / 8.f;
        if (gapNow <= kTight && gapAhead <= kTight && bend > 0.25f * w.speed) fit = std::min(fit, 2);
        *cap = fit;
    }
    float margin = half + w.speed * 2.f;
    if (spamming && gapNow <= kTight && gapAhead <= kTight) {
        float mid = 0.4f * (now.floor + now.ceil) * 0.5f + 0.6f * (ahead.floor + ahead.ceil) * 0.5f;
        float gap = std::min(gapNow, gapAhead);
        float pull = std::clamp((kTight - gap) / std::max(1.f, kTight - 2.f * half - 4.f), 0.f, 1.f);
        w.aimY += (mid - w.aimY) * pull * 0.25f;
        aim += (mid - aim) * pull * 0.25f;
    }
    // stay off the walls, here and just ahead
    float lo = std::max(now.floor, ahead.floor) + margin, hi = std::min(now.ceil, ahead.ceil) - margin;
    if (hi < lo) {
        lo = now.floor + margin;
        hi = now.ceil - margin;
    }
    if (hi >= lo) {
        aim = std::clamp(aim, lo, hi);
        if (spamming) w.aimY = std::clamp(w.aimY, lo, hi);
    }
    return aim;
}

// Which side of a slope is solid. GD keeps it in the slope's direction, and slopeFloorTop() is read
// as "solid under the slope". The wave itself double-checks that: whenever it flies right next to
// a slope it must be on the open side, and if that keeps disagreeing the reading is flipped.
static int g_slopeVotes = 0;
static std::vector<GameObject*> g_nearby; // walls around the wave this tick (filled by planGaps)

static bool slopeSolidBelow(GameObject* obj) {
    bool below = obj->slopeFloorTop();
    return g_slopeVotes < 0 ? !below : below;
}

// The solid parts of the level in the column cx +- halfW, between winLo and winHi, sorted.
static void blockedAt(std::vector<GameObject*> const& objs, float cx, float halfW, float winLo, float winHi,
    std::vector<std::pair<float, float>>& out) {
    out.clear();
    for (auto obj : objs) {
        auto r = wallRect(obj);
        if (r.getMaxX() < cx - halfW || r.getMinX() > cx + halfW) continue;
        float lo = r.getMinY(), hi = r.getMaxY();
        if (obj->m_objectType == GameObjectType::Slope) {
            // only the triangle on one side of the slope is solid
            float sa = (float)obj->slopeYPos(std::clamp(cx - halfW, r.getMinX(), r.getMaxX()));
            float sb = (float)obj->slopeYPos(std::clamp(cx + halfW, r.getMinX(), r.getMaxX()));
            if (slopeSolidBelow(obj)) hi = std::clamp(std::max(sa, sb), lo, hi);
            else lo = std::clamp(std::min(sa, sb), lo, hi);
        }
        if (hi < winLo || lo > winHi) continue;
        out.push_back({ lo, hi });
    }
    std::sort(out.begin(), out.end());
}

// The open spans between those (the window's own edges count as open, not as walls).
struct OpenSpan {
    float from, to;
    bool walled; // a wall both below and above
};

static void openAt(std::vector<std::pair<float, float>> const& blocks, float winLo, float winHi, std::vector<OpenSpan>& out) {
    out.clear();
    float from = winLo;
    bool floor = false;
    for (auto const& [lo, hi] : blocks) {
        if (lo > from) {
            float to = std::min(lo, winHi);
            if (to > from) out.push_back({ from, to, floor && lo < winHi });
        }
        if (hi > from) {
            from = hi;
            floor = true;
        }
        if (from >= winHi) return;
    }
    if (winHi > from) out.push_back({ from, winHi, false });
}

constexpr float kGapTight = 150.f; // openings narrower than 5 blocks (walls on both sides) are tight
constexpr int kGapAhead = 96, kGapStep = 3; // looks 96 ticks (0.4 s) ahead

// Everything that could be in the wave's way over the whole look-ahead, into g_nearby. False if none.
static bool gatherNearby(PlayerObject* p, WaveControl const& w, float yRef) {
    auto& nearby = g_nearby;
    nearby.clear();
    if (g_walls.empty() || w.dx <= 0.f || w.speed <= 0.f) return false;
    auto const& box = p->getObjectRect();
    float half = std::max(2.f, box.size.height * 0.5f);
    float halfW = std::max(2.f, box.size.width * 0.5f);
    float x = p->getPositionX(), y = p->getPositionY();
    float dir = p->m_isGoingLeft ? -1.f : 1.f;
    float reachAll = w.speed * (float)kGapAhead + kGapTight;
    float x0 = std::min(x, x + dir * w.dx * (float)kGapAhead) - halfW, x1 = std::max(x, x + dir * w.dx * (float)kGapAhead) + halfW;
    for (int b = (int)std::floor(x0 / kStrip) - 1; b <= (int)std::floor(x1 / kStrip) + 1; ++b) {
        auto it = g_walls.find(b);
        if (it == g_walls.end()) continue;
        for (auto obj : it->second) {
            if (obj->m_isGroupDisabled) continue;
            auto r = wallRect(obj);
            if (r.getMaxX() < x0 || r.getMinX() > x1) continue;
            if (r.getMaxY() < yRef - reachAll || r.getMinY() > yRef + reachAll) continue;
            nearby.push_back(obj);
        }
    }
    if (nearby.empty()) return false;
    std::sort(nearby.begin(), nearby.end()); // long objects sit in several strips: keep each once
    nearby.erase(std::unique(nearby.begin(), nearby.end()), nearby.end());
    // the wave is next to a slope: it's on the open side, so that tells which side is solid
    for (auto obj : nearby) {
        if (obj->m_objectType != GameObjectType::Slope) continue;
        auto r = wallRect(obj);
        if (x < r.getMinX() || x > r.getMaxX() || y < r.getMinY() + 1.f || y > r.getMaxY() - 1.f) continue;
        float sy = (float)obj->slopeYPos(x);
        if (std::abs(y - sy) < half) continue; // too close to the line to tell
        g_slopeVotes = std::clamp(g_slopeVotes + ((y > sy) == obj->slopeFloorTop() ? 1 : -1), -40, 40);
    }
    return true;
}

// Gap lock's map: follows the open space ahead, step by step (never through a wall, and only to
// heights the wave can reach in time, moving at most `speed` up or down a tick), up to 96 ticks
// ahead, keeping every way through. The route is the way through to the gap you're heading for
// (`prefV`, up/down per tick), out of the ways that have room `need` around the wave at their
// narrowest point, so it never picks a gap your zig-zags won't fit. Only if none has that room
// does it take the widest. Fills `route` with the open span it goes through every 3 ticks; true if
// any of them is tight (walls on both sides, under 5 blocks). Uses the walls gatherNearby collected.
struct RouteStep {
    int k;          // ticks ahead
    float from, to; // the open span there
    bool walled;
};

constexpr int kGapCols = kGapAhead / kGapStep + 1;
struct GapNode {
    float from, to;
    bool walled;
    float rLo, rHi;  // heights the wave's middle can be at here, on the way it came
    float neck;      // room left around the wave at the narrowest point so far
    int prev;        // the previous step on that way
    uint32_t joined; // which open spans one step back join up with this one
};
static std::array<std::vector<GapNode>, kGapCols> g_cols; // the map, as of the last routeGaps
static int g_lastCol = 0;                                 // how far it reaches

static bool routeGaps(PlayerObject* p, WaveControl const& w, float prefV, float need, std::vector<RouteStep>& route) {
    route.clear();
    for (auto& c : g_cols) c.clear();
    g_lastCol = 0;
    if (g_nearby.empty()) return false;
    constexpr int kCols = kGapCols;
    auto const& box = p->getObjectRect();
    float half = std::max(2.f, box.size.height * 0.5f);
    float halfW = std::max(2.f, box.size.width * 0.5f);
    float x = p->getPositionX(), y = p->getPositionY();
    float dir = p->m_isGoingLeft ? -1.f : 1.f;
    using Node = GapNode;
    auto& cols = g_cols;
    static std::vector<std::pair<float, float>> blocks;
    static std::vector<OpenSpan> spans;
    blockedAt(g_nearby, x, halfW, y - kGapTight, y + kGapTight, blocks);
    openAt(blocks, y - kGapTight, y + kGapTight, spans);
    Node start{ y - half, y + half, false, y, y, 0.f, -1, 0u };
    for (auto const& sp : spans) {
        if (sp.from <= y && sp.to >= y) {
            start.from = sp.from;
            start.to = sp.to;
            start.walled = sp.walled;
            break;
        }
    }
    start.neck = start.to - start.from - 2.f * half;
    cols[0].push_back(start);
    int last = 0;
    float step = w.speed * (float)kGapStep;
    for (int c = 1; c < kCols; ++c) {
        float cx = x + dir * w.dx * (float)(c * kGapStep);
        float lo = 1e9f, hi = -1e9f;
        for (auto const& n : cols[c - 1]) {
            lo = std::min(lo, n.from);
            hi = std::max(hi, n.to);
        }
        float winLo = lo - step - kGapTight, winHi = hi + step + kGapTight;
        blockedAt(g_nearby, cx, halfW, winLo, winHi, blocks);
        openAt(blocks, winLo, winHi, spans);
        for (auto const& sp : spans) {
            if (sp.to - sp.from <= 2.f * half) continue; // the wave doesn't fit
            Node best{ sp.from, sp.to, sp.walled, 0.f, 0.f, -1e9f, -1, 0u };
            for (int i = 0; i < (int)cols[c - 1].size() && i < 32; ++i) {
                auto const& pn = cols[c - 1][i];
                // joined up with that span (room for the wave between them) and reachable in time
                if (std::min(sp.to, pn.to) - std::max(sp.from, pn.from) < 2.f * half) continue;
                float rl = std::max(pn.rLo - step, sp.from + half), rh = std::min(pn.rHi + step, sp.to - half);
                if (rh < rl) continue;
                best.joined |= 1u << i;
                float neck = std::min(pn.neck, sp.to - sp.from - 2.f * half);
                if (neck > best.neck) {
                    best.neck = neck;
                    best.rLo = rl;
                    best.rHi = rh;
                    best.prev = i;
                }
            }
            if (best.prev >= 0) cols[c].push_back(best);
        }
        if (cols[c].empty()) break; // nothing gets through past here
        last = c;
    }
    g_lastCol = last;
    // the way to the gap you're heading for, of those with room for you; none has: the widest
    float bestNeck = -1e9f;
    bool anyFits = false;
    for (auto const& n : cols[last]) {
        bestNeck = std::max(bestNeck, n.neck);
        anyFits = anyFits || n.neck >= need;
    }
    float want = y + prefV * (float)(last * kGapStep);
    int pick = -1;
    float pickDist = 1e9f, pickNeck = -1e9f;
    for (int i = 0; i < (int)cols[last].size(); ++i) {
        auto const& n = cols[last][i];
        if (anyFits ? n.neck < need : n.neck < bestNeck) continue;
        float d = want < n.rLo ? n.rLo - want : want > n.rHi ? want - n.rHi : 0.f;
        if (d < pickDist - 2.f || (d <= pickDist + 2.f && n.neck > pickNeck)) {
            pickDist = std::min(pickDist, d);
            pickNeck = n.neck;
            pick = i;
        }
    }
    bool tight = false;
    for (int c = last, i = pick; c >= 0 && i >= 0; --c) {
        auto const& n = cols[c][i];
        route.push_back({ c * kGapStep, n.from, n.to, n.walled });
        if (n.walled && n.to - n.from <= kGapTight) tight = true;
        i = n.prev;
    }
    std::reverse(route.begin(), route.end());
    return tight;
}

// Gap lock for spamming: the angle (`v`, up/down per tick) that keeps your whole zig-zag (not just
// its middle) inside Gap lock's route; your own angle whenever that fits. False if nothing ahead is
// tight.
static bool planGaps(PlayerObject* p, WaveControl const& w, float yc, float prefV, float amp, float& v) {
    if (!gatherNearby(p, w, yc)) return false;
    static std::vector<RouteStep> route;
    if (!routeGaps(p, w, prefV, 2.f * amp + 2.f, route)) return false;
    auto const& box = p->getObjectRect();
    float half = std::max(2.f, box.size.height * 0.5f);
    float vLo = -w.speed, vHi = w.speed;
    for (auto const& st : route) {
        if (st.k <= 0) continue;
        float lo = st.from + half + amp + 1.f, hi = st.to - half - amp - 1.f; // room for your zig-zags
        if (hi < lo) {
            lo = st.from + half + 1.f; // too tight for them: at least keep the line in the middle
            hi = st.to - half - 1.f;
            if (hi < lo) lo = hi = (st.from + st.to) * 0.5f;
        }
        float nlo = std::max(vLo, (lo - yc) / (float)st.k), nhi = std::min(vHi, (hi - yc) / (float)st.k);
        if (nlo > nhi) break;
        vLo = nlo;
        vHi = nhi;
    }
    // your angle whenever it gets through, else the nearest one that does, a little in from the edge
    float margin = std::min(0.25f * (vHi - vLo), 0.15f * w.speed);
    v = std::clamp(prefV, vLo + margin, vHi - margin);
    return true;
}

// Would flying straight on (holding or not) for n ticks hit a wall? Uses the walls planGaps just
// gathered, so call it right after planGaps in the same tick.
// `pad` makes the wave count as that much bigger all round.
static bool straightHits(PlayerObject* p, WaveControl const& w, bool hold, int n, float pad) {
    if (g_nearby.empty() || n <= 0) return false;
    auto const& box = p->getObjectRect();
    float half = std::max(2.f, box.size.height * 0.5f) + pad;
    float halfW = std::max(2.f, box.size.width * 0.5f) + pad;
    float x = p->getPositionX(), y = p->getPositionY();
    float dir = p->m_isGoingLeft ? -1.f : 1.f;
    float g = p->m_isUpsideDown ? -1.f : 1.f;
    float dy = (hold ? 1.f : -1.f) * g * w.speed;
    static std::vector<std::pair<float, float>> blocks;
    for (int t = 1; t <= n; ++t) {
        float yt = y + dy * (float)t;
        blockedAt(g_nearby, x + dir * w.dx * (float)t, halfW, yt - half, yt + half, blocks);
        for (auto const& [lo, hi] : blocks) {
            if (lo < yt + half && hi > yt - half) return true;
        }
    }
    return false;
}

// Ticks until flying straight on (holding or not) hits a wall, or n + 1 if it doesn't within n.
static int ticksToHit(PlayerObject* p, WaveControl const& w, bool hold, int n, float pad) {
    if (g_nearby.empty()) return n + 1;
    auto const& box = p->getObjectRect();
    float half = std::max(2.f, box.size.height * 0.5f) + pad;
    float halfW = std::max(2.f, box.size.width * 0.5f) + pad;
    float x = p->getPositionX(), y = p->getPositionY();
    float dir = p->m_isGoingLeft ? -1.f : 1.f;
    float g = p->m_isUpsideDown ? -1.f : 1.f;
    float dy = (hold ? 1.f : -1.f) * g * w.speed;
    static std::vector<std::pair<float, float>> blocks;
    for (int t = 1; t <= n; ++t) {
        float yt = y + dy * (float)t;
        blockedAt(g_nearby, x + dir * w.dx * (float)t, halfW, yt - half, yt + half, blocks);
        for (auto const& [lo, hi] : blocks) {
            if (lo < yt + half && hi > yt - half) return t;
        }
    }
    return n + 1;
}

// Gap lock's map for the timing fix (see routeGaps). True if anything on the way is tight.
static bool traceGaps(PlayerObject* p, WaveControl const& w, float prefV) {
    if (!gatherNearby(p, w, p->getPositionY())) {
        for (auto& c : g_cols) c.clear();
        g_lastCol = 0;
        return false;
    }
    static std::vector<RouteStep> route;
    return routeGaps(p, w, prefV, 1.f, route);
}

// Can the wave still get through what's ahead, by ANY way on the map, if it goes straight on
// (holding or not) for about m more ticks? (After that it may go any way it likes.) Only when
// this says no does the timing fix step in, so it never pushes you toward a gap of its choosing.
static bool gapViable(PlayerObject* p, WaveControl const& w, bool hold, int m) {
    int cm = std::max(1, (m + kGapStep - 1) / kGapStep); // the first map step at or after m ticks
    int ticks = cm * kGapStep;
    if (ticksToHit(p, w, hold, ticks, 0.f) <= ticks) return false;
    if (cm > g_lastCol) return true; // past what's mapped: nothing more to check
    auto const& box = p->getObjectRect();
    float half = std::max(2.f, box.size.height * 0.5f);
    float g = p->m_isUpsideDown ? -1.f : 1.f;
    float ym = p->getPositionY() + (hold ? 1.f : -1.f) * g * w.speed * (float)ticks;
    float step = w.speed * (float)kGapStep;
    // where the wave's middle could be, per open span, from there on
    static std::array<std::pair<float, float>, 32> reach, next;
    bool any = false;
    auto const& start = g_cols[cm];
    for (int i = 0; i < (int)start.size() && i < 32; ++i) {
        bool in = ym >= start[i].from + half && ym <= start[i].to - half;
        reach[i] = in ? std::make_pair(ym, ym) : std::make_pair(1.f, -1.f);
        any = any || in;
    }
    if (!any) return false;
    for (int c = cm + 1; c <= g_lastCol; ++c) {
        any = false;
        auto const& col = g_cols[c];
        for (int j = 0; j < (int)col.size() && j < 32; ++j) {
            float lo = 1e9f, hi = -1e9f;
            for (int i = 0; i < 32; ++i) {
                if (!(col[j].joined & (1u << i)) || i >= (int)g_cols[c - 1].size()) continue;
                if (reach[i].first > reach[i].second) continue;
                lo = std::min(lo, reach[i].first - step);
                hi = std::max(hi, reach[i].second + step);
            }
            lo = std::max(lo, col[j].from + half);
            hi = std::min(hi, col[j].to - half);
            next[j] = { lo, hi };
            any = any || lo <= hi;
        }
        if (!any) return false;
        reach = next;
    }
    return true;
}

// Gap lock's timing fix, in a tight spot. It only ever nudges the timing of a press or let-go you
// (or the zig-zag) make: when going your way for 3 more ticks would leave no way at all through
// what's ahead (or would hit a wall within 5 ticks) and the other way still has one, it does your
// next press or let-go up to 8 ticks (1/30 s) early, or holds back the one you just made by up to 8
// ticks. Once per press or let-go, and never longer, so it can't fly for you: if you don't do it
// yourself within those 8 ticks, the wave goes back to exactly what you're pressing.
static bool gapSafe(PlayerObject* p, WaveControl& w, bool want, float tooth) {
    constexpr int kMaxNudge = 8;
    if (want != w.lastWant) {
        w.lastWant = want;
        w.nudged = false; // a new press or let-go of yours: it may be nudged once
    }
    if (w.save >= 0) {
        bool dir = w.save == 1;
        if (dir == want) {
            w.save = -1; // you did it too: the nudge was just a little early
            return want;
        }
        if (++w.saveRun >= kMaxNudge) {
            w.save = -1; // that's as far as a nudge goes
            return want;
        }
        int tWant = ticksToHit(p, w, want, 12, 0.5f);
        int back = 3 + std::max(4, (int)std::lround(tooth));
        bool room = tWant > 5 && gapViable(p, w, want, back);
        if (w.saveRun < 3 || !room) return dir;
        w.save = -1;
        return want;
    }
    if (w.nudged) return want;
    int tWant = ticksToHit(p, w, want, 12, 0.5f);
    int tOther = ticksToHit(p, w, !want, 12, 0.5f);
    bool okWant = gapViable(p, w, want, 3), okOther = gapViable(p, w, !want, 3);
    if ((!okWant && okOther) || (tWant <= 5 && tOther > tWant)) {
        w.save = want ? 0 : 1;
        w.saveRun = 0;
        w.nudged = true;
        return !want;
    }
    return want;
}

// What the wave gets this tick, through Gap lock's timing fix when it's in a tight spot.
static void emitWave(PlayLayer* pl, WaveControl& w, bool want, bool tight, float tooth) {
    auto p = pl->m_player1;
    bool out = want;
    if (tight && w.speed > 0.f && w.dx > 0.f) out = gapSafe(p, w, want, tooth);
    else w.save = -1;
    setButton(p, out);
    if (dualOn(pl)) setButton(pl->m_player2, out);
}

static void waveControlStep(PlayLayer* pl) {
    auto p = pl->m_player1;
    bool usable = S.waveStyle == 2 && userPlaying() && !A.straightHeld && !twoPlayer(pl) && p->m_isDart &&
        !pl->m_playerDied;
    auto& w = A.wc;
    if (!usable) {
        A.waveFast = false; // a new wave part (or attempt) waits for fast clicks again
        A.waveSeen = false;
        stopWaveControl(pl);
        return;
    }
    float x = p->getPositionX(), y = p->getPositionY();
    bool user = A.userHeld[0];
    // how fast the wave moves, measured the whole time it's a wave (also while you click as you like)
    if (A.waveSeen) {
        float dy = std::abs(y - A.waveLastY), dxs = std::abs(x - A.waveLastX);
        if (dy > 0.01f && dy < 20.f) A.waveSpeed = A.waveSpeed > 0.f ? A.waveSpeed * 0.8f + dy * 0.2f : dy;
        if (dxs > 0.01f && dxs < 20.f) A.waveDx = A.waveDx > 0.f ? A.waveDx * 0.8f + dxs * 0.2f : dxs;
        if (dy < 20.f) A.waveVel = A.waveVel * 0.8f + (y - A.waveLastY) * 0.2f; // which way you're heading
    }
    A.waveSeen = true;
    A.waveLastX = x;
    A.waveLastY = y;
    // Gap lock: is there a tight opening here or ahead? (this also gathers the walls for the checks)
    bool tightSpot = false;
    if (S.tunnelGuide && A.waveSpeed > 0.f && A.waveDx > 0.f) {
        WaveControl look;
        look.speed = A.waveSpeed;
        look.dx = A.waveDx;
        tightSpot = traceGaps(p, look, A.waveVel);
    }
    float safeTooth = w.lockTooth > 0.f ? w.lockTooth : std::clamp((w.avgPress + w.avgGap) * 0.5f, 4.f, 12.f);
    if (S.waveCps > 0 && !A.waveFast) {
        // Clicking slower than the setting: the wave gets your clicks as they are, except in a tight
        // gap, where Gap lock fixes their timing so you don't clip the walls.
        if (!tightSpot) {
            stopWaveControl(pl);
            return;
        }
        if (!w.active || !w.pass) {
            float avgPress = w.avgPress, avgGap = w.avgGap, lockTooth = w.lockTooth;
            w = WaveControl{};
            w.avgPress = avgPress;
            w.avgGap = avgGap;
            w.lockTooth = lockTooth;
            w.active = true;
            w.pass = true;
        }
        w.speed = A.waveSpeed;
        w.dx = A.waveDx;
        emitWave(pl, w, user, true, safeTooth);
        return;
    }
    if (w.active && w.pass) w.active = false; // you're spamming now: Wave control starts fresh
    if (!w.active) {
        float avgPress = w.avgPress, avgGap = w.avgGap;
        // start the zig-zags at the speed you're spamming right now
        float perClick = (float)(A.wavePress[2] - A.wavePress[0]) * 0.5f;
        if (S.waveCps > 0 && perClick >= 4.f && perClick <= 40.f) {
            float k = perClick / std::max(1.f, avgPress + avgGap);
            avgPress *= k;
            avgGap *= k;
        }
        w = WaveControl{};
        w.avgPress = avgPress;
        w.avgGap = avgGap;
        w.active = true;
        w.out = isHolding(p);
        w.lastUser = user;
        w.runStart = A.tick;
        w.lastX = x;
        w.lastY = y;
        w.aimY = y;
        w.intent = 2; // nothing yet: decided below
    }
    w.speed = A.waveSpeed;
    w.dx = A.waveDx;
    // a press (or let-go) much longer than your usual one is on purpose
    float cycle = w.avgPress + w.avgGap;
    int holdLimit = std::clamp((int)std::lround(std::max(1.5f * w.avgPress, 0.75f * cycle)) + 2, 6, 40);
    int gapLimit = std::clamp((int)std::lround(std::max(1.5f * w.avgGap, 0.75f * cycle)) + 2, 6, 40);
    if (user != w.lastUser) {
        int len = A.tick - w.runStart;
        if (w.lastUser) {
            // a press just ended (a long one still tells the angle if clicking goes on after it)
            w.pressLen = len <= 40 ? len : 0;
            if (len <= 40) w.avgPress = w.avgPress * 0.7f + (float)len * 0.3f;
        }
        else {
            // a let-go just ended: one whole click (press + let-go) is done
            if (len <= 40) w.avgGap = w.avgGap * 0.7f + (float)len * 0.3f;
            if (len <= gapLimit && w.pressLen > 0) {
                float share = (float)w.pressLen / (float)(w.pressLen + len);
                w.duty += (share - w.duty) * (w.clicks < 3 ? 0.6f : 0.35f); // quicker for the first clicks
                ++w.clicks;
            }
            w.pressLen = 0;
        }
        w.runStart = A.tick;
        w.lastUser = user;
    }
    int run = A.tick - w.runStart;
    int intentNow = run > (user ? holdLimit : gapLimit) ? (user ? 1 : -1) : 0;
    if (intentNow != 0) w.intentRun = run;
    float g = p->m_isUpsideDown ? -1.f : 1.f; // holding moves against gravity
    float aim;
    int tunnelCap = 0;
    if (intentNow != 0) {
        // holding or letting go on purpose: straight along the diagonal
        w.intent = intentNow;
        w.aimY = y;
        aim = y + (float)intentNow * g * w.speed * 6.f; // exactly your hold or let-go, tunnel or not
    }
    else {
        if (w.intent != 0) {
            // back to clicking: start a fresh line here, flat until your clicks say otherwise
            w.intent = 0;
            w.aimY = y;
            w.toothLeft = 0;
            w.out = !user; // the first zig goes the way you just clicked
            w.cycle = 0.f;
            w.carry = 0.f;
            w.midOff = 0.f;
            if (w.intentRun > 2 * std::max(holdLimit, gapLimit)) {
                // after a long hold or let-go: start flat until your clicks say otherwise
                w.duty = 0.5f;
                w.clicks = 0;
                w.steer = 0.f;
            }
            // You just let go of a hold (or pressed after a let-go). Until you click again it can't
            // tell spam from a turn, so the wave simply goes the way your button says.
            // (the same when a wave part starts, so entering wave or respawning never zig-zags on its own)
            w.follow = true;
            w.followUser = user;
        }
        if (w.follow) {
            if (user == w.followUser) {
                w.out = user;
                w.aimY = y;
                w.dwell = 0;
                emitWave(pl, w, w.out, tightSpot, safeTooth);
                return;
            }
            // you clicked again: you're spamming, start the zig-zags from here, your way first
            w.follow = false;
            w.aimY = y;
            w.toothLeft = 0;
            w.out = !user;
            w.cycle = 0.f;
            w.carry = 0.f;
            w.midOff = 0.f;
            w.dwell = S.waveZig + 12; // free to turn right away
        }
        // the angle: -1 straight down .. 1 straight up, in steps of an eighth so it holds steady (it
        // only moves to another step once your clicks clearly ask for it); nearly even clicks: flat
        float wanted = 2.f * w.duty - 1.f;
        if (std::abs(wanted - w.steer) > 0.09f) {
            float step = std::round(wanted * 8.f) / 8.f;
            w.steer = std::abs(wanted) < 0.2f ? 0.f : std::clamp(step, -1.f, 1.f);
        }
        float steer = w.steer;
        // how long one zig (or zag) is: your setting, or half of one of your clicks. For Even it's a
        // whole number of ticks and only changes when your speed clearly does, so every zig-zag
        // is the same size instead of following each click's little wobble.
        float tooth = S.waveZig > 0 ? (float)S.waveZig : std::clamp((w.avgPress + w.avgGap) * 0.5f, 2.f, 12.f);
        if (S.waveZig <= 0 && S.waveLook == 0) {
            if (w.lockTooth <= 0.f || std::abs(tooth - w.lockTooth) > 0.12f * w.lockTooth + 0.5f)
                w.lockTooth = std::max(2.f, std::round(tooth));
            tooth = w.lockTooth;
        }
        // In a tight spot the tunnel guide sets the angle instead: the same zig-zags at your speed,
        // only split between up and down so they go through the gap. No clicks of its own.
        float tunnelV = 0.f;
        bool tunnel = false;
        if (S.tunnelGuide && S.waveLook != 2 && w.speed > 0.f) {
            float amp = 0.5f * tooth * w.speed; // how far a zig-zag swings either side of its line
            float yc = std::clamp(w.aimY, y - amp - 2.f, y + amp + 2.f);
            tunnel = planGaps(p, w, yc, steer * g * w.speed, amp, tunnelV);
            if (tunnel) {
                steer = std::clamp(tunnelV * g / w.speed, -1.f, 1.f);
                w.aimY = yc;
            }
        }
        w.aimY += steer * g * w.speed;
        w.aimY = std::clamp(w.aimY, y - 24.f, y + 24.f);
        aim = w.aimY;
        if (S.tunnelGuide && S.waveLook == 2) aim = guideWave(p, w, aim, true, &tunnelCap);
        if (S.waveLook != 2 && w.speed > 0.f) {
            // Even (or Human): zigs and zags at the speed you spam, sized so the wave stays on the
            // line. Human adds a little natural unevenness and lets the line drift slightly.
            bool human = S.waveLook == 1;
            // In a tight spot, a zig that would run into a wall before it's due to end (a sharp
            // peak or dip in a slope tunnel) turns early, once it has gone at least a third of a
            // zig-zag, and only if turning doesn't hit anything. That's the same click a bit sooner,
            // not an extra one.
            int toothTicks = std::max(1, (int)std::lround(tooth));
            if (tunnel && w.toothLeft > 0 && w.toothLen > 0 && w.toothLen - w.toothLeft >= std::max(2, (int)std::lround(tooth / 3.f)) &&
                straightHits(p, w, w.out, w.toothLeft, 1.f) && !straightHits(p, w, !w.out, toothTicks, 0.f)) {
                w.toothLeft = 0;
                w.carry = 0.f;
            }
            if (w.toothLeft <= 0) {
                bool up = !w.out;
                float base = 2.f * tooth;
                if (up || w.cycle <= 0.f) {
                    if (human) {
                        float jitter = 0.6f + 0.9f * rnd01(); // this click 40% shorter to 50% longer
                        w.cycle = w.cycle > 0.f ? 0.3f * w.cycle + 0.7f * base * jitter : base * jitter;
                        w.wander = w.wander * 0.85f + (rnd01() - 0.5f) * 0.6f * w.speed;
                    }
                    else {
                        w.cycle = base;
                        w.wander = 0.f;
                    }
                    // The zig and zag of a pair are planned together: the angle sets how the pair is
                    // split, and the course correction shifts time from one to the other, so every
                    // pair lasts exactly as long as the last. Halfway through a zig or zag an even
                    // zig-zag is right on the line, so that's where how far off it is was measured.
                    float share = (1.f + steer) * 0.5f;
                    if (human) share += (rnd01() - 0.5f) * 0.12f;
                    share = std::clamp(share, 0.f, 1.f);
                    // back onto the line: quicker for Even, quickest in a tight spot
                    float fix = w.midOff * (tunnel ? 0.35f : human ? 0.2f : 0.3f);
                    w.midOff = 0.f;
                    float upLen = std::clamp(share * w.cycle + fix, 1.f, std::max(1.f, w.cycle - 1.f));
                    w.zigLen = upLen;
                    w.zagLen = w.cycle - upLen;
                }
                float len = up ? w.zigLen : w.zagLen;
                if (human) len *= 0.85f + 0.3f * rnd01();
                len = std::clamp(len, 1.f, base * 1.5f);
                int ticks = (int)std::floor(len + w.carry);
                if (tunnel && w.lateTurn < 8 * toothTicks && straightHits(p, w, up, std::clamp(ticks, 1, toothTicks), 1.f) &&
                    !straightHits(p, w, !up, 2, 0.f)) {
                    // Turning now would run into a wall (say the zig-zag is hugging a slope going the
                    // same way): keep going this way one more tick and look again. A click later, not
                    // an extra one.
                    ++w.lateTurn;
                    w.toothLeft = 1;
                    w.toothLen = 0;
                }
                else {
                    w.lateTurn = 0;
                    w.carry = std::clamp(len + w.carry - (float)ticks, 0.f, 0.999f);
                    w.toothLeft = std::max(1, ticks);
                    w.toothLen = w.toothLeft;
                    w.out = up;
                    w.dwell = 0;
                }
            }
            if (w.toothLeft == w.toothLen - w.toothLen / 2) w.midOff = ((aim + w.wander) - y) * g / w.speed;
            --w.toothLeft;
            emitWave(pl, w, w.out, tightSpot, tooth);
            return;
        }
    }
    w.toothLeft = 0;
    w.cycle = 0.f;
    // Tiny, a tunnel, or a hold / let-go on purpose: follow the line tick by tick
    bool want = (aim - y) * g > 0.f;
    ++w.dwell;
    int zig = S.waveLook == 2 ? (S.waveZig > 0 ? S.waveZig : 1)
                              : (S.waveZig > 0 ? S.waveZig : (int)std::lround(std::clamp((w.avgPress + w.avgGap) * 0.5f, 2.f, 12.f)));
    if (tunnelCap > 0) zig = std::min(zig, tunnelCap);
    if (w.intent != 0) zig = 1; // a hold or let-go on purpose turns straight away
    if (want != w.out && w.dwell >= zig) {
        w.out = want;
        w.dwell = 0;
    }
    emitWave(pl, w, w.out, tightSpot, safeTooth);
}

// ------------------------------------------------------------------ swing control
// While you spam in swing, your clicks steer a vertical speed (each click flips which way it
// would speed up); that's smoothed over one click, and the swing is flipped evenly to hold it.

static void stopSwingControl(PlayLayer* pl) {
    auto& c = A.sc;
    if (!c.active) return;
    c.active = false;
    auto p = pl->m_player1;
    // hand back with gravity the way your own clicks left it
    if (p->m_isSwing && p->m_isUpsideDown != c.virtualUp && !pl->m_playerDied) {
        if (isHolding(p)) p->releaseButton(PlayerButton::Jump);
        p->pushButton(PlayerButton::Jump);
    }
    setButton(p, A.userHeld[0]);
}

static void swingControlStep(PlayLayer* pl, bool freshPress) {
    auto p = pl->m_player1;
    auto& c = A.sc;
    bool usable = S.swingControl && userPlaying() && !A.straightHeld && !twoPlayer(pl) && !dualOn(pl) &&
        p->m_isSwing && !pl->m_playerDied;
    float y = p->getPositionY();
    if (!usable) {
        stopSwingControl(pl);
        c.haveV = false;
        return;
    }
    float v = c.haveV ? y - c.lastY : 0.f;
    if (c.haveV) {
        float a = std::abs(v - c.lastV);
        if (a > 0.0001f && a < 2.f) c.accel = c.accel > 0.f ? c.accel * 0.9f + a * 0.1f : a;
    }
    c.lastY = y;
    c.lastV = v;
    bool hadV = c.haveV;
    c.haveV = true;
    if (!c.active) {
        if (A.presses.size() < 3 || !hadV || c.accel <= 0.f) return; // 3 presses within 0.35 s: spamming
        c.active = true;
        c.virtualUp = p->m_isUpsideDown;
        c.rawV = v;
        c.count = 0;
        c.dwell = 0;
        c.tapRelease = -1;
    }
    else if (A.presses.empty()) {
        stopSwingControl(pl); // no press for 0.35 s
        return;
    }
    if (freshPress) c.virtualUp = !c.virtualUp;
    c.rawV += c.virtualUp ? c.accel : -c.accel;
    c.raw[c.count % c.raw.size()] = c.rawV;
    ++c.count;
    int window = 24;
    if (A.presses.size() >= 2) {
        window = std::clamp((A.presses.back() - A.presses.front()) / (int)(A.presses.size() - 1), 6, 60);
    }
    int n = std::min(window, c.count);
    float sum = 0.f;
    for (int k = 0; k < n; ++k) sum += c.raw[(c.count - 1 - k) % c.raw.size()];
    float aimV = sum / (float)n;
    if (c.tapRelease >= 0 && A.tick >= c.tapRelease) {
        setButton(p, false);
        c.tapRelease = -1;
    }
    bool wantUp = v < aimV;
    ++c.dwell;
    if (wantUp != p->m_isUpsideDown && c.dwell >= 2 && c.tapRelease < 0) {
        setButton(p, false);
        p->pushButton(PlayerButton::Jump); // a flip
        c.tapRelease = A.tick + 1;
        c.dwell = 0;
    }
}

// ------------------------------------------------------------------ late clicks
// A click a few ticks late still counts: right after running off an edge (cube, ball, robot,
// spider) the step is played as if you were still on it, and right after passing an orb you
// didn't use (all of those plus UFO and swing) the orb is used.

static bool lateOrbMode(Gm m) {
    return m != Gm::Ship && m != Gm::Wave;
}

static bool lateGroundMode(Gm m) {
    return m == Gm::Cube || m == Gm::Ball || m == Gm::Robot || m == Gm::Spider;
}

static RingObject* freshRing(PlayerObject* p, int i) {
    if (!p->m_touchingRings) return nullptr;
    for (auto obj : CCArrayExt<CCObject*>(p->m_touchingRings)) {
        auto ring = typeinfo_cast<RingObject*>(obj);
        if (ring && !(i == 0 ? ring->m_activatedByPlayer1 : ring->m_activatedByPlayer2)) return ring;
    }
    return nullptr;
}

static void lateClickStep(PlayLayer* pl) {
    PlayerObject* ps[2] = { pl->m_player1, pl->m_player2 };
    int count = dualOn(pl) || twoPlayer(pl) ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        auto p = ps[i];
        auto& l = A.late[i];
        bool fresh = l.fresh;
        l.fresh = false;
        if (!p || pl->m_playerDied || !userPlaying() || pl->m_isPlatformer) continue;
        bool ground = p->m_isOnGround;
        if (ground) {
            l.groundTick = A.tick;
            l.leftByJump = false;
        }
        else if (l.wasGround) {
            // just left the ground: by jumping if the button was down (or just pressed)
            l.leftByJump = isHolding(p) || A.tick - l.pressTick <= 2;
        }
        l.wasGround = ground;
        auto touching = freshRing(p, i);
        if (touching) {
            l.ring = touching;
            l.ringTick = A.tick;
        }
        // while an assist is clicking for you, your click on an orb still uses the orb
        if (fresh && touching && (A.wc.active || A.sc.active || A.shipAssist || A.snapActive)) {
            p->ringJump(touching, true);
            if (i == 0) touching->m_activatedByPlayer1 = true;
            else touching->m_activatedByPlayer2 = true;
            l.ring = nullptr;
            continue;
        }
        if (!fresh || S.lateClicks <= 0) continue;
        auto m = gamemode(p);
        int late = S.lateClicks;
        if (lateOrbMode(m) && l.ring && A.tick - l.ringTick <= late && A.tick != l.ringTick && !freshRing(p, i) &&
            !(i == 0 ? l.ring->m_activatedByPlayer1 : l.ring->m_activatedByPlayer2)) {
            p->ringJump(l.ring, true);
            if (i == 0) l.ring->m_activatedByPlayer1 = true;
            else l.ring->m_activatedByPlayer2 = true;
            if (!A.lateLogged) log::info("late click: orb used {} ticks after leaving it", A.tick - l.ringTick);
            A.lateLogged = true;
            A.pressUsed[i] = true;
            l.ring = nullptr;
            continue;
        }
        if (lateGroundMode(m) && !ground && !l.leftByJump && A.tick - l.groundTick <= late) {
            p->m_isOnGround = true; // this step plays your click as if you were still on the edge
            l.leftByJump = true;
            A.pressUsed[i] = true;
            if (!A.lateLogged) log::info("late click: jump {} ticks after leaving the ground", A.tick - l.groundTick);
            A.lateLogged = true;
        }
    }
}

// 60fps wave: in wave, your clicks only reach the game on the edges of a 60fps frame (every 4th
// tick), the way they do when the game runs at 60fps. Everything still moves and draws at your real
// fps; only the timing of your clicks is snapped, which evens out the zig-zags when you spam.
static int snapTicks() {
    return std::clamp((int)std::lround(240.0 / S.snapFps), 2, 8);
}

static void stopWaveSnap(PlayLayer* pl) {
    if (!A.snapActive) return;
    A.snapActive = false;
    setButton(pl->m_player1, A.userHeld[0]);
    if (dualOn(pl)) setButton(pl->m_player2, A.userHeld[1]);
}

static void waveSnapStep(PlayLayer* pl) {
    bool usable = S.waveStyle == 1 && userPlaying() && !A.straightHeld && !twoPlayer(pl) && pl->m_player1->m_isDart;
    if (!usable) {
        stopWaveSnap(pl);
        return;
    }
    if (!A.snapActive) {
        A.snapActive = true;
        A.snapOn = isHolding(pl->m_player1);
        A.snapChanges = 0;
    }
    if (A.tick % snapTicks() == 0) {
        bool want = A.userHeld[0];
        // a click (or a let-go) shorter than one frame still counts, for one frame
        if (want == A.snapOn && A.snapChanges >= 2) want = !A.snapOn;
        A.snapOn = want;
        A.snapChanges = 0;
    }
    setButton(pl->m_player1, A.snapOn);
    if (dualOn(pl)) setButton(pl->m_player2, A.snapOn);
}

// 4x ship: the ship's up-and-down movement runs slower by (level speed / chosen speed), so over
// the same distance it rises and falls the way it would at that speed: same heights, gentler
// slopes, and more time to correct. Left and right are untouched, so the level and music line up.
struct ShipFeel {
    bool on[2] = { false, false };
    float x[2] = {}, y[2] = {};
    double vy[2] = {};
    bool upsideDown[2] = {};
};

// The game's speeds in units per second, by the player's speed value.
static double unitsPerSecond(float speed) {
    static constexpr std::pair<float, double> kSpeeds[] = {
        { 0.7f, 251.16 }, { 0.9f, 311.58 }, { 1.1f, 387.42 }, { 1.3f, 468.0 }, { 1.6f, 576.0 },
    };
    for (auto const& [value, ups] : kSpeeds) {
        if (std::abs(speed - value) < 0.05f) return ups;
    }
    return speed * 360.0;
}

static double feelUnitsPerSecond(int feel) {
    switch (feel) {
        case 2: return 387.42;
        case 3: return 468.0;
        case 4: return 576.0;
        default: return 0.0;
    }
}

// Which speed this player's mode should feel like (0: leave it alone).
static int feelOf(PlayerObject* p) {
    if (p->m_isShip) return S.shipFeel;
    if (p->m_isBird) return S.ufoFeel;
    if (p->m_isSwing) return S.swingFeel;
    return 0;
}

static bool shipFeelPlayer(PlayerObject* p) {
    return p && (p->m_isShip || p->m_isBird || p->m_isSwing) && !p->m_isOnGround && !p->m_isOnSlope;
}

// How much slower its up and down should run.
static double feelFactor(PlayerObject* p) {
    int feel = feelOf(p);
    double k = feel ? std::min(1.0, unitsPerSecond(p->m_playerSpeed) / feelUnitsPerSecond(feel)) : 1.0;
    if (p->m_isShip && S.miniShipCalm && p->m_vehicleSize < 1.f) k *= 0.8; // mini ship: extra gentle
    return k;
}

static void shipFeelBefore(PlayLayer* pl, ShipFeel& f) {
    // straight fly flies for you, so it gets the normal physics it was made for
    if (!userPlaying() || pl->m_isPlatformer || pl->m_playerDied || A.straightHeld) return;
    if (!S.shipFeel && !S.ufoFeel && !S.swingFeel && !S.miniShipCalm) return;
    PlayerObject* ps[2] = { pl->m_player1, pl->m_player2 };
    int count = dualOn(pl) ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        auto p = ps[i];
        if (!shipFeelPlayer(p)) continue;
        auto pos = p->getPosition();
        f.on[i] = true;
        f.x[i] = pos.x;
        f.y[i] = pos.y;
        f.vy[i] = p->m_yVelocity;
        f.upsideDown[i] = p->m_isUpsideDown;
    }
}

static void shipFeelAfter(PlayLayer* pl, ShipFeel const& f) {
    bool applied = false;
    PlayerObject* ps[2] = { pl->m_player1, pl->m_player2 };
    for (int i = 0; i < 2; ++i) {
        auto p = ps[i];
        if (!f.on[i] || pl->m_playerDied || !shipFeelPlayer(p) || p->m_isUpsideDown != f.upsideDown[i]) continue;
        // touching a block above or below: leave it to the game's own collision
        if (p->m_collidedTopMinY != 0.0 || p->m_collidedBottomMaxY != 0.0) continue;
        auto pos = p->getPosition();
        float dy = pos.y - f.y[i];
        if (std::abs(dy) > 16.f || std::abs(pos.x - f.x[i]) > 16.f) continue; // a teleport or respawn
        double k = feelFactor(p);
        if (k >= 0.999) continue; // already that fast
        // A sudden kick (a UFO tap, an orb, a pad) keeps its full strength; only the steady pull of
        // gravity or the engine is slowed. That keeps hop and orb heights the same.
        double dv = p->m_yVelocity - f.vy[i];
        bool kick = p->m_usedRingThisStep || (p->m_isBird && A.tick - A.late[i].pressTick <= 1);
        if (A.feelSamples[i] >= 3 && std::abs(dv) > 4.0 * A.feelDv[i] + 1e-6) kick = true;
        if (!kick) {
            float a = (float)std::abs(dv);
            A.feelDv[i] = A.feelSamples[i] == 0 ? a : A.feelDv[i] * 0.9f + a * 0.1f;
            ++A.feelSamples[i];
            p->m_yVelocity = f.vy[i] + dv * k;
        }
        float y = f.y[i] + (float)(dy * k);
        p->m_position.y = y;
        p->setPosition({ pos.x, y });
        applied = true;
        int feel = feelOf(p);
        A.feelName = feel ? fmt::format("{}x {}", feel, p->m_isShip ? "ship" : p->m_isBird ? "UFO" : "swing") : "calm mini ship";
        if (!A.feelLogged) {
            A.feelLogged = true;
            log::info("{} feel: up and down runs at {:.2f} of normal here", p->m_isShip ? "ship" : p->m_isBird ? "UFO" : "swing", k);
        }
    }
    A.feelActive = applied;
}

// Ship spam assist (light): while you spam in ship, what the ship gets is half your button right
// now and half your average over your last click, played with fine timing. It still reacts to you
// straight away, but uneven clicks bump it around less.
static void shipSpamStep(PlayLayer* pl) {
    bool on = S.shipSpam && userPlaying() && !A.straightHeld && !twoPlayer(pl) &&
        pl->m_player1->m_isShip && A.presses.size() >= 3;
    if (!on) {
        if (A.shipAssist) {
            setButton(pl->m_player1, A.userHeld[0]);
            if (dualOn(pl)) setButton(pl->m_player2, A.userHeld[1]);
        }
        A.shipAssist = false;
        return;
    }
    if (!A.shipAssist) A.shipCarry = 0.f;
    A.shipAssist = true;
    int window = 24;
    if (A.presses.size() >= 2) {
        window = std::clamp((A.presses.back() - A.presses.front()) / (int)(A.presses.size() - 1), 8, 40);
    }
    int heldTicks = 0;
    for (int k = 0; k < window; ++k) heldTicks += A.held[(A.tick - k) % A.held.size()] ? 1 : 0;
    float duty = 0.5f * ((float)heldTicks / (float)window) + 0.5f * (A.userHeld[0] ? 1.f : 0.f);
    A.shipCarry += duty;
    bool hold = A.shipCarry >= 0.5f;
    if (hold) A.shipCarry -= 1.f;
    setButton(pl->m_player1, hold);
    if (dualOn(pl)) setButton(pl->m_player2, hold);
}

// Click leniency: a click up to a few ticks too early still counts. If you clicked in the air and
// then touch an orb you haven't used, or land (cube, ball, robot, spider), the click is played
// again right then. Clicks that already did something are left alone.
static bool lenientMode(PlayerObject* p) {
    return !(p->m_isShip || p->m_isDart || p->m_isSwing);
}

static bool landingMode(PlayerObject* p) {
    return lenientMode(p) && !p->m_isBird;
}

static void noteLenientPress(PlayLayer* pl, int i) {
    auto p = i == 0 ? pl->m_player1 : pl->m_player2;
    A.pressTick[i] = A.tick;
    A.pressUsed[i] = p->m_isOnGround || !lenientMode(p);
}

static bool touchingFreshOrb(PlayerObject* p, int i) {
    if (!p->m_touchingRings) return false;
    for (auto obj : CCArrayExt<CCObject*>(p->m_touchingRings)) {
        auto ring = typeinfo_cast<RingObject*>(obj);
        if (ring && !(i == 0 ? ring->m_activatedByPlayer1 : ring->m_activatedByPlayer2)) return true;
    }
    return false;
}

static void leniencyStep(PlayLayer* pl) {
    if (!userPlaying() || twoPlayer(pl) || A.straightHeld) return;
    PlayerObject* ps[2] = { pl->m_player1, pl->m_player2 };
    int count = dualOn(pl) ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        auto p = ps[i];
        if (A.letGoAt[i] && A.tick >= A.letGoAt[i]) {
            A.letGoAt[i] = 0;
            if (!A.userHeld[i]) setButton(p, false);
        }
        bool ground = p->m_isOnGround;
        bool landed = ground && !A.wasGround[i];
        A.wasGround[i] = ground;
        if (A.pressUsed[i]) continue;
        // in a run of quick jumps (2 or more presses within 0.35 s) it's a little more forgiving
        int leniency = S.leniency + (A.presses.size() >= 2 ? 4 : 0);
        bool expired = A.userHeld[i] ? A.tick - A.pressTick[i] > 120 : A.tick - A.releaseTick[i] > leniency;
        if (S.leniency <= 0 || expired || !lenientMode(p) || p->m_ringJumpedSincePress) {
            A.pressUsed[i] = true;
            continue;
        }
        bool orb = touchingFreshOrb(p, i);
        bool land = landed && landingMode(p) && !A.userHeld[i];
        if (!orb && !land) continue;
        if (isHolding(p)) p->releaseButton(PlayerButton::Jump);
        p->pushButton(PlayerButton::Jump);
        if (!A.userHeld[i]) A.letGoAt[i] = A.tick + 2;
        A.pressUsed[i] = true;
    }
}

static void setStraightFly(bool held) {
    if (held == A.straightHeld) return;
    A.straightHeld = held;
    auto pl = PlayLayer::get();
    for (int i = 0; i < 2; ++i) {
        bool wasFlying = A.fly[i].mode > 0;
        A.fly[i] = FlyState{};
        if (!held && wasFlying && pl) setButton(i == 0 ? pl->m_player1 : pl->m_player2, A.userHeld[i]);
    }
}

// Smaller hitboxes: when a hazard would kill you, check again with your hitbox shrunk around its
// centre. If the smaller box doesn't touch the hazard, you live. Solid blocks are unchanged.
static bool hitboxSaves(PlayLayer* pl, PlayerObject* player, GameObject* object) {
    if (!userPlaying() || S.hitboxScale >= 100 || !player || !object) return false;
    if (object == pl->m_anticheatSpike) return false;
    if (object->m_objectType != GameObjectType::Hazard) return false;
    CCRect full = player->getObjectRect();
    float k = S.hitboxScale / 100.f;
    float w = full.size.width * k, h = full.size.height * k;
    CCRect shrunk(full.getMidX() - w / 2.f, full.getMidY() - h / 2.f, w, h);
    return !shrunk.intersectsRect(object->getObjectRect());
}

static void applySpeed() {
    float speed = A.slowmo ? (float)S.slowSpeed : 1.f;
    A.appliedSpeed = speed;
    CCDirector::sharedDirector()->getScheduler()->setTimeScale(speed);
    auto fm = FMODAudioEngine::sharedEngine();
    if (!fm || !fm->m_system) return;
    FMOD::ChannelGroup* master = nullptr;
    if (fm->m_system->getMasterChannelGroup(&master) == FMOD_OK && master) master->setPitch(speed);
}

static void setFrozen(bool frozen) {
    A.frozen = frozen;
    A.pendingSteps = 0;
    auto fm = FMODAudioEngine::sharedEngine();
    if (!fm || !fm->m_system) return;
    FMOD::ChannelGroup* master = nullptr;
    if (fm->m_system->getMasterChannelGroup(&master) == FMOD_OK && master) master->setPaused(frozen);
}

// Frame stepping: while frozen the level only moves when you press the step key.
static void frozenFrame(PlayLayer* pl) {
    while (A.pendingSteps > 0) {
        --A.pendingSteps;
        if (!stepTick(pl) || pl->m_playerDied) {
            A.pendingSteps = 0;
            break;
        }
    }
}

static void drawBox(CCDrawNode* node, CCRect const& r, ccColor4F color) {
    CCPoint pts[4] = {
        { r.getMinX(), r.getMinY() }, { r.getMaxX(), r.getMinY() },
        { r.getMaxX(), r.getMaxY() }, { r.getMinX(), r.getMaxY() },
    };
    node->drawPolygon(pts, 4, { 0.f, 0.f, 0.f, 0.f }, 0.5f, color);
}

static void drawHitboxes(PlayLayer* pl) {
    bool want = S.showHitboxes || (S.hitboxesOnDeath && pl->m_playerDied);
    if (!want) {
        if (A.drewHitboxes) {
            pl->m_isDebugDrawEnabled = false;
            if (pl->m_debugDrawNode) pl->m_debugDrawNode->clear();
            if (A.boxes) A.boxes->clear();
            A.drewHitboxes = false;
        }
        return;
    }
    A.drewHitboxes = true;
    pl->m_isDebugDrawEnabled = true;
    if (pl->m_debugDrawNode) {
        pl->m_debugDrawNode->setVisible(true);
        pl->updateDebugDraw();
    }
    if (!A.boxes) return;
    A.boxes->clear();
    if (S.hitboxScale >= 100) return;
    float k = S.hitboxScale / 100.f;
    PlayerObject* ps[2] = { pl->m_player1, pl->m_player2 };
    int count = dualOn(pl) ? 2 : 1;
    for (int i = 0; i < count; ++i) {
        CCRect full = ps[i]->getObjectRect();
        float w = full.size.width * k, h = full.size.height * k;
        drawBox(A.boxes, CCRect(full.getMidX() - w / 2.f, full.getMidY() - h / 2.f, w, h), { 0.2f, 1.f, 0.3f, 1.f });
    }
}

static void updateStatus() {
    if (!A.status) return;
    A.status->setVisible(S.showStatus);
    if (!S.showStatus) return;
    std::string t = "F7 menu  |  ";
    switch (g_mode) {
        case Mode::Solving: t += "Autopilot solving"; break;
        case Mode::Playing: t += "Autopilot playing"; break;
        case Mode::Idle: t += !g_active ? "Autopilot off" : g_gaveUp ? "Autopilot gave up" : "Autopilot waiting"; break;
    }
    if (S.hitboxScale < 100) t += fmt::format("  |  Hitbox {}%", S.hitboxScale);
    if (A.slowmo) t += fmt::format("  |  Speed {:.2f}x", S.slowSpeed);
    if (A.straightHeld) t += "  |  Straight fly";
    if (A.wc.active) t += "  |  Wave control";
    if (A.sc.active) t += "  |  Swing control";
    if (A.snapActive) t += fmt::format("  |  {}fps wave", S.snapFps);
    if (A.feelActive && userPlaying()) t += "  |  " + A.feelName;
    if (A.shipAssist) t += "  |  Ship assist";
    if (A.frozen) t += "  |  FROZEN (step key moves 1 tick)";
    if (t != A.lastStatus) {
        A.lastStatus = t;
        A.status->setString(t.c_str());
    }
}

// After every frame of a level, except during a solve.
static void afterFrame(PlayLayer* pl) {
    if (A.slowmo && A.appliedSpeed != (float)S.slowSpeed) applySpeed();
    drawHitboxes(pl);
    updateStatus();
}

static void setupAssists(PlayLayer* pl) {
    if (A.frozen) setFrozen(false);
    A.fly[0] = A.fly[1] = FlyState{};
    A.userHeld[0] = A.userHeld[1] = false;
    A.presses.clear();
    A.wc = WaveControl{};
    A.wavePress.fill(-1000);
    A.waveFast = false;
    A.waveSeen = false;
    A.sc = SwingControl{};
    A.late[0] = A.late[1] = LateClick{};
    A.guardPress[0] = A.guardPress[1] = -1000;
    A.guardSwallow[0] = A.guardSwallow[1] = false;
    A.lateLogged = false;
    A.feelDv[0] = A.feelDv[1] = 0.f;
    A.feelSamples[0] = A.feelSamples[1] = 0;
    A.snapActive = false;
    A.snapChanges = 0;
    A.feelActive = false;
    A.feelLogged = false;
    A.pressUsed[0] = A.pressUsed[1] = true;
    A.letGoAt[0] = A.letGoAt[1] = 0;
    A.drewHitboxes = false;
    A.lastStatus.clear();
    A.status = CCLabelBMFont::create("", "bigFont.fnt");
    if (A.status) {
        auto ws = CCDirector::sharedDirector()->getWinSize();
        A.status->setAnchorPoint({ 0.f, 1.f });
        A.status->setScale(0.3f);
        A.status->setOpacity(170);
        A.status->setPosition({ 5.f, ws.height - 3.f });
        pl->addChild(A.status, 1000);
    }
    A.boxes = CCDrawNode::create();
    if (A.boxes && pl->m_objectLayer) pl->m_objectLayer->addChild(A.boxes, 1000);
    updateStatus();
}

static void leaveAssists() {
    if (A.frozen) setFrozen(false);
    A.status = nullptr;
    A.boxes = nullptr;
}

static void openMenu() {
    auto pl = PlayLayer::get();
    if (pl && !pl->m_isPaused && g_mode != Mode::Solving) pl->pauseGame(false);
    openSettingsPopup(Mod::get());
}


// ============================================================================== top level

static bool botAllowed(PlayLayer* pl) {
    return pl && !pl->m_isPlatformer && !pl->m_isPracticeMode && pl->m_player1 && pl->m_player2;
}

// Is a jump key (mouse, space, up, W) really down right now? Only Windows can tell; elsewhere
// trust the clicks that came in.
static bool jumpKeysDown() {
#if defined(GEODE_IS_WINDOWS)
    static constexpr int kKeys[] = { 0x01 /* left mouse */, 0x20 /* space */, 0x26 /* up */, 0x57 /* W */ };
    for (int key : kKeys) {
        if (GetAsyncKeyState(key) & 0x8000) return true;
    }
    return false;
#elif defined(AP_MOCK)
    return toy::g_keysDown;
#else
    return true;
#endif
}

// You respawned or paused. The game doesn't step while you're dead or paused, so anything the
// assists remember about your recent clicks is stale. Start clean: forget recent clicks and stop
// every assist that clicks for you. If it thinks you're holding but no jump key is down, the
// let-go got lost on the way, so let go now (holding through a respawn still works as normal).
static void freshStart(PlayLayer* pl, char const* why) {
    if (!pl || !userPlaying()) return;
    bool stale = (A.userHeld[0] || A.userHeld[1]) && !jumpKeysDown();
    if (stale) log::info("{}: you'd let go but the level never heard it, letting go now", why);
    A.presses.clear();
    A.held.fill(false);
    A.wc.active = false;
    A.wc.follow = false;
    A.wavePress.fill(-1000);
    A.waveFast = false;
    A.waveSeen = false;
    A.sc.active = false;
    A.sc.haveV = false;
    A.shipAssist = false;
    A.snapActive = false;
    A.snapChanges = 0;
    for (int i = 0; i < 2; ++i) {
        if (stale) A.userHeld[i] = false;
        A.late[i].fresh = false;
        A.late[i].ring = nullptr;
        A.late[i].groundTick = -1000;
        A.late[i].leftByJump = true;
        A.late[i].wasGround = false;
        A.guardSwallow[i] = false;
        A.letGoAt[i] = 0;
        A.pressUsed[i] = true;
        A.fly[i] = FlyState{};
    }
    if (stale) {
        setButton(pl->m_player1, false);
        setButton(pl->m_player2, false);
    }
}

// Double-click guard: in ball and spider, a second press right after the last one is dropped
// (and its release with it), so a double click doesn't flip or teleport you twice.
static bool guardSwallows(PlayLayer* pl, int who, bool down) {
    if (!down) {
        if (!A.guardSwallow[who]) return false;
        A.guardSwallow[who] = false;
        return true;
    }
    if (A.userHeld[who] || !userPlaying() || S.doubleGuard <= 0) return false;
    auto p = who == 0 ? pl->m_player1 : pl->m_player2;
    if (!p) return false;
    auto m = gamemode(p);
    if (m != Gm::Ball && m != Gm::Spider) return false;
    if (A.tick - A.guardPress[who] <= S.doubleGuard) {
        A.guardSwallow[who] = true;
        return true;
    }
    A.guardPress[who] = A.tick;
    return false;
}

static bool blocksUserInput(GJBaseGameLayer* gl) {
    auto pl = PlayLayer::get();
    if (!pl || static_cast<GJBaseGameLayer*>(pl) != gl) return false;
    if (g_mode == Mode::Solving) return true;
    if (g_mode == Mode::Idle && A.straightHeld && anyFlying(pl)) return true;
    if (g_mode == Mode::Idle && (A.wc.active || A.sc.active || A.shipAssist || A.snapActive)) return true;
    return g_active && S.blockClicks && g_mode == Mode::Playing;
}

static void startBot(PlayLayer* pl) {
    if (!botAllowed(pl) || g_gaveUp) return;
    if (!othersReady()) return; // starts next frame, once other mods' physics hooks are off
    if (g_haveRun) {
        g_mode = Mode::Playing;
        g_play = Play{};
        pl->resetLevel();
    }
    else beginSolve(pl);
}

static void onLevelLoaded(PlayLayer* pl) {
    loadSettings();
    g_mode = Mode::Idle;
    g_solver.reset();
    g_play = Play{};
    g_gaveUp = false;
    g_resolves = 0;
    g_key = levelKey(pl);
    g_haveRun = S.saveRuns && loadRun();
    setupAssists(pl);
    indexWalls(pl);
    if (S.clickSounds || S.clickYours) loadClicks(); // picks up new files in the config folder
    log::info("level {} loaded, bot is {}, {}", g_key, g_active ? "on" : "off", g_haveRun ? "saved run found" : "no saved run");
}

static void onLevelExit() {
    wantOthersPaused(false);
    leaveAssists();
    g_walls.clear();
    if (g_mode == Mode::Solving) endSolveUI();
    g_solver.reset();
    g_mode = Mode::Idle;
}

static void toggle() {
    g_active = !g_active;
    g_gaveUp = false;
    g_resolves = 0;
    auto pl = PlayLayer::get();
    if (!g_active) {
        if (g_mode == Mode::Solving) cancelSolve(pl);
        else if (g_mode == Mode::Playing && pl) {
            setButton(pl->m_player1, false);
            setButton(pl->m_player2, false);
        }
        g_mode = Mode::Idle;
    }
    else if (pl && g_mode == Mode::Idle) {
        startBot(pl);
    }
    if (S.popup) {
        Notification::create(
            g_active ? "Autopilot on" : "Autopilot off",
            g_active ? NotificationIcon::Success : NotificationIcon::Warning, 0.6f
        )->show();
    }
}


} // namespace ap

// ================================================================================== hooks

class $modify(APPlayLayer, PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        ap::onLevelLoaded(this);
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        if (ap::g_mode == ap::Mode::Solving) {
            if (!ap::g_ourReset) ap::g_externalReset = true;
            return;
        }
        if (ap::g_mode == ap::Mode::Playing && ap::g_active) {
            if (!ap::g_haveRun) {
                ap::g_mode = ap::Mode::Idle; // the next frame starts a new solve
                return;
            }
            ap::onPlaybackReset(this);
        }
        else if (ap::g_mode == ap::Mode::Idle) ap::freshStart(this, "respawned");
    }

    void onQuit() {
        ap::onLevelExit();
        PlayLayer::onQuit();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool anticheat = object && m_anticheatSpike && object == m_anticheatSpike;
        if (ap::g_mode == ap::Mode::Solving) {
            if (!anticheat) ap::g_died = true;
            return;
        }
        if (ap::hitboxSaves(this, player, object)) return;
        if (ap::g_mode == ap::Mode::Playing && ap::g_active && !anticheat && !m_playerDied) {
            bool thrown = ap::g_play.throwAt >= 0 && ap::g_play.t >= ap::g_play.throwAt;
            if (!thrown) ap::playbackDied(this);
        }
        PlayLayer::destroyPlayer(player, object);
    }

    void levelComplete() {
        if (ap::g_mode == ap::Mode::Solving) {
            ap::g_finished = true;
            return;
        }
        PlayLayer::levelComplete();
    }

    void playEndAnimationToPos(CCPoint position) {
        if (ap::g_mode == ap::Mode::Solving) {
            ap::g_finished = true;
            return;
        }
        PlayLayer::playEndAnimationToPos(position);
    }

    // fast search only: object culling is about drawing, and the full check replays without this
    void updateVisibility(float dt) {
        if (ap::g_skipVisibility && ap::g_inStep) return;
        PlayLayer::updateVisibility(dt);
    }

    // keep solving when the window loses focus
    void pauseGame(bool unfocused) {
        if (unfocused && ap::g_mode == ap::Mode::Solving) return;
        PlayLayer::pauseGame(unfocused);
        if (ap::g_mode == ap::Mode::Idle) ap::freshStart(this, "paused");
    }
};

class $modify(APGameLayer, GJBaseGameLayer) {
    void update(float dt) {
        auto pl = PlayLayer::get();
        if (ap::g_inStep || !pl || static_cast<GJBaseGameLayer*>(pl) != this) {
            GJBaseGameLayer::update(dt);
            return;
        }
        ap::loadSettings();
        if (ap::g_mode == ap::Mode::Idle && !(ap::g_active && !ap::g_gaveUp && ap::botAllowed(pl))) {
            ap::wantOthersPaused(false);
        }
        if (ap::g_mode == ap::Mode::Solving && ap::g_solver) {
            ap::solveFrame(pl);
            return;
        }
        // no wait for m_started here: right after a restart the game's own update would step the
        // level a few ticks without the bot's inputs, and the run would be off by those ticks
        if (ap::g_mode == ap::Mode::Playing && ap::g_active && !ap::g_run.lines.empty() && !m_playerDied &&
            !m_levelEndAnimationStarted) {
            ap::playFrame(pl, dt);
            ap::afterFrame(pl);
            return;
        }
        if (ap::g_mode == ap::Mode::Idle && ap::g_active && m_started && !m_playerDied && ap::botAllowed(pl)) {
            ap::startBot(pl);
            if (ap::g_mode != ap::Mode::Idle) return;
        }
        if (ap::g_mode == ap::Mode::Idle && ap::A.frozen) {
            ap::frozenFrame(pl);
            ap::afterFrame(pl);
            return;
        }
        GJBaseGameLayer::update(dt);
        ap::afterFrame(pl);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        ++ap::g_stepCalls;
        auto pl = PlayLayer::get();
        bool mine = pl && static_cast<GJBaseGameLayer*>(pl) == this;
        if (mine && !isHalfTick) {
            bool swingPress = ap::A.late[0].fresh;
            ap::tickStep();
            ap::lateClickStep(pl);
            ap::straightFlyStep(pl);
            ap::waveControlStep(pl);
            ap::waveSnapStep(pl);
            ap::swingControlStep(pl, swingPress);
            ap::shipSpamStep(pl);
            ap::leniencyStep(pl);
        }
        ap::ShipFeel feel;
        if (mine) ap::shipFeelBefore(pl, feel);
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        if (mine) ap::shipFeelAfter(pl, feel);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (button == 1) {
            auto pl = PlayLayer::get();
            bool split = pl && ap::twoPlayer(pl);
            int who = split && !isPlayer1 ? 1 : 0;
            if (pl && static_cast<GJBaseGameLayer*>(pl) == this && ap::guardSwallows(pl, who, down)) return;
            if (pl && down && !ap::A.userHeld[who]) {
                for (int i = 0; i < 2; ++i) {
                    if (split && i != who) continue;
                    ap::A.late[i].fresh = true;
                    ap::A.late[i].pressTick = ap::A.tick;
                }
            }
            if (pl && ap::S.clickYours && ap::g_mode == ap::Mode::Idle && down != ap::A.userHeld[split && !isPlayer1 ? 1 : 0]) {
                ap::playClick(down);
            }
            if ((!split || isPlayer1) && down && !ap::A.userHeld[0]) ap::notePress();
            if ((!split || isPlayer1) && down != ap::A.userHeld[0]) ++ap::A.snapChanges;
            if (pl && !split && down) {
                if (!ap::A.userHeld[0]) ap::noteLenientPress(pl, 0);
                if (!ap::A.userHeld[1]) ap::noteLenientPress(pl, 1);
            }
            if (pl && !split && !down) ap::A.releaseTick[0] = ap::A.releaseTick[1] = ap::A.tick;
            if (!split || isPlayer1) ap::A.userHeld[0] = down;
            if (!split || !isPlayer1) ap::A.userHeld[1] = down;
        }
        if (ap::blocksUserInput(this)) return;
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

// Purely visual effects are skipped while solving: thousands of rewound attempts would
// otherwise pile up rings, sparkles and trail points.
class $modify(APPlayer, PlayerObject) {
    void spawnCircle() {
        if (ap::g_mode == ap::Mode::Solving) return;
        PlayerObject::spawnCircle();
    }

    void playSpiderDashEffect(CCPoint from, CCPoint to) {
        if (ap::g_mode == ap::Mode::Solving) return;
        PlayerObject::playSpiderDashEffect(from, to);
    }
};

class $modify(APRingObject, RingObject) {
    void spawnCircle() {
        if (ap::g_mode == ap::Mode::Solving) return;
        RingObject::spawnCircle();
    }
};

class $modify(APGameObject, GameObject) {
    void playShineEffect() {
        if (ap::g_mode == ap::Mode::Solving) return;
        GameObject::playShineEffect();
    }
};

class $modify(APHardStreak, HardStreak) {
    void addPoint(CCPoint point) {
        if (ap::g_mode == ap::Mode::Solving) return;
        HardStreak::addPoint(point);
    }
};

$on_mod(Loaded) {
    ap::loadSettings();
    ap::g_active = ap::S.startOn;
}

class $modify(APPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto sprite = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png");
        if (!sprite) return;
        sprite->setScale(0.6f);
        auto button = CCMenuItemExt::createSpriteExtra(sprite, [](CCMenuItemSpriteExtra*) {
            openSettingsPopup(Mod::get());
        });
        button->setID("autopilot-settings-button");
        if (auto menu = typeinfo_cast<CCMenu*>(this->getChildByID("right-button-menu"))) {
            menu->addChild(button);
            menu->updateLayout();
        }
        else {
            auto ws = CCDirector::sharedDirector()->getWinSize();
            auto own = CCMenu::create();
            own->addChild(button);
            own->setPosition({ ws.width - 30.f, 30.f });
            this->addChild(own, 10);
        }
    }
};

$on_game(Loaded) {
    listenForKeybindSettingPresses("toggle-key", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (down && !repeat) ap::toggle();
    });
    listenForKeybindSettingPresses("menu-key", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (down && !repeat) ap::openMenu();
    });
    listenForKeybindSettingPresses("straight-fly-key", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (!repeat) ap::setStraightFly(down);
    });
    listenForKeybindSettingPresses("slowmo-key", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (!down || repeat) return;
        ap::A.slowmo = !ap::A.slowmo;
        ap::applySpeed();
    });
    listenForKeybindSettingPresses("freeze-key", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (down && !repeat && PlayLayer::get()) ap::setFrozen(!ap::A.frozen);
    });
    listenForKeybindSettingPresses("step-key", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (down && ap::A.frozen) ++ap::A.pendingSteps;
    });
}
