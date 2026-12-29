/**
 * @file AdventureTargeting.h
 * @brief 젤다의 주목(Z 주목)입니다. 버튼을 누르면 대상을 잡고(대상이 없으면 카메라만 앞으로 맞추는 평행 주목), 잡은 동안 옆 입력은 대상을 도는 옆걸음이 됩니다.
 *        점프와 뒤 입력은 뒤로 공중제비, 점프와 옆 입력은 옆 뛰기 회피입니다.
 * @details 대상을 고르고, 넘기고, 놓치는 일은 기반 `LockOnSelector` 가 맡는다. 이 파일은 그 위의 "주목 중 몸놀림" 상태 기계만 가진다.
 *          좌표는 +Y가 위이고, 오른쪽은 앞 × 위의 반대 방향이다(앞이 +Z면 오른쪽이 +X).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 주목 상태입니다. */
    ENUM()
    enum class AdventureTargetingState : uint8
    {
        Free = 0,     ///< 주목하지 않는다
        Parallel,     ///< 버튼은 누르고 있지만 대상이 없다. 카메라가 앞을 본다(옆걸음은 된다)
        Locked,       ///< 대상을 보고 선다
        StrafeLeft,   ///< 대상을 왼쪽으로 돈다
        StrafeRight,  ///< 대상을 오른쪽으로 돈다
        Backflip,     ///< 뒤로 공중제비(회피)
        SideHopLeft,  ///< 왼쪽 옆 뛰기(회피)
        SideHopRight, ///< 오른쪽 옆 뛰기(회피)
    };

    /** @brief 주목 설정입니다. 시간 단위는 초입니다. 값은 데이터에 있고 코드에는 기본값이 없다(록온 거리 · 각은 `LockOnRules` 의 몫). */
    REFLECT()
    struct SW_KIT_API AdventureTargetingRules
    {
        REFLECT_BODY();
        PROPERTY()
        LockOnRules _lockOn{};
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _deadZone{ 0.0f }; ///< 이 값 아래의 입력은 없는 것으로 본다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _backflipDuration{}; ///< 회피 동작 동안은 다른 입력을 받지 않는다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _sideHopDuration{};
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _evadeInvulnerable{}; ///< 회피를 시작하고 이 시간 동안은 무적이다(게임이 `isInvulnerable` 로 확인한다)
        PROPERTY( Required, Min = 0.0, Units = "m/s" )
        float32 _evadeSpeed{ 0.0f }; ///< 옆 뛰기 · 뒤 공중제비가 몸을 옮기는 빠르기
    };

    class Archive;

    /**
     * @class AdventureTargeting
     * @brief 플레이어 한 명의 주목 상태입니다. 매 틱 `update` 에 대상 후보, 이동 입력(x는 오른쪽, y는 앞, −1..1), 점프를 넘깁니다.
     */
    REFLECT()
    class SW_KIT_API AdventureTargeting
    {
    public:
        REFLECT_BODY();

        AdventureTargeting();

        void initialize( const AdventureTargetingRules& settings );

        /** @brief 주목 버튼을 눌렀을 때 호출합니다. 대상을 잡았으면 true 를 반환하고, 못 잡았으면 평행 주목이 됩니다. */
        bool press( const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate );
        /** @brief 주목 버튼을 뗐을 때 호출합니다. 대상을 놓습니다. 회피 중이면 회피와 무적은 끝까지 가고, 그 뒤 `Free` 가 됩니다. */
        void release();
        /** @brief 잡은 채로 다음 대상으로 넘깁니다(@p direction 이 1이면 오른쪽, −1이면 왼쪽). */
        uint64 cycleTarget( const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate, int32 direction );
        /** @brief 한 틱 진행합니다. 대상 유지 여부와 몸놀림 상태를 갱신합니다. */
        AdventureTargetingState update( const float3& eye, const vector<LockOnCandidate>& listCandidate, const float2& moveInput, bool bJumpPressed, GameSeconds frameTime );
        /** @brief 회피(옆 뛰기 · 뒤 공중제비) 동안 몸을 옮기는 속도(XZ, m/s)입니다. 회피가 아니면 0 입니다. 옆 뛰기는 대상을 도는 접선 쪽입니다. */
        float3 computeEvadeVelocity( const float3& position, const float3& cameraForward ) const;

        AdventureTargetingState getState() const { return _state; }
        bool                    hasTarget() const { return _selector.hasTarget(); }
        const float3&           getTargetPosition() const { return _targetPosition; }
        bool                    isHeld() const { return _bHeld == SW_TRUE; }
        bool                    isInvulnerable() const { return _invulnerable.isActive(); }

        /**
         * @brief 표적 선택 상태(표적, 숨은 시간), 표적 위치, 회피, 무적 남은 시간, 몸놀림 상태, 버튼 누름 여부를 씁니다. 설정은 `initialize` 에서 받은 것이라 싣지 않습니다.
         *        모두 리플렉션 상태 칸이다(표적 선택은 안쪽 구조체, 두 `Countdown` 은 값 형식의 상태 코덱).
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_REFLECTED_STATE_IO()

    private:
        friend struct AdventureTargetingTestAccess; ///< 테스트만 비공개 멤버를 본다

        void refreshTargetPosition( const vector<LockOnCandidate>& listCandidate );
        /**
         * @brief 이동 입력을 월드 방향(XZ, 길이는 입력 크기)으로 바꿉니다. 대상을 잡았으면 대상 쪽이 앞이 되어 옆 입력이 대상을 도는 원의 접선이 되고,
         *        아니면 @p cameraForward 가 앞입니다.
         */
        float3 computeMoveDirection( const float3& position, const float3& cameraForward, const float2& moveInput ) const;

    private:
        PROPERTY( NoSave )
        AdventureTargetingRules _settings;
        PROPERTY( RuntimeState )
        LockOnSelector _selector{};
        PROPERTY( RuntimeState )
        float3 _targetPosition{};
        PROPERTY( RuntimeState )
        Countdown _evade{};
        PROPERTY( RuntimeState )
        Countdown _invulnerable{};
        PROPERTY( RuntimeState )
        AdventureTargetingState _state{ AdventureTargetingState::Free };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bHeld{ SW_FALSE };
    };
} // namespace sw
