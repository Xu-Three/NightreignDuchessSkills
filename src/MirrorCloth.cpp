#include "pch.h"
#include "Mirror.h"
#include <cstring>

// 不调用求解器，仅读取上一绘制帧已经交给蒙皮的结果。读不到时继续用普通骨架。
// 实测用通用任务队列直接读节点时，布料常已随新一轮骨架更新回到绑定姿势。
namespace Mirror {
    namespace {
        // SE 1.5.97 现有 NiSkinInstance 的三个四元寄存器。平移量在每行末列。
        struct Matrix {
            float row[3][4];
        };
        static_assert(sizeof(Matrix) == 48 && sizeof(CRITICAL_SECTION) == sizeof(REX::W32::CRITICAL_SECTION));
        bool snapshot(RE::NiSkinInstance &skin, unsigned count, Matrix *dest, std::uint32_t &frame) {
            auto *guard = reinterpret_cast<CRITICAL_SECTION *>(&skin.lock);
            if (!TryEnterCriticalSection(guard)) return false;
            const bool ready = skin.boneMatrices && skin.numMatrices == count && skin.numRegisters == 3 &&
                               skin.allocatedSize == count * sizeof(Matrix);
            if (ready) {
                std::memcpy(dest, skin.boneMatrices, count * sizeof(Matrix));
                frame = skin.frameID;
            }
            LeaveCriticalSection(guard);
            return ready;
        }

        // 蒙皮矩阵是上一绘制姿势乘以绑定矩阵。两者可能有缩放，不能直接把前三列当旋转。
        bool unpack(const Matrix &mat, const Transform &bind, Transform &out) {
            if (!Good(bind)) return false;
            auto &r = mat.row;
            const float k = std::sqrt(r[0][0] * r[0][0] + r[0][1] * r[0][1] + r[0][2] * r[0][2]);
            if (!(k > .001f && k < 100.f)) return false;
            Transform m{};
            m.scale = k;
            m.translate = Vec{r[0][3], r[1][3], r[2][3]};
            for (unsigned i = 0; i < 3; ++i) {
                for (unsigned j = 0; j < 3; ++j) m.rotate.entry[i][j] = r[i][j] / k;
            }
            if (!Good(m)) return false;
            for (unsigned i = 0; i < 3; ++i) {
                for (unsigned j = 0; j <= i; ++j) {
                    float dot{};
                    for (unsigned n = 0; n < 3; ++n) dot += m.rotate.entry[i][n] * m.rotate.entry[j][n];
                    if (!(std::abs(dot - (i == j ? 1.f : 0.f)) < .008f)) return false;
                }
            }
            out = m * bind.Invert();
            return Good(out);
        }
    }

    void DetectCloth(Item &part, RE::NiSkinInstance &skin) {
        if (!skin.skinData->boneData || !skin.bones) return;
        unsigned anchor = part.count;
        for (unsigned j = 0; j < part.count; ++j) {
            auto *node = skin.bones[j];
            if (!node || skin.boneWorldTransforms[j] != &node->world || !node->name.c_str()) continue;
            std::string_view name(node->name.c_str());
            if (name.starts_with("hdtSSEPhysics_AutoRename_")) {
                part.cloth.push_back(static_cast<std::uint16_t>(j));
            } else if (name == "NPC Pelvis [Pelv]" || (anchor == part.count && name.starts_with("NPC "))) {
                anchor = j;
            }
        }
        if (anchor == part.count)
            part.cloth.clear();
        else
            part.anchor = static_cast<std::uint16_t>(anchor);
    }

    void ApplyCloth(Item &part, RE::NiSkinInstance &skin, Frame &pose) {
        if (part.cloth.empty() || part.count > maxBones || !skin.skinData->boneData) return;
        std::array<Matrix, maxBones> raw;
        std::uint32_t stamp{};
        if (!snapshot(skin, part.count, raw.data(), stamp)) return;
        if (!part.hasMatrix || part.drawFrame != stamp) {
            part.drawFrame = stamp;
            part.readAt = pose.time;
            part.hasMatrix = true;
        } else if (pose.time - part.readAt > .15)
            return;

        // 以前一次实际绘制的躯干对准当前记录。回放仍处于命中坐标，避免追着现在的本尊走。
        auto recover = [&](unsigned j, Transform &dest) {
            return unpack(raw[j], skin.skinData->GetBoneDataSkinToBone(j), dest);
        };
        Transform old{};
        if (!recover(part.anchor, old)) return;
        auto &current = pose.joints[part.indices[part.anchor]];
        if ((old.translate - current.translate).SqrLength() > 62500.f ||
            std::abs(old.scale / current.scale - 1.f) > .04f)
            return;
        auto fix = current * old.Invert();
        if (!Good(fix)) return;

        // 任一变换无效就保留这一整件的常规骨架，避免只改到一半。
        std::vector<Transform> values;
        values.reserve(part.cloth.size());
        for (auto j : part.cloth) {
            Transform tmp{};
            if (!recover(j, tmp)) return;
            auto value = fix * tmp;
            const auto &regular = pose.joints[part.indices[j]];
            if (!Good(value) || std::abs(value.scale / regular.scale - 1.f) > .04f ||
                (regular.translate - value.translate).SqrLength() > 62500.f)
                return;
            values.push_back(value);
        }
        for (size_t j = 0; j < values.size(); ++j) pose.joints[part.indices[part.cloth[j]]] = values[j];
        pose.clothBones += static_cast<unsigned>(values.size());
    }
}
