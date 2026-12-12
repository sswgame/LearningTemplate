/**
 * @file PushNotificationDispatcher.h
 * @brief 푸시 발송기입니다. 계정마다 도배를 서버 전체 창으로 제한하고(`SharedWindowCounter`), 기기 목록(영속 테이블 `liveops_device`)을 읽어 기기마다 배달하며, 결과에 따라 기기를 지우거나 백오프 뒤 다시 보냅니다. 서비스 스레드 하나에서 씁니다.
 * @details - 기기 레코드의 키는 `<계정 16진>/<제공자>.<토큰 해시 16진>` 이며 같은 토큰을 다시 등록하면 덮어쓴다. 값은 `[버전 1][제공자, 토큰, 언어, 등록 시각]` 이다.
 *            계정마다 10개까지 두며 넘으면 가장 오래 등록된 것을 같은 트랜잭션에서 지운다.
 *          - 결과에 따른 처리는 다음과 같다. InvalidToken 은 기기를 지운다. Transient 와 RateLimited 는 1, 2, 4, 8초 백오프로 최대 다섯 번까지 다시 보내며, 제공자가 준 시간이 더 길면 그 시간을 쓴다.
 *            Rejected 는 경고를 남기고 버린다. 이 서버 빌드에 없는 제공자의 기기(개발 서버의 실제 제공자)는 건너뛴다.
 *          - 접속해 있는 계정에게는 게임 알림이 먼저이다. "오프라인이면 푸시" 는 호출하는 쪽(게임, 우편, 이벤트)이 정한다.
 *
 *          PlayFab Push 의 등록과 FCM 관례(무효 토큰이면 등록을 지운다)와 같다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/ExponentialBackoff.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsTypes.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/IPushNotificationProvider.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ServiceTTLRule;

    /** @brief 토큰 → 기기 레코드 역색인(`liveops_device_owner`, 키 `<제공자>.<토큰 해시>`)의 값 — 그 토큰을 가진 기기 레코드의 키입니다. */
    REFLECT()
    struct PushDeviceOwnerRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _deviceKey{};

        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw

namespace sw
{
    enum class ServiceStoreResult : uint8;

    class ServiceStore;
    class ServiceIndexTable;
    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 토픽 알림 표(`liveops_push`) 키 모양입니다: `<이벤트 id>/<창 끝>/<토픽 해시>`. 만드는 쪽(`LiveOpsService`)과 보존 쓸기(`makeTopicClaimTTLRule`)가 이 모양 하나를 쓴다. */
    struct PushTopicClaimKeyShape
    {
        static constexpr const utf8* kLayout = "%p/%t/%x";
    };
    using PushTopicClaimKey = ServiceKey<PushTopicClaimKeyShape>;

    /** @brief 발송 통계입니다. 관측과 테스트에 씁니다. */
    struct PushDispatcherStats
    {
        uint64 _sentCount{ 0 };
        uint64 _deliveredCount{ 0 };
        uint64 _droppedCount{ 0 }; ///< 재시도를 모두 소진했거나 Rejected 인 횟수이다
        uint64 _invalidTokenCount{ 0 };
        uint64 _rateLimitedCount{ 0 };  ///< 계정 도배 제한에 걸렸거나 그 셈 · 저장소에 닿지 못해 보내지 않은 횟수이다
        uint64 _topicClaimedCount{ 0 }; ///< 토픽 알림의 표를 써서 이 서버가 보낸 횟수이다
        uint64 _topicSkippedCount{ 0 }; ///< 다른 서버가 이미 보냈거나 저장소에 닿지 못해 보내지 않은 토픽 알림 수이다
    };
} // namespace sw

namespace sw
{
    /** @brief 기기 등록과 해지 요청의 완료입니다. */
    struct PushDeviceCompletion
    {
        uint64               _requestTag{ 0 };
        LiveOpsServiceResult _result{ LiveOpsResult::Ok };
    };
} // namespace sw

namespace sw
{
    /**
     * @class PushNotificationDispatcher
     * @brief 푸시 발송기입니다.
     */
    class SW_KIT_SERVER_API PushNotificationDispatcher
    {
    public:
        static const ServiceRecordTable<PushDeviceRegistration>& getDeviceTable();      ///< "liveops_device" 이다
        static const ServiceRecordTable<PushDeviceOwnerRecord>&  getDeviceOwnerTable(); ///< "liveops_device_owner" 이다. 토큰 → 그 토큰을 가진 기기 레코드 키의 역색인입니다. 키는 `<제공자>.<토큰 해시>`, 값은 기기 키(`<계정 16진>/<제공자>.<토큰 해시 16진>`) 글이다. 한 토큰은 한 계정에만 있다(감사 O-15).
        static const ServiceIndexTable&                          getTopicClaimTable();  ///< "liveops_push" 이다

