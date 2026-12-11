// Autopilot: plays classic Geometry Dash levels by itself (GD 2.2091, Geode v6).
//
// Every physics tick it copies the real player into hidden "ghost" players, steps them forward
// with the game's own physics and collision code, and searches for an input timeline that keeps
// them alive for the look-ahead window. Then it presses the real button to follow that timeline.
// Clicks are moved around inside the safe window and held for varying lengths, so the inputs
// don't land on the last possible tick every time.

#include <Geode/Geode.hpp>
#include <Geode/loader/GameEvent.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/EffectGameObject.hpp>
#include <Geode/modify/EnhancedGameObject.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/HardStreak.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <Geode/modify/RingObject.hpp>
#include <Geode/ui/Notification.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;

namespace ap {

using Clock = std::chrono::steady_clock;

// =============================================================================== settings

struct Settings {
    bool startOn = true;
    bool popup = true;
    bool blockClicks = true;
    bool human = true;
    int spread = 12;
    int minHold = 8;
    int holdExtra = 12;
    bool learn = true;
    int fakeGrind = 0;
    int horizon = 180;
    int step = 3;
    double budgetMs = 4.0;
};

static Settings S;

static void loadSettings() {
    auto mod = Mod::get();
    S.startOn = mod->getSettingValue<bool>("start-on");
    S.popup = mod->getSettingValue<bool>("show-popup");
    S.blockClicks = mod->getSettingValue<bool>("block-clicks");
    S.human = mod->getSettingValue<bool>("human-timing");
    S.spread = std::clamp((int)mod->getSettingValue<int64_t>("timing-spread"), 0, 60);
    S.minHold = std::clamp((int)mod->getSettingValue<int64_t>("min-hold"), 1, 48);
    S.holdExtra = std::clamp((int)mod->getSettingValue<int64_t>("hold-variation"), 0, 60);
    S.learn = mod->getSettingValue<bool>("learn");
    S.fakeGrind = std::clamp((int)mod->getSettingValue<int64_t>("fake-grind"), 0, 100);
    S.horizon = std::clamp((int)mod->getSettingValue<int64_t>("look-ahead"), 30, 600);
    S.step = std::clamp((int)mod->getSettingValue<int64_t>("decision-step"), 2, 12);
    S.budgetMs = std::clamp(mod->getSettingValue<double>("time-budget"), 0.5, 50.0);
}

// ================================================================================== state

static bool g_active = true;      // flipped by the toggle key
static bool g_simulating = false; // true while ghosts are being stepped
static bool g_botInput = false;   // true while the bot itself presses the real button
static bool g_simDied = false;    // a ghost died during the current step
static bool g_simEnded = false;   // a ghost reached a portal we stop at, or the end of the level

static PlayLayer* g_layer = nullptr;
static Ref<CCLayer> g_effectsLayer; // invisible layer the ghosts put their particles in
static Ref<PlayerObject> g_ghostRef[2];
static PlayerObject* g_ghost[2] = { nullptr, nullptr };
static std::vector<Ref<PlayerObject>> g_pool[2]; // saved ghost states for the search, one per depth
static bool g_ghostHeld[2] = { false, false };
static int g_players = 1;
static std::vector<EnhancedGameObject*> g_simUsed; // orbs and pads the ghosts used on this path
static std::vector<GameObject*> g_filtered;

// physics step length, measured from the real player
static float g_stepDt = 0.25f;
static int g_subSteps = 1;
static float g_dtSum = 0.f;
static int g_dtCount = 0;

// what the bot is holding on the real button
static bool g_sentHeld = false;
static int g_heldTicks = 0;

struct Plan {
    std::vector<uint8_t> in;  // button state for each upcoming tick
    std::vector<CCPoint> pos; // predicted position of player 1 after each tick
    bool stopsEarly = false;  // ends at a portal or the end of the level
};

static Plan g_plan;
static size_t g_planIdx = 0;
static int g_sinceVerify = 0;
static int g_sinceReplan = 1000;

struct Hazard {
    float x, y, rx, ry;
    int hits;
};

static std::vector<Hazard> g_hazards; // spots where the real player died while in this level
static bool g_explore = false;

// Stretches of the level where the bot died: it looks further ahead there next time.
struct LongZone {
    float x0, x1;
    int mult;
};

static std::vector<LongZone> g_zones;
static float g_lastX = 0.f;
static float g_dxPerTick = 1.3f; // how far the player moves per tick, measured

static int g_attempt = 0;
static int g_ticksThisAttempt = 0;
static float g_throwAt = -1.f; // percent at which this attempt gets thrown (fake grind)
static bool g_throwing = false;
static bool g_throwInput = false;
static int g_throwHold = 0;

static std::mt19937 g_rng{ std::random_device{}() };

static float rnd01() {
    return std::uniform_real_distribution<float>(0.f, 1.f)(g_rng);
}

// stats for the log file
static int g_statReplans = 0;
static int g_statNoPath = 0;
static bool g_lastFound = true;
static int g_statDrifts = 0;
static int g_statTicks = 0;
static double g_statSearchMs = 0.0;

// ================================================================================ helpers

// Orb and pad "already used" flags, saved the first time a ghost touches one and put back after
// every simulation, in case the game writes them somewhere other than activatedByPlayer.
struct FlagSave {
    EnhancedGameObject* obj;
    bool activated, byP1, byP2;
};

static std::vector<FlagSave> g_flagSaves;

static void putFlagsBack() {
    for (auto const& f : g_flagSaves) {
        f.obj->m_activated = f.activated;
        f.obj->m_activatedByPlayer1 = f.byP1;
        f.obj->m_activatedByPlayer2 = f.byP2;
    }
}

static void restoreFlags() {
    putFlagsBack();
    g_flagSaves.clear();
}

static void saveFlags(GameObject* obj) {
    for (auto const& f : g_flagSaves) {
        if (static_cast<GameObject*>(f.obj) == obj) return;
    }
    if (auto e = typeinfo_cast<EnhancedGameObject*>(obj)) {
        g_flagSaves.push_back({ e, e->m_activated, e->m_activatedByPlayer1, e->m_activatedByPlayer2 });
    }
}

struct SimGuard {
    SimGuard() { g_simulating = true; }
    ~SimGuard() {
        g_simulating = false;
        restoreFlags();
    }
};

static bool isGhost(PlayerObject* p) {
    return p && (p == g_ghost[0] || p == g_ghost[1]);
}

static PlayerObject* realFor(PlayerObject* ghost) {
    if (!g_layer) return nullptr;
    return ghost == g_ghost[1] ? g_layer->m_player2 : g_layer->m_player1;
}

static bool isHolding(PlayerObject* p) {
    auto it = p->m_holdingButtons.find(1);
    return it != p->m_holdingButtons.end() && it->second;
}

// Portals the planner stops at instead of simulating through. Game mode, dual, speed, mirror,
// size and teleport portals change global state that a ghost must never touch.
static bool isStopPortal(int id) {
    switch (id) {
        case 12: case 13: case 47: case 111: case 660: case 745: case 1331: case 1933:
        case 286: case 287:
        case 200: case 201: case 202: case 203: case 1334:
        case 45: case 46:
        case 99: case 101:
        case 747: case 749:
            return true;
        default:
            return false;
    }
}

// Coins and other pickups a ghost must never collect.
static bool isPickup(int id) {
    switch (id) {
        case 142: case 1329: case 1614:
        case 1275: case 1587: case 1589: case 1598:
            return true;
        default:
            return false;
    }
}

// Jump pads and orbs (including dash, toggle, spider and teleport orbs).
static bool isOrbOrPad(int id) {
    switch (id) {
        case 35: case 67: case 140: case 1332: case 3005:
        case 36: case 84: case 141: case 1022: case 1330: case 1333: case 1594:
        case 1704: case 1751: case 3004: case 3027:
            return true;
        default:
            return false;
    }
}

// ================================================================================= ghosts

constexpr int kMaxDepth = 90;       // deepest the search goes (one saved state per level)
constexpr int kPreparedSlots = 48;  // saved-state slots made up front for player 1

static PlayerObject* makeGhost(PlayLayer* pl) {
    auto p = PlayerObject::create(1, 1, pl, g_effectsLayer.data(), true);
    if (!p) return nullptr;
    p->setVisible(false);
    pl->m_objectLayer->addChild(p);
    return p;
}

static void dropGhosts() {
    for (int i = 0; i < 2; ++i) {
        if (g_ghostRef[i]) g_ghostRef[i]->removeFromParent();
        g_ghostRef[i] = nullptr;
        g_ghost[i] = nullptr;
        for (auto& p : g_pool[i]) {
            if (p) p->removeFromParent();
        }
        g_pool[i].clear();
    }
    if (g_effectsLayer) g_effectsLayer->removeFromParent();
    g_effectsLayer = nullptr;
    g_layer = nullptr;
    g_simUsed.clear();
}

// The level was left some way that skipped onQuit, so the ghosts' level may already be gone.
// Let go of them without releasing (a small leak beats touching a dead level).
static void abandonGhosts() {
    for (int i = 0; i < 2; ++i) {
        (void)g_ghostRef[i].take();
        g_ghost[i] = nullptr;
        for (auto& p : g_pool[i]) (void)p.take();
        g_pool[i].clear();
    }
    (void)g_effectsLayer.take();
    g_layer = nullptr;
    g_simUsed.clear();
}

static bool ensureGhosts(PlayLayer* pl) {
    if (g_layer == pl && g_ghost[0] && g_ghost[1]) return true;
    if (g_layer && g_layer != pl) abandonGhosts();
    else dropGhosts();
    g_layer = pl;
    auto fx = CCLayer::create();
    if (!fx) return false;
    fx->setVisible(false);
    pl->addChild(fx);
    g_effectsLayer = fx;
    for (int i = 0; i < 2; ++i) {
        auto p = makeGhost(pl);
        if (!p) {
            dropGhosts();
            return false;
        }
        g_ghostRef[i] = p;
        g_ghost[i] = p;
    }
    // make the saved-state slots now, so the first hard section doesn't hitch
    for (int d = 0; d < kPreparedSlots; ++d) {
        auto p = makeGhost(pl);
        if (!p) break;
        g_pool[0].push_back(Ref<PlayerObject>(p));
    }
    return true;
}

static PlayerObject* poolAt(int i, int depth) {
    auto& pool = g_pool[i];
    while ((int)pool.size() <= depth) {
        auto p = makeGhost(g_layer);
        if (!p) return nullptr;
        pool.push_back(Ref<PlayerObject>(p));
    }
    return pool[depth].data();
}

static void syncModes(PlayerObject* dst, PlayerObject* src) {
    if (dst->m_isShip && !src->m_isShip) dst->toggleFlyMode(false, true);
    if (dst->m_isBird && !src->m_isBird) dst->toggleBirdMode(false, true);
    if (dst->m_isBall && !src->m_isBall) dst->toggleRollMode(false, true);
    if (dst->m_isDart && !src->m_isDart) dst->toggleDartMode(false, true);
    if (dst->m_isRobot && !src->m_isRobot) dst->toggleRobotMode(false, true);
    if (dst->m_isSpider && !src->m_isSpider) dst->toggleSpiderMode(false, true);
    if (dst->m_isSwing && !src->m_isSwing) dst->toggleSwingMode(false, true);
    if (src->m_isShip && !dst->m_isShip) dst->toggleFlyMode(true, true);
    if (src->m_isBird && !dst->m_isBird) dst->toggleBirdMode(true, true);
    if (src->m_isBall && !dst->m_isBall) dst->toggleRollMode(true, true);
    if (src->m_isDart && !dst->m_isDart) dst->toggleDartMode(true, true);
    if (src->m_isRobot && !dst->m_isRobot) dst->toggleRobotMode(true, true);
    if (src->m_isSpider && !dst->m_isSpider) dst->toggleSpiderMode(true, true);
    if (src->m_isSwing && !dst->m_isSwing) dst->toggleSwingMode(true, true);
}

// Copies everything the physics reads from one player to another. copyAttributes does the bulk
// (mode, size, speed...); the rest is what spawnFromPlayer and GD's own step rely on.
static void copyPlayer(PlayerObject* dst, PlayerObject* src) {
    dst->copyAttributes(src);
    syncModes(dst, src);
    if (dst->m_isUpsideDown != src->m_isUpsideDown) dst->flipGravity(src->m_isUpsideDown, true);
    dst->setPosition(src->getPosition());
    dst->m_position = src->m_position;
    dst->setRotation(src->getRotation());
    dst->m_yVelocity = src->m_yVelocity;
    dst->m_gravityMod = src->m_gravityMod;
    dst->m_isOnGround = src->m_isOnGround;
    dst->m_touchingGround = src->m_touchingGround;
    dst->m_wasTouchingGround = src->m_wasTouchingGround;
    dst->m_isUpsideDown = src->m_isUpsideDown;
    dst->m_isSecondPlayer = src->m_isSecondPlayer;
    dst->m_holdingButtons = src->m_holdingButtons;
    dst->m_jumpBuffered = src->m_jumpBuffered;
    dst->m_wasJumpBuffered = src->m_wasJumpBuffered;
    dst->m_stateJumpBuffered = src->m_stateJumpBuffered;
    dst->m_stateRingJump = src->m_stateRingJump;
    dst->m_ringJumpedSincePress = src->m_ringJumpedSincePress;
    dst->m_touchedRings = src->m_touchedRings;
    dst->m_isOnSlope = src->m_isOnSlope;
    dst->m_wasOnSlope = src->m_wasOnSlope;
    dst->m_vehicleSize = src->m_vehicleSize;
    dst->m_playerSpeed = src->m_playerSpeed;
    dst->m_speedMultiplier = src->m_speedMultiplier;
    dst->m_isSideways = src->m_isSideways;
    dst->m_isGoingLeft = src->m_isGoingLeft;
    dst->m_isRotating = src->m_isRotating;
    dst->m_lastGroundedPos = src->m_lastGroundedPos;
    dst->m_lastLandTime = src->m_lastLandTime;
    dst->m_stateOnGround = src->m_stateOnGround;
    dst->m_isDead = false;
}

static void syncFromReal(GJBaseGameLayer* gl) {
    copyPlayer(g_ghost[0], gl->m_player1);
    g_ghostHeld[0] = isHolding(gl->m_player1);
    if (g_players > 1) {
        copyPlayer(g_ghost[1], gl->m_player2);
        g_ghostHeld[1] = isHolding(gl->m_player2);
    }
    putFlagsBack();
    g_simUsed.clear();
    g_simDied = false;
    g_simEnded = false;
}

static bool inHazard(CCPoint const& pos) {
    for (auto const& h : g_hazards) {
        if (std::abs(h.x - pos.x) < h.rx && std::abs(h.y - pos.y) < h.ry) return true;
    }
    return false;
}

// One physics tick for the ghosts, in the order the game itself uses:
// input, reset collision state, move, collide, rotate.
static bool simStep(GJBaseGameLayer* gl, bool hold, CCPoint& out) {
    for (int i = 0; i < g_players; ++i) {
        if (hold != g_ghostHeld[i]) {
            if (hold) g_ghost[i]->pushButton(PlayerButton::Jump);
            else g_ghost[i]->releaseButton(PlayerButton::Jump);
            g_ghostHeld[i] = hold;
        }
    }
    for (int s = 0; s < g_subSteps; ++s) {
        for (int i = 0; i < g_players; ++i) {
            auto p = g_ghost[i];
            p->resetTouchedRings(false);
            p->resetCollisionLog(false);
            p->update(g_stepDt);
            if (g_simDied) return false;
            gl->checkCollisions(p, g_stepDt, false);
            if (g_simDied) return false;
            p->updateRotation(g_stepDt);
        }
        if (g_simEnded) break;
    }
    out = g_ghost[0]->getPosition();
    if (!g_hazards.empty()) {
        for (int i = 0; i < g_players; ++i) {
            if (inHazard(g_ghost[i]->getPosition())) return false;
        }
    }
    return true;
}

// ================================================================================= search

static uint64_t hashState(int t, bool held) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](int64_t v) {
        h ^= (uint64_t)v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    };
    mix(t);
    mix(held ? 1 : 0);
    mix((int64_t)g_simUsed.size());
    for (int i = 0; i < g_players; ++i) {
        auto p = g_ghost[i];
        auto pos = p->getPosition();
        mix(std::llround(pos.x * 2.0));
        mix(std::llround(pos.y * 4.0));
        mix(std::llround(p->m_yVelocity * 16.0));
        int bits = (int)p->m_isOnGround | ((int)p->m_isUpsideDown << 1) | ((int)p->m_isShip << 2) |
            ((int)p->m_isBird << 3) | ((int)p->m_isBall << 4) | ((int)p->m_isDart << 5) |
            ((int)p->m_isRobot << 6) | ((int)p->m_isSpider << 7) | ((int)p->m_isSwing << 8);
        mix(bits);
    }
    return h;
}

