// How Many Frames Off? (by taiagoglazer): when you die, finds the closest moment a click would have saved
// you and tells you how many frames early or late you were, like "7.21 frames late".
//
// How it works:
//   1. On every physics tick the mod saves a snapshot of your player (the same
//      PlayerCheckpoint data practice mode uses), the player physics calls GD
//      made that tick (move, collide, rotate), and every click with its exact
//      position inside the tick. Clicks are timed by how far the player had
//      moved through the tick, so Click Between Frames' mid-tick clicks work too.
//   2. When you die, it rewinds the player to a snapshot from shortly before and
//      replays those calls with your real clicks, splitting a tick wherever a
//      click landed inside it. If that replay doesn't die on the same tick you
//      really did, it can't be trusted and nothing is shown.
//   3. Then it moves your last click earlier and later, a whole tick at a time,
//      until a replay survives. Then it narrows down (bisection) to the exact
//      fraction of a tick where the click starts working.
//   4. If you didn't click near the death at all, it does the same with an added
//      click before the death instead.
//
//   Everything happens after you're already dead, so it can't change your attempt.

#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <vector>

using namespace geode::prelude;

namespace {

constexpr int kPopupTag = 0xF7A3E;
constexpr int kMaxTicks = 600;        // history kept, about 2.5 s at 240 TPS
constexpr int kPhysicsTPS = 240;      // GD 2.2 physics ticks per second
constexpr int kClickWindow = 150;     // a click this many ticks before death still counts as "your click"
constexpr int kSurviveTicks = 48;     // replay must live this many ticks past the real death
constexpr int kMinSearchTicks = 32;   // always search at least this far, so debug can report bigger misses
constexpr int kRefineSteps = 10;      // bisection steps, 1/1024 tick precision

enum class OpType { Update, Collide, PostCollision, Rotate };

struct Op {
    OpType type;
    float dt = 0.f;
    bool flag = false; // ignoreDamage for Collide, betweenSteps for PostCollision
    int player = 0;    // 0 = player 1, 1 = player 2 (duals)
};

struct Button {
    bool down;
    float x;   // player x when the click happened, used to place it inside the tick
    bool pre;  // happened inside GD's command step, before the tick's snapshot
    int player = 0;
};

// Where a level object was on one tick. Moving, rotating, scaling and toggled
// objects change between ticks, so the replay puts them back where they were.
struct ObjState {
    GameObject* obj = nullptr;
    double x = 0, y = 0;
    float rotX = 0, rotY = 0, scaleX = 1, scaleY = 1;
    bool disabled = false, disabled2 = false, groupDisabled = false;

    static ObjState read(GameObject* o) {
        return {o, o->m_positionX, o->m_positionY, o->getRotationX(), o->getRotationY(),
                o->getScaleX(), o->getScaleY(), o->m_isDisabled, o->m_isDisabled2, o->m_isGroupDisabled};
    }
    bool same(ObjState const& o) const {
        return x == o.x && y == o.y && rotX == o.rotX && rotY == o.rotY && scaleX == o.scaleX
            && scaleY == o.scaleY && disabled == o.disabled && disabled2 == o.disabled2
            && groupDisabled == o.groupDisabled;
    }
    void apply() const {
        auto o = obj;
        auto cur = read(o);
        if (cur.same(*this)) return;
        if (cur.x != x || cur.y != y) {
            o->setPosition({static_cast<float>(x), static_cast<float>(y)});
            o->m_positionX = x;
            o->m_positionY = y;
        }
        if (cur.rotX != rotX) o->setRotationX(rotX);
        if (cur.rotY != rotY) o->setRotationY(rotY);
        if (cur.scaleX != scaleX) o->setScaleX(scaleX);
        if (cur.scaleY != scaleY) o->setScaleY(scaleY);
        o->m_isDisabled = disabled;
        o->m_isDisabled2 = disabled2;
        o->m_isGroupDisabled = groupDisabled;
        o->m_isObjectRectDirty = true;
        o->m_isOrientedBoxDirty = true;
    }
};

// Physics values restored directly on top of the checkpoint load, in case the
// checkpoint load leaves any of them out.
struct PhysState {
    double yVelocity = 0, fallSpeed = 0, gravity = 0, yVelocityRelated = 0, yVelocityBeforeSlope = 0;
    float gravityMod = 0, vehicleSize = 1, playerSpeed = 0, rotation = 0;
    bool upsideDown = false, onGround = false, rising = false, jumpBuffered = false;
    CCPoint position, nodePosition;

