/**
 * @file CacheAccountPresence.h
 * @brief 서버 여러 대의 접속 상태를 관리합니다. `AccountPresence` 구현입니다.
 * @details 이 프로세스에 접속한 계정을 캐시에 기록한다. `presence:<계정>` 키는 서버를 값으로 갖고, `presence.name:<이름 해시>` 키는 계정, 서버, 이름을 값으로 갖는다.
 *          계정이 접속한 서버를 계정 id 나 표시 이름으로 찾을 수 있고, 다른 서버에 접속한 계정에게는 알림을 버스(`push.<서버>`)로 넘긴다.
 *          - 캐시는 원본이 아니다. 시한(기본 60초)을 걸고 주기(기본 30초)마다 다시 기록하므로, 캐시가 비어도(재시작) 다음 주기에 복구된다. 원본은 저장소의 세션 레코드이다.
 *          - 다시 기록할 때는 "지금 값이 내 것일 때만"(CompareAndSet) 쓴다. 다른 서버로 옮겨 간 계정을 덮지 않기 위해서이다.
 *            비교가 어긋나면 "없을 때만" 쓴다. 키가 없는 경우와 남의 값이 있는 경우를 캐시가 구분하지 못하기 때문이다.
 *          - 떠날 때는 "내 것일 때만" 지운다(CompareAndErase). 같은 계정이 이미 다른 서버에 새로 접속했으면 그 기록을 남긴다.
 *          - 알림은 최대 한 번 배달된다(버스). 놓치면 클라이언트가 다시 읽으며, 거래 스냅샷은 저장소에 있다.
 *          - 캐시나 버스가 없는 호스트(서버 한 대 구성 — `AccountPresence.h`)에서는 찾기가 다음 `update` 에 실패(`ReadResult::Invalid`, 계정 0 은 Missing)로 끝나고 원격 알림은 false 를 반환한다. 찾기 결과는 항상 맡긴 델리게이트로 한 번 전달한다.
 *
 *          계정 키트의 `AccountService` 가 소유하며 호스트 틱 스레드에서 쓴다. Nakama 의 status registry 와 PlayFab 의 presence 에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTypes.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Service/PendingRequestTable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CacheReply;
    struct CacheRequest;
    class CacheValue;

    /** @brief 이름으로 찾는 접속 기록(키 `presence.name:<소문자 이름>`)입니다. 다시 만들 수 있는 캐시다. */
    REFLECT()
    struct CacheAccountPresenceNameRecord
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _accountID{ 0 };
        PROPERTY()
        uint64 _serverID{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bGuest{ SW_FALSE };
        PROPERTY( MaxCount = LoginConstant::kMaxDisplayNameSize )
        string _displayName{};
    };
} // namespace sw

namespace sw
{
    class OnlineServiceHost;
    class ServerBusMessage;

} // namespace sw

namespace sw
{
    /** @brief 접속 상태의 서버 버스 주제입니다. 내보내는 클래스의 정적 멤버로 두지 않습니다(지연 로드 모듈은 데이터를 가져올 수 없습니다). */
    struct CacheAccountPresenceBus
    {
        static constexpr ServerBusTopicFamily<OnlinePushRelay> kPushTopic{ "push." }; ///< 뒤에 서버 16진. 그 서버에 접속한 계정에게 가는 알림 중계이다
    };
} // namespace sw

namespace sw
{
    /**
     * @class CacheAccountPresence
     * @brief 접속 상태를 관리합니다. 호스트 틱 스레드에서 씁니다.
     */
    class SW_KIT_SERVER_API CacheAccountPresence final : public AccountPresence
    {
    public:
        CacheAccountPresence();
        ~CacheAccountPresence() override;

        void setSettings( const CacheAccountPresenceConfig& settings ) { _settings = settings; }
        /**
         * @brief 호스트의 캐시 라우터와 버스를 씁니다. 호스트 `initialize` 뒤에 부르며, 둘 다 있을 때만 켜집니다. 알림 주제 `makePushTopic` 은 호출하는 쪽이 구독합니다. 버스 소비자는 서비스입니다.
         * @param relayLog 받은 중계를 바꾸지 못한 일을 세는 기록입니다(빌려 쓴다, 이 객체보다 오래 산다).
         */
        void attach( OnlineServiceHost* pHost, const OnlinePushRelayLog& relayLog );
        /** @brief 라우터에 맡긴 요청을 취소하고 종료합니다. 호스트가 살아 있을 때 부릅니다. */
        void shutdown();
        /** @brief 호스트가 종료될 때 부릅니다. 호스트를 기다리던 작업을 버립니다. 캐시 응답은 호스트가 이미 회수했습니다. 접속한 계정 목록은 남으며, 다시 `attach` 하면 다시 기록합니다. */
        void detach();
        bool isEnabled() const { return _pHost != nullptr; }

