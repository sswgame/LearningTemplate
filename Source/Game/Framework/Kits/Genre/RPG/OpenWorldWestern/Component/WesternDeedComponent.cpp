#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternDeedComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"

#include <algorithm>

namespace sw
{
    void WesternWitnessComponent::collect( const GameObjectManager& manager, vector<WesternWitness>& outListWitness )
    {
        outListWitness.clear();
        for ( const WesternWitnessComponent* pWitness : manager.getComponentRegistry().getAll<WesternWitnessComponent>() )
        {
            const GameObject*     pOwner     = pWitness->getOwner();
            const SceneComponent* pScene     = pWitness->findOwnerScene();
            const bool            bCannotSee = pScene == nullptr || pOwner->isActiveInHierarchy() == false || pOwner->getTags().hasTag( TargetFilter::getDeadTag(), TagMatch::Exact );
            if ( bCannotSee )
                continue; // 쓰러진 목격자는 보지도 신고하지도 못한다
            WesternWitness witness;
            witness._id       = pOwner->getObjectID();
            witness._position = pScene->getWorldPosition();
            witness._forward  = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() );
            witness._bLawman  = pWitness->_bLawman ? SW_TRUE : SW_FALSE;
            outListWitness.push_back( witness );
        }
        VectorUtil::sort( outListWitness, []( const WesternWitness& lhs, const WesternWitness& rhs )
        { return lhs._id < rhs._id; } );
    }

    WesternDeed WesternDeedComponent::makeDeed( const float3& position ) const
    {
        WesternDeed deed;
        deed._kind     = _kind;
        deed._id       = findKindID();
        deed._weapon   = _weapon.key();
        deed._zone     = _zone.key();
        deed._hitCount = _hitCount;
        deed._position = position;
        deed._targetID = getOwner()->getObjectID(); // 입막음은 이 자리의 주인(목격자 컴포넌트를 함께 둔 사람)을 겨눈다
        return deed;
    }

    hashed_string WesternDeedComponent::findKindID() const
    {
        switch ( _kind )
        {
            case WesternDeedKind::Crime:
                return _crime.key();
            case WesternDeedKind::HonorAction:
            case WesternDeedKind::SilenceWitness:
                return _honorAction.key();
            case WesternDeedKind::Hunt:
                return _animal.key();
            case WesternDeedKind::Eat:
                return _food.key();
            case WesternDeedKind::ChangeClothes:
                return _clothing.key();
            case WesternDeedKind::Skin:
            case WesternDeedKind::SellPelts:
            case WesternDeedKind::SellCarcasses:
            case WesternDeedKind::PayBounty:
                return hashed_string{};
        }
        return hashed_string{}; // 열거자는 위가 전부다(covered-switch) — 닿지 않는다
    }

    void WesternDeedComponent::markUsed()
    {
        ++_useCount;
        GameObject* pOwner = getOwner();
        if ( _bHideWhenUsed && pOwner != nullptr )
            pOwner->setActive( false );
    }

    float3 WesternDeedComponent::findDeedPosition() const
    {
        return getOwner()->getPrimarySceneComponent()->getWorldPosition();
    }

    bool WesternDeedComponent::perform( GameObjectManager& manager, WesternOutlaw& outlaw )
    {
        vector<WesternWitness> listWitness;
        WesternWitnessComponent::collect( manager, listWitness );
        if ( outlaw.commitDeed( makeDeed( findDeedPosition() ), listWitness ) == false )
            return false;
        markUsed();
        return true;
    }

    int32 WesternDeedComponent::countUses( const GameObjectManager& manager, WesternDeedKind kind )
    {
        int32 uses = 0;
        for ( const WesternDeedComponent* pDeed : manager.getComponentRegistry().getAll<WesternDeedComponent>() )
        {
            if ( pDeed->_kind == kind )
                uses += pDeed->_useCount;
        }
        return uses;
    }

    WesternDeedComponent* WesternDeedComponent::useNearest( GameObjectManager& manager, const float3& position, WesternOutlaw& outlaw )
    {
        WesternDeedComponent* pPicked = findNearest( manager, position, false, vector<uint64>{} );
        return pPicked != nullptr && pPicked->perform( manager, outlaw ) ? pPicked : nullptr;
    }

    WesternDeedComponent* WesternDeedComponent::markNearest( GameObjectManager& manager, const float3& position, WesternSurvival& inoutSurvival )
    {
        WesternDeedComponent* pPicked = findNearest( manager, position, true, inoutSurvival.getMarks() );
        const bool            bMarked = pPicked != nullptr && inoutSurvival.markTarget( pPicked->getOwner()->getObjectID() );
        return bMarked ? pPicked : nullptr;
    }

    void WesternDeedComponent::fireMarked( GameObjectManager& manager, const vector<uint64>& listMark, WesternOutlaw& outlaw, vector<const WesternDeedComponent*>& outListUsed )
    {
        // 행하면 오브젝트가 꺼질 수 있어(`_bHideWhenUsed`) 등록부를 도는 중에 행하지 않고 표시한 차례로 먼저 모은다.
        vector<WesternDeedComponent*> listTarget;
        for ( const uint64 targetID : listMark )
        {
            for ( WesternDeedComponent* pDeed : manager.getComponentRegistry().getAll<WesternDeedComponent>() )
            {
                const GameObject* pOwner = pDeed->getOwner();
                const bool        bMatch = pOwner != nullptr && pOwner->getObjectID() == targetID && pOwner->getPrimarySceneComponent() != nullptr;
                if ( bMatch )
                    listTarget.push_back( pDeed );
            }
        }
        for ( WesternDeedComponent* pDeed : listTarget )
        {
            if ( pDeed->canUse() && pDeed->perform( manager, outlaw ) )
                outListUsed.push_back( pDeed );
        }
    }

    WesternDeedComponent* WesternDeedComponent::findNearest( GameObjectManager& manager, const float3& position, bool bHuntOnly, const vector<uint64>& listSkipID )
    {
        vector<WesternDeedComponent*> listDeed;
        for ( WesternDeedComponent* pDeed : manager.getComponentRegistry().getAll<WesternDeedComponent>() )
        {
            const GameObject* pOwner  = pDeed->getOwner();
            const bool        bPlaced = pOwner != nullptr && pOwner->isActiveInHierarchy() && pOwner->getPrimarySceneComponent() != nullptr;
            if ( bPlaced == false || pDeed->canUse() == false )
                continue;
            const bool bSkipped = bHuntOnly && ( pDeed->_kind != WesternDeedKind::Hunt || VectorUtil::contains( listSkipID, pOwner->getObjectID() ) );
            if ( bSkipped == false )
                listDeed.push_back( pDeed );
        }
        // 방문 순서를 약속하지 않으므로 같은 거리의 자리를 id 로 정해 둔다.
        VectorUtil::sort( listDeed, []( const WesternDeedComponent* pLeft, const WesternDeedComponent* pRight )
        { return pLeft->getOwner()->getObjectID() < pRight->getOwner()->getObjectID(); } );
        vector<InteractionCandidate> listCandidate;
        listCandidate.reserve( listDeed.size() );
        for ( const WesternDeedComponent* pDeed : listDeed )
        {
            InteractionCandidate candidate;
            candidate._position             = pDeed->getOwner()->getPrimarySceneComponent()->getWorldPosition();
            candidate._objectID             = pDeed->getOwner()->getObjectID();
            candidate._maxDistance          = pDeed->_reach;
            candidate._bRequiresLineOfSight = SW_FALSE;
            listCandidate.push_back( candidate );
        }
        InteractionView viewer;
        viewer._position           = position;
        const optional<int32> pick = InteractionView::selectBest( viewer, listCandidate, nullptr );
        return pick.has_value() ? listDeed[static_cast<size_t>( *pick )] : nullptr;
    }
} // namespace sw
