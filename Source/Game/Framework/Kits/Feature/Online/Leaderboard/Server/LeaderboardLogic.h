/**
 * @file LeaderboardLogic.h
 * @brief 순위표 로직입니다. 점수와 통계는 영속 저장소에 버전 조건으로 쓰며 충돌이 나면 다시 시도합니다. 순위는 캐시 정렬 집합에 두며 잃으면 영속 저장소에서 다시 채웁니다. 전송은 모르며 서비스 스레드 하나에서 씁니다.
 * @details - 원본은 영속 테이블 `lb_score` 이다. 키는 `<보드>/<기간 16진>/<계정 16진>` 이고 값은 점수, 시각, 이름이다.
 *            순위는 캐시 `lb/<보드>/<기간>` 에 두며 멤버는 계정 id 의 보수 16진 문자열이다. 캐시는 같은 점수를 멤버 역순으로 줄 세우므로(Redis ZREVRANGE) 보수를 쓰면 계정 id 오름차순이 되어 정산과 같은 순위가 된다. 오름차순 보드는 부호를 뒤집어 저장한다.
 *            준비 표시(`lb/<보드>/<기간>/ready`)가 없으면 영속 저장소에서 모두 읽어 다시 채운 뒤 응답한다. 그동안 온 읽기는 대기시키고, 그동안 쓴 점수는 다시 채운 뒤 한 번 더 싣는다.
 *          - 갱신 방식은 Best, Latest, Sum 이고 기간은 None, Daily, Weekly 이다. 기간은 `ServiceScheduler::computeLatestOccurrence` 라는 같은 규칙 하나로 구하며 기간 id 는 기간 시작 시각이다.
 *          - 통계 `lb_stat`(`<계정>/<이름>`)이 바뀌면 그 통계에 연결된 보드에 같은 값을 낸다.
 *          - 상위와 내 주변 조회는 표시 이름을 캐시 `lb/name/<계정>`(30일)에서 함께 읽는다.
 *          - 이 서버에 접속한 계정과 줄 서는 파티원의 통계는 읽어 메모리에 두고(`retainStats`) 바뀌면 같이 고친다. 매칭 실력(`IAccountStatSource`)이 이것을 읽는다.
 *          - 업적은 통계가 임계값을 넘으면 `lb_achievement` 를 "없어야 함" 조건으로 쓰고 보상 우편(`ServiceMail::stageSend`, 재원 발행, 멱등 키 `ach.<계정>.<업적>`)을 한 트랜잭션에 넣는다. 두 번 넘어도 한 번만 처리된다.
 *          - 시즌 정산은 예약 작업(`lb.settle.<보드>.<시즌 16진 8자리>`, 창 [끝, 끝 + 7일))이 한다. 점수를 모두 읽어 순위(같은 점수는 계정 id 오름차순)대로 결과 `lb_season_result`("없어야 함")와 구간 보상 우편을 15명씩 한 트랜잭션에 쓴다.
 *            결과가 이미 있는 사람은 건너뛰므로 다시 돌아도 한 번만 처리된다.
 *          - 지난 기간의 점수와 시즌 결과는 TTL 규칙(`makeScoreTTLRule` · `makeSeasonResultTTLRule`, 기간은 `LeaderboardKitConfig`)이 지운다.
 *            점수는 처음 만들 때 TTL 색인 `lb_score_expiry` 에 `<기간 끝 16진>/<점수 키>` 를 함께 넣는다. 기간 끝은 일간 · 주간이면 다음 초기화, 시즌이면
 *            시즌 끝 + 정산 창(7일)이라 정산이 읽기 전에 지워지지 않는다. 초기화 없는 보드는 색인을 넣지 않아 지우지 않는다.
 *            시즌 결과는 정산 멱등의 근거지만 정산 창 안에서만 쓰인다. 색인 `lb_season_result_expiry` 의 시각이 창의 끝이라 창이 닫힌 뒤에만 지운다.
 *
 *          PlayFab Statistics 와 Leaderboards, EOS Stats 와 Leaderboards, Nakama Leaderboards(best, set, incr)에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardTypes.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IAccountStatSource.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAfterDeleteAccount.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Foundation/Network/Message/NetRequestClient.h"

namespace sw
{
    struct CacheReply;
    struct LeaderboardWriteInput;

    class CacheStoreRouter;
    class ServiceStore;
    struct LeaderboardSeasonResultRecord;
    struct LeaderboardValueRecord;

    /** @brief 빌려 쓰는 객체들입니다. */
    struct LeaderboardLogicDependencies
    {
        ServiceStore*            _pStore{ nullptr };     ///< 필수
        CacheStoreRouter*        _pRouter{ nullptr };    ///< 필수이다. 순위에 쓴다
        const IAccountNameIndex* _pNameIndex{ nullptr }; ///< 이름 없이 낸 점수(게임 서버의 제출 — 이 프로세스에 로그인하지 않은 계정)의 표시 이름을 저장소에서 찾는다. null 이면 빈 이름으로 남는다
    };
} // namespace sw