struct Search {
    GJBaseGameLayer* gl = nullptr;
    int target = 0;      // ticks the timeline has to survive after the prefix
    int seg = 3;         // ticks between decisions
    int minHold = 1;     // shortest press/release when there's a choice
    bool tapMode = true; // cube-like modes: let go whenever possible
    float targetY = 0.f; // ship/wave: altitude it drifts back to when nothing is in the way
    bool explore = false;
    Clock::time_point deadline;
    bool timedOut = false;
    bool ended = false;
    std::unordered_set<uint64_t> seen;
    std::vector<uint8_t> path;
    std::vector<CCPoint> pos;
    std::vector<uint8_t> bestPath;
    std::vector<CCPoint> bestPos;
};

static void keepBest(Search& s) {
    if (s.path.size() > s.bestPath.size()) {
        s.bestPath = s.path;
        s.bestPos = s.pos;
    }
}

static void saveAt(int depth) {
    for (int i = 0; i < g_players; ++i) {
        if (auto slot = poolAt(i, depth)) copyPlayer(slot, g_ghost[i]);
    }
}

static void loadAt(int depth) {
    for (int i = 0; i < g_players; ++i) {
        if (auto slot = poolAt(i, depth)) copyPlayer(g_ghost[i], slot);
    }
}

// Depth-first search over input timelines. The "natural" input is tried first (let go in
// tap modes, keep doing the same thing in ship and wave), so it only clicks when it has to.
static bool dfs(Search& s, int depth, int t, bool in, int heldFor) {
    if (t >= s.target) return true;
    if (Clock::now() >= s.deadline) {
        s.timedOut = true;
        keepBest(s);
        return false;
    }

    // Decisions get coarser further ahead: the far end of a plan is searched again before the
    // player gets there, so it only needs to show that a way through exists.
    int seg = t == 0 ? 1 : t < 32 ? s.seg : t < 96 ? s.seg * 2 : s.seg * 4;
    seg = std::min(seg, s.target - t);
    bool first = false;
    if (!s.tapMode) {
        // ship and wave: keep doing the same thing, but drift back toward the middle of the
        // flying area instead of hugging the floor, like a person flying the section would
        first = in;
        auto g = g_ghost[0];
        float y = g->getPosition().y;
        bool up = !g->m_isUpsideDown;
        if (y < s.targetY - 20.f) first = up;
        else if (y > s.targetY + 20.f) first = !up;
    }
    if (s.explore && rnd01() < 0.2f) first = !first;
    bool options[2] = { first, !first };
    bool allowed[2];
    int count = 0;
    for (int k = 0; k < 2; ++k) {
        allowed[k] = options[k] == in || heldFor >= s.minHold;
        if (allowed[k]) ++count;
    }

    size_t len = s.path.size();
    size_t used = g_simUsed.size();
    bool held0 = g_ghostHeld[0];
    bool held1 = g_ghostHeld[1];
    if (count > 1) saveAt(depth);

    bool tried = false;
    for (int k = 0; k < 2; ++k) {
        if (!allowed[k]) continue;
        if (tried) {
            loadAt(depth);
            putFlagsBack();
            s.path.resize(len);
            s.pos.resize(len);
            g_simUsed.resize(used);
            g_ghostHeld[0] = held0;
            g_ghostHeld[1] = held1;
            g_simDied = false;
            g_simEnded = false;
        }
        tried = true;

        bool o = options[k];
        bool died = false;
        CCPoint p;
        for (int i = 0; i < seg; ++i) {
            if (!simStep(s.gl, o, p)) {
                died = true;
                break;
            }
            s.path.push_back(o ? 1 : 0);
            s.pos.push_back(p);
            if (g_simEnded) {
                s.ended = true;
                return true;
            }
        }
        if (died) {
            keepBest(s);
            continue;
        }
        if (!s.seen.insert(hashState(t + seg, o)).second) continue;
        int nextHeld = o == in ? heldFor + seg : seg;
        if (dfs(s, depth + 1, t + seg, o, nextHeld)) return true;
        if (s.timedOut) return false;
    }
    return false;
}

