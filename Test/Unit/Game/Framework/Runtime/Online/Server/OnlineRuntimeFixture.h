/**
 * @file OnlineRuntimeFixture.h
 * @brief 설정 글로 서는 실제 서버 조립(`OnlineServerRuntime`)의 테스트 하니스입니다. 서버 코드라 클라이언트 구성은 이 폴더를 짓지 않습니다.
 * @details 클라이언트 묶음 · 테스트 로그인 서비스는 서비스 틀 하니스(`OnlineTestFixture.h`)의 것을 씁니다 — 그쪽은 서버 조립을 모르고 클라이언트 구성에서도 섭니다.
 *          스위트 파일이 아니다 — 조립을 지나는 끝단 테스트(우편 · 영수증 · 푸시 · Postgres · RESP)가 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerRuntime.h"

#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

namespace sw::test
{
    /**
     * @brief 설정 글로 서는 실제 서버 조립(`OnlineServerRuntime`) + 클라이언트 묶음입니다. 키트 · 저장소 · 캐시 · 제공자를 전용 서버와 같은 설정 파일 모양으로 고릅니다(전송만 루프백 · 평문이다).
     * @details `OnlineTestFixture` 는 서비스를 손으로 올리는 호스트 묶음이고, 이것은 조립(키트 의존 정렬 · 기동 · 종료)까지 지납니다. 로그인 없이 계정을 붙이려면 설정에 `testLogin` 키트를 적습니다.
     *          선언 순서가 수명이다(전송이 조립보다, 조립이 클라이언트보다 오래 산다).
     */
    struct SW_GAME_API OnlineRuntimeFixture
    {
        static constexpr uint16 kPort = 7600;

        LoopbackStreamNetwork        _network{ 5u };
        SystemMonotonicClock         _clock{};
        MetricRegistry               _metricRegistry{}; ///< 조립의 지표(키트가 센다). 조립보다 오래 산다
        unique_ptr<IStreamTransport> _serverTransport{ _network.createTransport() };
        OnlineServerRuntime          _runtime{};
        OnlineTestClients            _clients{ _network };

        /**
         * @brief 온라인 설정 글 @p onlineJSON(`{` 로 시작) 맨 앞에 서버 구성(한 대 · id 1)과 운영 칸(수용 · 연결 · 요청 한도 · 저장소 워커 @p storeWorkerCount) · 기반 표 TTL 칸("지우지 않음" — 기간 0)을 넣은 글입니다.
         * @details 그 칸들은 필수라(코드 기본값 없음) 쓸기를 보지 않는 끝단 테스트도 적어야 한다. 조립이 빠진 칸을 채워 주지는 않는다 — 테스트가 이 함수로 드러내 적는다.
         */
        static string withBaseSettings( string_view onlineJSON, int32 storeWorkerCount = 4 )
        {
            constexpr string_view                     kBaseJSON = R"( "_topology": "SingleServer", "_serverID": 1, "_serverKind": "game", "_region": "local", "_capacity": 100, "_maxConnections": 4096, "_ioThreadCount": 2, "_requestBurstPerRemote": 1000000, "_requestBurstPerAccount": 1000000,"_maxConnectionsPerRemote": 64, "_handshakeTimeout": 10, "_auditRetention": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 },
"_ledgerRetention": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 },
"_closedReportTTL": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 },
"_mailSentTTL": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 }, "_scheduleRunTTL": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 }, "_ttlSweepMinuteOfDay": 300, "_backfillRolloutHours": 0, "_maxPendingCallsPerService": 100000, "_maxTotalPendingReceiveBytes": 67108864, "_sendStallTimeout": 60, "_maxDecompressRatio": 256, "_maxPingsPerSecond": 4, "_maxOutstandingPings": 4, "_maxRequestTimeout": 300, "_maxReadsPerEvent": 16, "_maxReadBytesPerEvent": 262144, "_maxHTTP2ControlRepliesPerSecond": 32, "_listTrustedProxy": [], "_seatReservation": 30,)";
            StringBuilder<constant::buffer::kMax4096> text;
            text.appendFormat( "%#%# \"_storeWorkerCount\": %#, %#", onlineJSON.substr( 0, 1 ), kBaseJSON, storeWorkerCount, onlineJSON.substr( 1 ) );
            return string( text.view() );
        }

        /**
         * @brief 서버 설정 글 @p serverJSON(`{` 로 시작) 맨 앞에 정책 칸(`_ops` · `_admin` · `_maxGameConnectionsPerShard` — 저장소 서버 설정과 같은 값)을 넣은 글입니다.
         * @details 그 칸들은 필수라(코드 기본값 없음) 관측을 띄우지 않는 끝단 테스트도 적어야 한다. 조립이 채워 주지 않는다 — `withBaseSettings` 와 같은 까닭이다.
         */
        static string withServerBaseSettings( string_view serverJSON )
        {
            constexpr string_view                     kBaseJSON = R"( "_ops": { "_maxConnections": 64, "_idleTimeout": 10, "_requestTimeout": 5000, "_processSampleInterval": 1000, "_minFrameDumpInterval": 10000, "_loadWarningInterval": 60000, "_crashTailTicks": 40, "_livenessTimeout": 10000 },
"_admin": { "_idleTimeout": 300 }, "_maxGameConnectionsPerShard": 128,)";
            StringBuilder<constant::buffer::kMax1024> text;
            text.appendFormat( "%#%#%#", serverJSON.substr( 0, 1 ), kBaseJSON, serverJSON.substr( 1 ) );
            return string( text.view() );
        }

        /** @brief @p serverJSON(`ServerConfig`)과 @p onlineJSON(`OnlineServerConfig`)으로 유닉스 시각 @p serverNow 에 조립을 세웁니다. 실패하면 그 까닭입니다. */
        [[nodiscard]] expected<void> fromConfig( string_view serverJSON, string_view onlineJSON, UnixMilliseconds serverNow );

        /**
         * @brief `_mapKit` 의 몸 @p mapKitJSON 만 적은 메모리 구성으로 기동해 본 실패의 문장과 대상을 한 글로 돌려줍니다. 기동하면 빈 글입니다.
         * @details 필수 의존 키트를 빼고 서면 기동 오류로 멈추는지 보는 테스트가 쓴다(원장 정책을 받는 키트에 경제 키트가 없는 설정).
         */
        static string describeStartupFailure( string_view mapKitJSON, UnixMilliseconds serverNow )
        {
            constexpr string_view                    kServerJSON = R"({ "_mapStore": { "local": { "_driver": "memory" } }, "_mapCache": { "local": { "_driver": "memory" } } })";
            StringBuilder<constant::buffer::kMax512> onlineJSON;
            onlineJSON.appendFormat( R"({ "_storeName": "local", "_cacheName": "local", "_mapKit": %# })", mapKitJSON );
            OnlineRuntimeFixture rig;
            const expected<void> started = rig.fromConfig( withServerBaseSettings( kServerJSON ), withBaseSettings( onlineJSON.view() ), serverNow );
            if ( started.has_value() )
                return string{};
            StringBuilder<constant::buffer::kMax512> text;
            text.appendFormat( "%#", started.error() );
            return string( text.view() );
        }

        /** @brief 클라이언트 묶음과 조립을 번갈아 @p roundCount 번 돌립니다. 조립은 @p clock 의 유닉스 시각, 클라이언트는 단조 시각을 받는다. */
        void updateAll( const OnlineTestClock& clock, int32 roundCount = 6 )
        {
            for ( int32 round = 0; round < roundCount; ++round )
            {
                _clients.update( clock._clientTime );
                _runtime.update( clock._serverTime );
            }
        }
    };
} // namespace sw::test
