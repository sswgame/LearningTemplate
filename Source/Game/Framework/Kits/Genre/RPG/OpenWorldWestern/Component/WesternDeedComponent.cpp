#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternDeedComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/TraceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"

#include <algorithm>

namespace sw
{
    WesternDeed WesternDeedComponent::makeDeed( const float3& position ) const
    {
        WesternDeed deed;
        deed._kind     = _kind;
        deed._id       = findKindID();
        deed._weapon   = _weapon.key();
        deed._zone     = _zone.key();
        deed._hitCount = _hitCount;
        deed._bAlarm   = _bAlarm ? SW_TRUE : SW_FALSE;
        deed._position = position;
        deed._targetID = getOwner().getObjectID(); // 입막음은 이 자리의 주인(목격자 컴포넌트를 함께 둔 사람)을 겨눈다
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
            case WesternDeedKind::Surrender:
            case WesternDeedKind::ServeSentence:
            case WesternDeedKind::PayBail:
            case WesternDeedKind::Escape:
            case WesternDeedKind::ReturnGoods:
            case WesternDeedKind::Checkout:
            case WesternDeedKind::Cargo:
            case WesternDeedKind::CleanWeapon:
                return hashed_string{};
            case WesternDeedKind::BuyProperty:
                return _business.key();
            case WesternDeedKind::PickGoods:
                return _goods.key();
        }
        return hashed_string{}; // 열거자는 위가 전부다(covered-switch) — 닿지 않는다
    }

    void WesternDeedComponent::markUsed()
    {
        ++_useCount;
        GameObject&     owner  = getOwner();
        TraceComponent* pTrace = owner.getComponent<TraceComponent>();
        if ( pTrace != nullptr )
            pTrace->leaveTrace();
        if ( _bHideWhenUsed )
            owner.setActive( false );
    }

    void WesternDeedComponent::restore()
    {
        _restoredCount = _useCount;
        getOwner().setActive( true );
    }

    void WesternDeedComponent::takeByPredator()
    {
        --_restoredCount; // 쓴 횟수(사냥 수)를 늘리지 않고 `canUse` 를 끈다. `restore` 가 되돌린다
        if ( _bHideWhenUsed )
            getOwner().setActive( false );
    }

    bool WesternDeedComponent::perform( GameObjectManager& manager, WesternOutlaw& outlaw, WesternStore* pStore )
    {
        vector<LawWitness> listWitness;
        LawWitnessComponent::collect( manager, listWitness );
        const WesternDeed deed = makeDeed( getOwner().getPrimarySceneComponent()->getWorldPosition() );
        if ( outlaw.commitDeed( deed, listWitness, pStore ) == false )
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

    WesternDeedComponent* WesternDeedComponent::useNearest( GameObjectManager& manager, const float3& position, WesternOutlaw& outlaw, WesternStore* pStore, bool bSkipCargo )
    {
        WesternDeedComponent* pPicked = findNearest( manager, position, false, bSkipCargo, vector<uint64>{} );
        return pPicked != nullptr && pPicked->perform( manager, outlaw, pStore ) ? pPicked : nullptr;
    }

    const WesternDeedComponent* WesternDeedComponent::findFirst( const GameObjectManager& manager, WesternDeedKind kind )
    {
        for ( const WesternDeedComponent* pDeed : manager.getComponentRegistry().getAll<WesternDeedComponent>() )
        {
            if ( pDeed->_kind == kind )
                return pDeed;
        }
        return nullptr;
    }

    WesternDeedComponent* WesternDeedComponent::markNearest( GameObjectManager& manager, const float3& position, WesternSurvival& inoutSurvival )
    {
        WesternDeedComponent* pPicked = findNearest( manager, position, true, true, inoutSurvival.getMarks() );
        const bool            bMarked = pPicked != nullptr && inoutSurvival.markTarget( pPicked->getOwner().getObjectID() );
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
                const GameObject& owner  = pDeed->getOwner();
                const bool        bMatch = owner.getObjectID() == targetID && owner.getPrimarySceneComponent() != nullptr;
                if ( bMatch )
                    listTarget.push_back( pDeed );
            }
        }
        for ( WesternDeedComponent* pDeed : listTarget )
        {
            if ( pDeed->canUse() && pDeed->perform( manager, outlaw, nullptr ) )
                outListUsed.push_back( pDeed );
        }
    }

    WesternDeedComponent* WesternDeedComponent::findNearest( GameObjectManager& manager, const float3& position, bool bHuntOnly, bool bSkipCargo, const vector<uint64>& listSkipID )
    {
        NearestReachPicker<WesternDeedComponent> picker;
        for ( WesternDeedComponent* pDeed : manager.getComponentRegistry().getAll<WesternDeedComponent>() )
        {
            const GameObject&     owner  = pDeed->getOwner();
            const SceneComponent* pScene = owner.isActiveInHierarchy() ? owner.getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr || pDeed->canUse() == false )
                continue;
            const bool            bSkipped      = bHuntOnly && ( pDeed->_kind != WesternDeedKind::Hunt || VectorUtil::contains( listSkipID, owner.getObjectID() ) );
            const bool            bCargoSkipped = bSkipCargo && pDeed->_kind == WesternDeedKind::Cargo;
            const TraceComponent* pTrace        = owner.getComponent<TraceComponent>();
            const bool            bBroken       = pTrace != nullptr && pTrace->isActive(); // 흔적이 남은 것은 다시 부술 수 없다
            const bool            bFiltered     = bSkipped || bCargoSkipped;
            if ( bFiltered || bBroken )
                continue;
            picker.add( *pDeed, pScene->getWorldPosition(), owner.getObjectID(), pDeed->_reach );
        }
        return picker.pick( position );
    }
} // namespace sw
