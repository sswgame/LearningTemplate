/**
 * @file MeleeStrikeDemoComponent.h
 * @brief 폰의 버튼으로 앞의 적을 때리는 기능 데모입니다(테이밍 데모의 약화 · 길든 생물의 싸움).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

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
        PROPERTY( Category = "Strike", DisplayName = "Reach", Min = 0.0, Units = m )
        float32 _reach{ 1.8f };
        PROPERTY( Category = "Strike", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 10.0f };
        PROPERTY( Category = "Strike", DisplayName = "Cooldown", Min = 0.0, Units = s )
        Duration _cooldown{ Duration::fromMilliseconds( 800 ) };
        PROPERTY( Transient )
        float32 _remainingSeconds{ 0.0f };
    };
} // namespace sw
