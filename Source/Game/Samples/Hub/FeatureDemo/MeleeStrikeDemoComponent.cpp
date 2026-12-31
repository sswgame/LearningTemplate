/**
 * @file MeleeStrikeDemoComponent.cpp
 * @brief 폰의 버튼으로 앞의 적을 때리는 기능 데모입니다(테이밍 데모의 약화 · 길든 생물의 싸움).
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MeleeStrikeDemoComponent
     * @brief 버튼을 누르고 있으면 쿨다운마다, 다른 팀의 산 대상 중 사거리 안의 가장 가까운 것에 피해를 줍니다(`GimmickUtil::applyDamage`).
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Melee Strike Demo", Tooltip = "Strikes the nearest living enemy in reach while the pawn button is held" )
    class MeleeStrikeDemoComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit MeleeStrikeDemoComponent( GameObject& owner );
        ~MeleeStrikeDemoComponent() override = default;

        void onTick( TickContext& context ) override;
        /** @brief 쿨다운과 상관없이 한 번 때립니다. 사거리 안에 적이 없으면 false 입니다. 게임 스레드, 틱 밖에서만 부른다. */
        [[nodiscard]] FUNCTION( DevCommand = "strike.attack", Tooltip = "Strike the nearest living enemy in reach once" )
        bool strike();

    private:
        PROPERTY( Required, Category = "Strike", DisplayName = "Button", Tooltip = "Pawn button that strikes while held" )
        hashed_string _button{};
        PROPERTY( Category = "Strike", DisplayName = "Reach", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _reach{ 1.8f };
        PROPERTY( Category = "Strike", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 10.0f };
        PROPERTY( Category = "Strike", DisplayName = "Cooldown", Min = 0.0, Units = s )
        Duration _cooldown{ Duration::fromMilliseconds( 800 ) };
        PROPERTY( NoSave )
        float32 _remainingSeconds{ 0.0f };
    };

    MeleeStrikeDemoComponent::MeleeStrikeDemoComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void MeleeStrikeDemoComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _remainingSeconds                   = MathUtil::max( _remainingSeconds - context.getDeltaTime().count(), 0.0f );
        const PawnComponent* const pPawn    = getOwner().getComponent<PawnComponent>();
        const bool                 bPressed = pPawn != nullptr && pPawn->isButtonDown( pPawn->findButton( _button ) );
        if ( bPressed == false || _remainingSeconds > 0.0f )
            return;
        _remainingSeconds = _cooldown.toSecondsFloat32();
        // 사거리 안에 적이 없으면 헛친 것이라 결과를 버린다.
        context.deferPostTickOnComponent( *this, []( MeleeStrikeDemoComponent& self, GameObjectManager& )
        { (void)self.strike(); } );
    }

    bool MeleeStrikeDemoComponent::strike()
    {
        GameObjectManager* const               pManager = findMutableManager();
        const SceneComponent* const            pRoot    = findOwnerScene();
        const AIStimulusSourceComponent* const pOwn     = getOwner().getComponent<AIStimulusSourceComponent>();
        const bool                             bPlaced  = pRoot != nullptr && pOwn != nullptr;
        if ( pManager == nullptr || bPlaced == false )
            return false;
        const float3       feet = pRoot->getWorldPosition();
        vector<AIStimulus> listStimulus;
        vector<Component*> listKey;
        AIStimulusSourceComponent::collectStimuli( *pManager, pOwn->getTeam(), feet, _reach, 1.0f, listStimulus, listKey );

        const GameObject* pTarget         = nullptr;
        float32           nearestDistance = _reach;
        for ( const AIStimulus& stimulus : listStimulus )
        {
            const GameObject* const             pObject  = pManager->findGameObjectByID( stimulus.getID() );
            const AbilitySystemComponent* const pAbility = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            const bool                          bLiving  = pAbility != nullptr && pAbility->getHealthReading()._bDead == SW_FALSE;
            if ( stimulus.getType() != AIStimulusType::Sight || bLiving == false )
                continue;
            const float32 distance = float3::getHorizontalDistance( feet, stimulus.getPosition() );
            if ( distance > nearestDistance )
                continue;
            nearestDistance = distance;
            pTarget         = pObject;
        }
        if ( pTarget == nullptr )
            return false;
        GimmickUtil::applyDamage( *pTarget, &getOwner(), hashed_string( "Melee" ), _damage );
        return true;
    }
} // namespace sw

#include "MeleeStrikeDemoComponent.cpp.gen.inl"