// Runs one search from the real state, after replaying `prefix`. Returns true if a timeline
// survives the whole window; otherwise `out` gets the longest one found, if it beats `out`.
static bool runSearch(
    GJBaseGameLayer* gl, std::vector<uint8_t> const& prefix, int seg, int minHold, int target,
    bool tapMode, float targetY, Clock::time_point deadline, Plan& out, bool& prefixDied
) {
    prefixDied = false;
    Search s;
    s.gl = gl;
    s.seg = std::max(seg, (target + kMaxDepth - 1) / kMaxDepth);
    s.minHold = minHold;
    s.target = target;
    s.tapMode = tapMode;
    s.targetY = targetY;
    s.explore = g_explore;
    s.deadline = deadline;

    SimGuard guard;
    syncFromReal(gl);
    bool in = g_ghostHeld[0];
    int heldFor = g_heldTicks;
    CCPoint p;
    for (auto v : prefix) {
        bool b = v != 0;
        if (!simStep(gl, b, p)) {
            prefixDied = true;
            return false;
        }
        s.path.push_back(v);
        s.pos.push_back(p);
        if (b == in) ++heldFor;
        else {
            in = b;
            heldFor = 1;
        }
        if (g_simEnded) {
            out.in = s.path;
            out.pos = s.pos;
            out.stopsEarly = true;
            return true;
        }
    }

    if (dfs(s, 0, 0, in, heldFor)) {
        out.in = std::move(s.path);
        out.pos = std::move(s.pos);
        out.stopsEarly = s.ended;
        return true;
    }
    if (s.bestPath.size() > out.in.size()) {
        out.in = std::move(s.bestPath);
        out.pos = std::move(s.bestPos);
        out.stopsEarly = false;
    }
    return false;
}

