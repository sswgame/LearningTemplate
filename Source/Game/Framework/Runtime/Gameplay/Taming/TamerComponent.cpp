/**
 * @file TamerComponent.cpp
 * @brief 길들이는 쪽의 플레이어 입력입니다. 폰의 의도 버튼으로 곁의 생물을 길들이고 · 먹이고 · 명령하고 · 보관하고, 보관함에서 다시 부릅니다.
 */
#include "pch.h"

#include "Core/Algorithm/NearestTracker.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingRosterComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class TamerComponent
     * @brief 길들이는 쪽 폰 오브젝트에 붙습니다. PrePhysics 틱에서 폰의 의도만 읽고, 실행은 틱 뒤로 미룹니다(`MountInteractionComponent` 와 같은 꼴).
     * @details 대상은 클라이언트가 보내지 않습니다. 서버가 종의 `reach` 안에서 가장 가까운 것을 고르고(길들이기는 야생, 나머지는 자기 것), 판정도 서버가 합니다.
     *          접속한 클라이언트의 버튼은 의도로 서버의 폰에 닿으므로 RPC 가 없습니다. 보관 · 소환은 같은 오브젝트의 `TamingRosterComponent` 가 합니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Tamer", Tooltip = "Intent buttons to tame, feed, order, store and summon the nearest creature" )
    class TamerComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit TamerComponent( GameObject& owner );
        ~TamerComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        /** @brief 틱 뒤에 이번 틱의 의도에서 눌린 버튼을 읽어 실행합니다. 행동을 더하면 버튼 이름 칸 하나와 여기의 실행 줄이다. */
        void runPending( GameObjectManager& manager );
        /** @brief `reach` 안의 가장 가까운 생물입니다. @p bMine 이면 자기 것, 아니면 야생. 없으면 nullptr 입니다. */
        TameableComponent* findNearest( GameObjectManager& manager, bool bMine ) const;

    private:
        PROPERTY( Category = "Taming", DisplayName = "Tame Button" )
        hashed_string _tameButton{};
        PROPERTY( Category = "Taming", DisplayName = "Feed Button" )
        hashed_string _feedButton{};
        PROPERTY( Category = "Taming", DisplayName = "Order Button" )
        hashed_string _orderButton{};
        PROPERTY( Category = "Taming", DisplayName = "Store Button" )
        hashed_string _storeButton{};
        PROPERTY( Category = "Taming", DisplayName = "Summon Button" )
        hashed_string _summonButton{};
    };

    TamerComponent::TamerComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TamerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->getIntent()._listTrigger.empty() )
            return;
        // 버튼이 발동한 프레임에만 미룬다(남의 오브젝트를 바꾸고 생물을 세우거나 지우는 사건). 어느 버튼인지는 틱 뒤 작업이 같은 의도에서 읽는다 —
        // 의도는 조종 시스템이 다음 틱 전에 다시 쓸 때까지 그대로다(`RadialWheelComponent::applyInput` 과 같은 꼴).
        context.deferPostTickOnComponent( *this, []( TamerComponent& self, GameObjectManager& manager )
        { self.runPending( manager ); } );
    }

    void TamerComponent::runPending( GameObjectManager& manager )
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        const bool bTame   = pPawn->wasNamedButtonTriggered( _tameButton );
        const bool bFeed   = pPawn->wasNamedButtonTriggered( _feedButton );
        const bool bOrder  = pPawn->wasNamedButtonTriggered( _orderButton );
        const bool bStore  = pPawn->wasNamedButtonTriggered( _storeButton );
        const bool bSummon = pPawn->wasNamedButtonTriggered( _summonButton );

        TamingRosterComponent* const pRoster = getOwner().getComponent<TamingRosterComponent>();
        if ( bTame )
        {
            TameableComponent* const pWild = findNearest( manager, false );
            if ( pWild != nullptr )
                (void)pWild->tame( getOwner() ); // 결과는 생물의 감시 값 · 로그로 본다
        }
        const bool               bForMine = bFeed || bOrder || bStore;
        TameableComponent* const pMine    = bForMine ? findNearest( manager, true ) : nullptr;
        if ( pMine != nullptr && bFeed )
            (void)pMine->feed( getOwner() );
        if ( pMine != nullptr && bOrder )
            (void)pMine->cycleOrder( getOwner() );
        const bool bStoreMine = bStore && pRoster != nullptr;
        if ( pMine != nullptr && bStoreMine )
            (void)pRoster->store( pMine->getOwner() ); // 거절 사유는 보관함이 남긴다
        if ( bSummon && pRoster != nullptr )
            (void)pRoster->summon( 0 );
    }

    TameableComponent* TamerComponent::findNearest( GameObjectManager& manager, bool bMine ) const
    {
        const SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr )
            return nullptr;
        const float3                                          position = pRoot->getWorldPosition();
        NearestTracker<TameableComponent*, NearestTie::First> nearest;
        for ( TameableComponent* pTameable : manager.getComponentRegistry().getAll<TameableComponent>() )
        {
            const bool bOther = pTameable != nullptr && &pTameable->getOwner() != &getOwner();
            if ( bOther == false || pTameable->isActiveInHierarchy() == false )
                continue;
            const bool bOwned  = pTameable->isTamed() && pTameable->getTamer() == getOwner().getHandle();
            const bool bWanted = bMine ? bOwned : pTameable->isTamed() == false;
            if ( bWanted == false || pTameable->isWithinReach( getOwner() ) == false )
                continue;
            const SceneComponent* const pOther = pTameable->getOwner().getPrimarySceneComponent();
            if ( pOther != nullptr )
                nearest.offer( float3::getHorizontalDistance( position, pOther->getWorldPosition() ), pTameable );
        }
        return nearest.getBest().has_value() ? *nearest.getBest() : nullptr;
    }
} // namespace sw

#include "TamerComponent.cpp.gen.inl"
