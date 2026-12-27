#pragma once

#include <ISmmPlugin.h>
#include <server_class.h>
#include <shareddefs.h>
class CBasePlayer;
#include <igamemovement.h>
#include <gametrace.h>
#include <coordsize.h>
#include <engine/IEngineTrace.h>
#include <engine/ICollideable.h>
#include "guard.h"
#include "compat.h"

static_assert(sizeof(void*) == 4 && sizeof(Ray_t) == 80 && sizeof(trace_t) == 84);
static_assert(sizeof(SendProp) == 84 && METAMOD_PLAPI_VERSION == 16);
static_assert(fcf::contactEpsilon == DIST_EPSILON);

namespace sdk {
inline fcf::Vec vec(const Vector& v) { return {v.x, v.y, v.z}; }
inline Vector vector(fcf::Vec v) { return Vector(v.x, v.y, v.z); }

inline fcf::Sweep readTrace(const Ray_t& ray, const trace_t& tr) {

    fcf::Sweep s{};
    s.startSolid = tr.startsolid;
    s.allSolid = tr.allsolid;

    if (s.allSolid || s.startSolid) return s;

    s.start = vec(ray.m_Start) + vec(ray.m_StartOffset);
    s.delta = vec(ray.m_Delta);
    s.end = vec(tr.endpos);
    s.fraction = tr.fraction;

    if (tr.fraction < 1) s.normal = vec(tr.plane.normal);
    return s;
}

inline fcf::Sweep readRetry(const Ray_t& ray, const trace_t& tr) {
    auto s = readTrace(ray, tr);
    if (s.fraction > 0 && s.fraction < 1 && s.normal.z == 0) {
        const double nx = s.normal.x, ny = s.normal.y;
        s.wallLimit = double(tr.plane.dist) +
            fabs(nx)*ray.m_Extents.x + fabs(ny)*ray.m_Extents.y +
            nx*ray.m_StartOffset.x + ny*ray.m_StartOffset.y;
    }
    return s;
}

template<class World, class StillEligible>
bool protect(const fcf::Sweep& sweep, trace_t& out, World& world, StillEligible stillEligible) {
    const auto result = fcf::inspect(sweep, world);

    if (!result.change() || !stillEligible()) return false;
    if (result.action == fcf::Action::Replace || result.action == fcf::Action::Wall)
        out = world.retryTrace;

    if (result.action == fcf::Action::Block) {
        const Vector normal = vector(result.normal);
        out.plane.normal = normal;
        out.plane.dist = normal.Dot(vector(result.end));
        out.plane.type = PLANE_ANYZ;
        out.plane.signbits = (normal.x < 0) | (normal.y < 0) << 1 | (normal.z < 0) << 2;
        out.contents = CONTENTS_SOLID;
        out.dispFlags = 0;
        out.hitgroup = 0;
        out.hitbox = 0;
        out.m_pEnt = world.entity();
    }

    out.fraction = result.fraction;
    out.endpos = vector(result.end);
    return true;
}

inline SendProp* find(SendTable* table, const char* name, unsigned depth = 0) {
    if (!table || depth > 12) return nullptr;
    for (int i = 0; i < table->GetNumProps(); ++i) {
        auto* p = table->GetProp(i);
        if (p->GetType() == DPT_Int && p->GetProxyFn() && !strcmp(p->GetName(), name))
            return p;
        if (p->GetType() == DPT_DataTable && p->GetOffset() == 0) {
            if (auto* sub = find(p->GetDataTable(), name, depth + 1)) return sub;
        }
    }
    return nullptr;
}

inline bool walkState(int type, int life, int water, int ground, int parent) {
    return type == MOVETYPE_WALK && life == LIFE_ALIVE && water == WL_NotInWater &&
           (parent == INVALID_NETWORKED_EHANDLE_VALUE || parent == 0) &&
           (ground == INVALID_NETWORKED_EHANDLE_VALUE || (ground & (MAX_EDICTS-1)) == 0);
}

inline bool playerSweep(const Ray_t& ray, unsigned mask, const ITraceFilter& filter, bool moved) {
    return !moved && !ray.m_IsRay && ray.m_IsSwept && !ray.m_pWorldAxisTransform &&
           (ray.m_Delta.x != 0 || ray.m_Delta.y != 0) &&
           (mask & ~(CONTENTS_TEAM1 | CONTENTS_TEAM2)) == MASK_PLAYERSOLID &&
           filter.GetTraceType() == TRACE_EVERYTHING;
}

inline bool currentHull(const Ray_t& ray, const Vector& mins, const Vector& maxs) {
    for (int i = 0; i < 3; ++i) {
        if (ray.m_Extents[i] != (maxs[i] - mins[i]) * .5f ||
            ray.m_StartOffset[i] != -(maxs[i] + mins[i]) * .5f) return false;
    }
    return true;
}

inline bool worldHit(const trace_t& tr, const CBaseEntity* world) {
    return !tr.allsolid && !tr.startsolid && tr.fraction >= 0 && tr.fraction < 1 &&
           world && tr.m_pEnt == world && tr.hitbox == 0 && !(tr.contents & CONTENTS_LADDER);
}

struct Properties {
    ServerClass* player = nullptr;
    SendProp *type = nullptr, *life = nullptr, *ground = nullptr, *parent = nullptr;
    SendProp* water = nullptr;