    static PhysState read(PlayerObject* p) {
        PhysState s;
        s.yVelocity = p->m_yVelocity;
        s.fallSpeed = p->m_fallSpeed;
        s.gravity = p->m_gravity;
        s.yVelocityRelated = p->m_yVelocityRelated;
        s.yVelocityBeforeSlope = p->m_yVelocityBeforeSlope;
        s.gravityMod = p->m_gravityMod;
        s.vehicleSize = p->m_vehicleSize;
        s.playerSpeed = p->m_playerSpeed;
        s.rotation = p->getRotation();
        s.upsideDown = p->m_isUpsideDown;
        s.onGround = p->m_isOnGround;
        s.rising = p->m_isRising;
        s.jumpBuffered = p->m_jumpBuffered;
        s.position = p->m_position;
        s.nodePosition = p->getPosition();
        return s;
    }
    void apply(PlayerObject* p) const {
        p->m_yVelocity = yVelocity;
        p->m_fallSpeed = fallSpeed;
        p->m_gravity = gravity;
        p->m_yVelocityRelated = yVelocityRelated;
        p->m_yVelocityBeforeSlope = yVelocityBeforeSlope;
        p->m_gravityMod = gravityMod;
        p->m_vehicleSize = vehicleSize;
        p->m_playerSpeed = playerSpeed;
        p->setRotation(rotation);
        p->m_isUpsideDown = upsideDown;
        p->m_isOnGround = onGround;
        p->m_isRising = rising;
        p->m_jumpBuffered = jumpBuffered;
        p->m_position = position;
        p->setPosition(nodePosition);
    }
};

// Everything needed to put one player back exactly as it was at the start of a tick's physics.
struct PlayerSnap {
    Ref<PlayerCheckpoint> snap;
    PhysState phys;
    std::map<int, bool> holding;
    bool hasEverJumped = false;
    float x = 0.f, y = 0.f;

