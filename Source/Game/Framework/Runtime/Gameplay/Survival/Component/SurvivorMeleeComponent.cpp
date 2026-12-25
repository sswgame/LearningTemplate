#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/SurvivorMeleeComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/BodyPartAimComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/InfectedComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    namespace
    {
        struct SurvivorMeleeComponentInternal
        {
            static constexpr float32 kHandHeight = 0.8f; ///< 시선을 쏘는 높이(발 자리에서, m) — 바닥에 걸리지 않게

            /** @brief @p listThreat 가운데 @p self 의 손이 닿고 사이에 벽이 없는, 가장 가까운 산 감염체입니다(없으면 nullptr). */
            template <typename ListThreat>
            static auto findTarget( const GameObjectManager& manager, const GameObject& self, float32 reach, const ListThreat& listThreat )
            {
                std::decay_t<decltype( *listThreat.begin() )> pBest  = nullptr;
                const SceneComponent*                         pScene = self.getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return pBest;
                const float3 position = pScene->getWorldPosition();
                const float3 hand     = position + float3{ 0.0f, kHandHeight, 0.0f };
                float32      nearest  = reach;
                for ( auto* pThreat : listThreat )
                {
                    const SceneComponent* pOther = pThreat->getOwner().getPrimarySceneComponent();
                    if ( pOther == nullptr || pThreat->isHarmless() )
                        continue;
                    const float32 distance = float3::getHorizontalDistance( position, pOther->getWorldPosition() );
                    if ( distance > nearest )
                        continue;
                    if ( ScenePhysicsRaycastQuery{ manager }.hasLineOfSight( hand, pOther->getWorldPosition(), self.getObjectID(), pThreat->getOwner().getObjectID() ) == false )
                        continue;
                    pBest   = pThreat;
                    nearest = distance;
                }
                return pBest;
            }
        };
    } // namespace

    SurvivorMeleeComponent::SurvivorMeleeComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void SurvivorMeleeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _strikeIndex = PawnComponent::findOwnerButton( *this, _strikeButton );
        _kickIndex   = PawnComponent::findOwnerButton( *this, _kickButton );
        if ( CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>() )
            (void)pGrowth->validateSkillStatNames( SurvivorMeleeStat::kArrName ); // 틀린 이름은 오류 로그로 남고, 그 특전만 듣지 않는다
    }

    void SurvivorMeleeComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _cooldownLeft              = MathUtil::max( 0.0f, _cooldownLeft - context.getDeltaTime().count() );
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        // 감염체를 고치는 일은 틱 뒤(게임 스레드)다. 람다를 캡처 없이 두려고 버튼마다 하나씩 넣는다.
        if ( pPawn->wasButtonTriggered( _strikeIndex ) )
        {
            context.deferPostTickOnComponent( *this, []( SurvivorMeleeComponent& self, GameObjectManager& manager )
            { (void)self.strike( manager, false ); } ); // 헛치면 아무 일도 없다
        }
        else if ( pPawn->wasButtonTriggered( _kickIndex ) )
        {
            context.deferPostTickOnComponent( *this, []( SurvivorMeleeComponent& self, GameObjectManager& manager )
            { (void)self.strike( manager, true ); } );
        }
    }

    bool SurvivorMeleeComponent::strike( GameObjectManager& manager, bool bKick )
    {
        if ( _cooldownLeft > 0.0f )
            return false;
        InfectedComponent* pTarget = SurvivorMeleeComponentInternal::findTarget( manager, getOwner(), _reach, manager.getComponentRegistry().getAll<InfectedComponent>() );
        if ( pTarget == nullptr )
            return false;
        _cooldownLeft                           = _cooldown.toSecondsFloat32();
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        StatBlock                       perks;
        if ( pGrowth != nullptr )
            pGrowth->computeSkillStats( perks );
        float32               bodyDamage = bKick ? 0.0f : _damage + perks.getValue( SurvivorMeleeStat::kStrikeDamage );
        float32               legDamage  = bKick ? _legDamage + perks.getValue( SurvivorMeleeStat::kKickDamage ) : 0.0f;
        BodyPartAimComponent* pAim       = getOwner().getComponent<BodyPartAimComponent>();
        if ( pAim != nullptr )
            (void)pAim->consumeAim( bodyDamage + legDamage, bodyDamage, legDamage ); // 겨누지 않으면 버튼의 값 그대로다
        pTarget->damage( manager, bodyDamage, legDamage );
        if ( pTarget->isDead() )
        {
            ++_killCount;
            if ( pGrowth != nullptr && _killExperience > 0 )
                (void)pGrowth->addExperience( _killExperience ); // 오른 레벨 수는 쓰지 않는다
        }
        return true;
    }

    bool SurvivorMeleeComponent::canStrike() const
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || _cooldownLeft > 0.0f )
            return false;
        return SurvivorMeleeComponentInternal::findTarget( *pManager, getOwner(), _reach, pManager->getComponentRegistry().getAll<InfectedComponent>() ) != nullptr;
    }
} // namespace sw
