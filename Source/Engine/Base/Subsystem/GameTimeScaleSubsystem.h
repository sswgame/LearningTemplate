/**
 * @file GameTimeScaleSubsystem.h
 * @brief 게임 시간 배율(슬로 모션 · 빨리 감기)입니다. 호스트의 프레임 시간이 이 값을 곱해 게임 업데이트 · 씬 틱 · 고정 스텝으로 흐릅니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/FrameClock.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 게임 시간을 멈추는 까닭입니다(`GameTimeScaleSubsystem::addPauseRequest`). */
    ENUM()
    enum class GamePauseReason : uint8
    {
        Player = 0, ///< 플레이어가 멈췄다(정지 메뉴 · 포토 모드). 시간을 다른 기계와 함께 쓰는 동안은 듣지 않는다
        Host,       ///< 호스트가 붙잡았다(시나리오 시작 전). 늘 듣는다
    };
    constexpr uint32 kGamePauseReasonCount = 2;

    /** @brief 배속 프레임의 앞 걸음이 씬 진행까지 끝날 때마다 불리는 걸음 처리기입니다. `GameStepFlow::EndFrame` 을 돌려주면 남은 걸음을 버리고 그 프레임을 닫습니다. */
    using GameStepHandlerDelegate = Delegate<build::PresentInDev<GameStepFlow()>>;

    /**
     * @class GameTimeScaleSubsystem
     * @brief 게임 시간 배율입니다. 값은 전역 변수 `gv_timeScale` 하나에 있습니다(에디터 툴바 · 전역 변수 패널 · 콘솔 `timescale` 이 같은 값을 씁니다).
     * @details 0 이면 게임 시간이 멈춥니다(에디터 UI 와 에디터 카메라는 자기 시간으로 계속 돕니다). `set` 은 범위 밖을 `kMinScale` · `kMaxScale` 로 자르고, 콘솔 · 명령줄의 전역 변수 쓰기는 범위 밖을 거절합니다(`SW_GLOBAL_VARIABLE_RANGE`).
     *          정지 요청 수와 이번 프레임의 실제 경과는 이 서비스(서비스 범위 — `EngineScopeUtil` · `GameInstanceSubsystem` · `EditorSubsystem` 의 `getSubsystem<GameTimeScaleSubsystem>()`)가 든다(정적 칸이 아니다).
     */
    REFLECT( DevReflect )
    class SW_API GameTimeScaleSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "GameTimeScaleSubsystem", MemoryTag::EngineMisc );
        static constexpr float32 kMinScale = 0.0f;
        static constexpr float32 kMaxScale = 16.0f;

        GameTimeScaleSubsystem();

        /** @brief 지금 배율입니다(범위로 자른 값). 정지 요청이 하나라도 걸려 있으면 0 입니다. */
        float32 get() const;
        /** @brief 정한 배율입니다(범위로 자른 값, 정지 요청과 무관). 요청이 모두 풀리면 `get` 이 이 값이 된다. */
        float32 getSetting() const;
        /** @brief 듣는 정지 요청이 하나라도 걸려 있으면 true 입니다(정지 메뉴 · 로딩 화면 — 멈춘 편집기에서는 첫 Play 까지 로딩 화면이 남는다). */
        bool isPaused() const;
        /** @brief 배율을 정합니다(범위로 자릅니다). 정지 요청과 따로 남습니다 — 요청이 모두 풀리면 이 값으로 돌아갑니다. */
        void set( float32 scale );
        /**
         * @brief 게임 시간을 멈추는 요청을 하나 겁니다. 돌려준 구독이 요청의 주인이며, 풀리거나 사라지면 요청도 풀립니다. 요청은 쌓이고, 하나라도 있으면 멈춥니다.
         * @details `gv_timeScale` 은 바꾸지 않습니다(에디터 · 콘솔이 정한 배율이 남는다). 걸기와 풀기를 따로 부르게 두면 건 쪽이 사라지는 길마다 풀기를 되풀이해 적어야 하고, 하나를 빠뜨리면 게임이 영영 멈춘다.
         */
        [[nodiscard]] Subscription addPauseRequest( GamePauseReason reason );
        /**
         * @brief 이 세계의 시간을 다른 기계와 함께 씁니다(네트워크 세션). 쥔 동안 `GamePauseReason::Player` 요청은 걸려 있어도 듣지 않습니다.
         * @details 한 기계만 멈추면 서버와 다른 플레이어는 계속 흘러 그 기계의 시간만 뒤처진다(언리얼은 클라이언트의 `SetPause` 를 거절한다). 요청은 남아 세션이 끝나면 다시 듣는다.
         */
        [[nodiscard]] Subscription shareWorldTime();
        /** @brief 지금 걸린 정지 요청 수입니다(듣지 않는 요청도 센다). */
        uint32 getPauseRequestCount() const;
        /**
         * @brief 이번 프레임의 실제 경과(배율 · 정지와 무관, 최대 델타로 자름)를 적습니다. `Engine::beginFrame` 이 호스트에게 받은 값으로 부릅니다
         *        (App 은 `FrameClock::Time::_unscaledDeltaTime`, 서버는 틱 길이). 엔진 없이 게임 인스턴스를 돌리는 쪽은 이 서비스를 세워 직접 적습니다.
         * @details 게임이 멈춰도 도는 것, 곧 런타임 UI(정지 메뉴의 애니메이션 · 탐색 반복) · 화면 전환 페이드 · 로딩 화면이 읽습니다(유니티 `Time.unscaledDeltaTime`).
         */
        void setUnscaledDeltaTime( RealSeconds deltaTime );
        /**
         * @brief 이번 프레임의 실제 경과입니다. 적은 적이 없으면 단언으로 멈춥니다.
         * @details 대신할 값(ImGui 벽시계 · 배율 걸린 경과)을 받지 않습니다 — 받으면 호출부마다 다른 시간을 고르고, 시나리오 녹화(벽시계)와 재생(고정 스텝)이 어긋납니다.
         */
        RealSeconds getUnscaledDeltaTime() const;
        /**
         * @brief 걸음 처리기를 겁니다. 칸은 하나이고(이미 차 있으면 단언) 건 쪽이 `unregisterStepHandler` 로 뗀다.
         * @details 자동화 실행기가 건다. 배속 프레임의 걸음을 시나리오 프레임으로 세고, 붙잡은 조건이 선 걸음에서 프레임을 닫아 1 배속과 같은 걸음에서 놓는다.
         *          처리기가 없으면 배속은 걸음을 모두 돈다(플레이어가 건 배속).
         */
        void registerStepHandler( GameStepHandlerDelegate handler )
        {
            SW_ASSERT( _stepHandler.isBound() == false );
            _stepHandler = std::move( handler );
        }
        /** @brief 걸음 처리기 칸을 비웁니다. */
        void unregisterStepHandler() { _stepHandler = {}; }
        /** @brief 배속 프레임의 앞 걸음 하나가 씬 진행까지 끝났습니다(호스트 루프가 걸음마다 부른다). 걸린 처리기의 답이고, 처리기가 없으면 이어 돕니다. */
        [[nodiscard]] GameStepFlow notifyStepEnded() const { return _stepHandler.isBound() ? _stepHandler() : GameStepFlow::Continue; }

    private:
        /** @brief 정지 요청 하나의 구독이 풀렸습니다(@p reason 은 `GamePauseReason`). */
        void releasePauseRequest( uint64 reason );
        /** @brief 시간을 함께 쓰는 구독이 풀렸습니다. */
        void releaseWorldTimeShare( uint64 unusedID );
        /** @brief 구독이 풀릴 때 @p count 를 하나 내립니다. 이미 0 이면(건 것보다 많이 풀었다) @p pWhat 과 함께 멈춥니다. */
        FUNCTION( TestCallable )
        static void releaseCount( atomic<uint32>& count, const utf8* pWhat );

    private:
        atomic<uint32> _arrPauseRequestCount[kGamePauseReasonCount]; ///< 까닭마다 걸린 정지 요청 수(`addPauseRequest`)
        atomic<uint32> _worldTimeShareCount;                         ///< 시간을 함께 쓰는 쪽의 수(`shareWorldTime`)
        float32        _unscaledDeltaSeconds;                        ///< 이번 프레임의 실제 경과(-1 = 아직 적지 않았다)
        /** @brief 배속 프레임의 걸음 처리기입니다(`registerStepHandler`). 비어 있으면 걸음을 모두 돈다. */
        GameStepHandlerDelegate      _stepHandler;
        Subscription::Target<uint64> _pauseSubscriptionTarget;
        Subscription::Target<uint64> _worldTimeShareSubscriptionTarget;

        SW_SUBSYSTEM_SLOT( GameTimeScaleSubsystem, Required, GameVisible );
    };
} // namespace sw