// Steps the ghosts through a fixed timeline from the real state. True if they survive it.
static bool checkPlan(
    GJBaseGameLayer* gl, std::vector<uint8_t> const& in, std::vector<CCPoint>& pos, size_t limit = SIZE_MAX
) {
    SimGuard guard;
    syncFromReal(gl);
    pos.clear();
    CCPoint p;
    size_t n = std::min(in.size(), limit);
    for (size_t k = 0; k < n; ++k) {
        if (!simStep(gl, in[k] != 0, p)) return false;
        pos.push_back(p);
        if (g_simEnded) break;
    }
    // ticks past the limit keep the old predictions' shape; later checks cover them
    while (pos.size() < in.size()) pos.push_back(p);
    return true;
}

// ============================================================================ human timing

// Moves everything from index `sw` on `d` ticks earlier, padding the end with the last value.
static std::vector<uint8_t> shiftEarlier(std::vector<uint8_t> const& in, size_t sw, int d) {
    std::vector<uint8_t> out(in);
    size_t n = in.size();
    for (size_t k = sw - d; k < n; ++k) out[k] = in[std::min(k + d, n - 1)];
    return out;
}

// Holds the press that ends at index `rel` for `e` more ticks.
static std::vector<uint8_t> lengthenHold(std::vector<uint8_t> const& in, size_t rel, int e) {
    std::vector<uint8_t> out(in.size());
    for (size_t k = 0; k < in.size(); ++k) {
        if (k < rel) out[k] = in[k];
        else if (k < rel + e) out[k] = 1;
        else out[k] = in[k - e];
    }
    return out;
}

