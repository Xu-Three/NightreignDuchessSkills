// 仅在有顶点法线和纹理坐标的私有副本上加一层角度衰减的薄边。
// 同一片的第二次绘制复用第一层的姿势缓存；不接触原角色或独立的第二套骨表。
namespace {
    RE::NiPointer<RE::BSShaderProperty> templateFx;
    bool prepareEdge(Geo *mesh) {
        if (!mesh) return false;
        auto &p = mesh->GetGeometryRuntimeData().shaderProperty;
        if (!p || std::string_view(Type(p.get())) != "BSEffectShaderProperty" || !p->material ||
            p->material->GetType() != RE::BSShaderMaterial::Type::kEffect || p->controllers)
            return false;
        templateFx = p;
        return true;
    }
    int border(Surface &face, RE::NiNode *holder) {
        auto *mesh = face.mesh.get();
        if (!templateFx || !mesh || mesh->parent || !holder || !holder->AsFadeNode()) return 1;
        auto &d = mesh->GetGeometryRuntimeData();
        auto desc = d.vertexDesc;
        using V = RE::BSGraphics::Vertex;
        if (!desc.HasFlag(V::VF_NORMAL) || !desc.HasFlag(V::VF_UV)) return 2;
        if (desc.HasFlag(V::VF_SKINNED) != !!d.skinInstance) return 3;
        RE::NiPointer<RE::NiObject> propClone{templateFx->Clone()};
        if (!propClone || propClone.get() == templateFx.get() ||
            std::string_view(Type(propClone.get())) != "BSEffectShaderProperty")
            return 4;
        auto *p = static_cast<RE::BSEffectShaderProperty *>(propClone.get());
        auto *src = templateFx->material;
        if (!src || !p->material || p->controllers) return 5;
        if (p->material == src) {
            auto *mat = src->Create();
            if (!mat || mat == src) return 6;
            mat->CopyMembers(src);
            p->SetMaterial(mat, true);
            if (mat != p->material) {
                mat->~BSShaderMaterial();
                RE::free(mat);
            }
        }
        if (!p->material || p->material == src || p->material->GetType() != RE::BSShaderMaterial::Type::kEffect)
            return 7;
        auto *edge = p->GetMaterial();
        if (!edge->sourceTexture) return 8;
        RE::NiPointer<RE::NiObject> other{mesh->Clone()};
        auto *body = other ? other->AsGeometry() : nullptr;
        if (!body || body == mesh || body->parent || body->controllers || body->collisionObject) return 9;
        auto &out = body->GetGeometryRuntimeData();
        // 在同一位置以正常深度测试绘制。不复制原来的法术、碰撞和阴影。
        body->SetUserData(nullptr);
        out.skinInstance = d.skinInstance;
        out.alphaProperty = d.alphaProperty;
        out.shaderProperty = RE::NiPointer<RE::BSShaderProperty>{p};
        p->fadeNode = holder->AsFadeNode();
        p->lastRenderPassState = INT_MAX;
        using F = RE::BSShaderProperty::EShaderPropertyFlag;
        p->flags.set(F::kFalloff, F::kZBufferTest);
        p->flags.reset(F::kVertexColors, F::kVertexAlpha, F::kCastShadows, F::kZBufferWrite, F::kReceiveShadows);
        if (d.skinInstance)
            p->flags.set(F::kSkinned);
        else
            p->flags.reset(F::kSkinned);
        edge->baseColor = RE::NiColorA{.78f, .86f, 1.f, 1.f};
        edge->baseColorScale = 1.12f;
        edge->falloffStartAngle = .94f;
        edge->falloffStopAngle = .05f;
        edge->falloffStartOpacity = .095f;
        edge->falloffStopOpacity = .88f;
        p->SetMaterialAlpha(0.f);
        holder->AttachChild(body, true);
        if (body->parent != holder) return 10;
        face.edge = RE::NiPointer<Geo>{body};
        return 0;
    }
}