        /** @brief 계정이 이 프로세스에 접속했거나 표시 이름이 바뀌었을 때 부릅니다. */
        void recordOnline( const AccountIdentity& identity );
        /** @brief 계정이 이 프로세스에서 떠났을 때 부릅니다. */
        void recordOffline( AccountID accountID );
        /** @brief 캐시에 다시 기록하는 주기를 처리합니다. 주기가 되면 접속한 계정 전부를 줄 세우고 틱마다 일정 수씩 맡깁니다(연결 상한 4096 이 한 틱에 몰리지 않게). */
        void update( UnixMilliseconds now );
        /** @brief @p bus 에 온 이 서버의 알림 주제(`push.<서버>`) 메시지를 이 빌드의 알림으로 바꿔 접속해 있는 계정에게 넘깁니다. 이 주제가 아니면 false 를 반환합니다. */
        bool handlePushMessage( const ServerBus& bus, const ServerBusMessage& message );

        /** @brief 서버 @p serverID 의 알림 주제를 반환합니다. */
        static string makePushTopic( uint64 serverID );

        // AccountPresence
        uint64 submitFindByDisplayName( string_view displayName, const AccountPresenceDelegate& onFound, const Subscription& owner ) override;
        uint64 submitFindByAccount( AccountID accountID, const AccountPresenceDelegate& onFound, const Subscription& owner ) override;
        bool   relayRemotePush( const OnlinePushRelay& relay ) override;

    protected:
        /** @brief 찾기 주인 몫 @p ownerID 가 풀렸습니다. 그 몫으로 맡긴 찾기를 버립니다(캐시 답은 그대로 받아서 버린다). */
        void releaseSubscription( uint64 ownerID ) override;

    private:
        /** @brief @p owner 몫의 찾기 하나를 열고 그 번호를 돌려줍니다. 결과는 `_lookupTable` 가 부른 쪽에 넘긴다. 이 객체가 낸 살아 있는 몫이 아니면 오류 로그를 남기고 0 이다. */
        uint64 openLookup( const AccountPresenceDelegate& onFound, const Subscription& owner );
        /** @brief 캐시에 맡기고 답을 @p complete 로 받습니다. */
        template <typename TComplete>
        void submitCache( const CacheRequest& request, TComplete&& complete );
        void writeAccountEntries( const AccountIdentity& identity, bool bRefresh );
        void finishFindName( uint64 lookupID, const string& nameKey, const CacheReply& reply );
        void finishFindAccount( uint64 lookupID, AccountID accountID, const CacheReply& reply );
        void deliverDeferred();
        void finishPush( const OnlinePushRelay& relay, const CacheReply& reply );
        /** @brief 다시 쓰기의 비교가 어긋났고 계정이 아직 이 서버에 있으면 그 신원입니다. */
        const AccountIdentity* findLostEntry( AccountID accountID, const CacheReply& reply ) const;
        void                   deliverRelay( const OnlinePushRelay& relay );
        CacheValue             makeServerValue() const;
        CacheValue             makeNameValue( const AccountIdentity& identity ) const;

    private:
        PendingRequestTable<uint64, AccountPresenceResult> _lookupTable;          ///< 부른 쪽에 준 번호 → 찾기(주인 몫의 번호가 주인이다)
        unordered_map<AccountID, AccountIdentity>          _mapAccountToIdentity; ///< 이 프로세스에 접속한 계정이다
        vector<AccountPresenceResult>                      _listDeferredLookup;   ///< 캐시 없이 끝난 찾기와 그 답이다. 맡긴 함수 안에서 부르지 않고 다음 `update` 에 알린다
        vector<AccountID>                                  _listRefreshPending;   ///< 이번 주기에 아직 다시 기록하지 않은 계정이다. `update` 가 틱마다 일정 수만 비운다
        CacheAccountPresenceConfig                         _settings;
        OnlineServiceHost*                                 _pHost;
        const OnlinePushRelayLog*                          _pRelayLog;  ///< `attach` 가 받은 중계 거절 기록이다. 붙은 동안만 쓴다
        Subscription                                       _replyOwner; ///< 라우터 답의 주인 몫(`attach` 가 열고 `detach` 가 놓는다)
        uint64                                             _serverID;
        IDAllocator<uint64>                                _lookupIDAllocator;
        UnixMilliseconds                                   _nextRefresh;
    };
} // namespace sw
