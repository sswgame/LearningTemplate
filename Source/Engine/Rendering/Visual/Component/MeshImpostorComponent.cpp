#include "pch.h"

#include "Engine/Rendering/Visual/Component/MeshImpostorComponent.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    MeshImpostorComponent::MeshImpostorComponent( GameObject& owner )
        : Component{ owner }
        , _bShowingImpostor{ SW_FALSE }
    {
    }

    SpawnStateReset MeshImpostorComponent::resetToSpawnState()
    {
        MeshComponent* const pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setDrawProxy( MeshComponent::DrawProxy{} );
        _tint             = float4{ 1.0f, 1.0f, 1.0f, 1.0f };
        _bShowingImpostor = SW_FALSE;
        return SpawnStateReset::Reset;
    }
} // namespace sw
