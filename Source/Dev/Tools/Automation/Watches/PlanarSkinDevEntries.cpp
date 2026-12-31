#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/Animation/Component/PlanarSkinComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct PlanarSkinDevEntries @brief 2D 골격 메시의 감시 값입니다. */
    REFLECT()
    struct PlanarSkinDevEntries final : DevEntryExtension<PlanarSkinDevEntries, PlanarSkinComponent>
    {
        REFLECT_BODY();

        /** @brief 사슬 끝 본이 쉬는 자세에서 좌우로 벗어난 거리입니다. 흔들리지 않으면 0 입니다. */
        FUNCTION( Watch = "PlanarSkin.TipOffsetX", Tooltip = "Sideways offset of the chain's last bone from its rest position" )
        float32 computeTipOffsetX() const
        {
            const SkeletalMeshComponent* const pMesh = getTarget().getOwner().getComponent<SkeletalMeshComponent>();
            if ( pMesh == nullptr || pMesh->getModelSpaceTransforms().empty() )
                return 0.0f;
            return pMesh->getModelSpaceTransforms().back().getTranslation()._x;
        }
    };
} // namespace sw

#include "PlanarSkinDevEntries.cpp.gen.inl"