    static PlayerSnap take(PlayerObject* p) {
        PlayerSnap s;
        s.snap = PlayerCheckpoint::create();
        p->saveToCheckpoint(s.snap);
        s.phys = PhysState::read(p);
        s.holding = p->m_holdingButtons;
        s.hasEverJumped = p->m_hasEverJumped;
        s.x = p->getPositionX();
        s.y = p->getPositionY();
        return s;
    }
    void load(PlayerObject* p) const {
        p->loadFromCheckpoint(snap);
        phys.apply(p);
        p->m_holdingButtons = holding;
        p->m_hasEverJumped = hasEverJumped;
    }
};

struct Tick {
    PlayerSnap players[2];  // [1] only filled in dual mode
    bool dual = false;
    float xStart = 0.f;     // player 1, used to place clicks inside the tick
    std::optional<float> xEnd;
    std::vector<Op> ops;          // top-level player physics calls, in order
    std::vector<Button> buttons;  // jump presses/releases during this tick, in order
    std::vector<ObjState> objs;   // level objects near the player, as the player physics saw them
};

struct State {
    std::deque<Tick> ticks;
    int baseTick = 0;      // global index of ticks.front()
    int tickCount = 0;     // global index of the next tick
    bool recording = false;
    int depth = 0;
    bool inCommands = false;  // inside GD's command step (processCommands) for the current tick
    bool pending = false;
    int deathTick = -1;
    int deathPlayer = 0;
    GameObject* killer = nullptr;
};

State g;
bool g_simulating = false;
bool g_simDied = false;
GameObject* g_simKiller = nullptr;

// Objects that move during the replay window: per tick, where to put them.
std::map<int, std::vector<ObjState>> g_objPlan;

// Diagnostics for the replay with your real inputs.
struct Divergence {
    int tick = -1;
    float dx = 0, dy = 0;
};
Divergence* g_divergence = nullptr;

constexpr float kObjRange = 450.f;  // record objects this far left/right of the player

bool tracksObject(GameObject* o) {
    switch (o->m_objectType) {
        case GameObjectType::Decoration:
        case GameObjectType::Modifier:
        case GameObjectType::EnterEffectObject:
            return false;
        default:
            return true;
    }
}

void captureObjects(GJBaseGameLayer* layer, float px, std::vector<ObjState>& out) {
    int n = std::min<int>(layer->m_activeObjectsCount, static_cast<int>(layer->m_activeObjects.size()));
    for (int i = 0; i < n; ++i) {
        auto o = layer->m_activeObjects[i];
        if (!o || !tracksObject(o)) continue;
        if (std::abs(o->m_positionX - px) > kObjRange) continue;
        out.push_back(ObjState::read(o));
    }
}

bool settingEnabled() { return Mod::get()->getSettingValue<bool>("enabled"); }
int settingThreshold() { return static_cast<int>(Mod::get()->getSettingValue<int64_t>("threshold")); }
int settingFrameRate() { return std::max<int>(1, static_cast<int>(Mod::get()->getSettingValue<int64_t>("frame-rate"))); }
bool settingShowMeter() { return Mod::get()->getSettingValue<bool>("show-meter"); }
float settingHoldTime() { return static_cast<float>(Mod::get()->getSettingValue<double>("hold-time")); }
bool settingDebug() { return Mod::get()->getSettingValue<bool>("debug"); }

void resetHistory() {
    g = State{};
}

Tick* tickAt(int i) {
    if (i < g.baseTick || i >= g.tickCount) return nullptr;
    return &g.ticks[i - g.baseTick];
}

// 0 for player 1, 1 for player 2 while in dual mode, -1 for anything else.
int playerIndex(PlayerObject* p) {
    auto pl = PlayLayer::get();
    if (!pl || !p) return -1;
    if (p == pl->m_player1) return 0;
    if (p == pl->m_player2 && pl->m_gameState.m_isDualMode) return 1;
    return -1;
}

PlayerObject* playerAt(GJBaseGameLayer* layer, int i) {
    return i == 0 ? layer->m_player1 : layer->m_player2;
}

bool shouldRecord(PlayerObject* p) {
    return !g_simulating && g.recording && !g.ticks.empty() && playerIndex(p) >= 0;
}

// Records one top-level player physics call into the current tick.
// In GD 2.2091 the player physics runs between processCommands calls.
// Calls made from inside another recorded call (for example by Click Between
// Frames) are part of that call, so they aren't recorded separately.
template <class F>
auto recordOp(PlayerObject* p, Op op, F&& call) {
    // Calls inside the command step happen before the tick's snapshot, so they're already in it.
    if (!shouldRecord(p) || g.depth > 0 || g.inCommands) return call();
    op.player = playerIndex(p);
    g.ticks.back().ops.push_back(op);
    ++g.depth;
    struct Guard { ~Guard() { --g.depth; } } guard;
    return call();
}

void recordButton(PlayerObject* p, bool down) {
    if (!shouldRecord(p)) return;
    g.ticks.back().buttons.push_back({down, p->getPositionX(), g.inCommands, playerIndex(p)});
}

std::string opsString(int tick) {
    std::string s;
    if (auto t = tickAt(tick)) {
        for (auto& op : t->ops) s += "UCPR"[static_cast<int>(op.type)];
        for (auto& b : t->buttons) s += b.down ? '+' : '-';
    }
    return s.empty() ? "(none)" : s;
}

// ---------- Replay ----------

struct Event {
    double time;  // in ticks: integer part = tick, fraction = how far through the tick
    bool down;
    bool pre = false;  // already part of that tick's snapshot
    int player = 0;
};

void sortEvents(std::vector<Event>& evs) {
    std::stable_sort(evs.begin(), evs.end(), [](Event const& a, Event const& b) { return a.time < b.time; });
}

// Your real clicks as timed events.
std::vector<Event> realEvents(int from, int to) {
    std::vector<Event> out;
    for (int i = from; i <= to; ++i) {
        auto t = tickAt(i);
        if (!t) continue;
        float span = t->xEnd ? *t->xEnd - t->xStart : 0.f;
        for (auto& b : t->buttons) {
            double f = 0.0;
            if (std::abs(span) > 0.01f) f = std::clamp((b.x - t->xStart) / span, 0.f, 0.999f);
            if (b.pre) f = 0.0;
            out.push_back({i + f, b.down, b.pre, b.player});
        }
    }
    sortEvents(out);
    return out;
}

void applyButton(GJBaseGameLayer* layer, Event const& e) {
    if (e.player == 1 && !layer->m_gameState.m_isDualMode) return;
    auto p = playerAt(layer, e.player);
    if (!p) return;
    if (e.down) p->pushButton(PlayerButton::Jump);
    else p->releaseButton(PlayerButton::Jump);
}

void runOp(GJBaseGameLayer* layer, Op const& op, float dt, bool rotate) {
    auto p = playerAt(layer, op.player);
    if (!p || (op.player == 1 && !layer->m_gameState.m_isDualMode)) return;
    switch (op.type) {
        case OpType::Update: p->update(dt); break;
        case OpType::Collide: layer->checkCollisions(p, dt, op.flag); break;
        case OpType::PostCollision: p->postCollision(dt, op.flag); break;
        case OpType::Rotate: if (rotate) p->updateRotation(dt); break;
    }
}

// Runs the movement/collision calls of one tick for `frac` of its duration.
void runSegment(GJBaseGameLayer* layer, std::vector<Op> const& ops, double frac) {
    for (auto& op : ops) {
        runOp(layer, op, static_cast<float>(op.dt * frac), false);  // rotation is done once per tick
        if (g_simDied) return;
    }
}

// Replays from the snapshot at tick `start` until `end` with the given clicks.
// Returns the tick a player died on, or nothing if they survived.
std::optional<int> simulate(GJBaseGameLayer* layer, int start, int end, std::vector<Event> const& events) {
    auto first = tickAt(start);
    if (!first || !first->players[0].snap) return start;
    if (first->dual && !first->players[1].snap) return start;

    // Ticks from the real death on reuse the physics calls of the last full tick.
    auto last = tickAt(g.deathTick - 1);
    if (!last || last->ops.empty()) return start;
    std::vector<Op> const& tmpl = last->ops;

    layer->m_gameState.m_isDualMode = first->dual;
    first->players[0].load(layer->m_player1);
    layer->m_player1->m_isDead = false;
    if (first->dual) {
        first->players[1].load(layer->m_player2);
        layer->m_player2->m_isDead = false;
    }
    g_simDied = false;
    g_simKiller = nullptr;

    size_t ev = 0;
    // Skip inputs before the start, and the start tick's command-step inputs (already in the snapshot).
    while (ev < events.size() && (events[ev].time < start || (events[ev].pre && events[ev].time < start + 1e-9))) ++ev;

    for (int i = start; i < end; ++i) {
        // Put moving level objects where they were on this tick.
        if (auto it = g_objPlan.find(i); it != g_objPlan.end()) {
            for (auto& s : it->second) s.apply();
        }

        std::vector<Op> const* ops = &tmpl;
        if (i < g.deathTick) {
            if (auto t = tickAt(i); t && !t->ops.empty()) ops = &t->ops;
            // Diagnostics: where a replayed player first leaves your real path.
            if (g_divergence && g_divergence->tick < 0) {
                if (auto t = tickAt(i)) {
                    for (int k = 0; k < (t->dual ? 2 : 1); ++k) {
                        auto p = playerAt(layer, k);
                        if (!p || !t->players[k].snap) continue;
                        float dx = p->getPositionX() - t->players[k].x, dy = p->getPositionY() - t->players[k].y;
                        if (std::abs(dx) > 0.01f || std::abs(dy) > 0.01f) {
                            *g_divergence = {i, dx, dy};
                            break;
                        }
                    }
                }
            }
        }

        bool hasEvents = ev < events.size() && events[ev].time < i + 1;
        if (!hasEvents) {
            for (auto& op : *ops) {
                runOp(layer, op, op.dt, true);
                if (g_simDied) return i;
            }
            continue;
        }

        // Split the tick at each click.
        double done = 0.0;
        while (ev < events.size() && events[ev].time < i + 1) {
            double f = std::clamp(events[ev].time - i, 0.0, 1.0);
            if (f - done > 1e-6) {
                runSegment(layer, *ops, f - done);
                if (g_simDied) return i;
                done = f;
            }
            applyButton(layer, events[ev]);
            ++ev;
        }
        if (1.0 - done > 1e-6) {
            runSegment(layer, *ops, 1.0 - done);
            if (g_simDied) return i;
        }
        for (auto& op : *ops) {
            if (op.type == OpType::Rotate) runOp(layer, op, op.dt, true);
        }
    }
    return std::nullopt;
}

// Which input the result is about.
enum class Kind {
    Click,          // your press + release moved together (a tap, like a cube jump)
    Press,          // only your press moved (the hold gets longer/shorter)
    Release,        // only your release moved (wave, ship, UFO hold...)
    MissedPress,    // you didn't click; a new click was needed
    MissedRelease,  // you were still holding; a release was needed
};

struct Result {
    double ticks = 0.0;   // > 0 late, < 0 early
    Kind kind = Kind::Click;
};

struct Analysis {
    std::optional<Result> result;
    bool farOff = false;   // the replay matched, but nothing nearby would have saved you
    bool releaseCase = false; // the deciding input was a release (wave, ship holds)
    std::string failReason;
};

// Narrows down between a value that dies and one that survives.
template <class F>
double refine(double failV, double okV, F&& survives) {
    for (int i = 0; i < kRefineSteps; ++i) {
        double mid = (failV + okV) / 2;
        if (survives(mid)) okV = mid;
        else failV = mid;
    }
    return okV;
}

constexpr double kEps = 1e-3;

Analysis analyze(GJBaseGameLayer* layer) {
    Analysis out;
    int death = g.deathTick;
    if (death < 0 || !tickAt(death)) { out.failReason = "no history"; return out; }

    int threshold = settingThreshold();
    int windowTicks = static_cast<int>(std::ceil(threshold * static_cast<double>(kPhysicsTPS) / settingFrameRate()));
    int maxTicks = std::max(windowTicks, kMinSearchTicks);

    auto all = realEvents(std::max(g.baseTick, death - kClickWindow - maxTicks - 2), death);
    double now = death + 1.0;  // end of the tick you died on

    // Duals: normally one click drives both players, so a click is moved or added for
    // both. In 2-player mode each player has their own clicks: only the dead player's count.
    bool dualAtDeath = tickAt(death)->dual;
    bool linked = dualAtDeath && !(layer->m_levelSettings && layer->m_levelSettings->m_twoPlayerMode);
    int mine = linked ? 0 : (dualAtDeath ? g.deathPlayer : 0);

    // Your last press close enough before the death, the release after it,
    // and the release before it.
    std::optional<size_t> press, release, prevRelease;
    for (size_t i = all.size(); i-- > 0;) {
        if (all[i].player == mine && all[i].down && all[i].time >= death - kClickWindow) { press = i; break; }
    }
    if (press) {
        for (size_t i = *press + 1; i < all.size(); ++i)
            if (all[i].player == mine && !all[i].down) { release = i; break; }
        for (size_t i = *press; i-- > 0;)
            if (all[i].player == mine && !all[i].down) { prevRelease = i; break; }
    }
    // The same click on the other player (duals): moved together with it.
    auto withSiblings = [&](std::vector<size_t> idx) {
        if (!linked) return idx;
        size_t n = idx.size();
        for (size_t k = 0; k < n; ++k) {
            auto const& e = all[idx[k]];
            for (size_t j = 0; j < all.size(); ++j) {
                if (all[j].player != e.player && all[j].down == e.down && std::abs(all[j].time - e.time) < 1e-3)
                    idx.push_back(j);
            }
        }
        return idx;
    };
    // Adds an input for the player(s) it belongs to.
    auto addInput = [&](std::vector<Event>& evs, double t, bool down) {
        evs.push_back({t, down, false, mine});
        if (linked) evs.push_back({t, down, false, 1});
    };
    bool holdingAtDeath = press && !release;
    // You were holding when you died (wave/ship): letting go is what mattered.
    out.releaseCase = holdingAtDeath;

    double anchor = press ? all[*press].time : death;
    int start = std::max(g.baseTick, static_cast<int>(std::floor(anchor)) - maxTicks - 1);
    start = std::min(start, death - 1);
    if (start < g.baseTick || !tickAt(start)) { out.failReason = "not enough history"; return out; }
    int end = death + kSurviveTicks;

    // Save both players so we can put everything back afterwards.
    struct Saved { PlayerSnap snap; bool dead, visible; CCPoint pos; };
    bool dualNow = layer->m_gameState.m_isDualMode;
    std::optional<Saved> saved[2];
    for (int k = 0; k < 2; ++k) {
        auto pp = playerAt(layer, k);
        if (pp) saved[k] = Saved{PlayerSnap::take(pp), pp->m_isDead, pp->isVisible(), pp->getPosition()};
    }

    g_simulating = true;
    auto startedAt = std::chrono::steady_clock::now();
    int sims = 0;

    // Find level objects that moved/rotated/toggled during the replay window, and
    // plan where to put them on each tick. Everything else stays as it is.
    std::map<GameObject*, ObjState> liveObjs;  // their state right now, to put back afterwards
    g_objPlan.clear();
    for (int i = start; i <= death; ++i) {
        for (auto& s : tickAt(i)->objs) {
            auto [it, inserted] = liveObjs.try_emplace(s.obj, ObjState::read(s.obj));
            (void)inserted;
        }
    }
    std::set<GameObject*> moving;
    for (int i = start; i <= death; ++i) {
        for (auto& s : tickAt(i)->objs)
            if (!s.same(liveObjs[s.obj])) moving.insert(s.obj);
    }
    for (int i = start; i <= death; ++i) {
        for (auto& s : tickAt(i)->objs)
            if (moving.contains(s.obj)) g_objPlan[i].push_back(s);
    }
    std::erase_if(liveObjs, [&](auto const& kv) { return !moving.contains(kv.first); });
    auto restoreObjects = [&] { for (auto& [o, s] : liveObjs) s.apply(); };

    // Each replay starts from your real saved state one tick before the first input it
    // changes, so everything up to that point is exactly what really happened.
    auto startFor = [&](double firstChange) {
        return std::clamp(static_cast<int>(std::floor(firstChange)) - 1, start, death - 1);
    };

    // A start tick is trusted only if replaying your REAL inputs from it dies exactly
    // when you did. Untrusted starts are skipped, never guessed.
    std::map<int, bool> trust;
    int trustedCount = 0, untrustedCount = 0;
    std::optional<int> firstBadStart, firstBadDeath;
    Divergence firstBadDiv;
    GameObject* firstBadKiller = nullptr;
    auto trusted = [&](int s) {
        if (auto it = trust.find(s); it != trust.end()) return it->second;
        Divergence div;
        g_divergence = &div;
        auto died = simulate(layer, s, death + 4, all);
        g_divergence = nullptr;
        ++sims;
        bool ok = died && *died == death;
        trust[s] = ok;
        if (ok) ++trustedCount;
        else {
            ++untrustedCount;
            if (!firstBadStart) {
                firstBadStart = s;
                firstBadDeath = died ? *died : -1;
                firstBadDiv = div;
                firstBadKiller = g_simKiller;
            }
        }
        return ok;
    };

    auto survivesFrom = [&](int s, std::vector<Event> evs) {
        sortEvents(evs);
        ++sims;
        return !simulate(layer, s, end, evs);
    };

    std::optional<Result> best;
    auto consider = [&](double ticks, Kind kind) {
        if (!best || std::abs(ticks) < std::abs(best->ticks) - 1e-9) best = Result{ticks, kind};
    };
    // How far we still need to search: no point looking past the best fix found so far.
    auto limit = [&]() { return best ? std::abs(best->ticks) : static_cast<double>(maxTicks); };

    double lowT = std::max<double>(start + 1, prevRelease ? all[*prevRelease].time + kEps : start + 1);
    double highT = now - kEps;

    // Moves some of your inputs by the same amount, within [dMin, dMax].
    auto searchMove = [&](std::vector<size_t> idx, double dMin, double dMax, Kind kind) {
        idx = withSiblings(std::move(idx));
        double firstOrig = all[idx.front()].time;
        for (auto i : idx) firstOrig = std::min(firstOrig, all[i].time);
        for (int sign : {-1, 1}) {
            double lastFail = 0.0;  // your real input: you died
            double prev = 0.0;
            for (int d = 1; d <= maxTicks; ++d) {
                double delta = std::clamp(sign * static_cast<double>(d), dMin, dMax);
                if (std::abs(delta - prev) < 1e-6) break;   // can't move further this way
                prev = delta;
                if (std::abs(lastFail) >= limit()) break;   // already have a closer fix
                int s = startFor(firstOrig + std::min(0.0, delta));
                if (!trusted(s)) continue;                  // can't check this one reliably
                auto moved = [&](double dd) {
                    auto evs = all;
                    for (auto i : idx) evs[i].time += dd;
                    return survivesFrom(s, std::move(evs));
                };
                if (moved(delta)) {
                    double ok = refine(lastFail, delta, moved);
                    // Needed an earlier input (negative delta) means you were late.
                    consider(-ok, kind);
                    break;
                }
                lastFail = delta;
            }
        }
    };

    // Adds one input somewhere in (lowerT, now), searching back from the death.
    auto searchAdd = [&](double lowerT, Kind kind, std::function<std::vector<Event>(double)> make) {
        double lastFail = now;  // clicking after you died can't save you
        double prevT = now;
        for (int d = 1; d <= maxTicks; ++d) {
            double t = std::max(now - d, lowerT);
            if (prevT - t < 1e-6) break;
            prevT = t;
            if (now - lastFail >= limit()) break;
            int s = startFor(t);
            if (!trusted(s)) continue;
            auto test = [&](double tt) { return survivesFrom(s, make(tt)); };
            if (test(t)) {
                double ok = refine(lastFail, t, test);
                consider(now - ok, kind);
                break;
            }
            lastFail = t;
        }
    };

    if (press) {
        double tp = all[*press].time;
        if (release) {
            double tr = all[*release].time;
            // Whole tap moved (cube, ball, orbs...).
            searchMove({*press, *release}, lowT - tp, highT - tr, Kind::Click);
            // Only the release moved (wave, ship...).
            searchMove({*release}, tp + kEps - tr, highT - tr, Kind::Release);
            // Only the press moved.
            searchMove({*press}, lowT - tp, tr - kEps - tp, Kind::Press);
        } else {
            // Still holding when you died: move the press, or let go somewhere.
            searchMove({*press}, lowT - tp, highT - tp, Kind::Press);
            searchAdd(tp + kEps, Kind::MissedRelease, [&](double t) {
                auto evs = all;
                addInput(evs, t, false);
                return evs;
            });
        }
    }

    if (!holdingAtDeath) {
        double lastT = all.empty() ? start + 1 : std::max<double>(start + 1, all.back().time + kEps);
        // A missed tap...
        searchAdd(lastT, Kind::MissedPress, [&](double t) {
            auto evs = all;
            addInput(evs, t, true);
            addInput(evs, t + 1.0, false);
            return evs;
        });
        // ...or a missed hold (wave, ship).
        searchAdd(lastT, Kind::MissedPress, [&](double t) {
            auto evs = all;
            addInput(evs, t, true);
            return evs;
        });
    }

    out.result = best;
    if (!out.result) {
        if (trustedCount == 0) {
            out.failReason = firstBadDeath && *firstBadDeath >= 0
                ? fmt::format("replay died {} ticks off", *firstBadDeath - death)
                : std::string("replay survived");
        } else {
            out.farOff = true;
            out.failReason = "no input within the search saves it";
        }
    }

    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startedAt).count();
    log::info("death tick {} | window {}..{} | press {} release {} | tick before death [{}] death tick [{}] | starts trusted {} untrusted {} | {} replays in {} ms",
        death, start, death,
        press ? fmt::format("{:.3f}", all[*press].time) : std::string("none"),
        release ? fmt::format("{:.3f}", all[*release].time) : std::string("none"),
        opsString(death - 1), opsString(death), trustedCount, untrustedCount, sims, ms);
    auto objDesc = [](GameObject* o) {
        return o ? fmt::format("id {} type {} at ({:.1f}, {:.1f})", o->m_objectID, static_cast<int>(o->m_objectType),
                               o->m_positionX, o->m_positionY)
                 : std::string("none");
    };
    if (firstBadStart) {
        log::info("  first untrusted start {}: replay {} | path differs from tick {} (dx {:.2f} dy {:.2f}) | moving objects {} | real killer {} | replay killer {}",
            *firstBadStart, *firstBadDeath >= 0 ? fmt::format("died at {}", *firstBadDeath) : std::string("survived"),
            firstBadDiv.tick, firstBadDiv.dx, firstBadDiv.dy, moving.size(), objDesc(g.killer), objDesc(firstBadKiller));
    }
    g_simulating = false;
    g_simDied = false;
    restoreObjects();
    g_objPlan.clear();

