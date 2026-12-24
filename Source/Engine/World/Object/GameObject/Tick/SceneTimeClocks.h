/**
 * @file SceneTimeClocks.h
 * @brief 씬 하나의 시계 트리입니다: 세계 → 기본 묶음 · 오브젝트.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/GameObject/Tick/TickTurn.h"

namespace sw
{
    /**
     * @class SceneTimeClocks
     * @brief 시계마다 배속 · 정지 요청 · 부모를 갖고, 실효 배속은 조상의 곱입니다. `GameObjectManager` 가 하나씩 듭니다.
     * @details 트리의 위쪽은 씬 밖에 있습니다: 실제 시간(UI · 정지 메뉴, `GameTimeScaleSubsystem::getUnscaledDeltaTime`) → 게임 시간(`gv_timeScale` · 정지 요청,
     *          호스트가 `update` 에 넘기는 델타) → 여기의 세계 시계. 세계 아래에 기본 묶음이 있고, 자기 시계가 없는 오브젝트는 모두 기본 묶음입니다. 시간 정지
     *          스킬은 기본 묶음을 멈추고 움직일 오브젝트만 세계 바로 아래의 자기 시계에 둡니다 — 세계를 0 으로 하면 곱이라 아무도 못 움직인다(언리얼
     *          `CustomTimeDilation` 도 월드 배율에 곱한다).
     *          배속이 음수면 그 시계는 시간이 흐르지 않고(델타 0) 되감을 양(`getRewindDelta`)만 냅니다. 시뮬레이션은 거꾸로 계산하지 않고, 기록한 쪽
     *          (`RewindComponent`)이 그 양만큼 기록을 거슬러 읽습니다.
     *          게임 스레드에서, 틱 밖에서 바꿉니다. 바꾼 값은 다음 `beginFrame` 부터 듣습니다.
     *
     *          배속이 1 을 넘으면 델타를 키우지 않고 1 배속 크기의 걸음을 여러 번 돕니다(같은 결과가 빨라진다). 세계 시계는 `GameObjectManager::update` 가
     *          씬 한 프레임을 `computeStepCount` 번 돌고, 세계보다 빠른 시계는 한 걸음 안에서 틱만 `getTickPassCount` 번 나눠 돈다(`beginTickPass`).
     */
    class SW_API SceneTimeClocks
    {
    public:
        static constexpr uint16  kWorldClock        = 0;
        static constexpr uint16  kDefaultGroupClock = 1;
        static constexpr float32 kMinScale          = -16.0f;
        static constexpr float32 kMaxScale          = 16.0f;
        /** @brief `GameObject::setTimeClock` 값: 자기 시계 없이 부모의 시계를 물려받습니다(루트면 기본 묶음). */
        static constexpr uint16 kInheritClock = 0xFFFF;

        SceneTimeClocks();

        SceneTimeClocks( const SceneTimeClocks& )            = delete;
        SceneTimeClocks& operator=( const SceneTimeClocks& ) = delete;

        /** @brief 시계의 배속을 정합니다. 범위 밖(NaN 포함) · 없는 시계면 그대로 두고 false 입니다. */
        [[nodiscard]] bool setScale( uint16 clock, float32 scale );
        /** @brief 시계 자신에게 정한 배속입니다(조상 · 정지 요청과 무관). */
        float32 getScale( uint16 clock ) const;
        /** @brief 실효 배속(자기와 조상의 곱)입니다. 자기나 조상에 정지 요청이 있으면 0 입니다. */
        float32 computeScale( uint16 clock ) const;
        /** @brief 시계를 멈추는 요청을 하나 겁니다. 요청은 쌓이고, 돌려준 구독이 풀리면 그 요청이 풀립니다. */
        [[nodiscard]] Subscription addPauseRequest( uint16 clock );
        /** @brief @p parent 아래에 시계를 더하고 번호를 줍니다. 새 시계가 지나온 시간은 세계에서 이어 셉니다. */
        uint16 addClock( uint16 parent );
        /** @brief `addClock` 으로 더한 시계의 부모를 바꿉니다. 없는 시계 · 순환이면 그대로 두고 false 입니다. */
        [[nodiscard]] bool setParent( uint16 clock, uint16 parent );
        /** @brief 그 시계의 부모입니다. */
        uint16 getParent( uint16 clock ) const;
        /** @brief 그 시계가 지금까지 흐른 시간(초)입니다. */
        float64 getElapsedSeconds( uint16 clock ) const;
        /** @brief `addClock` 으로 더한 시계를 지웁니다. 자식 시계는 지운 시계의 부모로 옮깁니다. */
        void removeClock( uint16 clock );

        /** @brief 배속 @p scale 의 시간을 1 배속 크기를 넘지 않는 걸음으로 나누는 수입니다(올림, 1 이하 · NaN 이면 1). */
        static uint32 computeStepCount( float32 scale );
        /**
         * @brief 게임 시간의 이번 프레임 델타로 모든 시계를 한 걸음 진행합니다(`GameObjectManager::update`).
         * @param worldStepCount 이 프레임을 몇 걸음으로 나눠 부르는지입니다. 걸음마다 시계는 델타의 1 / @p worldStepCount 에 배속을 곱해 흐릅니다.
         */
        void beginFrame( GameSeconds hostDeltaTime, uint32 worldStepCount = 1 );
        /** @brief 이번 걸음에 틱을 몇 번 나눠 도는지입니다(세계보다 빠른 시계의 걸음 수 중 가장 큰 것). */
        uint32 getTickPassCount() const { return _tickPassCount; }
        /**
         * @brief 틱 @p pass 번째(0 부터)의 시계별 시간입니다. 걸음을 다 돈 시계는 `_bDone` 입니다. 다음 `beginTickPass` · `beginFrame` 까지 유효합니다.
         * @details 1 번째부터 `endTickPasses` 까지 `isRepeatPass` 가 참입니다.
         */
        span<const TickFrameTime> beginTickPass( uint32 pass );
        /** @brief 나눠 도는 틱을 마칩니다. */
        void endTickPasses() { _bRepeatPass = SW_FALSE; }
        /** @brief 같은 물리 프레임 안의 두 번째 이후 틱인가입니다 — 물리 프레임마다 쌓는 입력(힘 · 표면 속도 · 필드)은 첫 틱 것만 받습니다. */
        bool isRepeatPass() const { return _bRepeatPass != SW_FALSE; }
        /** @brief 이번 프레임의 시계별 시간입니다. 번호가 곧 자리입니다. 다음 `beginFrame` 까지 유효합니다(`addClock` 은 건드리지 않는다). */
        span<const TickFrameTime> getFrameTimes() const { return span<const TickFrameTime>{ _listFrameTime.data(), _listFrameTime.size() }; }
        /** @brief 이번 프레임에 그 시계로 흐른 시간입니다(0 이상). */
        GameSeconds getDelta( uint16 clock ) const;
        /** @brief 이번 프레임에 그 시계가 되감을 시간입니다(실효 배속이 음수일 때만 0 보다 크다). */
        GameSeconds getRewindDelta( uint16 clock ) const;
        /**
         * @brief 이번 프레임에 그 시계가 세계 시계의 몇 배로 흐르는지입니다(같으면 1, 음수 배속은 0) — 세계 델타를 받는 곳이 오브젝트 몫을 곱해 씁니다.
         * @details 델타를 나누지 않고 `beginFrame` 이 정한 배속의 비를 냅니다(부동소수 잡음이 물리에 들지 않게).
         */
        float32 getRelativeScale( uint16 clock ) const;

    private:
        struct Clock
        {
            float64     _elapsedSeconds{ 0.0 };
            float32     _scale{ 1.0f };
            float32     _frameScale{ 1.0f }; ///< 이번 프레임의 실효 배속
            GameSeconds _rewindDelta{};
            uint32      _pauseCount{ 0 };
            uint32      _generation{ 0 }; ///< 지운 자리를 다시 쓸 때 올린다 — 지난 시계의 정지 구독이 새 시계를 풀지 않는다
            uint32      _stepCount{ 1 };  ///< 이번 걸음에 이 시계의 틱을 도는 수
            uint16      _parent{ 0 };
            uint8       _bUsed{ SW_FALSE };
        };

        bool isUsed( uint16 clock ) const { return clock < _listClock.size() && _listClock[clock]._bUsed != SW_FALSE; }
        /** @brief 정지 요청의 구독이 풀렸습니다(@p token 은 세대와 시계 번호). */
        void releasePauseRequest( uint64 token );

    private:
        vector<Clock>         _listClock;
        vector<TickFrameTime> _listFrameTime;
        vector<TickFrameTime> _listPassTime; ///< `beginTickPass` 가 채우는 나눠 도는 틱의 시간
        SubscriptionList<>    _pauseSubscriptions;
        uint32                _tickPassCount;
        uint8                 _bRepeatPass;
    };
} // namespace sw
