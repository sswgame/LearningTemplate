/**
 * @file AimAssistComponent.h
 * @brief 조준 보조입니다. 조준 중에 가깝고 화면 가운데에 있는 대상을 소프트 록온하고, 좌우 입력으로 넘기며, 패드 조준을 대상 쪽으로 보정합니다.
 * @details 붙이지 않은 게임은 조준 보조를 허용하지 않습니다. 대상 후보와 시선 판정은 게임이 넘깁니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 조준 보조의 이번 프레임 입력입니다. 자리는 후보와 같은 좌표, 각은 라디안(피치는 위가 +)입니다. */
    struct AimAssistFrame
    {
        float3  _eye{};
        float32 _yaw{ 0.0f };
        float32 _pitch{ 0.0f };
        float32 _step{ 0.0f };         ///< 이번 프레임의 게임 시간(초)
        int32   _switchDirection{ 0 }; ///< 대상 전환: 1 오른쪽, -1 왼쪽, 0 없음
        bool    _bAim{ false };
        bool    _bGamepad{ false }; ///< 마지막으로 쓴 장치가 패드다
    };
} // namespace sw

namespace sw
{
    /**
     * @class AimAssistComponent
     * @brief 조준하는 폰에 붙습니다. `update` 는 조종 회전에 더할 만큼만 돌려주고 맞음 판정은 바꾸지 않습니다(온라인은 서버가 그 조준으로 판정한다).
     * @details 언리얼 Lyra · 콘솔 슈터의 aim assist 처럼 기본은 패드만 끌어당깁니다. 마우스는 대상 선택 · 전환만 받습니다.
     */
    REFLECT( Category = "Combat", DisplayName = "Aim Assist", Tooltip = "Soft lock-on and gamepad aim correction while aiming; a pawn without it gets no aim assist" )
    class SW_GAME_API AimAssistComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit AimAssistComponent( GameObject& owner );
        ~AimAssistComponent() override = default;

        /**
         * @brief 대상을 고르거나 넘기고, 조종 회전에 더할 (요, 피치) 라디안을 돌려줍니다. 조준 중이 아니면 대상을 놓습니다.
         * @details 가려진 동안(유예)에는 끌어당기지 않습니다. 벽 너머로 시선이 따라가지 않게 합니다.
         */
        [[nodiscard]] float2 update( const AimAssistFrame& frame, const vector<LockOnCandidate>& listCandidate );

        uint64 getTarget() const { return _selector.getTarget(); }
        FUNCTION( Watch = "AimAssist.HasTarget", Tooltip = "True while aim assist holds a target" )
        bool hasTarget() const { return _selector.hasTarget(); }
        FUNCTION( Watch = "AimAssist.AimError", Tooltip = "Radians between the view and the held target (-1 without a target)" )
        float32 getAimError() const { return _aimError; }
        /** @brief 쥔 대상까지의 거리(m)입니다. 대상이 있을 때만(`hasTarget`) 뜻이 있습니다 — 매크로의 거리 조건에 씁니다. */
        float32 getTargetDistance() const { return _targetDistance; }
        /** @brief 겨눌 높이(대상 키의 비율)입니다. 후보의 자리를 낼 때 게임이 씁니다. */
        float32 getTargetHeight() const { return _targetHeight; }
        /** @brief 록온한 대상 위에 띄울 표시입니다(잡거나 넘긴 순간 한 번). 그리기는 게임이 합니다. */
        const float4& getMarkerColor() const { return _markerColor; }
        float32       getMarkerSize() const { return _markerSize; }
        float32       getMarkerLift() const { return _markerLift; }
        Duration      getMarkerDuration() const { return _markerDuration; }

    private:
        PROPERTY( Category = "Aim Assist", DisplayName = "Max Distance", Tooltip = "Targets farther than this are ignored", Min = 1.0, Units = m )
        float32 _maxDistance{ 40.0f };
        PROPERTY( Category = "Aim Assist", DisplayName = "Acquire Angle", Tooltip = "Degrees from the screen center a new target may be", Min = 1.0, Max = 90.0 )
        Radians _acquireAngle{ Radians::fromDegrees( 20.0f ) };
        PROPERTY( Category = "Aim Assist", DisplayName = "Release Angle", Tooltip = "Degrees of turning away that drop the held target", Min = 1.0, Max = 180.0 )
        Radians _releaseAngle{ Radians::fromDegrees( 35.0f ) };
        PROPERTY( Category = "Aim Assist", DisplayName = "Center Weight", Tooltip = "How much the screen center counts against distance when picking", Min = 0.0 )
        float32 _centerWeight{ 3.0f };
        PROPERTY( Category = "Aim Assist", DisplayName = "Pull Rate", Tooltip = "Radians per second the view is pulled toward the target (0: selection only)", Min = 0.0 )
        float32 _pullRate{ 1.2f };
        PROPERTY( Category = "Aim Assist", DisplayName = "Target Height", Tooltip = "Aim point as a fraction of the target's height", Min = 0.0, Max = 1.0 )
        float32 _targetHeight{ 0.6f };
        PROPERTY( Category = "Aim Assist", DisplayName = "Gamepad Pull Only", Tooltip = "Pull the view only when the last used device is a gamepad" )
        uint8                  _bGamepadPullOnly : 1;
        [[maybe_unused]] uint8 _reserved         : 7;
        PROPERTY( ColorHDR, Category = "Aim Assist", DisplayName = "Marker Color", Tooltip = "Colour of the mark over a newly held target, HDR linear" )
        float4 _markerColor{ 4.0f, 0.4f, 0.2f, 1.0f };
        PROPERTY( Category = "Aim Assist", DisplayName = "Marker Size", Min = 0.01, Units = m )
        float32 _markerSize{ 0.15f };
        PROPERTY( Category = "Aim Assist", DisplayName = "Marker Lift", Tooltip = "Height of the mark above the aim point", Min = 0.0, Units = m )
        float32 _markerLift{ 0.9f };
        PROPERTY( Category = "Aim Assist", DisplayName = "Marker Duration", Min = 0.0, Units = s )
        Duration _markerDuration{ Duration::fromMilliseconds( 300 ) };

        PROPERTY( Transient )
        LockOnSelector _selector{};
        PROPERTY( Transient )
        float32 _aimError{ -1.0f };
        PROPERTY( Transient )
        float32 _targetDistance{ 0.0f };
    };
} // namespace sw
