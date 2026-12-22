#include "pch.h"

#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    void MeshSectionComponent::resolveRenderAssets()
    {
        resolveMaterialAsset();
        followSourceMesh();
    }

    MeshComponent* MeshSectionComponent::findSourceMeshComponent() const
    {
        const GameObject* pOwner = getOwner();
        if ( pOwner == nullptr )
            return nullptr;
        MeshComponent* pSource = nullptr;
        pOwner->forEachComponentOfType<MeshComponent>( [&pSource]( MeshComponent* pMesh )
        {
            const bool bSection = castTo<MeshSectionComponent>( pMesh ) != nullptr;
            if ( pSource == nullptr && bSection == false )
                pSource = pMesh;
        } );
        return pSource;
    }

    uint32 MeshSectionComponent::getSkinSlot() const
    {
        const MeshComponent* pSource = findSourceMeshComponent();
        return pSource != nullptr ? pSource->getSkinSlot() : constant::invalid_index::kUint32;
    }

    float32 MeshSectionComponent::getBoundsRadius() const
    {
        const MeshComponent* pSource = findSourceMeshComponent();
        return pSource != nullptr ? pSource->getBoundsRadius() : MeshComponent::getBoundsRadius();
    }

    void MeshSectionComponent::followSourceMesh()
    {
        const MeshComponent* pSource = findSourceMeshComponent();
        if ( pSource == nullptr )
        {
            if ( getOwner() != nullptr )
                SW_LOG_ERROR_ID( "MeshSectionComponent.MeshSectionNoMain", "Mesh section '%#' has no main mesh component on its object - it draws nothing", getSectionName().c_str() );
            assignMeshWithoutFollowers( nullptr );
            return;
        }
        assignMeshWithoutFollowers( pSource->getMesh() );
        setLODIndex( pSource->getLODIndex() ); // 메시를 새로 빌리면 단계가 0 으로 돌아간다. 주 메시가 이미 고른 단계를 받는다
    }
} // namespace sw
