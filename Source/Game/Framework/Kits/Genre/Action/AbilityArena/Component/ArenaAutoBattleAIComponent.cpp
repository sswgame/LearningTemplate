#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaEnemyAIComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"
#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/AutoHunt/AutoHuntComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/PickupComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ArenaAutoBattleAIComponent
     * @brief 감각(체력 비율 · 대상 · 둘러싼 적 수 · 대시 중)만 냅니다. 판단(회복 · 근접 · 화염구 · 대시)은 행동 트리 데이터(`ai/ability_arena/auto_battle.bt.xml`)이고, 플레이어와 같은 폰 버튼만 누릅니다.
     * @details 몸 안의 자동 플레이 분기가 아니라 조종자 바꾸기입니다(언리얼에서 자동 플레이 AIController 가 플레이어 폰을 Possess 하는 것과 같다) — 움직임 ·
     *          어빌리티는 키보드로 할 때와 같은 `ArenaUnitComponent` 를 지납니다. 플레이어 유닛은 움직이는 쪽을 바라봅니다(대시는 물러나는 쪽으로).
     *          블랙보드: `SelfPosition` · `TargetPosition`(위치), `TargetDistance`(m), `HealthRatio`(체력 어트리뷰트가 있을 때만), `NearbyEnemyCount`(`_crowdRadius` 안), `Dashing`,
     *          자동 사냥(`AutoHuntComponent`)이 켜져 있으면 `PickupPosition` · `PickupDistance`.
     *          전투 문맥(어빌리티 · 디렉터 · 자기 자리)이 없으면 `SelfPosition` 을 지우고, 대상이 없으면 `TargetPosition` · `TargetDistance` 를 지웁니다.
     */
    REFLECT( Category = "AbilityArena", DisplayName = "Arena Auto Battle AI", Tooltip = "AI controller that plays the arena player while auto play is on; its behavior tree decides" )
    class ArenaAutoBattleAIComponent : public AIControllerComponent
    {
    private:
        // 자리 · 대상 키는 적 AI 와 같은 감각이라 `ArenaEnemyAIComponent` 의 것을 쓴다(`writeTargetSense`).
        static constexpr BlackboardKey<float32> kHealthRatioKey{ "HealthRatio" };
        static constexpr BlackboardKey<int32>   kNearbyEnemyCountKey{ "NearbyEnemyCount" };
        static constexpr BlackboardKey<bool>    kDashingKey{ "Dashing" };

    public:
        REFLECT_BODY();

        explicit ArenaAutoBattleAIComponent( GameObject& owner );
        ~ArenaAutoBattleAIComponent() override = default;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        /** @brief 살아 있는 적(자동 사냥이 켜져 있으면 그 범위 안)에서 공용 대상 고르기(`LockOnSelector::findBest`)로 하나를 골라 대상 칸에 적습니다. */
        static void writeHuntTarget( Blackboard& blackboard, const ArenaGameModeComponent& gameMode, const AutoHuntComponent* pHunt, const ArenaUnitView* pSelfView, const float3& selfPosition );

        PROPERTY( Category = "Auto Play", DisplayName = "Crowd Radius", Tooltip = "Enemies inside this distance count into NearbyEnemyCount", Min = 0.0, Units = m )
        float32 _crowdRadius{ 2.5f };
    };

    ArenaAutoBattleAIComponent::ArenaAutoBattleAIComponent( GameObject& owner )
        : AIControllerComponent{ owner }
    {
        requireBehaviorTree();
        getBlackboard().declare( ArenaEnemyAIComponent::kSelfPositionKey, kHealthRatioKey, ArenaEnemyAIComponent::kTargetPositionKey, ArenaEnemyAIComponent::kTargetDistanceKey,
                                 kNearbyEnemyCountKey, kDashingKey, PickupComponent::kPositionKey, PickupComponent::kDistanceKey );
    }

    void ArenaAutoBattleAIComponent::updateBlackboard( const ControlFrameContext& /*context*/, const PawnComponent& pawn )
    {
        Blackboard&                   blackboard     = getBlackboard();
        const GameObject&             owner          = pawn.getOwner();
        const AbilitySystemComponent* pAbilitySystem = pawn.getOwner().getComponent<AbilitySystemComponent>();
        const ArenaGameModeComponent* pGameMode      = ArenaGameModeComponent::findForUnit( pawn );
        GameObjectManager* const      pManager       = pawn.findMutableManager();
        float3                        selfPosition{};
        const bool                    bMissingBattleContext =
            pAbilitySystem == nullptr || pGameMode == nullptr || pManager == nullptr || pGameMode->findUnitPosition( owner.getHandle(), selfPosition ) == false;
        if ( bMissingBattleContext )
        {
            blackboard.clear();
            return;
        }
        blackboard.set( ArenaEnemyAIComponent::kSelfPositionKey, selfPosition );
        const ArenaUnitView* const pSelfView = pGameMode->findUnitView( owner.getHandle() ); // 스냅샷끼리 견준다(절대 자리 — 블랙보드 자리는 로컬이다)

        // 자동 사냥을 허용한 게임이면 범위 · 줍기 · 멈춤을 먼저 본다. 가방은 디렉터의 플레이어 상태 오브젝트다.
        AutoHuntComponent* pHunt     = nullptr;
        GameObject* const  pDirector = pManager->resolveGameObject( pGameMode->getOwner().getHandle() );
        if ( pDirector != nullptr )
            pHunt = pDirector->getComponent<AutoHuntComponent>();
        if ( pHunt != nullptr )
        {
            const bool bAlive = pSelfView != nullptr && pSelfView->_bAlive == SW_TRUE;
            pHunt->updateHunt( blackboard, *pManager, pGameMode->findPlayerState(), selfPosition, bAlive );
        }
        writeHuntTarget( blackboard, *pGameMode, pHunt, pSelfView, selfPosition );

        // 체력 어트리뷰트가 없는 유닛은 비율을 적지 않는다(전투 세트를 받지 않은 유닛) — 트리의 비교가 거짓이라 회복하지 않는다.
        const optional<float32> health    = pAbilitySystem->getAttributeValue( CombatAttributes::health() );
        const optional<float32> maxHealth = pAbilitySystem->getAttributeValue( CombatAttributes::maxHealth() );
        if ( health.has_value() && maxHealth.has_value() )
            blackboard.set( kHealthRatioKey, *health / MathUtil::max( 1.0f, *maxHealth ) );
        else
            blackboard.clearValue( kHealthRatioKey );

        int32 nearbyEnemyCount = 0;
        for ( const ArenaUnitView& view : pGameMode->getUnitViews() )
        {
            const bool bNearby = pSelfView != nullptr && isArenaEnemyKind( view._kind ) && view._bAlive == SW_TRUE && float3::getDistance( view._position._value, pSelfView->_position._value ) < _crowdRadius;
            if ( bNearby )
                ++nearbyEnemyCount;
        }
        blackboard.set( kNearbyEnemyCountKey, nearbyEnemyCount );
        blackboard.set( kDashingKey, ArenaUnitComponent::isDashing( *pAbilitySystem ) );
    }

    void ArenaAutoBattleAIComponent::writeHuntTarget( Blackboard& blackboard, const ArenaGameModeComponent& gameMode, const AutoHuntComponent* pHunt, const ArenaUnitView* pSelfView,
                                                      const float3& selfPosition )
    {
        vector<LockOnCandidate> listCandidate;
        for ( const ArenaUnitView& view : gameMode.getUnitViews() )
        {
            float3     position{};
            const bool bHostile = pSelfView != nullptr && view._bAlive == SW_TRUE && isHostileTeam( pSelfView->_team, view._team );
            if ( bHostile == false || gameMode.findUnitPosition( view._object, position ) == false )
                continue;
            if ( pHunt == nullptr || pHunt->isInLeash( position ) )
                listCandidate.push_back( LockOnCandidate{ position, view._unitID, 0.0f, SW_TRUE } );
        }
        const LockOnRules rules    = LockOnRules::makeNearest( gameMode.getHostileSearchRadius() );
        const uint64      targetID = LockOnSelector::findBest( rules, selfPosition, float3{ 0.0f, 0.0f, 1.0f }, listCandidate );
        for ( const LockOnCandidate& candidate : listCandidate )
        {
            if ( candidate._id != targetID )
                continue;
            blackboard.set( ArenaEnemyAIComponent::kTargetPositionKey, candidate._position );
            blackboard.set( ArenaEnemyAIComponent::kTargetDistanceKey, float3::getDistance( selfPosition, candidate._position ) );
            return;
        }
        blackboard.clearValue( ArenaEnemyAIComponent::kTargetPositionKey );
        blackboard.clearValue( ArenaEnemyAIComponent::kTargetDistanceKey );
    }
} // namespace sw

#include "ArenaAutoBattleAIComponent.cpp.gen.inl"