    bool bind(IServerGameDLL* game) {
        for (auto* c = game->GetAllServerClasses(); c; c = c->m_pNext) {
            if (strcmp(c->GetName(), "CCSPlayer")) continue;
            player = c;
            type = find(c->m_pTable, "movetype");
            life = find(c->m_pTable, "m_lifeState");
            ground = find(c->m_pTable, "m_hGroundEntity");
            parent = find(c->m_pTable, "moveparent");
            water = find(c->m_pTable, "m_nWaterLevel");
            return type && life && ground && parent && water &&
                   type->m_nBits == MOVETYPE_MAX_BITS && ground->m_nBits == NUM_NETWORKED_EHANDLE_BITS &&
                   parent->m_nBits == NUM_NETWORKED_EHANDLE_BITS;
        }
        return false;
    }
    bool walking(CBasePlayer* base, int index) const {
        auto value = [=](SendProp* p) {
            DVariant out;
            out.m_Int = -1;

            const auto* data = reinterpret_cast<const unsigned char*>(base) + p->GetOffset();
            p->GetProxyFn()(p, base, data, &out, 0, index);

            return out.m_Int;
        };
        return walkState(value(type), value(life), value(water), value(ground), value(parent));
    }
};

struct Interfaces {
    IEngineTrace* trace = nullptr;
    IGameMovement* movement = nullptr;
    IServerGameEnts* entities = nullptr;
    Properties props{};
    char detail[128]{};

    const char* resolve(CreateInterfaceFn engine, CreateInterfaceFn server) {
        if (!engine || !server) return "Missing game factories";
        trace = static_cast<IEngineTrace*>(engine(INTERFACEVERSION_ENGINETRACE_SERVER, nullptr));
        movement = static_cast<IGameMovement*>(server(INTERFACENAME_GAMEMOVEMENT, nullptr));
        entities = static_cast<IServerGameEnts*>(server(INTERFACEVERSION_SERVERGAMEENTS, nullptr));
        auto* game = static_cast<IServerGameDLL*>(server(INTERFACEVERSION_SERVERGAMEDLL, nullptr));
        if (!trace || !movement || !entities || !game) return "Missing Source 1 interface";

        const auto engineOwner = compat::identify(trace);
        const auto serverOwner = compat::identify(movement);
        const auto* profile = compat::lookup(engineOwner.id, serverOwner.id);

        if (!profile) {
            snprintf(detail, sizeof detail, "Unsupported build IDs: engine=%s server=%s",
                     engineOwner.id, serverOwner.id);
            return detail;
        }

        const struct { const char* name; const void* object; } gameInterfaces[] = {
            {INTERFACEVERSION_SERVERGAMEENTS, entities},
            {INTERFACEVERSION_SERVERGAMEDLL, game},
        };

        for (const auto& iface : gameInterfaces) {
            const auto owner = compat::identify(iface.object);
            if (strcmp(owner.id, profile->server)) {
                snprintf(detail, sizeof detail, "Unexpected build ID for %s: %s", iface.name, owner.id);
                return detail;
            }
        }

        if (!props.bind(game)) return "Missing CCSPlayer movement send properties";
        return nullptr;
    }
};
} // namespace sdk