namespace sw
{
    /** @brief 요청 종류입니다. 완료가 어느 요청의 것인지 나타냅니다. */
    enum class LeaderboardOperation : uint8
    {
        Submit = 0,
        Top,
        Around,
        Stats,
        StatChange,
        Achievements,
        SeasonResult,
        ScoresOf,
        AchievementProgress
    };
} // namespace sw

namespace sw
{
    /** @brief 로직의 결과입니다. 업무 결과(`LeaderboardResult`) 또는 공통 범주(`OnlineError` — 범위 밖 요청 · 일시 장애 · 경합)입니다. */
    using LeaderboardServiceResult = OnlineServiceResult<LeaderboardResult>;

    /** @brief 요청 하나의 완료입니다. 바인딩이 `_operation` 으로 메서드의 응답 타입을 고른다. */
    struct LeaderboardCompletion
    {
        vector<LeaderboardEntry>    _listEntry{};
        vector<LeaderboardStat>     _listStat{};
        vector<AchievementState>    _listAchievement{};
        vector<AchievementProgress> _listProgress{};
        string                      _nextCursor{}; ///< Stats · Achievements 의 쪽이 가득 찼으면 다음 쪽의 커서(마지막 이름)이다. 비면 끝
        uint64                      _periodID{ 0 };
        uint64                      _requestTag{ 0 };
        int64                       _score{ 0 }; ///< Submit 과 StatChange 의 적용 뒤 값이다
        LeaderboardServiceResult    _result{ LeaderboardResult::Ok };
        LeaderboardOperation        _operation{ LeaderboardOperation::Submit };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 등록한 보드입니다. 정의에 저장소 키 칸으로 검사한 보드 id(`_keyID`)를 붙인다.
     * @details 키를 만드는 곳마다 `tryMake` 의 실패 분기를 두지 않으려고 `registerBoard` 에서 한 번 검사한다. 정의(`LeaderboardDef`)는 클라이언트와 함께 쓰는 키트 형식이라 저장소 형식을 넣지 않고 서버가 여기서 붙인다.
     */
    struct LeaderboardBoard : LeaderboardDef
    {
        ServiceKeySegment _keyID{};
    };

    /** @brief 계정 하나의 점수입니다. 다시 채우기와 정산에서 씁니다. */
    struct LeaderboardScoreRow
    {
        AccountID _accountID{ kInvalidAccountID };
        int64     _score{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 업적 달성 하나입니다. 서버가 알림으로 보냅니다. */
    struct AchievementUnlock
    {
        AchievementState _state{};
        AccountID        _accountID{ kInvalidAccountID };
    };

    using SettlementDelegate = Delegate<void( bool )>;
} // namespace sw

namespace sw
{
    /**
     * @class LeaderboardLogic
     * @brief 순위표 로직입니다. 서비스 스레드에서 씁니다.
     */
    class SW_KIT_SERVER_API LeaderboardLogic final : public IAccountStatSource
    {
    public:
        static const ServiceRecordTable<LeaderboardValueRecord>&        getAchievementTable();        ///< "lb_achievement" 이다
        static const ServiceRecordTable<LeaderboardSeasonResultRecord>& getSeasonResultTable();       ///< "lb_season_result" 이다
        static const ServiceIndexTable&                                 getSeasonResultExpiryTable(); ///< "lb_season_result_expiry" 이다
        static const ServiceIndexTable&                                 getScoreExpiryTable();        ///< "lb_score_expiry" 이다
        static const ServiceRecordTable<LeaderboardValueRecord>&        getScoreTable();              ///< "lb_score" 이다
        static const ServiceRecordTable<LeaderboardValueRecord>&        getStatTable();               ///< "lb_stat" 이다

