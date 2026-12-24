#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthObserverComponent.h"

namespace sw
{
    void LawWitnessComponent::collect( const GameObjectManager& manager, vector<LawWitness>& outListWitness )
    {
        outListWitness.clear();
        for ( const LawWitnessComponent* pWitness : manager.getComponentRegistry().getAll<LawWitnessComponent>() )
        {
            const GameObject&               owner      = pWitness->getOwner();
            const SceneComponent*           pScene     = pWitness->findOwnerScene();
            const bool                      bCannotSee = pScene == nullptr || owner.isActiveInHierarchy() == false || owner.getTags().hasTag( TargetFilter::getDeadTag(), TagMatch::Exact );
            const StealthObserverComponent* pObserver  = owner.getComponent<StealthObserverComponent>();
            const bool                      bBlinded   = pObserver != nullptr && pObserver->isDisabled();
            if ( bCannotSee || bBlinded )
                continue; // 쓰러졌거나 무력화된 목격자는 보지도 신고하지도 못한다
            LawWitness witness;
            witness._id       = owner.getObjectID();
            witness._position = pScene->getWorldPosition();
            witness._forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
            witness._bLawman  = pWitness->_bLawman ? SW_TRUE : SW_FALSE;
            outListWitness.push_back( witness );
        }
        VectorUtil::sort( outListWitness, []( const LawWitness& lhs, const LawWitness& rhs )
        { return lhs._id < rhs._id; } );
    }
} // namespace sw