// Picks how far to move a click from the last safe tick: usually somewhere in the middle of
// the safe window, sometimes a late reaction.
static int pickShift(int maxShift) {
    float u = (rnd01() + rnd01()) * 0.5f;
    if (rnd01() < 0.2f) u *= 0.35f;
    return std::clamp((int)std::lround(u * maxShift), 0, maxShift);
}

static void humanize(GJBaseGameLayer* gl, Plan& plan, size_t from, bool tapMode, int horizon) {
    if (!S.human) return;
    auto& in = plan.in;
    size_t n = in.size();
    if (n < 2 || from >= n) return;

    bool prev = from == 0 ? g_sentHeld : in[from - 1] != 0;
    size_t sw = n;
    for (size_t k = from; k < n; ++k) {
        if ((in[k] != 0) != prev) {
            sw = k;
            break;
        }
    }
    if (sw >= n) return;

    std::vector<CCPoint> pos;
    size_t limit = sw + (size_t)horizon;

    // 1. Move the first click (or release) earlier, somewhere inside the safe window.
    if (S.spread > 0 && sw > from) {
        int room = (int)std::min<size_t>(sw - from, (size_t)S.spread);
        // binary search for the earliest the click can safely move (the safe window is a range)
        int ok = 0, lo = 1, hi = room;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            if (checkPlan(gl, shiftEarlier(in, sw, mid), pos, limit)) {
                ok = mid;
                lo = mid + 1;
            }
            else {
                hi = mid - 1;
            }
        }
        int d = ok > 0 ? pickShift(ok) : 0;
        if (d > 0) {
            auto cand = shiftEarlier(in, sw, d);
            if (checkPlan(gl, cand, pos, limit)) {
                in = std::move(cand);
                plan.pos = pos;
                sw -= d;
            }
        }
    }

    // 2. In tap modes, hold the click for a varying length when that's safe.
    if (tapMode && in[sw] && S.holdExtra > 0) {
        size_t rel = n;
        for (size_t k = sw + 1; k < n; ++k) {
            if (!in[k]) {
                rel = k;
                break;
            }
        }
        if (rel < n) {
            int e = (int)std::lround(rnd01() * S.holdExtra);
            while (e > 0) {
                auto cand = lengthenHold(in, rel, e);
                if (checkPlan(gl, cand, pos, limit)) {
                    in = std::move(cand);
                    plan.pos = pos;
                    break;
                }
                e /= 2;
            }
        }
    }
}

// ================================================================================ planning

// keep > 0: keep the next `keep` ticks of the current plan and search `target` ticks past them.
// keep == 0: plan from scratch for `target` ticks.
static void replan(PlayLayer* pl, size_t keep, int target, int fullTarget) {
    auto start = Clock::now();
    auto p1 = pl->m_player1;
    bool tapMode = !(p1->m_isShip || p1->m_isDart);
    float targetY = pl->m_gameState.m_portalY > 0.f ? pl->m_gameState.m_portalY : p1->getPosition().y;

    std::vector<uint8_t> prefix;
    if (keep > 0 && g_planIdx < g_plan.in.size()) {
        size_t end = std::min(g_plan.in.size(), g_planIdx + keep);
        prefix.assign(g_plan.in.begin() + g_planIdx, g_plan.in.begin() + end);
    }

    auto budget = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double, std::milli>(S.budgetMs)
    );
    auto hardStop = start + budget;

    struct Try {
        int seg, minHold, target;
    };
    // 1. normal, human-looking search; 2. allow short taps; 3. short, precise last resort
    Try tries[3] = {
        { S.step, S.minHold, target },
        { S.step, std::min(S.minHold, 2), target },
        { 2, 1, std::min(target, 72) },
    };

    Plan best;
    bool found = false;
    size_t usedPrefix = 0;
    std::vector<uint8_t> none;
    for (int pass = 0; pass < 2 && !found; ++pass) {
        auto const& pre = pass == 0 ? prefix : none;
        if (pass == 1 && prefix.empty()) break;
        for (int k = 0; k < 3 && !found; ++k) {
            if (k == 1 && tries[1].minHold == tries[0].minHold) continue;
            auto now = Clock::now();
            auto deadline = std::max(hardStop, now + budget / 4);
            Plan cand;
            bool prefixDied = false;
            // Without a prefix the search covers the whole window itself. If extending the old
            // plan failed, look as far as that extension tried to, so the new plan doesn't walk
            // into the same dead end.
            int want = pass == 0 && !pre.empty()
                ? tries[k].target
                : std::max({ tries[k].target, fullTarget, (int)prefix.size() + target });
            if (k == 2) want = std::min(want, 72);
            bool ok = runSearch(
                pl, pre, tries[k].seg, tries[k].minHold, want, tapMode, targetY, deadline, cand, prefixDied
            );
            if (prefixDied) break;
            if (ok) {
                best = std::move(cand);
                found = true;
                usedPrefix = pre.size();
            }
            else if (cand.in.size() > best.in.size()) {
                best = std::move(cand);
                usedPrefix = pre.size();
            }
        }
    }

    if (best.in.empty()) {
        best.in.assign(1, g_sentHeld ? 1 : 0);
        best.pos.assign(1, p1->getPosition());
        best.stopsEarly = false;
    }
    g_plan = std::move(best);
    g_planIdx = 0;
    g_sinceVerify = 0;
    g_sinceReplan = 0;
    if (found) humanize(pl, g_plan, usedPrefix, tapMode, fullTarget);

    g_lastFound = found;
    if (!found) ++g_statNoPath;
    ++g_statReplans;
    g_statSearchMs += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