    // Put both players back exactly as they were.
    layer->m_gameState.m_isDualMode = dualNow;
    for (int k = 0; k < 2; ++k) {
        auto pp = playerAt(layer, k);
        if (!pp || !saved[k]) continue;
        saved[k]->snap.load(pp);
        pp->m_isDead = saved[k]->dead;
        pp->setPosition(saved[k]->pos);
        pp->setVisible(saved[k]->visible);
    }

    return out;
}

// ---------- UI ----------

void fadeChildren(CCNode* node, float fadeIn, float hold, float fadeOut) {
    for (auto child : CCArrayExt<CCNode*>(node->getChildren())) {
        if (auto rgba = typeinfo_cast<CCRGBAProtocol*>(child)) {
            GLubyte target = rgba->getOpacity();
            rgba->setOpacity(0);
            child->runAction(CCSequence::create(
                CCFadeTo::create(fadeIn, target),
                CCDelayTime::create(hold),
                CCFadeTo::create(fadeOut, 0),
                nullptr
            ));
        }
    }
}

void showPanel(PlayLayer* layer, std::string const& title, std::string const& subtitle,
               ccColor3B accent, std::optional<int> meterPos) {
    layer->removeChildByTag(kPopupTag);

    int threshold = settingThreshold();

    auto root = CCNode::create();
    root->setTag(kPopupTag);
    root->setID("frames-off-popup"_spr);

    auto label = CCLabelBMFont::create(title.c_str(), "bigFont.fnt");
    label->setScale(0.6f);
    label->setColor(accent);

    auto sub = CCLabelBMFont::create(subtitle.c_str(), "chatFont.fnt");
    sub->setScale(0.55f);
    sub->setColor({200, 200, 200});

    bool meter = meterPos && settingShowMeter();
    float cell = 8.f, gap = 3.f;
    int cells = threshold * 2 + 1;
    float meterW = cells * cell + (cells - 1) * gap;

    float width = std::max({label->getScaledContentSize().width, sub->getScaledContentSize().width,
                            meter ? meterW : 0.f}) + 28.f;
    float height = meter ? 66.f : 50.f;

    auto bg = CCScale9Sprite::create("square02_001.png", {0, 0, 80, 80});
    bg->setContentSize({width, height});
    bg->setColor({0, 0, 0});
    bg->setOpacity(140);
    root->addChild(bg);

    float top = height / 2;
    label->setPosition({0, top - 16.f});
    root->addChild(label);
    sub->setPosition({0, top - 31.f});
    root->addChild(sub);

    if (meter) {
        // Middle box: where you clicked. Colored box: the closest click that would have worked.
        int hit = std::clamp(*meterPos, -threshold, threshold) + threshold;
        float startX = -meterW / 2 + cell / 2;
        float y = top - 50.f;
        for (int i = 0; i < cells; ++i) {
            ccColor4B col = {255, 255, 255, 45};
            if (i == threshold) col = {255, 255, 255, 170};
            if (i == hit) col = {accent.r, accent.g, accent.b, 255};
            float size = (i == hit) ? cell + 2.f : cell;
            auto box = CCLayerColor::create(col, size, size);
            box->ignoreAnchorPointForPosition(false);
            box->setAnchorPoint({0.5f, 0.5f});
            box->setPosition({startX + i * (cell + gap), y});
            root->addChild(box);
        }
    }

    auto win = CCDirector::get()->getWinSize();
    root->setPosition({win.width / 2, win.height - 55.f});
    root->setZOrder(1000);
    layer->addChild(root);

    float hold = settingHoldTime();
    fadeChildren(root, 0.12f, hold, 0.3f);

    root->setScale(0.85f);
    root->runAction(CCSequence::create(
        CCEaseBackOut::create(CCScaleTo::create(0.2f, 1.f)),
        CCDelayTime::create(hold + 0.25f),
        CCRemoveSelf::create(),
        nullptr
    ));
}

