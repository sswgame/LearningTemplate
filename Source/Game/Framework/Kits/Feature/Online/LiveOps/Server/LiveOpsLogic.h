/**
 * @file LiveOpsLogic.h
 * @brief 라이브 운영 로직입니다. 이벤트 정의 다시 읽기(서버 설정의 주기와 버스), 계정별 열린 이벤트 계산(원격 설정 값 해석), 경계 알림 판정, 운영의 변경(감사 기록과 한 트랜잭션)을 처리합니다. 전송은 모릅니다.
 * @details - 정의는 영속 테이블 `liveops_event` 에 있으며 키는 이벤트 id 이다. 운영 도구(Game_Admin, 게임 조립)가 `setEvent` 나 `removeEvent` 로 바꾸면 버스 `liveops.changed` 로 다른 서버가 바로 다시 읽는다.
 *            버스는 최대 한 번만 배달하므로 주기적인 읽기가 놓친 변경을 메운다.
 *          - 매개변수 값이 `@<설정 키>` 이면 원격 설정(`RemoteConfig`)의 문자열이나 정수로 해석한다. 이벤트를 다시 쓰지 않고 값을 운영 설정으로 바꿀 수 있다.
 *            기능 플래그 `feature.liveops` 가 꺼지면 아무 이벤트도 보이지 않는다. 플래그가 없으면 켜진 것으로 본다. 긴급 스위치이다.
 *          - 열린 이벤트 목록, 회차 끝, 원격 설정 번들의 해시가 바뀌면 `takeStateChange` 가 true 를 반환한다. 시작, 끝, 회차 경계, 다시 읽기가 해당한다. 바인딩이 모든 클라이언트에 "다시 받아라" 를 알린다.
 *
 *          PlayFab LiveOps(타이틀 데이터와 예약)와 Unity Remote Config(조건, 출시 비율, 일정)에 해당한다. 일정은 영속 테이블과 버스로, 값은 원격 설정으로 관리해서 두 원본을 섞지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsTypes.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/IPushNotificationProvider.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventControl.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceAuditedWriteQueue.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ServiceStore;
    class RemoteConfig;
    class ServerBus;
    struct LiveOpsStateReply;
    struct LiveOpsStateRequest;
    struct ServiceTTLRule;

    /**
     * @brief 라이브 이벤트 시작 푸시의 약속입니다. 서버와 앱이 같은 이름을 씁니다.
     * @details 이벤트 매개변수에 `push.title` · `push.body`(현지화 키, 원격 설정 `@키` 가능)가 있으면 이벤트가 열릴 때 지역 토픽으로 한 번 보낸다. `push.link` 는 앱이 열 화면이다.
     *          토픽은 지역마다 `liveops.<지역>`, 지역 제한이 없는 이벤트는 `liveops.all` 이다 — 앱이 자기 지역의 토픽을 구독한다. 문구는 현지화 키라 기기가 자기 언어로 풀어서
     *          언어 토픽은 따로 두지 않는다. 계정마다 보내지 않으므로 계정 도배 제한은 적용하지 않는다.
     */
    struct LiveOpsPushConstant
    {
        static constexpr const utf8* kTitleParameter = "push.title";
        static constexpr const utf8* kBodyParameter  = "push.body";
        static constexpr const utf8* kLinkParameter  = "push.link";
        static constexpr const utf8* kAllTopic       = "liveops.all";
        static constexpr const utf8* kTopicPrefix    = "liveops.";

        static string makeRegionTopic( string_view region )
        {
            StringBuilder<constant::buffer::kMax128> topic;
            topic.appendFormat( "%#%#", kTopicPrefix, region );
            return topic.toString();
        }
    };

    /** @brief 방금 열린 이벤트 창 하나의 시작 푸시입니다(`LiveOpsLogic::takeStartedEvents`). 문구는 이벤트 매개변수 `push.*` 를 풀어 채웁니다. */
    struct LiveEventStart
    {
        PushNotificationMessage _message{};
        vector<string>          _listRegion{}; ///< 비면 모든 지역(전체 토픽)이다
        string                  _eventID{};
        UnixMilliseconds        _windowEnd{}; ///< 이 창을 가르는 값이다(같은 창은 서버 여럿이 한 번만 알린다)
    };

    /** @brief 라이브 운영 정의를 바꿨다는 버스 신호의 본문입니다. 필드가 없고 받는 서버가 다시 읽습니다. */
    REFLECT()
    struct SW_KIT_SERVER_API LiveOpsChanged
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 의미 버전
    };

    /**
     * @class LiveOpsLogic
     * @brief 라이브 운영 로직입니다. 서비스 스레드 하나에서 씁니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API LiveOpsLogic final : public ILiveEventControl
    {
    public:
        /** @brief 빌려 쓰는 객체들과 서버 설정(`LiveOpsKitConfig`)에서 온 시간입니다. 객체는 로직보다 오래 살아야 합니다. */
        struct Dependencies
        {
            ServiceStore*       _pStore{ nullptr };        ///< 필수
            ServerBus*          _pBus{ nullptr };          ///< 서버가 한 대이면 null 이다. 바꾼 뒤 알리기만 하며, 받기는 바인딩이 구독한다
            const RemoteConfig* _pRemoteConfig{ nullptr }; ///< null 이면 '@' 값은 그대로 두고 긴급 스위치도 없다
            Duration            _eventReloadPeriod{};      ///< 필수. 정의를 다시 읽는 주기
            Duration            _eventStartGrace{};        ///< 필수. 열린 지 이만큼 안에 처음 본 창만 시작으로 알린다
        };

        static constexpr ServerBusTopic<LiveOpsChanged> kChangedTopic{ "liveops.changed" };  ///< 정의를 바꿨다는 알림이다. 받는 서버가 다시 읽는다
        static constexpr const utf8*                    kKillSwitchFlag = "feature.liveops"; ///< 꺼지면 아무 이벤트도 보이지 않는다

        REFLECT_BODY( DevReflect );
        LiveOpsLogic();
        ~LiveOpsLogic() override;

        LiveOpsLogic( const LiveOpsLogic& )            = delete;
        LiveOpsLogic& operator=( const LiveOpsLogic& ) = delete;

        void initialize( const Dependencies& dependencies );
        /** @brief 끝난 이벤트(`liveops_event`)의 TTL 규칙입니다(커서 규칙). 지우지 않으면 끝난 이벤트가 쌓여 새 이벤트를 더할 자리가 없어집니다. */
        static ServiceTTLRule makeEventTTLRule( Duration expireAfter );
        /** @brief 맡긴 저장소 작업은 저장소의 `shutdown` 과 `pollCompletions` 가 회수합니다. 이 객체는 그때까지 살아 있어야 합니다. */
        void shutdown();
        /** @brief 주기적인 다시 읽기와 경계 판정을 합니다. 저장소 완료는 호스트(또는 서버 루프)가 비웁니다. */
        void update( UnixMilliseconds now );
        /** @brief 다른 서버가 바꿨음을 버스로 받았을 때 부릅니다. 다음 tick 에 다시 읽습니다. */
        void notifyChanged() { _reloadJob.request(); }
        /** @brief 열린 이벤트 목록이 지난번 이후 바뀌었으면 true 입니다. 읽으면 표시를 지웁니다. */
        [[nodiscard]] bool takeStateChange();
        /**
         * @brief 지난번 이후 새로 열린 이벤트 창 중 시작 푸시를 달아 둔 것(`push.title` 또는 `push.body`)을 @p outListStart 뒤에 붙이고 비웁니다.
         * @details 열린 지 `Dependencies::_eventStartGrace` 가 지난 창은 알리지 않는다 — 서버가 다시 떠서 이미 열려 있던 이벤트를 새로 알리지 않는다.
         *          같은 창을 서버 여럿이 보지 않게 하는 일은 부르는 쪽이다(발송기의 `notifyTopicOnce`).
         */
        void takeStartedEvents( vector<LiveEventStart>& outListStart );

        /** @brief 이 계정에 지금 열린 이벤트 한 쪽을 id 순서로 반환합니다. @p bClientOnly 이면 클라이언트에 보이는 것만 반환합니다. */
        LiveOpsStateReply computeActiveEvents( AccountID accountID, const LiveOpsStateRequest& request, UnixMilliseconds now, bool bClientOnly ) const;
        bool              isEventActive( string_view eventID, AccountID accountID, string_view region, uint32 buildVersion, UnixMilliseconds now ) const;

        // 운영 함수들이다. Game_Admin 은 서버 조립 문맥의 `ILiveEventControl` 로 부르고 완료를 `pollControlCompletions` 로 받는다.
        // 같은 프로세스의 코드와 테스트는 직접 부르고 `takeCompletions` 로 받는다. 한 서비스의 완료를 두 쪽이 함께 거두지 않는다. @p instigatorID 는 감사 기록의 GM 계정이며 0이면 system 이다.
        void removeEvent( string_view eventID, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag ) override;
        // ILiveEventControl
        void  setEventJSON( string_view definitionJSON, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag ) override;
        void  collectEventJSON( vector<string>& outListJSON ) const override;
        void  pollControlCompletions( vector<ServiceControlCompletion>& outListCompletion ) override { _writeQueue.pollControlCompletions( outListCompletion ); }
        void  takeCompletions( vector<LiveOpsCompletion>& outListCompletion ) { _writeQueue.takeCompletions( outListCompletion ); }
        int32 getPendingCount() const { return _store.getOpenCount(); }

    private:
        /** @brief 지난번에 열려 있던 이벤트 창 하나입니다. 이벤트 id 는 해시로 둔다 — 매 틱 이 목록을 새로 쌓으므로 글을 복사하지 않는다(64 비트 해시, 이벤트는 256 개 이하). */
        struct OpenEventSpan
        {
            uint64           _eventKey{ 0 };
            UnixMilliseconds _windowEnd{};
        };

        void startReload( UnixMilliseconds now );
        void markIfChanged( UnixMilliseconds now );
        /** @brief 열린 창을 한 번 훑어 새로 시작한 이벤트를 쌓고, 같은 훑기에서 열린 이벤트 목록의 해시를 돌려줍니다. */
        uint64              collectStarts( UnixMilliseconds now );
        string              resolveValue( const string& value ) const;
        bool                isKillSwitchOff() const;
        const LiveEventDef* findEvent( string_view eventID ) const;
        void                submitWrite( ServiceAuditedWrite&& job, uint64 requestTag );
        /** @brief 저장소 작업의 `complete` 가 호출합니다. 키트 안에서만 씁니다. */
        void applyReload( vector<LiveEventDef>&& listEvent, bool bReadOk, UnixMilliseconds now );
        /** @brief 매개변수 값을 반환합니다. 원격 설정까지 해석한 값이며 이벤트나 키가 없으면 false 를 반환합니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool tryGetParameter( string_view eventID, string_view key, string& outValue ) const;
        FUNCTION( TestCallable )
        void setEvent( const LiveEventDef& definition, const ServiceOperator& instigator, string_view memo, UnixMilliseconds now, uint64 requestTag );

    private:
        vector<LiveEventDef>                    _listEvent;
        vector<uint64>                          _listEventHash;     ///< `_listEvent` 와 같은 차례의 정의 전체 해시(레코드 바이트)다. 다시 읽을 때 한 번 만든다
        vector<OpenEventSpan>                   _listOpenEventSpan; ///< 지난번 판정에서 열려 있던 창
        vector<OpenEventSpan>                   _listOpenScratch;   ///< `collectStarts` 가 이번 판정을 쌓는 자리다(끝에 `_listOpenEventSpan` 와 바꿔 용량을 이어 쓴다)
        EventBuffer<LiveEventStart>             _startedBuffer;
        ServiceAuditedWriteQueue<LiveOpsResult> _writeQueue;
        Dependencies                            _dependencies;
        uint64                                  _lastOpenHash;
        ServicePeriodicJob                      _reloadJob; ///< 다시 읽기 일정(요청 · 주기 · 읽는 중)
        ServiceStoreTracker                     _store;     ///< 저장소에 맡긴 일의 앞이다
        uint8                                   _bStateChanged;
    };
} // namespace sw
