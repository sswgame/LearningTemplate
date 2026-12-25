/**
 * @file LockpickComponent.h
 * @brief 잠긴 문 · 상자를 따는 규칙입니다(스카이림 · 폴아웃: 맞는 각도에 가까울수록 자물쇠가 더 돌고, 틀리면 따개가 닳아 부러진다).
 * @details 협동 수집 키트의 따개는 산 물건이 있으면 문이 열리는 것뿐이라 따는 행동이 없다. 이것은 그 키트 밖에서 쓰는 행동이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Radians.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    struct ItemDef;

    /** @brief 자물쇠 하나를 따는 상태입니다. 각도는 -90 ~ 90 도입니다. */
    REFLECT()
    struct SW_GAME_API LockpickState
    {
        REFLECT_BODY();

        static constexpr Radians kAngleLimit = Radians::fromDegrees( 90.0f );

        PROPERTY( RuntimeState )
        Radians _angle{}; ///< 지금 따개 각도
        PROPERTY( RuntimeState )
        Radians _step{ Radians::fromDegrees( 40.0f ) }; ///< 다음에 옮길 각
        PROPERTY( RuntimeState )
        float32 _direction{ 1.0f };
        PROPERTY( RuntimeState )
        float32 _lastRatio{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _wear{ 0 }; ///< 지금 따개가 버틴 횟수
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bOpen{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRewarded{ SW_FALSE }; ///< 안에 든 보상을 내줬다

        /** @brief 각도 @p angle 에서 자물쇠가 도는 비율(0 ~ 1)입니다. 1 이면 열립니다. */
        [[nodiscard]] static float32 computeTurnRatio( Radians angle, Radians sweetAngle, Radians tolerance );

        /**
         * @brief 한 번 돌려 봅니다. 열리면 `_bOpen`, 아니면 따개가 닳고 다음 각도를 고릅니다(앞 시도보다 덜 돌았으면 방향을 바꾸고 걸음을 반으로).
         * @return 따개가 이번에 부러졌으면 true 입니다(`_wear` 는 0 으로 돌아간다).
         */
        bool attempt( Radians sweetAngle, Radians tolerance, int32 pickDurability );
    };

    /**
     * @class LockpickComponent
     * @brief 같은 오브젝트의 상호작용을 끝낸 쪽이 따개(`_pickItem`)를 가지고 한 번 돌려 봅니다. 열리면 문의 몸(메시 · 콜라이더)을 끄고 안의 보상(`_rewardItem`)을 내줍니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Lockpick Lock", Tooltip = "A lock opened by repeated picking; picks wear and break" )
    class SW_GAME_API LockpickComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit LockpickComponent( GameObject& owner );
        ~LockpickComponent() override = default;

        void onBeginPlay() override;
        void onStateApplied( bool bRestored ) override;

        /** @brief 따개를 가진 @p user 가 한 번 시도합니다. 열렸으면 남은 보상을 건넵니다. 따개가 없거나 할 일이 없으면 false 입니다(게임 스레드, 틱 밖). */
        bool tryPick( const GameObject& user );

        FUNCTION( Watch = "Lock.Open", Tooltip = "1 once the lock is picked" )
        int32 isOpen() const { return _state._bOpen == SW_TRUE ? 1 : 0; }
        FUNCTION( Watch = "Lock.Wear", Tooltip = "Attempts the current pick has taken" )
        int32 getWear() const { return _state._wear; }

    private:
        void handleUsed( const GameObject& user ) { (void)tryPick( user ); }
        /** @brief 보상을 가방에 넣습니다. 가방이 차 있으면 남겨 다음 E 에 다시 줍니다. */
        void giveReward( const GameObject& user );
        void showState();

    private:
        Subscription _usedSubscription;
        PROPERTY( Category = "Lock", DisplayName = "Sweet Angle", Min = -90.0, Max = 90.0 )
        Radians _sweetAngle{ Radians::fromDegrees( 30.0f ) };
        PROPERTY( Category = "Lock", DisplayName = "Tolerance", Min = 1.0, Max = 45.0, Tooltip = "Angle around the sweet angle that opens the lock" )
        Radians _tolerance{ Radians::fromDegrees( 8.0f ) };
        PROPERTY( Category = "Lock", DisplayName = "Pick Item" )
        CatalogKey<ItemDef> _pickItem{};
        PROPERTY( Category = "Lock", DisplayName = "Pick Durability", Min = 1, Tooltip = "Failed attempts one pick survives" )
        int32 _pickDurability{ 4 };
        PROPERTY( Category = "Lock", DisplayName = "Reward Item" )
        CatalogKey<ItemDef> _rewardItem{};
        PROPERTY( Category = "Lock", DisplayName = "Reward Count", Min = 1 )
        int32 _rewardCount{ 1 };
        PROPERTY( RuntimeState )
        LockpickState _state{};
    };
} // namespace sw