constexpr ccColor3B kFarOffColor = {255, 80, 90};  // red: a real miss, not the grey "can't measure"

void showFarOff(PlayLayer* layer, bool release) {
    showPanel(layer, "very far off",
        release ? "no release close by would have saved it" : "no click close by would have saved it",
        kFarOffColor, std::nullopt);
}

void showResult(PlayLayer* layer, Result const& r) {
    double frames = std::abs(r.ticks) * settingFrameRate() / static_cast<double>(kPhysicsTPS);
    bool late = r.ticks > 0;
    bool isRelease = r.kind == Kind::Release || r.kind == Kind::MissedRelease;
    std::string amount = fmt::format("{:.2f} frames {}", frames, late ? "late" : "early");
    std::string input = isRelease ? "release" : "click";

    // Bigger miss than your frame window.
    if (frames > settingThreshold()) {
        showPanel(layer, "very far off",
            fmt::format("closest {} that would have saved it: {}", input, amount), kFarOffColor, std::nullopt);
        return;
    }

    ccColor3B accent = late ? ccColor3B{255, 160, 70} : ccColor3B{110, 200, 255};
    std::string sub = fmt::format("closest {} that would have saved it", input);
    if (r.kind == Kind::MissedPress) sub += " (you didn't click)";
    if (r.kind == Kind::MissedRelease) sub += " (you didn't let go)";
    // The meter shows where the working click was compared to yours (the middle box).
    int boxes = std::max(1, static_cast<int>(std::lround(frames)));
    showPanel(layer, amount, sub, accent, late ? -boxes : boxes);
}

} // namespace

