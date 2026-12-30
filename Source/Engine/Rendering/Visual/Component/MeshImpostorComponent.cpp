#include "pch.h"

#include "Engine/Rendering/Visual/Component/MeshImpostorComponent.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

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

    optional<float32> MeshImpostorComponent::findShownCount()
    {
        const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
        if ( pManager == nullptr || pManager->getComponentRegistry().getAll<MeshImpostorComponent>().empty() )
            return nullopt;
        uint32 count = 0;
        for ( const MeshImpostorComponent* pImpostor : pManager->getComponentRegistry().getAll<MeshImpostorComponent>() )
        {
            // 숨긴 메시(풀에서 대기하는 오브젝트)는 화면에 없다
            const MeshComponent* const pMesh = pImpostor->getOwner().getComponent<MeshComponent>();
            count += pImpostor->isShowingImpostor() && pMesh != nullptr && pMesh->isVisible() ? 1u : 0u;
        }
        return static_cast<float32>( count );
    }
} // namespace sw
