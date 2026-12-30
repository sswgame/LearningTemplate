/**
 * @file StateHashHistorySubsystem.h
 * @brief 활성 씬 상태 해시(`GameObjectHash`)의 틱별 이력입니다 — 두 프로세스의 상태가 처음 어긋난 틱을 찾는 데 씁니다.
 * @details 엔진 서비스 하나이고 게임 스레드만 씁니다. 용량 0(기본)이면 꺼져 있어 해시를 계산하지 않습니다(`-gv_stateHashHistory=N`).
 *          전용 서버는 자기 틱 번호로, 클라이언트(App)는 서버가 알린 틱 번호(`NetSessionSubsystem` 의 프레임 끝 훅)로 남겨 두 이력의 틱이 같은 뜻이다.
 *          읽기와 답 글(개발 명령 `state.hash*` · 에디터 Sync 탭)은 EngineDev 의 `StateHashHistoryReport` 가 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/World/Scene/GameObjectHash.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 틱 하나의 해시입니다. */
    struct StateHashSample
    {
        uint64 _tick{ 0 };
        uint64 _hash{ 0 };
    };

    /**
     * @class IStateHashProvider
     * @brief 씬 트랜스폼 말고 키트가 가진 상태(파괴 구조 · 롤백 상태 바이트 …)의 해시를 이력에 이름 붙은 줄로 남기게 하는 제공자입니다.
     * @details `StateHashHistorySubsystem::registerChannel` 로 등록하면 이력이 틱을 남길 때(`recordActiveScene`) 같은 호스트 틱에 `trySampleStateHash` 를 부른다.
     *          제공자가 틱 번호를 바꿀 수 있다 — 롤백처럼 호스트 틱이 아니라 자기 프레임 번호가 두 프로세스의 같은 시각인 키트가 그렇게 한다.
     */
    class IStateHashProvider
    {
    public:
        IStateHashProvider()          = default;
        virtual ~IStateHashProvider() = default;

        IStateHashProvider( const IStateHashProvider& )            = default;
        IStateHashProvider& operator=( const IStateHashProvider& ) = default;

        /** @brief 호스트 틱 @p hostTick 에 남길 샘플을 @p outSample 에 씁니다. 지금 남길 것이 없으면 false 입니다(그 틱은 이 줄에 비어 있다). 게임 스레드에서 불립니다. */
        [[nodiscard]] virtual bool trySampleStateHash( uint64 hostTick, StateHashSample& outSample ) const = 0;
    };

    /**
     * @class StateHashHistorySubsystem
     * @brief 최근 N 틱의 해시 이력(링 버퍼)입니다. 서버가 틱마다 `record` 하고 개발 명령이 읽습니다.
     * @details 엔진 서비스입니다(`engine::EngineScopeUtil::findSubsystem<StateHashHistorySubsystem>()`) — 서비스 범위가 소유한다. 용량은 개발 도구가 실행 인자
     *          `-gv_stateHashHistory=N` 으로 정한다(`Dev/Tools/DevToolsHostSubsystem.cpp` 의 `StateHashRecorderSubsystem` — 0 이면 끈 채로 둔다. 배포 호스트는 DevTools 가 없어 늘 꺼져 있다).
     *          씬 해시 줄(기본) 말고 키트가 이름 붙은 줄(`registerChannel`)을 더한다 — 줄마다 같은 용량의 링이고 샘플 형식 · 비교(`tryGetFirstDivergence`)가 같다.
     *          이름 붙은 줄은 구독이 풀려도(키트 종료) 이력을 남긴다. 같은 이름으로 다시 등록하면 그 줄을 이어 쓴다.
     */
    REFLECT( DevReflect )
    class SW_API StateHashHistorySubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 진단 해시 기록
        SW_SUBSYSTEM_NAME( "StateHashHistorySubsystem", MemoryTag::Scene );
        /** @brief 이름 붙은 줄의 상한입니다(풀린 줄도 센다). 넘으면 등록을 거절합니다. */
        static constexpr uint32 kMaxChannels = 8;
        /** @brief 씬 줄을 뜻하는 이름입니다(명령 인자에서 이름을 생략한 것과 같다). */
        static constexpr const utf8* kSceneChannelName = "scene";

        /** @brief 이름 붙은 줄의 이름이 맞는지 봅니다(`[a-z0-9_.-]`, 1 ~ 32 자, 씬 줄의 이름 `scene` 은 쓸 수 없다). 명령 인자 · 로그 줄에 그대로 실려 공백이 없어야 한다. */
        [[nodiscard]] static bool isValidChannelName( string_view name );

        void        resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8* findGameInstanceStateName() const override;

        /** @brief 담을 틱 수를 정합니다(0 이면 끄고 비웁니다). */
        void setCapacity( uint32 capacity );
        bool isRecording() const { return _capacity > 0; }

        /**
         * @brief 키트의 상태 해시 줄을 @p name 으로 더합니다. 구독이 살아 있는 동안 `recordActiveScene` 이 @p pProvider 를 불러 같은 이력에 남깁니다.
         * @return 이름이 형식에 안 맞거나 이미 다른 제공자가 쓰고 있거나 줄이 상한(`kMaxChannels`)을 넘으면 오류를 남기고 빈 구독(`isActive` 가 false)입니다.
         */
        [[nodiscard]] Subscription registerChannel( string_view name, const IStateHashProvider* pProvider );

        /**
         * @brief 활성 씬의 해시를 틱 @p tick 으로 남깁니다. 켜져 있지 않거나, 엔진 서비스 · 활성 씬이 없거나, 가장 최근 샘플이 이미 이 틱이면 아무 일도 없습니다.
         * @details 클라이언트는 프레임마다 부르고 서버 틱이 바뀐 프레임만 남는다(같은 틱을 두 번 남기면 비교가 같은 틱의 두 값을 본다).
         */
        void recordActiveScene( uint64 tick );
        /** @brief 남은 샘플 중 가장 최근 것입니다(없으면 false). */
        [[nodiscard]] bool tryGetLatest( StateHashSample& outSample ) const;

    private:
        /** @brief 링 버퍼 하나입니다(틱 오름차순으로 쌓이고 가득 차면 가장 오래된 칸부터 덮는다). 용량은 이력이 정한다(`setCapacity`). */
        using Ring = RingBuffer<StateHashSample, kRingDynamicCapacity>;

        /** @brief 이름 붙은 줄 하나입니다. 제공자가 nullptr 이면 구독이 풀렸고 이력만 남은 줄이다. */
        struct Channel
        {
            string                    _name;
            const IStateHashProvider* _pProvider{ nullptr };
            Ring                      _ring;
        };

        /** @brief 가장 새 표본입니다. 비었으면 false 입니다. */
        [[nodiscard]] static bool tryGetLatestFrom( const Ring& ring, StateHashSample& outSample );

        /** @brief 제공자의 등록 구독이 풀렸습니다. 그 제공자가 맡은 줄을 비웁니다(이력은 남긴다). 주소로만 찾는다. */
        void releaseProvider( const IStateHashProvider* pProvider );

        /** @brief 등록된 제공자마다 호스트 틱 @p hostTick 의 샘플을 받아 자기 줄에 남깁니다(`recordActiveScene` 이 씬 해시 뒤에 부른다). 켜져 있지 않으면 아무 일도 없습니다. */
        FUNCTION( TestCallable )
        void recordChannels( uint64 hostTick );
        /** @brief 틱 하나를 남깁니다. 가득 차면 가장 오래된 것을 덮습니다. 켜져 있지 않으면 아무 일도 없습니다. */
        FUNCTION( TestCallable )
        void record( uint64 tick, uint64 hash );

    private:
        Ring                   _scene; ///< 씬 줄
        vector<Channel>        _listChannel;
        vector<GameObjectHash> _listGameObject; ///< `recordActiveScene` 이 틱마다 다시 쓰는 목록(이름 버퍼를 틱마다 다시 잡지 않는다)
        uint32                 _capacity{ 0 };
        /** @brief 제공자 등록의 구독입니다. 풀리면 `releaseProvider` 가 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        Subscription::Target<const IStateHashProvider> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<const IStateHashProvider>::ReleaseFunction, &StateHashHistorySubsystem::releaseProvider, this ) };

        SW_SUBSYSTEM_SLOT( StateHashHistorySubsystem, Optional, GameVisible );
    };
} // namespace sw
