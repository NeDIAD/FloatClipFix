/*
    /ᐠ. ｡.ᐟ\ᵐᵉᵒʷˎˊ˗
    Credits: NeDIAD

    © Copyright 2026 NeDIAD | GNU/GPL-3.0 License
*/

#include "sdk.h"
#include "version.h"
PLUGIN_GLOBALVARS();

SH_DECL_HOOK2_void(IGameMovement, ProcessMovement, SH_NOATTRIB, 0, CBasePlayer*, CMoveData*);
SH_DECL_HOOK4_void(IEngineTrace, TraceRay, SH_NOATTRIB, 0, const Ray_t&, unsigned int, ITraceFilter*, trace_t*);
SH_DECL_HOOK5_void(IEngineTrace, TraceRayAgainstLeafAndEntityList, SH_NOATTRIB, 0, const Ray_t&, ITraceListData*, unsigned int, ITraceFilter*, trace_t*);

class FloatClipFix final : public ISmmPlugin {
public:
    bool Load(PluginId id, ISmmAPI* ismm, char* error, size_t maxlen, bool) override;
    bool Unload(char*, size_t) override;
    const char* GetAuthor() override { return "NeDIAD"; }
    const char* GetName() override { return "FloatClipFix"; }
    const char* GetDescription() override { return "CS:GO Legacy player hull collision guard"; }
    const char* GetURL() override { return ""; }
    const char* GetLicense() override { return "GPL-3.0"; }
    const char* GetVersion() override { return FLOATCLIPFIX_VERSION; }
    const char* GetDate() override { return "2026-12-27"; }
    const char* GetLogTag() override { return "FloatClipFix"; }
};

FloatClipFix plugin;
PLUGIN_EXPOSE(FloatClipFix, plugin);

namespace {
using namespace fcf;

sdk::Interfaces api;
CGlobalVars* globals;
int hooks[4]{};

struct Frame {
    unsigned depth;
    bool probing;
    CBasePlayer* player;
    CBaseEntity* world;
    CMoveData* move;
    ICollideable* body;
    int slot;
    unsigned checked;
};

thread_local Frame frame{};

void begin(CBasePlayer* player, CMoveData* move) {
    if (++frame.depth != 1 || META_RESULT_STATUS == MRES_SUPERCEDE)
        RETURN_META(MRES_IGNORED);

    if (!player || !move || move->m_bGameCodeMovedPlayer || !globals->pEdicts)
        RETURN_META(MRES_IGNORED);

    auto* edict = api.entities->BaseEntityToEdict(reinterpret_cast<CBaseEntity*>(player));
    if (!edict || edict->IsFree() || !edict->GetNetworkable() ||
        edict->GetNetworkable()->GetServerClass() != api.props.player)
        RETURN_META(MRES_IGNORED);

    const auto index = edict - globals->pEdicts;
    if (index < 1 || index > globals->maxClients || !api.props.walking(player, index))
        RETURN_META(MRES_IGNORED);

    auto* world = api.entities->EdictToBaseEntity(globals->pEdicts);
    auto* body = edict->GetCollideable();

    if (!world || !body) RETURN_META(MRES_IGNORED);
    frame = {1, false, player, world, move, body, static_cast<int>(index), 0};

    RETURN_META(MRES_IGNORED);
}

void finish(CBasePlayer*, CMoveData*) {
    if (frame.depth && --frame.depth == 0) frame = {};
    RETURN_META(MRES_IGNORED);
}

struct World {
    Vec start;
    Vector mins, maxs;
    unsigned mask;
    CTraceFilterWorldOnly filter;
    trace_t retryTrace;

    World(Vec p, Vector a, Vector b, unsigned m) : start(p), mins(a), maxs(b), mask(m) {}

    void cast(const Ray_t& ray, trace_t& out) {
        SH_CALL(api.trace, &IEngineTrace::TraceRay)(ray, mask, &filter, &out);
    }