static bool verifyPlan(PlayLayer* pl, int horizon) {
    if (g_planIdx >= g_plan.in.size()) return false;
    size_t end = std::min(g_plan.in.size(), g_planIdx + (size_t)horizon);
    std::vector<uint8_t> rest(g_plan.in.begin() + g_planIdx, g_plan.in.begin() + end);
    std::vector<CCPoint> pos;
    if (!checkPlan(pl, rest, pos)) return false;
    for (size_t k = 0; k < pos.size() && g_planIdx + k < g_plan.pos.size(); ++k) {
        g_plan.pos[g_planIdx + k] = pos[k];
    }
    return true;
}

// ============================================================================== real input

static void setHeld(GJBaseGameLayer* gl, bool want) {
    if (want == g_sentHeld) {
        ++g_heldTicks;
        return;
    }
    g_botInput = true;
    gl->handleButton(want, 1, true);
    if (g_players > 1 && gl->m_levelSettings && gl->m_levelSettings->m_twoPlayerMode) {
        gl->handleButton(want, 1, false);
    }
    g_botInput = false;
    g_sentHeld = want;
    g_heldTicks = 1;
}

static bool botAllowed(PlayLayer* pl) {
    return pl && !pl->m_isPlatformer;
}

static bool blocksUserInput(GJBaseGameLayer* gl) {
    if (!g_active || !S.blockClicks) return false;
    auto pl = PlayLayer::get();
    return pl && static_cast<GJBaseGameLayer*>(pl) == gl && botAllowed(pl);
}

static void resetPlan() {
    g_plan = Plan{};
    g_planIdx = 0;
    g_sinceVerify = 0;
    g_sinceReplan = 1000;
}

// ============================================================================ fake grind

static int survivalWith(GJBaseGameLayer* gl, bool in, int maxTicks) {
    SimGuard guard;
    syncFromReal(gl);
    CCPoint p;
    for (int k = 0; k < maxTicks; ++k) {
        if (!simStep(gl, in, p)) return k;
        if (g_simEnded) return maxTicks;
    }
    return maxTicks;
}

// Throws the attempt: picks whichever input runs into something sooner.
static void throwTick(PlayLayer* pl) {
    if (g_throwHold > 0) {
        --g_throwHold;
        setHeld(pl, g_throwInput);
        return;
    }
    bool cur = g_sentHeld;
    int keepGoing = survivalWith(pl, cur, 90);
    int flip = survivalWith(pl, !cur, 90);
    g_throwInput = flip < keepGoing ? !cur : cur;
    g_throwHold = S.minHold;
    setHeld(pl, g_throwInput);
}

// ================================================================================ events

static void noteRealUpdate(PlayerObject* p, float dt) {
    auto pl = PlayLayer::get();
    if (pl && p == pl->m_player1 && dt > 0.f && dt < 10.f) {
        g_dtSum += dt;
        ++g_dtCount;
    }
}

// Look-ahead for where the player is now: longer in stretches where it already died.
static int horizonAt(float x) {
    int mult = 1;
    for (auto const& z : g_zones) {
        if (x >= z.x0 && x <= z.x1) mult = std::max(mult, z.mult);
    }
    return std::min(S.horizon * mult, 600);
}

static void onTick(GJBaseGameLayer* gl) {
    auto pl = PlayLayer::get();
    if (!pl || static_cast<GJBaseGameLayer*>(pl) != gl) return;

    // step length of the real player's last tick
    if (g_dtCount > 0) {
        g_subSteps = std::clamp(g_dtCount, 1, 4);
        g_stepDt = g_dtSum / g_dtCount;
        g_dtSum = 0.f;
        g_dtCount = 0;
    }

    if (!g_active || !botAllowed(pl)) return;
    auto p1 = pl->m_player1;
    if (!p1 || p1->m_isDead || pl->m_hasCompletedLevel || pl->m_levelEndAnimationStarted) return;
    if (!ensureGhosts(pl)) return;
    ++g_ticksThisAttempt;

    int players = pl->m_gameState.m_isDualMode && pl->m_player2 ? 2 : 1;
    if (players != g_players) {
        g_players = players;
        resetPlan();
    }

    // fake grind: throw this attempt once it gets far enough
    if (g_throwAt >= 0.f && !g_throwing && pl->getCurrentPercent() >= g_throwAt) g_throwing = true;
    if (g_throwing) {
        throwTick(pl);
        return;
    }

    float x = p1->getPosition().x;
    if (g_ticksThisAttempt > 1) {
        float dx = x - g_lastX;
        if (dx > 0.05f && dx < 20.f) g_dxPerTick = dx;
    }
    g_lastX = x;
    int horizon = horizonAt(x);

    bool need = g_planIdx >= g_plan.in.size();
    size_t keep = 0;

    // the real player drifted away from the prediction: plan again
    if (!need && g_planIdx > 0 && g_sinceReplan >= 3 && g_planIdx - 1 < g_plan.pos.size()) {
        auto pred = g_plan.pos[g_planIdx - 1];
        auto now = p1->getPosition();
        if (std::abs(pred.x - now.x) > 2.f || std::abs(pred.y - now.y) > 2.f) {
            need = true;
            ++g_statDrifts;
        }
    }
    // Always keep a full look-ahead window of checked inputs in front of the player, so a click
    // is never committed to before the bot has seen where it lands.
    if (!need) {
        size_t remaining = g_plan.in.size() - g_planIdx;
        if (!g_plan.stopsEarly && (int)remaining < horizon) {
            need = true;
            keep = remaining;
        }
        else if (++g_sinceVerify >= 12) {
            g_sinceVerify = 0;
            if (!verifyPlan(pl, horizon)) need = true;
        }
    }
    // When nothing safe was found, don't burn the time budget again every single tick.
    if (need && !g_lastFound && g_sinceReplan < 4 && g_planIdx < g_plan.in.size()) need = false;
    if (need) {
        if (keep > 0) replan(pl, keep, std::max(horizon / 2, 24), horizon);
        else replan(pl, 0, horizon, horizon);
    }
    ++g_sinceReplan;

    bool want = g_planIdx < g_plan.in.size() ? g_plan.in[g_planIdx] != 0 : false;
    setHeld(pl, want);
    ++g_planIdx;

    if (++g_statTicks >= 2400) {
        log::info(
            "{} plans in the last 10 s (avg {:.2f} ms, {} without a safe path), {} drifts, {} learned spots",
            g_statReplans, g_statReplans ? g_statSearchMs / g_statReplans : 0.0, g_statNoPath, g_statDrifts,
            g_hazards.size()
        );
        g_statTicks = 0;
        g_statReplans = 0;
        g_statNoPath = 0;
        g_statDrifts = 0;
        g_statSearchMs = 0.0;
    }
}