        LeaderboardLogic();
        ~LeaderboardLogic() override;

        LeaderboardLogic( const LeaderboardLogic& )            = delete;
        LeaderboardLogic& operator=( const LeaderboardLogic& ) = delete;

        void initialize( const LeaderboardLogicDependencies& dependencies );
        /** @brief 기다리는 캐시 요청을 취소하고 메모리를 비웁니다. 맡긴 저장소 작업은 호출하는 쪽이 먼저 회수합니다. */
        void shutdown();

        /** @brief 보드를 등록합니다. 기동할 때 게임 데이터로 부르며, 규칙에 맞지 않으면 false 를 반환합니다. 통계에 연결된 보드는 Sum 일 수 없습니다(통계의 누적값을 또 더한다). */
        [[nodiscard]] bool      registerBoard( const LeaderboardDef& definition );
        const LeaderboardBoard* findBoard( string_view boardID ) const;
        /** @brief 현재 기간 id 를 반환합니다. 기간 시작 시각이며 None 이면 0입니다. */
        uint64 computePeriodID( const LeaderboardDef& definition, UnixMilliseconds now ) const;
        /** @brief 지난 기간 점수를 남기는 기간입니다. 키트 조립이 보존 규칙과 같은 값을 넣습니다(탈퇴 정리가 지울 기간을 정한다). */
        void setPastScoreRetention( Duration retention ) { _pastScoreRetention = retention; }
        /**
         * @brief 읽기 운영 값을 정합니다(키트 설정 `_maxAroundRadius` · `_nameCacheTTL` — 설정 읽기가 범위를 봤다). 정하지 않은 서비스는 반지름 0(자기 줄)만 읽습니다.
         * @param maxAroundRadius 둘레 읽기(`around`)의 반지름 상한. 와이어 상한(`LeaderboardLimit::kMaxPage`) 안이다
         * @param nameCacheTTL 표시 이름 캐시의 시한
         */
        void setReadPolicy( int32 maxAroundRadius, Duration nameCacheTTL )
        {
            _maxAroundRadius = maxAroundRadius;
            _nameCacheTTL    = nameCacheTTL;
        }
        /**
         * @brief 탈퇴한 계정의 통계 · 업적 · 점수 · 시즌 결과를 지웁니다(키트 조립이 `AfterDeleteAccountMember` 로 훅에 건다). 저장소 스레드에서 부르며 `start` 뒤 바뀌지 않는 보드 정의를 읽습니다.
         * @details 통계 · 업적과 쓰기의 멱등 기록(`ServiceIdempotency::deleteAccount`)은 계정 접두어로, 점수는 보드마다 남아 있을 수 있는 기간(초기화 없음 · 시즌 전부 · 일간/주간은 보존 기간 안)의 키로, 시즌 결과는 시즌마다 키로 지운다.
         *          캐시 순위 멤버와 이름 키는 서비스 스레드만 지울 수 있어, 처음 부르면 계정을 잠금 아래 대기에 넣고 Conflict 로 답한다(탈퇴 대기열에 남는다).
         *          `eraseDeletedAccountsFromCache` 가 지운 뒤의 회차가 Ok 다. 초기화 없는 보드의 순위는 만료가 없어서, 지우지 않으면 탈퇴한 이름이 Top 에 남는다.
         */
        [[nodiscard]] ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const;
        /** @brief `deleteAccount` 가 넘긴 계정을 모든 보드의 현재 기간 캐시 순위와 이름 캐시에서 지웁니다. 서비스 스레드의 틱마다 부릅니다. */
        void eraseDeletedAccountsFromCache( UnixMilliseconds now );

