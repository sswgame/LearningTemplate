/**
 * @file CameraModeState.h
 * @brief 카메라 모드의 계산을 정의합니다.
 * @details 입력을 상태로 바꾸고(`CameraModeState::applyInput`), 프리셋과 대상과 상태를 포즈로 바꾼다(`CameraModeState::evaluate`).
 *          컴포넌트와 씬을 모르는 순수 계산이라 씬 없이 테스트할 수 있다.
 *          모드는 `CameraPresetMode` 하나이고 거기에 프리셋의 섹션(입력, 제약, 프레이밍, 충돌, 훑기)이 더해진다.
 *          프레임 사이에 남는 것(입력이 돌린 각, 줌, 팬, 스프링 암 길이, 조준, look-ahead)은 `CameraModeState` 에 있다.
 *          1인칭(`FirstPersonCameraComponent`), 디렉터(`CameraDirectorComponent`)가 같은 계산을 부른다. 직교 시점도 디렉터의 모드(`OrthoTopDown`)다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

namespace sw
{
    struct CameraPose;
    struct CameraShakeOffset;

    class ICameraCollisionProbe;

    /** @brief 이번 프레임의 카메라 입력입니다. `InputSubsystem` 를 보는 컴포넌트가 채우고, 모드는 프리셋의 `<Input>` 이 받는 것만 씁니다. */
    struct CameraModeInput
    {
        float2  _lookDelta{};           ///< 시점 이동량(`Camera.Look`). 마우스면 픽셀이고, +y 는 화면 아래다
        float2  _pan{};                 ///< 앞 축과 오른쪽 축(-1..1)
        float32 _zoomNotches{ 0.0f };   ///< 줌 단계 수(`Camera.Zoom`). 휠 한 칸이나 패드 버튼 한 번이 1 이고, 스틱은 축 값 × 초당 단계 × 프레임 시간이다(`<stick axis="Y" scaleByDelta>`). + 는 확대다
        int32   _rotateSteps{ 0 };      ///< 회전 키(E 는 +1, Q 는 -1)
        uint8   _bLookHeld{ SW_FALSE }; ///< 시점 돌리기 버튼(오른쪽)을 누르고 있다
    };

    /**
     * @brief 모드가 프레임 사이에 보관하는 상태입니다. 새 프리셋을 켜면 새로 시작합니다(`reset`).
     * @details 요와 피치 오프셋은 입력이 돌린 것이며 프리셋 각에 더한다. 줌이 0 이면 프리셋 값(원근은 거리, 직교는 높이)을 쓴다.
     *          칸은 런타임 상태다 — 스냅숏 · 리플레이 키가 되살리지 않으면 흔들림 위상 · look-ahead 가 처음부터 다시 쌓여 되살린 카메라가 기록과 갈린다.
     *          돌리 곡선은 프리셋에서 다시 만드는 파생이라 싣지 않는다(`_bDollyPathBuilt` 도 함께 빠져 처음 평가가 다시 짓는다).
     */
    REFLECT()
    struct CameraModeState
    {
        REFLECT_BODY();

        PROPERTY( NoSave )
        SplinePath _dollyPath{}; ///< 돌리 레일 곡선. 처음 평가할 때 `<Dolly>` 의 점으로 한 번 만든다
        PROPERTY( RuntimeState )
        quaternion _springTargetRotation{}; ///< 회전 스프링이 지난 스텝에 따라간 목표
        PROPERTY( RuntimeState )
        float3 _springTargetPosition{}; ///< 위치 스프링이 지난 스텝에 따라간 목표(월드)
        PROPERTY( RuntimeState )
        float3 _springVelocity{}; ///< 위치 스프링의 속도(월드, m/s)
        PROPERTY( RuntimeState )
        float3 _springAngularVelocity{}; ///< 회전 스프링의 속도(월드 회전 벡터, rad/s)
        PROPERTY( RuntimeState )
        float3 _panOffset{}; ///< 이동 키가 옮긴 초점(월드)
        PROPERTY( RuntimeState )
        float3 _previousFocus{}; ///< 지난 프레임의 대상 초점. look-ahead 가 속도를 구할 때 쓴다
        PROPERTY( RuntimeState )
        float3 _lookAhead{}; ///< 부드럽게 따라가는 look-ahead 오프셋(월드)
        PROPERTY( RuntimeState )
        float3 _bobPreviousFocus{}; ///< 머리 흔들림이 지난 평가에 본 초점. 수평으로 간 거리를 구할 때 쓴다
        PROPERTY( RuntimeState )
        float32 _bobPhase{ 0.0f }; ///< 머리 흔들림 위상(rad). 간 거리로 간다
        PROPERTY( RuntimeState )
        float32 _bobWeight{ 0.0f }; ///< 머리 흔들림 크기 비율(0..1). 빠르기를 따라간다
        PROPERTY( RuntimeState, Min = 0 )
        float32 _bobDistance{ 0.0f }; ///< 아직 속도로 바꾸지 않은 누적 거리. 시간이 흐르지 않은 평가(틱 밖에서 눈 위치를 넣은 것)의 거리도 모은다
        PROPERTY( RuntimeState )
        float32 _yawOffset{ 0.0f }; ///< 마우스가 돌린 요(rad)
        PROPERTY( RuntimeState )
        float32 _pitchOffset{ 0.0f }; ///< 마우스가 돌린 피치(rad)
        PROPERTY( RuntimeState )
        float32 _rotateYaw{ 0.0f }; ///< 회전 키가 정한 요(rad)
        PROPERTY( RuntimeState )
        float32 _rotateYawShown{ 0.0f }; ///< 화면에 보이는 회전 요. `_rotateYaw` 를 `rotateTime` 동안 따라간다
        PROPERTY( RuntimeState )
        float32 _zoom{ 0.0f }; ///< 거리(원근) · 직교 높이. 0 이면 프리셋 값
        PROPERTY( RuntimeState, Min = 0 )
        float32 _time{ 0.0f }; ///< 이 모드로 흐른 시간(훑기 · 잡음)
        PROPERTY( RuntimeState )
        float32 _armLength{ -1.0f }; ///< 스프링 암의 지금 길이. 음수면 아직 없음
        PROPERTY( RuntimeState )
        float32 _armVelocity{ 0.0f }; ///< 스프링 암 길이가 바뀌는 속도(m/s)
        PROPERTY( RuntimeState )
        float32 _aimYaw{ 0.0f }; ///< 프레이밍이 정한 조준 요
        PROPERTY( RuntimeState )
        float32 _aimPitch{ 0.0f }; ///< 프레이밍이 정한 조준 피치
        PROPERTY( RuntimeState )
        uint8 _bAimValid{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bHasPreviousFocus{ SW_FALSE };
        PROPERTY( NoSave )
        uint8 _bArmBlocked{ SW_FALSE }; ///< 지난 평가에서 암이 막혀 당겨졌다(진단 · 테스트)
        PROPERTY( NoSave )
        uint8 _bDollyPathBuilt{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bHasBobFocus{ SW_FALSE };

        /** @brief 새로 시작합니다. 프리셋을 켤 때 부릅니다. */
        void reset() { *this = CameraModeState{}; }
        /** @brief 감쇠 스프링을 @p pose 에 멈춘 채로 다시 시작합니다. 화면이 포즈에 바로 붙을 때 부릅니다. */
        SW_GAME_API void restartDamping( const CameraPose& pose );

        // 아래는 상태 @p inoutState 를 마지막 인자로 받는 정적 함수다. 프리셋 · 대상 · 시간이 앞에 오는 계산 순서를 그대로 둔다.
        /**
         * @brief 입력을 상태에 더합니다. 프리셋의 `<Input>` 이 받는 것만 쓰고 `<Confiner>` 의 피치와 줌 범위로 자릅니다.
         * @details 마우스 시점의 피치는 화면 아래로 끌면 아래(+)이다.
         *          휠 한 칸마다 줌에 `zoomStep`(확대) 또는 1/`zoomStep`(축소)을 곱한다.
         *          이동은 지금 보이는 요 기준이고, 직교 시점은 화면 높이에 비례한다. 확대할수록 느려져서 화면에서 보이는 빠르기가 같다.
         */
        SW_GAME_API static void applyInput( const CameraPresetDef& def, const CameraModeInput& input, float32 deltaTime, CameraModeState& inoutState );

        /**
         * @brief 프리셋을 대상과 상태로 평가해 포즈를 냅니다. 감쇠, 블렌드, 흔들림을 적용하기 전의 포즈입니다.
         * @details @p pProbe 가 있고 `<Collision>` 이 켜져 있으면 암을 쓸어 본다.
         *          시간(@p deltaTime)에 따라 상태의 시간, look-ahead, 회전 요 따라가기, 암 회복, 조준 감쇠가 흐른다.
         *          계산 순서는 다음과 같다.
         *          줌과 그룹 맞추기, 각(프리셋과 입력과 훑기를 더하고 피치는 제약으로 자름), 피벗(모드별로 look-ahead, 팬, 직교 초점 상자),
         *          위치(피벗에서 거리만큼 뒤), 스프링 암, 프레이밍(조준), 카메라 상자 순이다.
         *          피벗 오프셋에는 `CameraViewDef::computeOffsetScale`, 원근 거리에는 `computeTargetScale` 을 곱한다.
         */
        [[nodiscard]] SW_GAME_API static CameraPose evaluate( const CameraPresetDef& def, const CameraTarget& target, float32 deltaTime, CameraModeState& inoutState,
                                                              const ICameraCollisionProbe* pProbe );

        /**
         * @brief 머리 흔들림(`<HeadBob>`)을 대상 초점 @p focus 의 수평 이동으로 계산해 오프셋을 냅니다. 진폭이 0 이면 0 이고 상태도 건드리지 않습니다.
         * @details 위상은 간 거리로, 크기는 속도(모은 거리 ÷ @p deltaTime)로 정한다. @p deltaTime 이 0 인 평가(틱 밖에서 눈 위치를 넣은 것)는 거리만 모으고,
         *          다음에 시간이 흐른 평가가 그 거리로 빠르기를 구한다. 그래서 같은 프레임에 여러 번 불러도 위상이 겹쳐 가지 않는다.
         */
        [[nodiscard]] SW_GAME_API static CameraShakeOffset computeHeadBob( const CameraHeadBobDef& headBob, const float3& focus, float32 deltaTime, CameraModeState& inoutState );

        /** @brief 프리셋을 대상에 맞춰 새 상태로 풉니다. 입력, 암, 프레이밍 상태가 없고 시간은 0 입니다. 순수 함수입니다. */
        [[nodiscard]] SW_GAME_API static CameraPose evaluatePreset( const CameraPresetDef& def, const CameraTarget& target );

        /** @brief @p from 에서 @p to 를 보는 요와 피치(rad, 피치는 +가 아래)입니다. 같은 점이면 0 입니다. */
        SW_GAME_API static float2 computeLookAngles( const float3& from, const float3& to );
    };
} // namespace sw
