#include "StageCloud.h"
#include "StageNodes.h"
#include <fstream>

// 每次施放一棵独立的转向面片树。出生时记录挂点，之后在世界坐标中漂移。
namespace StageCloud
{
    namespace
    {
        constexpr std::uint32_t slots = 93;
        struct Event
        {
            std::uint32_t slot, joint, phase, start, count;
            float delay, life;
        };
        struct Sample { float x, y, z, size, spin; };
        struct Origin
        {
            RE::NiPoint3 world{};
            RE::NiMatrix3 basis{};
            float scale{};
        };
        static_assert(sizeof(Event) == 28 && sizeof(Sample) == 20);
        std::vector<Event> events;
        std::vector<Sample> keys;
        std::array<Origin, 192> origins{};
        RE::NiPointer<RE::NiNode> root;
        std::array<RE::NiPointer<RE::NiNode>, slots> sprites{};
        std::array<RE::NiPointer<RE::NiAVObject>, slots> quads{};
        std::array<RE::NiPointer<RE::NiAVObject>, 3> joints{};
        std::array<RE::NiPoint3, 3> last{};
        float begin = -1, end = -1, prior = -1;
        bool failed = false;

        bool Read()
        {
            if (!events.empty()) return true;
            std::ifstream input("Data\\SKSE\\Plugins\\NRDuchess\\FinaleCloud.bin", std::ios::binary);
            std::uint32_t h[4]{};
            if (!input.read(reinterpret_cast<char*>(h), sizeof(h)) || h[0] != 0x3143444E ||
                h[1] != slots || !h[2] || h[2] > origins.size() || !h[3] || h[3] > 30000) return false;
            std::vector<Event> e(h[2]);
            std::vector<Sample> s(h[3]);
            if (!input.read(reinterpret_cast<char*>(e.data()), e.size() * sizeof(Event)) ||
                !input.read(reinterpret_cast<char*>(s.data()), s.size() * sizeof(Sample)) ||
                input.peek() != std::char_traits<char>::eof()) return false;
            for (const auto& r : e) {
                if (r.slot >= slots || r.joint >= joints.size() || r.phase > 2 || r.start >= s.size() ||
                    r.count < 2 || r.count > s.size() - r.start || !(r.delay >= 0 && r.delay <= 16) ||
                    !(r.life > 0 && r.life <= 7)) return false;
            }
            for (const auto& k : s)
                if (!(std::abs(k.x) < 1800 && std::abs(k.y) < 1800 && std::abs(k.z) < 1800 &&
                    k.size >= 0 && k.size < 500 && std::abs(k.spin) < 100)) return false;
            events.swap(e);
            keys.swap(s);
            return true;
        }

        void Unbind()
        {
            if (root) root->SetAppCulled(true);
            sprites = {};
            quads = {};
            joints = {};
            if (root) StageNodes::Detach(root);
            root = {};
            prior = -1;
            for (auto& o : origins) o.scale = 0;
        }

        bool Bind(RE::NiNode* parent)
        {
            if (!Read()) return false;
            root = StageNodes::Load("NRDuchess\\Cloud\\Finale.nif");
            if (!root) return false;
            root->SetAppCulled(true);
            auto& nodes = root->GetChildren();
            if (nodes.size() != slots || nodes.capacity() < slots) return false;
            for (std::uint32_t i = 0; i < slots; ++i) {
                auto* child = nodes[i] ? nodes[i]->AsNode() : nullptr;
                if (!child || child->parent != root.get() || !child->name.c_str() ||
                    std::string("NRDC_") + std::to_string(i) != child->name.c_str()) return false;
                auto& shapes = child->GetChildren();
                if (shapes.size() != 1 || shapes.capacity() < 1 || !shapes[0] ||
                    shapes[0]->parent != child) return false;
                sprites[i].reset(child);
                quads[i].reset(shapes[0].get());
                child->SetAppCulled(true);
            }
            constexpr const char* names[]{ "NPC R Hand [RHnd]", "NPC L Hand [LHnd]", "NPC Spine [Spn0]" };
            for (unsigned i = 0; i < joints.size(); ++i) {
                joints[i].reset(parent->GetObjectByName(RE::BSFixedString(names[i])));
                if (!joints[i]) return false;
            }
            return StageNodes::Attach(parent, root.get());
        }
    }