        PushNotificationDispatcher();

        PushNotificationDispatcher( const PushNotificationDispatcher& )            = delete;
        PushNotificationDispatcher& operator=( const PushNotificationDispatcher& ) = delete;

        /** @brief @p pStore 는 빌려 씁니다. 맡긴 작업은 저장소의 `shutdown` 과 `pollCompletions` 가 회수하므로 이 객체는 그때까지 살아 있어야 합니다. */
        [[nodiscard]] bool initialize( ServiceStore* pStore, const LiveOpsKitConfig& settings );
        /**
         * @brief 계정 도배 제한을 셀 캐시를 붙입니다. 키트는 호스트가 선 뒤(`start`) 붙이고 `stop` 에서 뗍니다(`detachCache`). 라우터는 그동안 살아 있어야 합니다.
         * @details 붙이지 않았으면 셈이 `Unavailable` 이라 계정 알림을 보내지 않는다(fail-closed).
         */
        void attachCache( CacheStoreRouter& router ) { _accountWindow.initialize( router ); }
        /** @brief 붙인 캐시를 뗍니다. 셈을 기다리던 알림은 보내지 않습니다. */
        void detachCache() { _accountWindow.shutdown(); }
        /** @brief 제공자를 등록합니다. 빌려 쓰는 포인터이며 같은 id 가 있으면 false 를 반환합니다. */
        [[nodiscard]] bool registerProvider( IPushNotificationProvider* pProvider );

        /**
         * @brief 계정의 모든 기기에 보냅니다. 계정 도배 제한(서버 전체 창 `LiveOpsKitConfig::getPushAccountLimit`)을 센 뒤에 기기 목록을 읽습니다.
         * @details 셈이 비동기라 결과를 돌려주지 않는다. 한도를 넘었거나 세지 못했으면 보내지 않고 `_rateLimitedCount` 를 올린다.
         */
        void notifyAccount( AccountID accountID, const PushNotificationMessage& message, UnixMilliseconds now );
        /**
         * @brief 토픽을 구독한 모든 기기에 한 번에 보냅니다(전체 대상 알림 — 계정마다 보내지 않는다). 토픽 발송을 하는 제공자(`supportsTopics`)마다 한 번씩 맡기고 맡긴 수를 반환합니다.
         * @details 0 이면 토픽을 보낼 제공자가 없다는 뜻이다(호출하는 쪽이 알 수 있게 숫자로 돌려준다). 같은 알림을 서버 여럿이 보내지 않게 하는 일은 호출하는 쪽의 몫이다.
         *          재시도는 기기 배달과 같다. 계정 도배 제한은 적용하지 않는다(계정이 없다).
         */
        int32 notifyTopic( string_view topic, const PushNotificationMessage& message, UnixMilliseconds now );
        /**
         * @brief `notifyTopic` 을 같은 @p claimKey 로 한 번만 합니다 — 저장소의 `liveops_push` 에 "없어야 한다" 조건으로 표를 쓰고, 쓴 서버만 보냅니다.
         * @details 서버 여럿이 같은 이벤트 시작을 보고도 전체 대상 알림이 한 번만 나가게 한다. 키는 저장소 키 규칙(`[0-9a-z_./-]`)을 지켜야 한다. 저장소에 닿지 못하면 보내지 않고 센다
         *          (다음 시작 알림이 아니라 이번 알림을 놓치는 쪽이 중복보다 낫다). 표는 창이 끝난 뒤 TTL 규칙(`makeTopicClaimTTLRule`)이 지운다 —
         *          창이 끝나면 같은 창의 시작 알림이 다시 나갈 일이 없어 멱등 근거가 아니다. 키 모양(`PushTopicClaimKey`)이 창 끝을 담아 보존 쓸기가 읽는다.
         */
        void notifyTopicOnce( const PushTopicClaimKey& claimKey, string_view topic, const PushNotificationMessage& message, UnixMilliseconds now );
        /** @brief 제공자의 결과를 회수하고, 백오프가 끝난 배달을 다시 보냅니다. 저장소 완료는 호스트(또는 서버 루프)가 비웁니다. */
        void update( UnixMilliseconds now );

        // 기기 등록 함수들이며 바인딩이 부른다. 완료는 요청 태그로 받고, 태그가 0이면 완료가 없다
        void registerDevice( AccountID accountID, const PushDeviceRegistration& registration, uint64 requestTag );
        void unregisterDevice( AccountID accountID, string_view providerID, string_view token, uint64 requestTag );
        void takeCompletions( vector<PushDeviceCompletion>& outListCompletion ) { _completionBuffer.moveAllTo( outListCompletion ); }

        const PushDispatcherStats& getStats() const { return _stats; }
        int32                      getInFlightCount() const { return static_cast<int32>( _mapDelivery.size() ); }
        int32                      getPendingJobCount() const { return _store.getOpenCount() + _accountWindow.getPendingCount(); }
        bool                       hasProvider( string_view providerID ) const { return findProvider( providerID ) != nullptr; }

