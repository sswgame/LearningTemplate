/**
 * @file KickableShellComponent.h
 * @brief 밟으면 멈추고 건드리면 미끄러지는 껍질 적입니다(슈퍼 마리오의 등껍질).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /** @brief 껍질 적의 상태입니다. */
    ENUM()
    enum class KickShellState : uint8
    {
        Walking = 0, ///< 걸어 다닌다(옆에서 닿으면 아프다)
        Idle,        ///< 밟혀 멈췄다(닿으면 찬다)
        Sliding,     ///< 차여 미끄러진다(적을 쓰러뜨리고 벽에서 튄다)
    };

    /** @brief 껍질에 닿은 결과입니다. */
    ENUM()
    enum class KickShellTouch : uint8
    {
        Damage = 0, ///< 닿은 쪽이 피해를 입는다
        Stomp,      ///< 걷던 것이 밟혀 멈춘다
        Kick,       ///< 멈춘 것이 차여 미끄러진다
        Stop,       ///< 미끄러지던 것이 밟혀 멈춘다
    };

    /**
     * @class KickableShellComponent
     * @brief 몸 없이 거리로 닿음을 재는 껍질 적입니다. `_touchTags` 를 가진 것이 밟으면 멈추고, 멈춘 것을 건드리면 반대쪽으로 미끄러집니다.
     *        미끄러지는 동안 `_foeTags` 를 가진 것의 몸을 끄고, 앞이 막히면 되튑니다.
     * @details 겹침 볼륨 대신 고정 스텝마다 태그 색인의 거리를 본다 — 움직이는 트리거(키네마틱 센서)는 캐릭터의 속 바디(키네마틱)를 받지 못한다.
     */
    REFLECT( TickMode = Main, Category = "Gimmick", DisplayName = "Kick Shell", Tooltip = "Stomp to stop it, touch to kick it; the sliding shell defeats foes and bounces off walls" )
    class SW_GAME_API KickableShellComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit KickableShellComponent( GameObject& owner );
        ~KickableShellComponent() override = default;

        void onTick( TickContext& context ) override;

        KickShellState getShellState() const { return _state; }

    private:
        void move();
        void scanTouches();
        /** @brief 상태 @p state 의 껍질에 닿은 결과입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static KickShellTouch computeTouch( KickShellState state, bool bFromAbove );
        FUNCTION( TestCallable )
        void stepOnce();
        /** @brief @p other 가 껍질에 닿았습니다(고정 스텝이 새로 닿은 것마다 부른다). */
        FUNCTION( TestCallable )
        void touch( GameObject& other );

    private:
        PROPERTY( Category = "Shell", DisplayName = "Touch Tags", Tooltip = "Objects that stomp and kick the shell" )
        TagContainer _touchTags{};
        PROPERTY( Category = "Shell", DisplayName = "Foe Tags", Tooltip = "Objects a sliding shell defeats" )
        TagContainer _foeTags{};
        PROPERTY( Category = "Shell", DisplayName = "Direction", Tooltip = "Heading on the ground plane", Meta = "Shape=Arrow, ShapeAxes=World" )
        float3 _direction{ 1.0f, 0.0f, 0.0f };
        PROPERTY( Category = "Shell", DisplayName = "Walk Speed", Min = 0.0, Units = "m/s" )
        float32 _walkSpeed{ 0.0f };
        PROPERTY( Category = "Shell", DisplayName = "Slide Speed", Min = 0.0, Units = "m/s" )
        float32 _slideSpeed{ 8.0f };
        PROPERTY( Category = "Shell", DisplayName = "Reach", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _reach{ 0.9f };
        PROPERTY( Category = "Shell", DisplayName = "Stomp Height", Tooltip = "A falling toucher this far above the shell stomps it", Min = 0.0, Units = m )
        float32 _stompHeight{ 0.3f };
        PROPERTY( Category = "Shell", DisplayName = "Bounce Speed", Min = 0.0, Units = "m/s" )
        float32 _bounceSpeed{ 6.0f };
        PROPERTY( Category = "Shell", DisplayName = "Damage", Min = 0.0 )
        float32 _damage{ 10.0f };

        PROPERTY( RuntimeState, Category = "Shell", DisplayName = "State", Tooltip = "Runtime" )
        KickShellState _state{ KickShellState::Walking };
        PROPERTY( RuntimeState, Category = "Shell", DisplayName = "Kick Count", Tooltip = "Runtime" )
        int32 _kickCount{ 0 };
        PROPERTY( RuntimeState, Category = "Shell", DisplayName = "Strike Count", Tooltip = "Runtime" )
        int32 _strikeCount{ 0 };
        PROPERTY( RuntimeState, Category = "Shell", DisplayName = "Bounce Count", Tooltip = "Runtime" )
        int32 _bounceCount{ 0 };

        PROPERTY( NoSave )
        vector<GameObject*> _listTagged; ///< 태그 색인의 답을 받는 버퍼(용량 재사용)
        PROPERTY( RuntimeState, Category = "Shell", DisplayName = "Touching", Tooltip = "Runtime" )
        vector<GameObjectHandle> _listInside{}; ///< 지금 닿아 있는 것 — 새로 닿은 것만 센다
    };
} // namespace sw