// ---------- Hooks ----------

class $modify(FCBaseLayer, GJBaseGameLayer) {
    // Run before other mods (Mega Hack, Eclipse, Click Between Frames...) so we always see the call.
    static void onModify(auto& self) {
        (void)self.setHookPriority("GJBaseGameLayer::processCommands", Priority::First);
        (void)self.setHookPriority("GJBaseGameLayer::checkCollisions", Priority::First);
        (void)self.setHookPriority("GJBaseGameLayer::update", Priority::First);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        bool track = !g_simulating && static_cast<GJBaseGameLayer*>(PlayLayer::get()) == this && m_player1
            && !m_player1->m_isDead && !(m_gameState.m_isDualMode && m_player2 && m_player2->m_isDead) && !m_isPlatformer;
        if (track) {
            if (!g.ticks.empty() && !g.ticks.back().xEnd) g.ticks.back().xEnd = m_player1->getPositionX();
            g.ticks.emplace_back();
            ++g.tickCount;
            while (static_cast<int>(g.ticks.size()) > kMaxTicks) {
                g.ticks.pop_front();
                ++g.baseTick;
            }
            g.recording = true;
            g.inCommands = true;
        }

        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        g.inCommands = false;

        // Snapshot after the command step: exactly the state the player physics starts from
        // this tick, with the level objects where this tick's triggers put them.
        if (track && !g.ticks.empty() && m_player1) {
            auto& t = g.ticks.back();
            t.players[0] = PlayerSnap::take(m_player1);
            t.dual = m_gameState.m_isDualMode && m_player2;
            if (t.dual) t.players[1] = PlayerSnap::take(m_player2);
            t.xStart = m_player1->getPositionX();
            captureObjects(this, t.xStart, t.objs);
        }
    }

