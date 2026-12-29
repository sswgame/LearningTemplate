/**
 * @file TrapComponent.h
 * @brief 바닥 함정(덫 · 가시 · 지뢰)입니다. 위협(`InfectedComponent`)이 반경 안으로 들어서면 체력 · 다리를 깎고 한 번씩 닳습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class TrapComponent
     * @brief `_charges` 번 발동하는 함정입니다. 다 쓰면 메시를 숨깁니다.
     * @details 같은 오브젝트의 상호작용을 끝낸 사람이 가방의 재료를 내면 설치(`_bStartsAsSite` 의 빈 자리)하거나 다시 채웁니다(Project Zomboid · 7 Days to Die 의 함정 설치).
     */
    REFLECT( Category = "Survival", DisplayName = "Trap", Tooltip = "A floor trap that hurts threats walking into it until its charges run out" )
    class SW_GAME_API TrapComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TrapComponent );

        explicit TrapComponent( GameObject& owner );
        ~TrapComponent() override = default;

        void onBeginPlay() override;
        /** @brief 메시의 보임은 상태에 싣지 않는다 — 되돌린 설치 여부 · 쓴 횟수에서 다시 세운다. */
        void onStateApplied( bool bRestored ) override;

        /** @brief 한 번 발동합니다. 남은 횟수가 없으면 false 입니다. */
        [[nodiscard]] bool trigger();
        bool               isArmed() const { return isSet() && _usedCount < _charges; }
        /**
         * @brief 평면에서 @p point 가 함정의 감지 범위 안인지입니다 — 원판(지뢰 · 덫)은 가운데까지, 인계철선(`_wireLength` > 0)은 로컬 X 로 뻗은 선분까지의 거리가 `_radius` 이하.
         * @param world 함정 오브젝트의 월드 행렬(@p point 와 같은 공간).
         */
        bool    isTouching( const float4x4& world, const float3& point ) const;
        float32 getDamage() const { return _damage; }
        float32 getLegDamage() const { return _legDamage; }

    private:
        friend struct TrapComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 남은 횟수에 맞춰 메시를 보이거나 숨깁니다. */
        void showState();
        /** @brief 상호작용을 끝낸 쪽이 `setOrRearm` 합니다. */
        void handleUsed( const GameObject& user ) { (void)setOrRearm( user ); }
        bool isSet() const { return _bStartsAsSite == SW_FALSE || _bSet == SW_TRUE; }
        /** @brief @p worker 가 설치하거나(빈 자리) 쓴 횟수를 다시 채웁니다. 가득 차 있거나 가방의 재료가 모자라면 false 를 반환합니다. */
        bool setOrRearm( const GameObject& worker );

    private:
        Subscription _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
        PROPERTY( Category = "Build", DisplayName = "Starts As Site", Min = 0, Max = 1, Tooltip = "An empty site until someone sets the trap with materials" )
        uint8 _bStartsAsSite{ SW_FALSE };
        PROPERTY( Category = "Build", DisplayName = "Material", Tooltip = "Item taken from the worker's bag to set or rearm" )
        hashed_string _material{};
        PROPERTY( Category = "Build", DisplayName = "Material Count", Min = 0, Tooltip = "Items per set or rearm; 0 is free" )
        int32 _materialCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bSet{ SW_FALSE };
        PROPERTY( Category = "Trap", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 0.6f };
        PROPERTY( Category = "Trap", DisplayName = "Wire Length", Min = 0.0, Units = m, Tooltip = "Length of a tripwire along the object's X axis, centred on it (0 = a round trap)" )
        float32 _wireLength{ 0.0f };
        PROPERTY( Category = "Trap", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 0.0f };
        PROPERTY( Category = "Trap", DisplayName = "Leg Damage", Min = 0.0 )
        float32 _legDamage{ 50.0f };
        PROPERTY( Category = "Trap", DisplayName = "Charges", Min = 1 )
        int32 _charges{ 3 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _usedCount{ 0 };
    };
} // namespace sw