    bool solid(Vec p) {
        Ray_t ray;
        const auto point = sdk::vector(p);
        ray.Init(point, point, mins, maxs);
        trace_t tr;
        cast(ray, tr);
        return tr.allsolid || tr.startsolid;
    }

    CBaseEntity* entity() const { return frame.world; }

    Sweep retry(Vec end) { return sweep(start, end); }

    Sweep sweep(Vec from, Vec end) {
        Ray_t ray;

        ray.Init(sdk::vector(from), sdk::vector(end), mins, maxs);
        cast(ray, retryTrace);

        if (!sdk::worldHit(retryTrace, frame.world)) return {};
        return sdk::readRetry(ray, retryTrace);
    }
};

void inspectTrace(const Ray_t& ray, unsigned mask, ITraceFilter* filter, trace_t* tr) {
    if (frame.depth != 1 || !frame.player || frame.probing || frame.checked >= 8 ||
        !tr || !filter || META_RESULT_STATUS == MRES_SUPERCEDE) return;
    if (tr->allsolid || tr->startsolid || tr->fraction == 0) return;
    if (tr->fraction != 1 && !sdk::worldHit(*tr, frame.world)) return;
    if (!sdk::playerSweep(ray, mask, *filter, frame.move->m_bGameCodeMovedPlayer)) return;

    const auto& mins = frame.body->OBBMins();
    const auto& maxs = frame.body->OBBMaxs();

    if (!sdk::currentHull(ray, mins, maxs)) return;

    const auto s = sdk::readTrace(ray, *tr);
    const Vec offset = s.start - sdk::vec(frame.body->GetCollisionOrigin());

    if (!(offset.dot(offset) <= 64*64)) return;

    ++frame.checked;
    frame.probing = true;
    World world(s.start, mins, maxs, mask);

    sdk::protect(s, *tr, world, [] {
        return !frame.move->m_bGameCodeMovedPlayer && api.props.walking(frame.player, frame.slot);
    });
    frame.probing = false;
}

void afterRay(const Ray_t& ray, unsigned mask, ITraceFilter* filter, trace_t* tr) {
    inspectTrace(ray, mask, filter, tr);
    RETURN_META(MRES_IGNORED);
}
void afterList(const Ray_t& ray, ITraceListData*, unsigned mask, ITraceFilter* filter, trace_t* tr) {
    inspectTrace(ray, mask, filter, tr);
    RETURN_META(MRES_IGNORED);
}

void detach() {
    for (auto& id : hooks) {
        if (id) SH_REMOVE_HOOK_ID(id);
        id = 0;
    }
    frame = {};
}
} // namespace

bool FloatClipFix::Load(PluginId id, ISmmAPI* ismm, char* error, size_t maxlen, bool) {
    PLUGIN_SAVEVARS();
    auto fail = [=](const char* message) {
        snprintf(error, maxlen, "%s", message);
        return false;
    };

    if (!g_SHPtr || ismm->GetSourceEngineBuild() != SOURCE_ENGINE_CSGO ||
        !(globals = ismm->GetCGlobals())) return fail("Expected CS:GO Legacy with SourceHook");

    if (auto* reason = api.resolve(ismm->GetEngineFactory(), ismm->GetServerFactory()))
        return fail(reason);

    hooks[0] = SH_ADD_HOOK(IGameMovement, ProcessMovement, api.movement, SH_STATIC(begin), false);
    hooks[1] = SH_ADD_HOOK(IGameMovement, ProcessMovement, api.movement, SH_STATIC(finish), true);
    hooks[2] = SH_ADD_HOOK(IEngineTrace, TraceRay, api.trace, SH_STATIC(afterRay), true);
    hooks[3] = SH_ADD_HOOK(IEngineTrace, TraceRayAgainstLeafAndEntityList, api.trace, SH_STATIC(afterList), true);

    for (auto hook : hooks) {
        if (!hook) { detach(); return fail("Failed to attach all movement hooks"); }
    }

    return true;
}

bool FloatClipFix::Unload(char*, size_t) {
    detach();
    return true;
}