static void onAttemptStart(PlayLayer* pl) {
    loadSettings();
    if (g_ticksThisAttempt > 0 || g_attempt == 0) ++g_attempt;
    g_ticksThisAttempt = 0;
    resetPlan();
    g_throwing = false;
    g_throwHold = 0;
    g_throwAt = -1.f;
    if (S.fakeGrind > 0 && g_attempt <= S.fakeGrind && !pl->m_isPracticeMode) {
        float frac = (float)g_attempt / (float)(S.fakeGrind + 1);
        g_throwAt = std::clamp(6.f + 86.f * frac + (rnd01() - 0.5f) * 16.f, 2.f, 97.f);
    }
    // after a respawn the game may still think the button is held, so let go
    g_sentHeld = pl->m_player1 ? isHolding(pl->m_player1) : false;
    g_heldTicks = 0;
    if (g_active && g_sentHeld) setHeld(pl, false);
}

static void onLevelStart(PlayLayer* pl) {
    if (g_layer && g_layer != pl) abandonGhosts();
    else dropGhosts();
    g_hazards.clear();
    g_zones.clear();
    g_explore = false;
    g_attempt = 0;
    g_ticksThisAttempt = 0;
    g_dtSum = 0.f;
    g_dtCount = 0;
    onAttemptStart(pl);
    log::info("level loaded, bot is {}", g_active ? "on" : "off");
}

static void onLevelExit() {
    dropGhosts();
    g_hazards.clear();
    g_zones.clear();
    resetPlan();
}

// Before a spot where it died, look further ahead next time: the fix often has to start
// earlier than the normal look-ahead window can see.
static void addLongZone(float deathX) {
    for (auto& z : g_zones) {
        if (deathX >= z.x0 && deathX <= z.x1) {
            z.mult = std::min(z.mult + 1, 3);
            z.x0 = std::min(z.x0, deathX - (z.mult + 1) * S.horizon * g_dxPerTick);
            return;
        }
    }
    g_zones.push_back({ deathX - 3.f * S.horizon * g_dxPerTick, deathX + 30.f, 2 });
}

static void onRealDeath(PlayLayer* pl, PlayerObject* p) {
    if (!g_active || !botAllowed(pl) || g_throwing || !S.learn) return;
    auto pos = p->getPosition();
    for (auto& h : g_hazards) {
        if (std::abs(h.x - pos.x) < h.rx && std::abs(h.y - pos.y) < h.ry) {
            ++h.hits;
            h.rx = std::min(h.rx + 4.f, 36.f);
            h.ry = std::min(h.ry + 3.f, 34.f);
            g_explore = h.hits >= 2;
            addLongZone(pos.x);
            log::info("died again near x={:.0f} y={:.0f} ({} times)", pos.x, pos.y, h.hits);
            return;
        }
    }
    g_hazards.push_back({ pos.x, pos.y, 9.f, 15.f, 1 });
    g_explore = false;
    addLongZone(pos.x);
    log::info("died at x={:.0f} y={:.0f}, will steer around it", pos.x, pos.y);
}

static void toggle() {
    g_active = !g_active;
    resetPlan();
    if (auto pl = PlayLayer::get()) {
        if (!g_active && g_sentHeld) {
            setHeld(pl, false);
        }
        else if (g_active && pl->m_player1) {
            g_sentHeld = isHolding(pl->m_player1);
            g_heldTicks = 0;
        }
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
        ap::onLevelStart(this);
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        ap::onAttemptStart(this);
    }

    void onQuit() {
        ap::onLevelExit();
        PlayLayer::onQuit();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool anticheat = object && m_anticheatSpike && object == m_anticheatSpike;
        if (ap::g_simulating && ap::isGhost(player)) {
            if (!anticheat) ap::g_simDied = true;
            return;
        }
        if (!anticheat && player && !player->m_isDead && !m_playerDied) ap::onRealDeath(this, player);
        PlayLayer::destroyPlayer(player, object);
    }

    void levelComplete() {
        if (ap::g_simulating) return;
        PlayLayer::levelComplete();
    }

    void playEndAnimationToPos(CCPoint position) {
        if (ap::g_simulating) {
            ap::g_simEnded = true;
            return;
        }
        PlayLayer::playEndAnimationToPos(position);
    }

    void checkpointActivated(CheckpointGameObject* object) {
        if (ap::g_simulating) return;
        PlayLayer::checkpointActivated(object);
    }
};