        /**
         * @brief 점수를 냅니다. 서버 게임 로직이 부르며, 클라이언트 제출은 바인딩이 `_bClientSubmit` 보드만 넘깁니다. 요청 태그가 0이면 완료가 없습니다.
         * @details Sum · Latest 보드는 @p idempotencyKey 의 멱등 기록을 점수와 같은 트랜잭션에 남긴다 — 커밋이 Unavailable(적용 여부 모름)이어도 같은 키의 재시도가
         *          두 번 더하지 않는다(감사 O-5, PlayFab 통계 Version · Nakama 유일 키 자리). 같은 키로 다시 오면 그때의 값을 돌려준다.
         */
        void submitScore( string_view boardID, AccountID accountID, string_view displayName, int64 score, const NetIdempotencyKey& idempotencyKey, UnixMilliseconds now,
                          uint64 requestTag );
        void readTop( string_view boardID, int32 offset, int32 count, UnixMilliseconds now, uint64 requestTag );
        /** @brief 내 순위 주변을 조회합니다. 위아래로 @p radius 명씩이며 나를 포함합니다. 점수가 없으면 NotRanked 입니다. */
        void readAround( string_view boardID, AccountID accountID, int32 radius, UnixMilliseconds now, uint64 requestTag );
        /** @brief 통계를 바꿉니다. @p update 방식을 따르며 Best 는 큰 값을 씁니다. 그 통계에 연결된 보드에 같은 값을 냅니다. */
        void changeStat( AccountID accountID, string_view displayName, string_view statName, int64 value, LeaderboardUpdate update, const NetIdempotencyKey& idempotencyKey,
                         UnixMilliseconds now, uint64 requestTag );
        /**
         * @brief 계정의 통계를 이름 순으로 @p cursor 다음부터 한 쪽 읽습니다. @p maxCount 는 `kMaxStatCount` 로 자르고, 1 보다 작거나 커서가 이름 규칙 밖이면 Invalid 입니다.
         * @details 쪽이 가득 차면 완료의 `_nextCursor` 가 다음 쪽의 커서다 — 상한에서 잘린 것을 숨기지 않는다.
         */
        void readStats( AccountID accountID, string_view cursor, int32 maxCount, uint64 requestTag );
        // IAccountStatSource. 바인딩이 계정이 붙을 때 · 떠날 때 부르고, 매칭이 다른 서버의 파티원을 줄 세우는 동안 부른다
        AccountStatLookup findStat( AccountID accountID, string_view statName, int64& outValue ) const override;
        void              retainStats( AccountID accountID ) override;
        void              releaseStats( AccountID accountID ) override;

        /** @brief 시즌 정산 작업을 등록할 예약 테이블을 지정합니다. 빌려 쓰며 `registerBoard` 전에 지정합니다. 없으면 `settleSeason` 을 부르는 쪽이 정산합니다. */
        void setScheduler( ServiceScheduler* pScheduler ) { _pScheduler = pScheduler; }
        /** @brief 업적을 등록합니다. 기동할 때 게임 데이터로 부르며, 규칙에 맞지 않으면 false 를 반환합니다. */
        [[nodiscard]] bool registerAchievement( const OnlineAchievementDef& definition );
        /** @brief 달성한 업적을 id 순으로 @p cursor 다음부터 한 쪽 읽습니다. 규칙은 `readStats` 와 같고 상한은 `kMaxAchievementCount` 입니다. */
        void readAchievements( AccountID accountID, string_view cursor, int32 maxCount, uint64 requestTag );
        /** @brief 등록한 업적마다 진행률(연결된 통계 값)과 달성 시각을 읽습니다. 숨긴 업적은 달성 전에 가립니다. id 순서입니다. */
        void readAchievementProgress( AccountID accountID, uint64 requestTag );
        /**
         * @brief 계정 목록의 이번 기간 점수를 읽어 목록 안 순위로 돌려줍니다(친구 순위표). 점수가 없는 계정은 빠집니다.
         * @details 전체 순위가 아니라 목록 안의 순위입니다. 영속 점수(`lb_score`)를 계정마다 읽으므로 캐시를 잃어도 같은 결과입니다.
         *          같은 점수는 계정 id 오름차순입니다(정산과 같은 규칙). 목록이 비었거나 상한을 넘으면 Invalid 입니다.
         */
        void readScoresOf( string_view boardID, const vector<AccountID>& listAccountID, UnixMilliseconds now, uint64 requestTag );
        /** @brief 시즌 결과 하나를 조회합니다. 점수와 순위이며 완료의 항목 하나이고 기간 id 가 시즌입니다. 정산 전이거나 점수가 없었으면 NotRanked 입니다. */
        void readSeasonResult( string_view boardID, uint32 seasonID, AccountID accountID, uint64 requestTag );
        /** @brief 시즌 하나를 정산합니다. 예약 작업이 부르며 테스트와 운영은 직접 부릅니다. 끝나면 @p onDone 을 부르며 인자는 모두 정산했는지 여부입니다. */
        void settleSeason( string_view boardID, uint32 seasonID, UnixMilliseconds now, const SettlementDelegate& onDone );
        void pollAchievementUnlocks( vector<AchievementUnlock>& outListUnlock ) { _unlockBuffer.moveAllTo( outListUnlock ); }
        /** @brief 시즌 정산 작업 id `lb.settle.<보드>.<시즌 16진 8자리>` 를 만듭니다. 키 칸 형식이라 보드 id 에 '.' 가 들 수 없다. */
        [[nodiscard]] static string makeSettlementJobID( const ServiceKeySegment& boardID, uint32 seasonID );

