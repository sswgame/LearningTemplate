/**
 * @file LoadBotMetrics.h
 * @brief 부하 테스트 지표 — 동작마다 지연 표본(마이크로초) · 오류 수, 오류 종류별 수, 알림 종류별 수, 연결 사건, 경기 id. 끝에 백분위 표와 JSON 을 냅니다.
 * @details 표본을 모두 들고 끝에 정렬한다(봇 수천 × 동작 수십 = 수십만 개 — 수 MB, 백분위가 정확하다). 실행기 스레드 하나에서 쓴다.
 *          오류 종류는 글 키다: 전송 · 공통 오류는 `code<OnlineError 번호>`, 업무 결과가 Ok 가 아니면 `<동작>.result<결과 번호>`.
 *          원장 경로의 지표(감사 O-12): `kBusy` 비율(봇이 받은 `code11` / 끝낸 동작), 저장소 Conflict 재시도율(서버 저장소 앞의 충돌 / 커밋), 끝의 원장 감사 균형,
 *          도착률 실행기가 풀이 모자라 버린 도착 수. 서버 쪽 값은 같은 프로세스 서버(`--local-server`)만 있어 `setServerStats` 로 받는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 아래 구조체는 보고서 JSON(`LoadBotMetrics::formatJSON`)에 리플렉션으로 그대로 나간다 — 칸 이름이 곧 JSON 키다.
namespace sw
{
    /** @brief 동작 하나의 요약입니다. */
    REFLECT()
    struct LoadBotActionSummary
    {
        REFLECT_BODY();
        PROPERTY()
        string _actionName{};
        PROPERTY()
        int64 _p50Us{ 0 };
        PROPERTY()
        int64 _p95Us{ 0 };
        PROPERTY()
        int64 _p99Us{ 0 };
        PROPERTY()
        int64 _maxUs{ 0 };
        PROPERTY()
        int64 _count{ 0 };
        PROPERTY()
        int64 _errorCount{ 0 };
    };

    /** @brief 같은 프로세스 서버에서 읽은 값입니다(`--server` 로 붙으면 서버를 읽을 수 없어 비어 있다 — `_bRead` 거짓). */
    REFLECT()
    struct LoadBotServerStats
    {
        REFLECT_BODY();
        PROPERTY()
        int64 _commitCount{ 0 }; ///< 저장소 앞의 커밋 수(`ServiceStoreCommitStats`)
        PROPERTY()
        int64 _conflictCount{ 0 }; ///< 그 가운데 버전 충돌 — 서비스가 다시 읽고 다시 했다
        // 상주 메모리는 프로세스 전체다(봇 로직 · 지표 표본이 같은 프로세스에 산다). 처음은 봇을 만들기 전, 끝은 봇을 지운 뒤에 읽는다. 0 이면 운영체제가 답하지 못했다.
        PROPERTY()
        int64 _residentStartBytes{ 0 };
        PROPERTY()
        int64 _residentEndBytes{ 0 };
        PROPERTY()
        int32 _assetCount{ 0 }; ///< 감사한 자산 수
        PROPERTY()
        int32 _mismatchedAssetCount{ 0 }; ///< 보유 != 발행 - 소각 인 자산 수
        PROPERTY()
        int32 _journalCount{ 0 }; ///< 감사가 훑은 분개 수
        PROPERTY()
        int32 _negativeEscrowCount{ 0 }; ///< 음수 맡김(위반)
        PROPERTY()
        int32 _unreadableRecordCount{ 0 }; ///< 읽지 못한 원장 레코드(위반)
        PROPERTY()
        uint8 _bRead{ SW_FALSE }; ///< 서버 값을 읽었다(같은 프로세스 서버)
        PROPERTY()
        uint8 _bBalanced{ SW_FALSE }; ///< 원장 감사가 균형이다(`LedgerAuditReport::isBalanced`)
    };

    /** @brief 연결 사건 수입니다. */
    REFLECT()
    struct LoadBotConnectionReport
    {
        REFLECT_BODY();
        PROPERTY()
        int64 _opened{ 0 };
        PROPERTY()
        int64 _failed{ 0 };
        PROPERTY()
        int64 _closed{ 0 };
    };

    /** @brief 보고서 JSON 하나입니다. 예산 대조(`Scripts/verify/load_budget.py`)가 봇 수를 규모로 읽습니다. */
    REFLECT()
    struct LoadBotReport
    {
        REFLECT_BODY();
        PROPERTY()
        string _scenario{};
        PROPERTY()
        int32 _botCount{ 0 };
        PROPERTY()
        string _pacing{}; ///< `open` · `closed` — 지연이 보내려던 시각 기준인지(열린 루프) 보고서만 보고 안다
        PROPERTY()
        int64 _elapsedMs{ 0 };
        PROPERTY()
        vector<LoadBotActionSummary> _listAction{};
        PROPERTY()
        map<string, int64> _mapError{};
        PROPERTY()
        map<string, int64> _mapPush{}; ///< 알림 종류 번호(글) → 받은 수
        PROPERTY()
        LoadBotConnectionReport _connection{};
        PROPERTY()
        int64 _matchCount{ 0 };
        PROPERTY()
        string _executor{}; ///< `constant_arrival_rate` · `per_vu_iterations`
        PROPERTY()
        int64 _droppedArrivalCount{ 0 };
        PROPERTY()
        int64 _busyCount{ 0 };
        PROPERTY()
        int64 _busyBasisPoints{ 0 }; ///< 만분율 — kBusy / 끝낸 동작
        PROPERTY()
        int64 _conflictRetryBasisPoints{ 0 }; ///< 만분율 — 저장소 충돌 / 커밋
        PROPERTY()
        LoadBotServerStats _server{};
    };

    /**
     * @class LoadBotMetrics
     * @brief 부하 테스트 지표입니다.
     */
    REFLECT( DevReflect )
    class LoadBotMetrics
    {
    public:
        REFLECT_BODY( DevReflect );
        LoadBotMetrics();

        /** @brief 끝난 동작 하나 — @p errorKey 가 비면 성공입니다. */
        void recordLatency( LoadBotAction action, Duration latency, string_view errorKey );
        void recordPush( uint16 pushType );
        void recordConnection( bool bOpened );
        void recordDisconnect();
        void recordMatch( uint64 matchID );
        /** @brief 도착률 실행기가 풀이 바닥나 띄우지 못한 도착 하나(k6 `dropped_iterations`). */
        void recordDroppedArrival() { ++_droppedArrivalCount; }
        void setServerStats( const LoadBotServerStats& serverStats ) { _serverStats = serverStats; }

        string formatTable( Duration elapsed ) const;
        /** @brief 보고서 JSON 글입니다. 시나리오 이름 등에 잘못된 UTF-8 이 있으면 오류입니다(`JSONDocument::dump`). */
        [[nodiscard]] expected<string> formatJSON( const LoadBotScenario& scenario, Duration elapsed ) const;

        // 동작 · 푸시 · 연결 · 버린 도착의 수는 요약(`summarize`)과 보고서(`formatTable` · `formatJSON`)로만 읽는다.
        int64                     getTotalCompletedCount() const;
        int64                     getTotalErrorCount() const;
        const LoadBotServerStats& getServerStats() const { return _serverStats; }

    private:
        /** @brief 서로 다른 경기 id 수입니다. */
        int64 getDistinctMatchCount() const;
        /** @brief 봇이 받은 `kBusy`(저장소 충돌을 서버 재시도 안에 풀지 못함) 수입니다. */
        int64 getBusyCount() const;
        FUNCTION( TestCallable )
        void summarize( vector<LoadBotActionSummary>& outListSummary ) const;
        FUNCTION( TestCallable )
        int64 getErrorKeyCount( string_view errorKey ) const;

    private:
        vector<vector<int64>> _listSampleByAction; ///< 동작 번호 → 지연 표본
        vector<int64>         _listErrorCountByAction;
        vector<uint64>        _listMatchID;
        map<string, int64>    _mapErrorKeyToCount;
        map<uint16, int64>    _mapPushTypeToCount;
        int64                 _openedCount;
        int64                 _failedCount;
        int64                 _disconnectCount;
        int64                 _droppedArrivalCount;
        LoadBotServerStats    _serverStats;
    };
} // namespace sw