        static string makeAccountPrefix( AccountID accountID );
        /** @brief 탈퇴한 계정의 기기 목록(`liveops_device`, 푸시 토큰)을 지웁니다(`IAfterDeleteAccount`). 저장소 스레드에서 부릅니다. */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now );
        /**
         * @brief 라이브 운영 키트의 탈퇴 훅 몫입니다. 기기 목록을 지우고(`deleteAccount`) 그 계정에 걸린 배달을 다음 `update` 가 버리게 합니다. 저장소 스레드에서 부릅니다.
         * @details 기기 표를 지워도 이미 토큰을 든 배달은 메모리에 남아 재시도 백오프(`_pushMaxRetry`) 동안 지운 계정의 기기로 다시 나간다. 그 잔재를 끊는다.
         */
        [[nodiscard]] ServiceStoreResult deleteAccountWithDeliveries( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const;
        /**
         * @brief 토픽 알림 표(`liveops_push`)의 TTL 규칙입니다. 창 끝에서 @p expireAfterMs 가 지나면 지웁니다. 키트 조립이 `IOnlineServerKit::addTTLRule` 로 올립니다.
         * @details 표는 이벤트 창마다 지역 수만큼이라 작다. TTL 색인 없이 키의 창 끝을 읽는 커서 훑기로 둔다 — 색인 줄이 표 수와 같아 얻는 것이 없다.
         */
        static ServiceTTLRule makeTopicClaimTTLRule( Duration expireAfter );

    private:
        /** @brief 기기 등록 · 해지(@p bytes 가 비었다) 일을 맡깁니다. */
        /** @brief 기기 등록(@p registration 이 있다)이나 해지(없다)를 저장 일로 맡깁니다. */
        void submitWrite( AccountID accountID, string&& key, string&& ownerKey, optional<PushDeviceRegistration>&& registration, uint64 requestTag );
        /** @brief 기기 키와 역색인 키를 만들어 `submitWrite` 로 맡깁니다. 키 모양에 들지 않는 제공자 id 는 `kInvalidRequest` 로 끝낸다. */
        void submitDeviceWrite( AccountID accountID, string_view providerID, string_view token, optional<PushDeviceRegistration>&& registration, uint64 requestTag );
        /** @brief 저장소 일의 완료입니다. */
        void applyDevices( AccountID accountID, const PushNotificationMessage& message, vector<PushDeviceRegistration>&& listDevice, UnixMilliseconds now );
        void applyWrite( uint64 requestTag, LiveOpsServiceResult result );
        void applyTopicClaim( const string& topic, const PushNotificationMessage& message, ServiceStoreResult result, UnixMilliseconds now );

        struct Delivery
        {
            PushNotificationMessage _message{};
            PushDeviceRegistration  _device{};                            ///< 토픽 배달이면 제공자 id 만 채운다
            string                  _topic{};                             ///< 토픽 배달의 토픽 이름
            ExponentialBackoff      _retryBackoff{ Duration::zero(), 1 }; ///< 첫 실패에 씨앗을 운영체제 난수로 바꾼다
            AccountID               _accountID{ kInvalidAccountID };
            int64                   _nextAttemptMs{ 0 };
            int32                   _attempt{ 0 }; ///< 실패한 횟수이다
            uint8                   _bInFlight{ SW_FALSE };
            uint8                   _bTopic{ SW_FALSE }; ///< 기기가 아니라 토픽으로 보내는 배달이다
        };

        IPushNotificationProvider* findProvider( string_view providerID ) const;
        void                       sendDelivery( uint64 deliveryID, Delivery& delivery, UnixMilliseconds now );

    private:
        unordered_map<uint64, Delivery>    _mapDelivery;
        vector<IPushNotificationProvider*> _listProvider;
        vector<PushDeliveryResult>         _listResultScratch;
        EventBuffer<PushDeviceCompletion>  _completionBuffer;
        SharedWindowCounter                _accountWindow; ///< 계정 도배 제한의 서버 전체 셈이다(`attachCache` 가 붙이고 `detachCache` 가 뗀다)
        LiveOpsKitConfig                   _settings;      ///< `initialize` 가 받은 운영 값
        PushDispatcherStats                _stats;
        IDAllocator<uint64>                _deliveryIDAllocator;
        ServiceStoreTracker                _store;               ///< 저장소에 맡긴 일의 앞이다
        mutable LockedSwapQueue<AccountID> _deletedAccountQueue; ///< 배달을 버릴 탈퇴 계정이다. 저장소 스레드(`deleteAccountWithDeliveries`)가 쌓고 서비스 스레드(`update`)가 비운다
    };
} // namespace sw