        /** @brief 지난 기간 점수의 TTL 규칙입니다(TTL 색인 규칙). 키트 조립이 `IOnlineServerKit::addTTLRule` 로 올립니다. */
        static ServiceTTLRule makeScoreTTLRule( Duration expireAfter );
        /** @brief 시즌 결과의 TTL 규칙입니다(TTL 색인 규칙, 정산 창이 닫힌 뒤부터 잰다). */
        static ServiceTTLRule makeSeasonResultTTLRule( Duration expireAfter );
        /** @brief 색인보다 먼저 쓴 점수의 백필 출처입니다. 줄의 시각이 보드 정의(초기화 · 시즌)에서 나오므로 @p listBoard 를 복사한 불변 사본을 든다. */
        static shared_ptr<const IServiceTTLBackfillSource> makeScoreBackfillSource( const vector<LeaderboardDef>& listBoard );
        /** @brief 색인보다 먼저 쓴 시즌 결과의 백필 출처입니다(시즌 끝 + 정산 창). */
        static shared_ptr<const IServiceTTLBackfillSource> makeSeasonResultBackfillSource( const vector<LeaderboardDef>& listBoard );

        // 예약 작업
        void onScheduledRun( const ScheduledRun& run );

        void takeCompletions( vector<LeaderboardCompletion>& outListCompletion ) { _completionBuffer.moveAllTo( outListCompletion ); }
        /** @brief 저장소에 맡긴 일과 진행 중인 정산의 수입니다. 정산은 페이지가 몇이든 하나로 센다. */
        int32 getPendingCount() const { return _store.getOpenCount() + static_cast<int32>( _mapSettlement.size() ); }

        /**
         * @brief 기간 보드의 캐시 순위(정렬 집합과 준비 표시)를 남겨 둘 시간(밀리초)입니다. 초기화가 없는 보드는 0(지우지 않음)입니다.
         * @details 기간이 끝난 뒤 하루까지 남기고 캐시가 지운다(만료). 지난 기간의 순위는 읽지 않고, 시즌 결과는 영속 저장소(`lb_season_result`)가 원본이기 때문이다.
         *          기간마다 정렬 집합이 쌓여 캐시를 채우지 않게 하는 것이다(Redis 순위표의 기간 키 + EXPIRE 관례).
         */
        Duration computeRankRetention( const LeaderboardDef& definition, uint64 periodID, UnixMilliseconds now ) const;
        /** @brief 캐시 점수를 구합니다. 오름차순 보드는 부호를 뒤집으며 두 번 부르면 원래 값이 됩니다. */
        static int64 toCacheScore( LeaderboardOrder order, int64 score ) { return order == LeaderboardOrder::Ascending ? -score : score; }

