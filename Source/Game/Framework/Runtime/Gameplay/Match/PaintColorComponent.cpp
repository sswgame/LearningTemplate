#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/PaintColorComponent.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    PaintColorComponent::PaintColorComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void PaintColorComponent::applyColor()
    {
        MeshComponent* const    pMesh     = getOwner().getComponent<MeshComponent>();
        MaterialInstance* const pInstance = pMesh != nullptr ? pMesh->getOrCreateMaterialInstance() : nullptr;
        // 같은 값이면 인스턴스가 다시 올리지 않는다.
        if ( pInstance != nullptr )
            pInstance->setVectorParameter( hashed_string( "_baseColor" ), float4{ _color._x, _color._y, _color._z, 1.0f } );
    }
} // namespace sw