    void Reset()
    {
        Unbind();
        begin = end = -1;
        failed = false;
    }

    bool Tick(RE::Actor* player, float elapsed, float veilRemaining)
    {
        if (failed || !std::isfinite(elapsed) || elapsed < 0) return false;
        if (veilRemaining > 0 && begin < 0) begin = elapsed;
        if (begin >= 0 && veilRemaining <= 0 && end < 0) end = elapsed;
        auto* tree = player ? player->Get3D(false) : nullptr;
        auto* parent = tree ? tree->AsNode() : nullptr;
        if (root && (!parent || root->parent != parent)) Unbind();
        if (!parent) return false;
        if (!root && !Bind(parent)) {
            logger::warn("[落幕] 粒子数据、模型或挂点不可用，本发停用粒子");
            Unbind();
            failed = true;
            return false;
        }
        const auto& world = parent->world;
        if (!(world.scale > .001f && world.scale < 20.f)) {
            root->SetAppCulled(true);
            return false;
        }
        RE::NiMatrix3 inv{};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) inv.entry[i][j] = world.rotate.entry[j][i];
        std::array<bool, slots> visible{};
        bool any = false;
        for (std::size_t i = 0; i < events.size(); ++i) {
            const auto& e = events[i];
            const float t0 = e.phase == 0 ? 0.f : e.phase == 1 ? begin : end;
            if (t0 < 0 || (e.phase != 2 && end >= 0)) continue;
            const float age = elapsed - (t0 + e.delay);
            if (age < 0 || age >= e.life) continue;
            auto& o = origins[i];
            if (!o.scale) {
                auto now = joints[e.joint]->world.translate;
                if (prior >= 0 && elapsed > prior && elapsed - prior < .2f) {
                    const float frac = (std::min)(1.f, age / (elapsed - prior));
                    now += (last[e.joint] - now) * frac;
                } else if (age > .2f) continue; // 换模后不把旧粒子补到新挂点。
                o.world = now;
                o.basis = world.rotate;
                o.scale = world.scale;
            }
            const auto j = (std::min)(static_cast<unsigned>(age * 20.f), e.count - 2);
            const auto& a = keys[e.start + j];
            const auto& b = keys[e.start + j + 1];
            const float dt = (std::min)(.05f, e.life - static_cast<float>(j) * .05f);
            const float u = dt > 0 ? std::clamp((age - static_cast<float>(j) * .05f) / dt, 0.f, 1.f) : 1.f;
            const auto mix = [u](float x, float y) { return x + (y - x) * u; };
            const float size = mix(a.size,b.size);
            if (size < .04f) continue;
            const RE::NiPoint3 delta{ mix(a.x,b.x), mix(a.y,b.y), mix(a.z,b.z) };
            const auto point = o.world + (o.basis * delta) * o.scale;
            auto& sprite = sprites[e.slot]->local;
            sprite.translate = inv * (point - world.translate) / world.scale;
            sprite.scale = size * o.scale / world.scale;
            const float theta = mix(a.spin,b.spin);
            auto& r = quads[e.slot]->local.rotate.entry;
            r[0][0] = r[1][1] = std::cos(theta);
            r[1][0] = std::sin(theta);
            r[0][1] = -r[1][0];
            any = visible[e.slot] = true;
        }
        for (unsigned i = 0; i < slots; ++i) sprites[i]->SetAppCulled(!visible[i]);
        for (unsigned i = 0; i < joints.size(); ++i) last[i] = joints[i]->world.translate;
        root->SetAppCulled(!any);
        StageNodes::Update(root.get());
        prior = elapsed;
        return true;
    }
}