    private:
        /** @brief 저장소 일의 완료입니다. */
        void applyScoreWrite( const string& boardID, uint64 periodID, AccountID accountID, const string& displayName, int64 finalScore, bool bChanged,
                              LeaderboardServiceResult result, uint64 requestTag, LeaderboardOperation operation, UnixMilliseconds now );
        void applyStats( uint64 requestTag, LeaderboardServiceResult result, vector<LeaderboardStat>&& listStat, string&& nextCursor );
        void applyStatCache( AccountID accountID, bool bReadOk, ServiceStoreCompletion completion, vector<LeaderboardStat>&& listStat );
        void applyRebuildRead( const string& rankKey, vector<LeaderboardScoreRow>&& listScore, bool bReadOk );
        void applyAchievementUnlock( AccountID accountID, const AchievementState& achievement, bool bUnlocked );
        void applyAchievements( uint64 requestTag, LeaderboardServiceResult result, vector<AchievementState>&& listAchievement, string&& nextCursor );
        void applyAchievementProgress( uint64 requestTag, LeaderboardServiceResult result, vector<AchievementProgress>&& listProgress );
        void applyScores( uint64 requestTag, uint64 periodID, LeaderboardServiceResult result, vector<LeaderboardEntry>&& listEntry );
        void applySeasonResult( uint64 requestTag, uint32 seasonID, LeaderboardServiceResult result, const LeaderboardEntry& entry );
        /** @brief 정산의 순위 읽기가 끝났습니다. 순위대로 정렬한 점수를 받아 첫 페이지를 맡깁니다. */
        void applySettlementRanking( uint64 settlementID, bool bReadOk, vector<LeaderboardScoreRow>&& listRanked );
        /** @brief 정산 페이지 하나가 끝났습니다. 다 썼으면 다음 페이지를, 실패했거나 끝이면 정산을 마칩니다. */
        void applySettlementPage( uint64 settlementID, bool bCommitted );

        struct PendingRead
        {
            ServiceKeySegment    _boardID{}; ///< 등록한 보드의 키 칸(`LeaderboardBoard::_keyID`). 보드를 찾지 못한 요청은 비어 있다
            AccountID            _accountID{ kInvalidAccountID };
            uint64               _periodID{ 0 };
            uint64               _requestTag{ 0 };
            UnixMilliseconds     _now{ 0 }; ///< 요청 시각 — 다시 채운 순위의 만료를 정한다
            int32                _offset{ 0 };
            int32                _count{ 0 };
            LeaderboardOperation _operation{ LeaderboardOperation::Top };
        };

        /** @brief 메모리에 올린 계정 하나의 통계입니다. 읽기가 끝나야 `_bLoaded` 가 켜진다. */
        struct AccountStats
        {
            unordered_map<string, int64> _mapValue{};
            int32                        _retainCount{ 0 };
            uint8                        _bLoaded{ SW_FALSE };
            uint8                        _bLoading{ SW_FALSE };
        };

        struct RankQuery
        {
            vector<LeaderboardEntry> _listEntry{};
            PendingRead              _read{};
            int32                    _outstandingNameCount{ 0 };
        };

        /**
         * @brief 진행 중인 시즌 정산 하나입니다. 순위를 매긴 점수를 들고 페이지마다 저장소 일 하나를 맡깁니다.
         * @details 시즌 하나를 일 하나로 돌리면 참가가 수십만일 때 저장소 워커 하나를 오래 잡아 다른 요청이 기다린다. 페이지로 나누면 페이지 사이에 다른 일이 낀다.
         */
        struct SettlementProgress
        {
            vector<LeaderboardScoreRow> _listRanked{};
            LeaderboardBoard            _board{};
            LeaderboardSeason           _season{};
            string                      _jobID{}; ///< 예약 작업에서 왔으면 그 id, 직접 부른 정산이면 빈 글
            SettlementDelegate          _onDone{};
            UnixMilliseconds            _now{ 0 };
            size_t                      _nextIndex{ 0 }; ///< 다음 페이지의 첫 사람(0 부터, 순위 - 1)
        };