    int checkCollisions(PlayerObject* player, float dt, bool ignoreDamage) {
        return recordOp(player, Op{OpType::Collide, dt, ignoreDamage}, [&] {
            return GJBaseGameLayer::checkCollisions(player, dt, ignoreDamage);
        });
    }

    void update(float dt) {
        // Run the replay once, on the frame after you die (never inside GD's own physics step).
        if (g.pending && static_cast<GJBaseGameLayer*>(PlayLayer::get()) == this) {
            g.pending = false;
            auto pl = static_cast<PlayLayer*>(static_cast<GJBaseGameLayer*>(this));
            auto dead = playerAt(this, g.deathPlayer);
            if (dead && dead->m_isDead && settingEnabled()) {
                auto a = analyze(this);
                if (a.result) {
                    log::info("result: {:.3f} ticks {} (kind {})", std::abs(a.result->ticks),
                        a.result->ticks > 0 ? "late" : "early", static_cast<int>(a.result->kind));
                    showResult(pl, *a.result);
                } else if (a.farOff) {
                    log::info("very far off ({})", a.failReason);
                    showFarOff(pl, a.releaseCase);
                } else {
                    log::info("can't measure: {}", a.failReason);
                    if (settingDebug())
                        showPanel(pl, "can't measure", a.failReason, {170, 170, 170}, std::nullopt);
                }
            }
        }
        GJBaseGameLayer::update(dt);
    }
};

