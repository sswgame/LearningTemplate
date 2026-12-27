#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternInteractionComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternCarcassComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/DamageMarkComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"

#include <algorithm>

namespace sw
{
    WesternInteraction WesternInteractionComponent::makeInteraction( const float3& position ) const
    {
        WesternInteraction deed;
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

    hashed_string WesternInteractionComponent::findKindID() const
    {
        switch ( _kind )
        {
            case WesternInteractionKind::Crime:
                return _crime.key();
            case WesternInteractionKind::HonorAction:
            case WesternInteractionKind::SilenceWitness:
                return _honorAction.key();
            case WesternInteractionKind::Hunt:
                return _animal.key();
            case WesternInteractionKind::Eat:
                return _food.key();
            case WesternInteractionKind::ChangeClothes:
                return _clothing.key();
            case WesternInteractionKind::Skin:
            case WesternInteractionKind::SellPelts:
            case WesternInteractionKind::SellCarcasses:
            case WesternInteractionKind::PayBounty:
            case WesternInteractionKind::Surrender:
            case WesternInteractionKind::ServeSentence:
            case WesternInteractionKind::PayBail:
            case WesternInteractionKind::Escape:
            case WesternInteractionKind::ReturnGoods:
            case WesternInteractionKind::Checkout:
            case WesternInteractionKind::Cargo:
            case WesternInteractionKind::CleanWeapon:
                return hashed_string{};
            case WesternInteractionKind::BuyProperty:
                return _business.key();
            case WesternInteractionKind::PickGoods:
                return _goods.key();
        }
        return hashed_string{}; // 열거자는 위가 전부다(covered-switch) — 닿지 않는다
    }

    void WesternInteractionComponent::markUsed()
    {
        ++_useCount;
        GameObject&          owner  = getOwner();
        DamageMarkComponent* pTrace = owner.getComponent<DamageMarkComponent>();
        if ( pTrace != nullptr )
            pTrace->leaveMark();
        if ( _bHideWhenUsed )
            owner.setActive( false );
    }

    void WesternInteractionComponent::restore()
    {
        _restoredCount = _useCount;
        getOwner().setActive( true );
    }

    void WesternInteractionComponent::takeByPredator()
    {
        --_restoredCount; // 쓴 횟수(사냥 수)를 늘리지 않고 `canUse` 를 끈다. `restore` 가 되돌린다
        if ( _bHideWhenUsed )
            getOwner().setActive( false );
    }

    bool WesternInteractionComponent::perform( GameObjectManager& manager, WesternOutlaw& outlaw, WesternStore* pStore )
    {
        vector<LawWitness> listWitness;
        LawWitnessComponent::collect( manager, listWitness );
        const WesternInteraction deed = makeInteraction( getOwner().getPrimarySceneComponent()->getWorldPosition() );
        if ( outlaw.performInteraction( deed, listWitness, pStore ) == false )
            return false;
        // 사체를 들어 옮기는 규칙이면 잡은 사체가 이 자리의 몸에 눕는다. 몸이 있는지는 판을 열 때 디렉터가 보았다.
        const optional<WesternCarcass> dropped     = outlaw.takeDroppedCarcass();
        GameObject* const              pBodyObject = dropped.has_value() ? manager.resolveGameObject( _carcassBody ) : nullptr;
        WesternCarcassComponent* const pBody       = pBodyObject != nullptr ? pBodyObject->getComponent<WesternCarcassComponent>() : nullptr;
        if ( pBody != nullptr )
            pBody->place( *dropped );
        else if ( dropped.has_value() )
            SW_LOG_ERROR_ID( "WesternDeed.CarcassBodyMissing", "[Western] 사냥 자리 '%#' 에 사체 몸(_carcassBody)이 없다 - 잡은 사체를 잃었다", getOwner().getName().c_str() );
        markUsed();
        return true;
    }

    const WesternCarcassComponent* WesternInteractionComponent::findCarcassBody( const GameObjectManager& manager ) const
    {
        const GameObject* const pBodyObject = manager.resolveGameObject( _carcassBody );
        return pBodyObject != nullptr ? pBodyObject->getComponent<WesternCarcassComponent>() : nullptr;
    }

    int32 WesternInteractionComponent::countUses( const GameObjectManager& manager, WesternInteractionKind kind )
    {
        int32 uses = 0;
        for ( const WesternInteractionComponent* pDeed : manager.getComponentRegistry().getAll<WesternInteractionComponent>() )
        {
            if ( pDeed->_kind == kind )
                uses += pDeed->_useCount;
        }
        return uses;
    }

    WesternInteractionComponent* WesternInteractionComponent::useNearest( GameObjectManager& manager, const float3& position, WesternOutlaw& outlaw, WesternStore* pStore, bool bSkipCargo )
    {
        WesternInteractionComponent* pPicked = findNearest( manager, position, false, bSkipCargo, vector<uint64>{} );
        return pPicked != nullptr && pPicked->perform( manager, outlaw, pStore ) ? pPicked : nullptr;
    }

    const WesternInteractionComponent* WesternInteractionComponent::findFirst( const GameObjectManager& manager, WesternInteractionKind kind )
    {
        for ( const WesternInteractionComponent* pDeed : manager.getComponentRegistry().getAll<WesternInteractionComponent>() )
        {
            if ( pDeed->_kind == kind )
                return pDeed;
        }
        return nullptr;
    }

    WesternInteractionComponent* WesternInteractionComponent::markNearest( GameObjectManager& manager, const float3& position, WesternSurvival& inoutSurvival )
    {
        WesternInteractionComponent* pPicked = findNearest( manager, position, true, true, inoutSurvival.getMarks() );
        const bool                   bMarked = pPicked != nullptr && inoutSurvival.markTarget( pPicked->getOwner().getObjectID() );
        return bMarked ? pPicked : nullptr;
    }

    void WesternInteractionComponent::fireMarked( GameObjectManager& manager, const vector<uint64>& listMark, WesternOutlaw& outlaw, vector<const WesternInteractionComponent*>& outListUsed )
    {
        // 행하면 오브젝트가 꺼질 수 있어(`_bHideWhenUsed`) 등록부를 도는 중에 행하지 않고 표시한 차례로 먼저 모은다.
        vector<WesternInteractionComponent*> listTarget;
        for ( const uint64 targetID : listMark )
        {
            for ( WesternInteractionComponent* pDeed : manager.getComponentRegistry().getAll<WesternInteractionComponent>() )
            {
                const GameObject& owner  = pDeed->getOwner();
                const bool        bMatch = owner.getObjectID() == targetID && owner.getPrimarySceneComponent() != nullptr;
                if ( bMatch )
                    listTarget.push_back( pDeed );
            }
        }
        for ( WesternInteractionComponent* pDeed : listTarget )
        {
            if ( pDeed->canUse() && pDeed->perform( manager, outlaw, nullptr ) )
                outListUsed.push_back( pDeed );
        }
    }

    WesternInteractionComponent* WesternInteractionComponent::findNearest( GameObjectManager& manager, const float3& position, bool bHuntOnly, bool bSkipCargo, const vector<uint64>& listSkipID )
    {
        NearestReachPicker<WesternInteractionComponent> picker;
        for ( WesternInteractionComponent* pDeed : manager.getComponentRegistry().getAll<WesternInteractionComponent>() )
        {
            const GameObject&     owner  = pDeed->getOwner();
            const SceneComponent* pScene = owner.isActiveInHierarchy() ? owner.getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr || pDeed->canUse() == false )
                continue;
            const bool                 bSkipped      = bHuntOnly && ( pDeed->_kind != WesternInteractionKind::Hunt || VectorUtil::contains( listSkipID, owner.getObjectID() ) );
            const bool                 bCargoSkipped = bSkipCargo && pDeed->_kind == WesternInteractionKind::Cargo;
            const DamageMarkComponent* pTrace        = owner.getComponent<DamageMarkComponent>();
            const bool                 bBroken       = pTrace != nullptr && pTrace->isActive(); // 흔적이 남은 것은 다시 부술 수 없다
            const bool                 bFiltered     = bSkipped || bCargoSkipped;
            if ( bFiltered || bBroken )
                continue;
            picker.add( *pDeed, pScene->getWorldPosition(), owner.getObjectID(), pDeed->_reach );
        }
        return picker.pick( position );
    }
} // namespace sw