        void startRead( const PendingRead& read );
        void onReadyReply( const PendingRead& read, const CacheReply& reply );
        void onRankReply( uint64 queryID, const CacheReply& reply );
        void onRangeReply( uint64 queryID, const CacheReply& reply );
        void onNameReply( uint64 queryID, size_t entryIndex, const CacheReply& reply );
        void finishQuery( uint64 queryID );
        void completeRead( const PendingRead& read, LeaderboardServiceResult result );
        void pushCompletion( uint64 requestTag, LeaderboardOperation operation, LeaderboardServiceResult result );
        void submitCacheScore( const string& rankKey, AccountID accountID, int64 cacheScore );
        /** @brief 점수 · 통계 쓰기 일 하나를 맡깁니다. 완료가 `applyScoreWrite` 로 간다. */
        void submitWrite( const LeaderboardWriteInput& input, const string& boardID, AccountID accountID, uint64 periodID, uint64 requestTag, LeaderboardOperation operation );
        /** @brief 정산 하나를 시작합니다. 순위 읽기 일을 맡깁니다. */
        void startSettlement( const LeaderboardBoard& board, const LeaderboardSeason& season, string jobID, UnixMilliseconds now, const SettlementDelegate& onDone );
        /** @brief 다음 페이지를 맡기거나, 남은 사람이 없으면 성공으로 마칩니다. */
        void submitNextSettlementPage( uint64 settlementID );
        /** @brief 정산을 마치고 예약 작업과 완료 델리게이트에 알립니다. */
        void finishSettlement( uint64 settlementID, bool bSucceeded );
        void applySettlement( const string& jobID, const SettlementDelegate& onDone, bool bSucceeded );

    private:
        using BoardCatalog       = GameCatalog<LeaderboardBoard, GameCatalogNoBase, &LeaderboardBoard::_boardID>;
        using AchievementCatalog = GameCatalog<OnlineAchievementDef, GameCatalogNoBase, &OnlineAchievementDef::_achievementID>;

    private:
        BoardCatalog                                       _boardCatalog;            ///< 등록 순서다. 통계 연결 보드 · 지우기 순회가 이 순서로 일을 낸다
        Duration                                           _pastScoreRetention;      ///< `setPastScoreRetention`
        Duration                                           _nameCacheTTL;            ///< `setReadPolicy`
        int32                                              _maxAroundRadius;         ///< `setReadPolicy`
        unordered_map<string, vector<PendingRead>>         _mapRankKeyToWaitingRead; ///< 다시 채우는 동안 대기 중인 읽기이다
        unordered_map<string, vector<LeaderboardScoreRow>> _mapRankKeyToLateWrite;   ///< 다시 채우는 동안 쓴 점수(캐시 점수)이다. 채운 뒤 한 번 더 싣는다
        unordered_map<uint64, RankQuery>                   _mapQuery;
        AchievementCatalog                                 _achievementCatalog;      ///< 등록 순서다. 업적 풀기 순회가 이 순서로 일을 낸다
        unordered_map<AccountID, AccountStats>             _mapAccountStats;         ///< 이 서버에 접속한 계정의 통계이다
        unordered_map<string, ScheduledRun>                _mapJobToRun;             ///< 정산 작업 id 에서 차지한 회차로 가는 맵이다. 끝나면 completeRun 을 부른다
        unordered_map<uint64, SettlementProgress>          _mapSettlement;           ///< 진행 중인 정산(정산 번호 → 진행)
        unordered_set<string>                              _uniqueExpiringRankKeys;  ///< 이 프로세스가 만료를 건 기간 순위 키(기간마다 한 번)
        mutable mutex                                      _deletedAccountMutex;     ///< 아래 두 집합을 저장소 스레드(`deleteAccount`)와 서비스 스레드가 함께 만진다
        mutable unordered_set<AccountID>                   _uniqueCacheErasePending; ///< 캐시에서 지울 탈퇴 계정
        mutable unordered_set<AccountID>                   _uniqueCacheErased;       ///< 캐시에서 지웠고 다음 `deleteAccount` 가 Ok 로 끝낼 계정
        EventBuffer<AchievementUnlock>                     _unlockBuffer;
        EventBuffer<LeaderboardCompletion>                 _completionBuffer;
        LeaderboardLogicDependencies                       _dependencies;
        Subscription                                       _replyOwner; ///< 라우터 답의 주인 몫(`initialize` 가 열고 `shutdown` 이 놓는다)
        ServiceScheduler*                                  _pScheduler;
        IDAllocator<uint64>                                _queryIDAllocator;
        IDAllocator<uint64>                                _settlementIDAllocator;
        ServiceStoreTracker                                _store; ///< 저장소에 맡긴 일의 앞이다(`initialize` 가 잇는다)
    };
} // namespace sw