class $modify(FCPlayer, PlayerObject) {
    static void onModify(auto& self) {
        (void)self.setHookPriority("PlayerObject::update", Priority::First);
        (void)self.setHookPriority("PlayerObject::postCollision", Priority::First);
        (void)self.setHookPriority("PlayerObject::updateRotation", Priority::First);
        (void)self.setHookPriority("PlayerObject::pushButton", Priority::First);
        (void)self.setHookPriority("PlayerObject::releaseButton", Priority::First);
    }

    void update(float dt) {
        recordOp(this, Op{OpType::Update, dt}, [&] { PlayerObject::update(dt); });
    }

    void postCollision(float dt, bool betweenSteps) {
        recordOp(this, Op{OpType::PostCollision, dt, betweenSteps}, [&] { PlayerObject::postCollision(dt, betweenSteps); });
    }

    void updateRotation(float dt) {
        recordOp(this, Op{OpType::Rotate, dt}, [&] { PlayerObject::updateRotation(dt); });
    }

    bool pushButton(PlayerButton button) {
        if (button == PlayerButton::Jump) recordButton(this, true);
        return PlayerObject::pushButton(button);
    }

    bool releaseButton(PlayerButton button) {
        if (button == PlayerButton::Jump) recordButton(this, false);
        return PlayerObject::releaseButton(button);
    }
};

class $modify(FCPlayLayer, PlayLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriority("PlayLayer::destroyPlayer", Priority::First);
        (void)self.setHookPriority("PlayLayer::resetLevel", Priority::First);
    }

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        resetHistory();
        return PlayLayer::init(level, dontCreateObjects);
    }

    void resetLevel() {
        resetHistory();
        PlayLayer::resetLevel();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        // During a replay, a death just means "this click doesn't work".
        if (g_simulating) {
            if ((player == m_player1 || player == m_player2) && object != m_anticheatSpike) {
                g_simDied = true;
                g_simKiller = object;
            }
            return;
        }

        bool wasDead = player && player->m_isDead;
        PlayLayer::destroyPlayer(player, object);

        if (object == m_anticheatSpike) return;
        int who = playerIndex(player);
        if (who < 0 || wasDead || !player->m_isDead) return;
        if (!g.recording || m_isPlatformer) {
            log::info("death ignored: recording={} platformer={} ticks={}", g.recording, m_isPlatformer, g.tickCount);
            return;
        }

        if (!g.ticks.empty() && !g.ticks.back().xEnd) g.ticks.back().xEnd = player->getPositionX();
        g.deathTick = g.tickCount - 1;
        g.deathPlayer = who;
        g.killer = object;
        g.recording = false;
        g.pending = true;
    }

    void levelComplete() {
        g.recording = false;
        PlayLayer::levelComplete();
    }
};