class $modify(APGameLayer, GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        // Half ticks normally only happen when a click splits a step. If the game ever reports
        // nothing but half ticks, treat them as ticks so the bot doesn't go idle.
        static int halfRun = 0;
        halfRun = isHalfTick ? halfRun + 1 : 0;
        if (!isHalfTick || halfRun >= 3) ap::onTick(this);
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (!ap::g_botInput && ap::blocksUserInput(this)) return;
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    // Ghosts only collide with what the planner can simulate safely. Portals that change global
    // state end the look-ahead instead, and pickups are skipped so a ghost never takes a coin.
    void collisionCheckObjects(PlayerObject* player, std::vector<GameObject*>* objects, int objectCount, float dt) {
        if (!ap::g_simulating || !ap::isGhost(player) || !objects) {
            GJBaseGameLayer::collisionCheckObjects(player, objects, objectCount, dt);
            return;
        }
        auto& keep = ap::g_filtered;
        keep.clear();
        int n = std::min(objectCount, (int)objects->size());
        CCRect self = player->getObjectRect();
        for (int i = 0; i < n; ++i) {
            auto obj = (*objects)[i];
            if (!obj) continue;
            int id = obj->m_objectID;
            if (ap::isPickup(id)) continue;
            if (ap::isStopPortal(id)) {
                // a portal the real player is already going through doesn't end the look-ahead
                CCRect portal = obj->getObjectRect();
                if (self.intersectsRect(portal)) {
                    auto real = ap::realFor(player);
                    if (!real || !real->getObjectRect().intersectsRect(portal)) ap::g_simEnded = true;
                }
                continue;
            }
            if (ap::isOrbOrPad(id)) ap::saveFlags(obj);
            keep.push_back(obj);
        }
        GJBaseGameLayer::collisionCheckObjects(player, &keep, (int)keep.size(), dt);
    }

    void playerWillSwitchMode(PlayerObject* player, GameObject* object) {
        if (ap::g_simulating) {
            ap::g_simEnded = true;
            return;
        }
        GJBaseGameLayer::playerWillSwitchMode(player, object);
    }

    void toggleDualMode(GameObject* object, bool dual, PlayerObject* player, bool noEffects) {
        if (ap::g_simulating) {
            ap::g_simEnded = true;
            return;
        }
        GJBaseGameLayer::toggleDualMode(object, dual, player, noEffects);
    }

    void teleportPlayer(TeleportPortalObject* object, PlayerObject* player) {
        if (ap::g_simulating) {
            ap::g_simEnded = true;
            return;
        }
        GJBaseGameLayer::teleportPlayer(object, player);
    }

    void flipGravity(PlayerObject* player, bool flip, bool noEffects) {
        if (ap::g_simulating) {
            if (ap::isGhost(player)) player->flipGravity(flip, true);
            return;
        }
        GJBaseGameLayer::flipGravity(player, flip, noEffects);
    }

    void gameEventTriggered(GJGameEvent event, int material, int playerID) {
        if (ap::g_simulating) return;
        GJBaseGameLayer::gameEventTriggered(event, material, playerID);
    }

    void playerTouchedTrigger(PlayerObject* player, EffectGameObject* object) {
        if (ap::g_simulating) return;
        GJBaseGameLayer::playerTouchedTrigger(player, object);
    }

    // toggle and spawn orbs must not change the real level when a ghost uses them
    void spawnGroup(int group, bool ordered, double delay, std::vector<int> const& remapKeys, int triggerID, int controlID) {
        if (ap::g_simulating) return;
        GJBaseGameLayer::spawnGroup(group, ordered, delay, remapKeys, triggerID, controlID);
    }

    void toggleGroupTriggered(int group, bool activate, std::vector<int> const& remapKeys, int triggerID, int controlID) {
        if (ap::g_simulating) return;
        GJBaseGameLayer::toggleGroupTriggered(group, activate, remapKeys, triggerID, controlID);
    }

    void toggleGroup(int id, bool activate) {
        if (ap::g_simulating) return;
        GJBaseGameLayer::toggleGroup(id, activate);
    }
};

class $modify(APPlayer, PlayerObject) {
    void update(float dt) {
        if (!ap::g_simulating) ap::noteRealUpdate(this, dt);
        PlayerObject::update(dt);
    }

    void incrementJumps() {
        if (ap::g_simulating) return;
        PlayerObject::incrementJumps();
    }

    void spawnCircle() {
        if (ap::g_simulating) return;
        PlayerObject::spawnCircle();
    }

    void playSpiderDashEffect(CCPoint from, CCPoint to) {
        if (ap::g_simulating) return;
        PlayerObject::playSpiderDashEffect(from, to);
    }
};

// Orbs and pads: a ghost using one is remembered only for the simulated path, never written
// to the real object, so the real player can still use it.
class $modify(APEnhancedObject, EnhancedGameObject) {
    void activatedByPlayer(PlayerObject* player) {
        if (ap::g_simulating && ap::isGhost(player)) {
            ap::g_simUsed.push_back(this);
            return;
        }
        EnhancedGameObject::activatedByPlayer(player);
    }

    bool hasBeenActivatedByPlayer(PlayerObject* player) {
        if (ap::g_simulating && ap::isGhost(player)) {
            for (auto obj : ap::g_simUsed) {
                if (obj == this) return true;
            }
            auto real = ap::realFor(player);
            return real ? EnhancedGameObject::hasBeenActivatedByPlayer(real) : false;
        }
        return EnhancedGameObject::hasBeenActivatedByPlayer(player);
    }

    void triggerActivated(float x) {
        if (ap::g_simulating) return;
        EnhancedGameObject::triggerActivated(x);
    }

    void powerOnObject(int state) {
        if (ap::g_simulating) return;
        EnhancedGameObject::powerOnObject(state);
    }
};

class $modify(APEffectObject, EffectGameObject) {
    void triggerActivated(float x) {
        if (ap::g_simulating) return;
        EffectGameObject::triggerActivated(x);
    }

    void triggerObject(GJBaseGameLayer* layer, int uniqueID, std::vector<int> const* remapKeys) {
        if (ap::g_simulating) return;
        EffectGameObject::triggerObject(layer, uniqueID, remapKeys);
    }
};

class $modify(APRingObject, RingObject) {
    void triggerActivated(float x) {
        if (ap::g_simulating) return;
        RingObject::triggerActivated(x);
    }

    void powerOnObject(int state) {
        if (ap::g_simulating) return;
        RingObject::powerOnObject(state);
    }

    void spawnCircle() {
        if (ap::g_simulating) return;
        RingObject::spawnCircle();
    }
};

class $modify(APGameObject, GameObject) {
    void playShineEffect() {
        if (ap::g_simulating) return;
        GameObject::playShineEffect();
    }
};

class $modify(APHardStreak, HardStreak) {
    void addPoint(CCPoint point) {
        if (ap::g_simulating) return;
        HardStreak::addPoint(point);
    }
};

$on_mod(Loaded) {
    ap::loadSettings();
    ap::g_active = ap::S.startOn;
}

$on_game(Loaded) {
    listenForKeybindSettingPresses("toggle-key", [](Keybind const& keybind, bool down, bool repeat, double timestamp) {
        if (down && !repeat) ap::toggle();
    });
}
