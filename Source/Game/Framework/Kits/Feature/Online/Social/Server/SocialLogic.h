/**
 * @file SocialLogic.h
 * @brief 친구 로직입니다. 관계 바꾸기, 이 서버 계정의 관계 메모리(차단 조회), 접속 상태(캐시와 버스)를 처리합니다. 전송은 모릅니다.
 * @details 관계 바꾸기는 저장소 작업이며, 양쪽 줄과 양쪽 개수를 버전 조건으로 묶은 한 트랜잭션이다. 충돌이 나면 다시 시도한다.
 *          - 관계는 방향이 있는 레코드 둘(`social_link` 의 `<나>/<상대>`)과 사람마다의 개수(`social_count`)로 이루어진다.
 *            두 사람이 동시에 서로 신청해도 하나만 이기고, 진 쪽은 다시 읽어 "상대가 이미 신청함" 을 보고 자동 수락한다. 상한은 경합이 나도 넘지 않는다.
 *          - 이 서버에 접속한 계정의 관계는 메모리에 로드한다. 그 계정의 첫 요청에서 로드하며, 클라이언트는 로그인 뒤 `SocialListLinksMethod` 를 먼저 부른다.
 *            관계가 바뀌면(다른 서버의 것은 버스 `social.links`) 바뀐 상대의 줄만 다시 읽는다. 목록 전체를 다시 읽으면 변경 하나의 비용이 관계 수만큼 는다.
 *            `queryBlockLocal`(메모리 · 한 방향)과 `readContact`(저장소 · 두 방향)는 서버 조립(`SocialOnlineServerKit`)이 기반의 `IAccountBlockList` 로 내놓는다. 키트끼리는 서로 모르므로 다른 키트는 그 정적 함수로만 차단을 본다.
 *          - 접속 상태는 캐시 `social/rp/<계정>` 에 시한 90초로 저장하고 30초마다 연장한다. 버스 `social.presence` 로 알리면 받은 서버마다 그 계정을 친구로 둔 이 서버의 계정에게 전달한다.
 *          - 이름으로 친구 신청은 계정 이름 인덱스(`IAccountNameIndex`, 정식 계정만)를 같은 저장소 작업 안에서 읽는다. 찾기와 쓰기가 한 번의 왕복으로 끝난다.
 *          - 서비스 스레드 하나에서 쓴다. 결과는 `takeCompletions` 로 회수하며 요청 태그 0은 내부에서 건 작업이라 완료가 없다. 알림은 `pollNotifications` 로 회수하며 받는 사람을 포함한다.
 *
 *          Nakama Friends(친구, 보낸 신청, 받은 신청, 막음 상태와 방향 있는 행 둘)와 같은 구조이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialTypes.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialCounts.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Server/DeadlineQueue.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

namespace sw
{
    enum class SocialLinkOperation : uint8;

    struct CacheReply;
    struct SocialLinkDecision;

    class CacheStoreRouter;
    class IAccountNameIndex;
    class ServiceStore;
    class ServiceIndexTable;
    template <typename TRecord>
    class ServiceRecordTable;
    struct SocialCounts;
    struct SocialLinkStoreRecord;
    class ServerBus;
    class ServerBusMessage;

    /** @brief 요청 하나의 완료입니다. */
    struct SocialCompletion
    {
        vector<SocialLink>     _listLink{};     ///< 관계 목록이다
        vector<SocialPresence> _listPresence{}; ///< 친구의 접속 상태이다
        uint64                 _requestTag{ 0 };
        AccountID              _otherID{ kInvalidAccountID }; ///< 관계를 바꾼 상대이다. 이름으로 찾았으면 찾은 계정이다
        SocialServiceResult    _result{ SocialResult::Ok };
    };

    /**
     * @class SocialLogic
     * @brief 친구 로직입니다. 서비스 스레드에서 씁니다.
     */
    class SW_KIT_SERVER_API SocialLogic
    {
    public:
        /** @brief 빌려 쓰는 객체들입니다. */
        struct Dependencies
        {
            ServiceStore*            _pStore{ nullptr };     ///< 필수이다
            CacheStoreRouter*        _pRouter{ nullptr };    ///< 접속 상태에 쓴다. null 이면 이 서버의 계정만 다룬다
            ServerBus*               _pBus{ nullptr };       ///< null 이면 서버가 한 대이다
            const IAccountNameIndex* _pNameIndex{ nullptr }; ///< 이름으로 친구 신청할 때와 id 로 받은 신청 · 차단 상대가 있는 계정인지 볼 때 쓴다. null 이면 둘 다 NotFound 로 끝낸다
            SocialLinkSettings       _linkPolicy{};          ///< 필수이다 — 관계 수 상한(서버 설정 `SocialKitConfig::_links`)
        };

        static constexpr ServerBusTopic<SocialLinkChanged> kLinksTopic{ "social.links" };       ///< 관계가 바뀐 두 사람이다
        static constexpr ServerBusTopic<SocialPresence>    kPresenceTopic{ "social.presence" }; ///< 접속 상태이다

        static const ServiceRecordTable<SocialLinkStoreRecord>& getLinkTable();      ///< "social_link" 이다
        static const ServiceRecordTable<SocialCounts>&          getCountTable();     ///< "social_count" 이다
        static const ServiceIndexTable&                         getBlockedByTable(); ///< "social_blocked_by" 이다. 막음의 역색인 `<막힌 사람>/<막은 사람>`(값 없음)입니다. 막힌 쪽 줄은 없으므로 탈퇴 정리가 "나를 막은 사람" 을 여기서 찾는다.

        SocialLogic();
        ~SocialLogic();

        SocialLogic( const SocialLogic& )            = delete;
        SocialLogic& operator=( const SocialLogic& ) = delete;

        void initialize( const Dependencies& dependencies );
        /** @brief 기다리는 캐시 읽기를 취소하고 메모리를 비웁니다. 맡긴 저장소 작업은 호출하는 쪽이 먼저 회수해야 하며, 호스트와 저장소를 종료한 뒤에 합니다. */
        void shutdown();
        /** @brief 접속 상태의 시한을 연장합니다. */
        void update( UnixMilliseconds now );

        /**
         * @brief 탈퇴한 계정의 관계 레코드를 모두 지웁니다(친구 키트의 `IAccountDeletionListener` 몫). 저장소 스레드에서 부릅니다.
         * @details 내 줄(`<나>/<상대>`)과 상대 쪽 짝 줄을 지우고 상대 개수를 고친다. 내 쪽 줄이 없는 "나를 막은 사람" 은 역색인(`social_blocked_by`, `<막힌 사람>/<막은 사람>`)으로 찾는다.
         *          마지막으로 내 개수를 지운다. 짝마다 커밋하고 멱등이다. 짝을 지운 상대는 @p pOutListCounterpart(null 이 아니면)에 더한다.
         */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now, vector<AccountID>* pOutListCounterpart = nullptr );
        /**
         * @brief 탈퇴 정리가 관계를 지운 상대 @p listCounterpart 를 넘깁니다. 저장소 스레드에서 불러도 된다.
         * @details 다음 `update` 가 상대마다 이 서버의 메모리를 다시 읽고 버스 `social.links` 로 다른 서버에 알린다. 접속해 있던 상대의 친구 목록 · 친구 역색인에서 지운 계정이 빠진다.
         */
        void queueDeletedLinks( AccountID deletedID, const vector<AccountID>& listCounterpart ) const;

        // 관계 함수들은 비동기이며 완료는 요청 태그로 받는다
        void changeLink( SocialLinkOperation operation, AccountID accountID, AccountID otherID, UnixMilliseconds now, uint64 requestTag );
        /** @brief 정식 계정의 표시 이름으로 친구 신청합니다. 완료의 `_otherID` 가 찾은 계정입니다. */
        void requestFriendByName( AccountID accountID, string_view displayName, UnixMilliseconds now, uint64 requestTag );
        /** @brief 관계 목록을 저장소에서 읽습니다. 이 서버의 메모리도 그 결과로 바꿉니다. */
        void listLinks( AccountID accountID, uint64 requestTag );

        // 접속 상태
        void setPresence( AccountID accountID, SocialPresenceStatus status, string_view activity, UnixMilliseconds now, uint64 requestTag );
        void queryFriendPresence( AccountID accountID, uint64 requestTag );
        /** @brief 계정이 이 서버를 떠났을 때 부릅니다. 오프라인을 알리고 캐시와 메모리에서 뺍니다. */
        void removeAccount( AccountID accountID );

        /** @brief 계정이 이 서버에 붙었을 때 부릅니다. 관계 읽기를 걸어 차단 조회가 Unknown 에서 벗어나게 한다. */
        void attachAccount( AccountID accountID );
        /** @brief 이 서버에 접속한 @p ownerID 가 @p otherID 를 막았는지입니다. 관계를 아직 읽지 않았으면 Unknown 입니다. */
        AccountBlockState queryBlockLocal( AccountID ownerID, AccountID otherID ) const;
        /**
         * @brief @p fromID 가 @p toID 에게 닿아도 되는지 저장소의 두 관계 줄에서 읽습니다. `IAccountBlockList::readContact` 의 구현이고 이 키트 안(길드 초대)은 바로 부른다.
         * @details 쓰는 일의 시도 연결로 부르면 읽은 줄이 커밋 조건이 되어 읽은 뒤 막아도 그 커밋이 들어가지 않는다. 깨진 줄은 Unknown 이다(막음을 없는 것으로 읽지 않는다).
         */
        [[nodiscard]] static AccountContact readContact( IServiceStoreConnection& connection, AccountID fromID, AccountID toID );
        /** @brief 다른 서버가 낸 버스 메시지를 처리합니다. `kLinksTopic` · `kPresenceTopic` 주제이며 자기 서버가 낸 것은 호출하는 쪽이 거릅니다. */
        void handleBusMessage( const ServerBus& bus, const ServerBusMessage& message );

        void  takeCompletions( vector<SocialCompletion>& outListCompletion ) { _completionBuffer.takeAll( outListCompletion ); }
        void  pollNotifications( vector<SocialNotification>& outListNotification ) { _notificationBuffer.takeAll( outListNotification ); }
        int32 getPendingCount() const { return _store.getOpenCount(); }

    private:
        /** @brief 저장소 일의 완료입니다. */
        void applyLinkChange( uint64 requestTag, AccountID accountID, AccountID otherID, const SocialLinkDecision& decision );
        void applyLinksLoaded( AccountID accountID, uint64 localID, uint64 requestTag, bool bReadOk, vector<SocialLink>&& listLink );
        void applyChangedLinksLoaded( AccountID accountID, uint64 localID, bool bReadOk, const vector<SocialLink>& listLink );
        struct LocalAccount
        {
            vector<SocialLink>   _listLink{};      ///< 상대 id 오름차순. `replaceLinks` · `replaceLink` 로만 바꾼다(떠날 때도 비운 뒤 항목을 지운다) — 친구 역색인이 함께 바뀐다
            vector<AccountID>    _listChangedID{}; ///< 관계가 바뀌어 줄을 다시 읽을 상대. 도는 읽기는 바뀌기 전 값일 수 있어 모두 끝난 뒤에 읽는다
            string               _activity{};
            UnixMilliseconds     _loadRetriedAt{};   ///< 실패한 읽기를 마지막으로 다시 맡긴 시각. 읽기가 또 실패하면 이 시각에서 간격 뒤로 `_loadRetryQueue` 에 오른다
            uint64               _localID{ 0 };      ///< 이 항목의 번호. 떠났다 다시 온 계정의 새 항목에 떠나기 전 읽기의 결과가 들어오지 않게 가른다
            int32                _loadingCount{ 0 }; ///< 도는 읽기 수. 목록 요청은 도는 읽기가 있어도 새로 읽어 둘 이상일 수 있다
            SocialPresenceStatus _status{ SocialPresenceStatus::Offline };
            uint8                _bLoaded{ SW_FALSE };
        };

        struct PresenceQuery
        {
            vector<SocialPresence> _listPresence{};
            uint64                 _requestTag{ 0 };
            int32                  _outstandingCount{ 0 };
        };

        /** @brief 캐시에 쓴 때가 연장 간격을 넘긴 계정의 시한을 늘립니다. 한 번에 묶음 상한까지다. */
        void refreshPresence( UnixMilliseconds now );
        /** @brief 실패한 관계 읽기를 다시 맡깁니다. 한 번에 묶음 상한까지다. 차단 조회(`queryBlockLocal`)는 읽기만 해서 스스로 다시 읽지 못한다. */
        void          retryFailedLoads( UnixMilliseconds now );
        LocalAccount& ensureLocal( AccountID accountID );
        void          startLoad( AccountID accountID, uint64 requestTag );
        /** @brief @p accountID 가 이 서버에 있으면 상대 @p otherID 의 줄을 다시 읽습니다. */
        void reloadIfLocal( AccountID accountID, AccountID otherID );
        /** @brief 도는 읽기가 없으면 `_listChangedID` 의 줄을 읽습니다. 목록을 아직 읽지 못한 계정은 전체를 읽습니다. */
        void startChangedLoad( AccountID accountID, LocalAccount& local );
        /** @brief 끝난 읽기 하나를 셈에서 뺍니다. 실패면 전체 다시 읽기 큐에 올립니다. 그 항목이 떠났으면 nullptr 입니다. */
        LocalAccount* finishLoad( AccountID accountID, uint64 localID, bool bReadOk );
        /** @brief 관계 목록을 바꾸고 친구 역색인을 함께 고칩니다. */
        void replaceLinks( AccountID accountID, LocalAccount& local, const vector<SocialLink>& listLink );
        /** @brief 관계 한 줄을 바꾸고 친구 역색인을 함께 고칩니다. 상태가 None 이면 지웁니다. */
        void replaceLink( AccountID accountID, LocalAccount& local, const SocialLink& link );
        void addFriendWatcher( AccountID accountID, const SocialLink& link );
        void removeFriendWatcher( AccountID accountID, const SocialLink& link );
        void submitLinkJob( SocialLinkOperation operation, AccountID accountID, AccountID otherID, string_view displayName, UnixMilliseconds now, uint64 requestTag );
        void publishPresence( AccountID accountID, const LocalAccount& local );
        void notifyFriendsOfPresence( const SocialPresence& presence );
        /** @brief 접속 상태 캐시 값을 씁니다. 값을 못 쓰면 오류 로그를 남기고 false 이며 캐시에 아무것도 보내지 않습니다. */
        [[nodiscard]] bool writePresenceRecord( const SocialPresence& presence ) const;
        void               onPresenceReply( uint64 queryID, AccountID friendID, const CacheReply& reply );
        void               pushCompletion( uint64 requestTag, SocialServiceResult result );

    private:
        unordered_map<AccountID, LocalAccount> _mapAccountToLocal;
        DeadlineQueue<AccountID>               _presenceRefreshQueue; ///< 접속 상태를 캐시에 쓴 계정과 그 값을 연장할 시각이다. 떠난 계정은 뺀다
        /// 마지막 관계 읽기가 실패한 계정과 다시 읽을 시각이다(첫 읽기면 차단 조회가 Unknown 에 머물고, 다시 읽기면 막음이 빠진 옛 목록이 남는다)
        DeadlineQueue<AccountID> _loadRetryQueue;
        /// 친구 id → 그를 친구(`Friend`)로 둔 이 서버 계정들이다. 접속 상태 한 건의 전달 비용을 그 계정의 관계 수에 맞춘다(Nakama status follow · EOS Presence 의 구독자 역색인).
        /// 집합이라 관계 하나를 뺄 때 지켜보는 계정 수와 무관하다(유명한 계정 하나를 수천이 친구로 둬도 떠날 때마다 훑지 않는다)
        unordered_map<AccountID, unordered_set<AccountID>> _mapFriendToWatcher;
        unordered_map<uint64, PresenceQuery>               _mapQuery;
        EventBuffer<SocialCompletion>                      _completionBuffer;
        EventBuffer<SocialNotification>                    _notificationBuffer;
        Dependencies                                       _dependencies;
        Subscription                                       _replyOwner; ///< 라우터 답의 주인 몫(`initialize` 가 열고 `shutdown` 이 놓는다)
        IDAllocator<uint64>                                _queryIDAllocator;
        IDAllocator<uint64>                                _localIDAllocator; ///< `LocalAccount::_localID` 를 낸다
        ServiceStoreTracker                                _store;            ///< 저장소에 맡긴 일의 앞이다
        mutable LockedSwapQueue<SocialLinkChanged>         _deletedLinkQueue; ///< 탈퇴 정리가 지운 관계(지운 계정, 상대)다. 저장소 스레드(`queueDeletedLinks`)가 쌓고 서비스 스레드(`update`)가 비운다
    };
} // namespace sw
