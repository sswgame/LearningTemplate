/**
 * @file JumpMoveComponent.h
 * @brief 착지에 이어 뛰면 더 높아지는 연속 점프와, 공중에서 내리찍는 엉덩이 찍기입니다(슈퍼 마리오의 3단 점프 · 엉덩이 찍기).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class JumpMoveComponent
     * @brief 같은 오브젝트의 캐릭터 이동 점프 초속을 착지마다 올려 셋째 점프까지 잇고, 공중에서 찍기 버튼을 누르면 곧게 떨어져 밟은 상자를 엽니다.
     * @details 착지 뒤 `_chainWindow` 안에 다시 뛰지 않으면 처음 높이로 돌아갑니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Jump Moves", Tooltip = "Chained higher jumps and a ground pound" )
    class SW_GAME_API JumpMoveComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit JumpMoveComponent( GameObject& owner );
        ~JumpMoveComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 되돌린 단계의 점프 초속을 이동에 다시 겁니다. */
        void onStateApplied( bool bRestored ) override;

        bool isPounding() const { return _bPounding == SW_TRUE; }

    private:
        /** @brief 연속 점프 단계 @p stage 를 겁니다(0 은 처음 높이). */
        void applyStage( int32 stage );
        /** @brief 발밑의 상자(`ItemBoxComponent`)를 엽니다. */
        void openBoxBelow( GameObjectManager& manager );
        void stepOnce();
        /** @brief 땅을 떠났습니다. 위로 떠났으면 점프로 셉니다. */
        FUNCTION( TestCallable )
        void handleLeaveGround( float32 verticalSpeed );
        /** @brief 땅에 닿았습니다. 점프의 착지면 다음 점프를 올리고, 찍기의 착지면 연속 점프를 처음으로 돌립니다. */
        FUNCTION( TestCallable )
        void handleLanding();
        /** @brief 공중에서 내리찍기를 시작합니다. 캐릭터 컨트롤러가 있으면 아래로 쏩니다. */
        FUNCTION( TestCallable )
        void startPound();

    private:
        PROPERTY( Category = "Jump", DisplayName = "Jump Button" )
        hashed_string _jumpButton{};
        PROPERTY( Category = "Jump", DisplayName = "Pound Button" )
        hashed_string _poundButton{};
        PROPERTY( Category = "Jump", DisplayName = "Pound Speed", Min = 0.0, Units = m )
        float32 _poundSpeed{ 14.0f };
        PROPERTY( Category = "Jump", DisplayName = "Chain Window", Min = 0.0, Units = s )
        Duration _chainWindow{ Duration::fromMilliseconds( 250 ) };
        PROPERTY( Category = "Jump", DisplayName = "Second Jump Scale", Min = 1.0 )
        float32 _secondJumpScale{ 1.2f };
        PROPERTY( Category = "Jump", DisplayName = "Third Jump Scale", Min = 1.0 )
        float32 _thirdJumpScale{ 1.45f };

        PROPERTY( RuntimeState, Category = "Jump", DisplayName = "Base Jump Speed", Tooltip = "Runtime" )
        float32 _baseJumpSpeed{ 0.0f };
        PROPERTY( RuntimeState, Category = "Jump", DisplayName = "Chain Stage", Tooltip = "Runtime" )
        int32 _chainStage{ 0 };
        PROPERTY( RuntimeState, Category = "Jump", DisplayName = "Window Steps Left", Tooltip = "Runtime" )
        int32 _windowStepsLeft{ 0 };
        PROPERTY( RuntimeState, Category = "Jump", DisplayName = "Jump Landing Count", Tooltip = "Runtime" )
        int32 _jumpLandingCount{ 0 };
        PROPERTY( RuntimeState, Category = "Jump", DisplayName = "Pound Count", Tooltip = "Runtime" )
        int32 _poundCount{ 0 };

        PROPERTY( RuntimeState, Category = "Jump", DisplayName = "Was Grounded", Tooltip = "Runtime" )
        uint8 _bWasGrounded : 1;
        PROPERTY( RuntimeState, Category = "Jump", DisplayName = "Jumped", Tooltip = "Runtime" )
        uint8 _bJumped : 1;
        PROPERTY( RuntimeState, Category = "Jump", DisplayName = "Pounding", Tooltip = "Runtime" )
        uint8 _bPounding : 1;
    };
} // namespace sw
