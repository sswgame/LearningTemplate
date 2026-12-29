/**
 * @file LoadBotRunner.h
 * @brief 봇 실행기 — 전송 하나 · 엔드포인트 하나 · 요청 클라이언트 하나에 봇(연결) 여럿. 실행기(`LoadBotExecutor`)대로 봇을 띄우고, 틱마다 봇의 다음 단계를 낸다.
 * @details - 전송은 빌려 쓴다(테스트는 루프백 망의 전송, 실제는 `StreamTransportFactory::createPlatformTransport()` — `LoadBotModuleEntry.cpp` 가 만든다). I/O 스레드 없이
 *            `update` 가 `pollIO` 를 돈다 — 실행기 스레드 하나.
 *          - 시계: 설정의 `_clock`(`getNow` 는 첫 틱부터의 나노초). 실행은 실제 단조 시계, 테스트는 `ManualClock` 을 밀어 결정적으로 돈다.
 *          - 받은 Message 프레임(알림)은 종류(첫 2 바이트)별로 센 뒤 그 봇에 넘긴다.
 *          - `per_vu_iterations`: 늘리는 시간 동안 봇 풀 전부를 고르게 띄운다. 시나리오를 다 돌았거나(모든 봇이 끝남) 늘린 뒤 `_duration` 이 지나면 `update` 가 false 다.
 *          - `constant_arrival_rate`: 길이 동안 초당 `_arrivalRatePerSecond` 개를 띄운다(`LoadBotArrivalSchedule`). 풀이 바닥나면 그 도착은 버린 수로 센다(k6 `dropped_iterations`).
 *            도착이 끝나고 띄운 봇이 다 끝났거나 길이 + `_gracefulStop` 이 지나면 `update` 가 false 다.
 *          - 시한이 지났는데 끝나지 않은 봇은 하나마다 `run.timeout` 오류로 센다. 세지 않으면 서버가 답을 멈춘 실행이 오류 0 으로 통과한다. 단계가 남은 채 연결을 잃은 봇도 하나씩 센다(`LoadBot::fail`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

#include "Programs/OnlineLoadBot/LoadBotMetrics.h"
#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Foundation/Network/Message/NetRequestClient.h"
#include "Foundation/Network/Message/StreamMessageEndpoint.h"
#include "Foundation/Network/NetAddress.h"

namespace sw
{
    class IStreamTransport;
    class ITLSContext;
    class LoadBot;

    /** @brief 실행기 설정입니다. */
    struct LoadBotRunnerDesc
    {
        NetAddress     _serverAddress{};
        NetAddress     _gameAddress{};                       ///< 게임 UDP 포트 — 시나리오의 `game_connect` 가 붙는다. 비어 있으면(`isValid` 거짓) 그 동작은 `game.noaddress` 오류다
        string         _gameServerID{};                      ///< 접속 티켓이 가리킬 게임 서버 이름(서버의 계정 키트 `gameConnect._serverName`). 비면 티켓 없이 평문으로 붙는다(로컬 서버)
        uint32         _gameWireVersion{ 0 };                ///< 티켓으로 붙을 서버의 최종 와이어 버전(서버 로그 `NetSessionSubsystem.ListenWireVersion`). `_gameServerID` 가 있을 때만 쓴다
        ITLSContext*   _pTLSContext{ nullptr };              ///< 있으면 모든 연결이 TLS 1.3(전용 서버의 서비스 포트). 빌려 쓰며 실행기보다 오래 산다
        ClockReference _clock{ ClockReference::realTime() }; ///< 실행기 시각을 재는 단조 시계. 결정적 테스트는 `ManualClock` 을 빌려준다
    };

    /**
     * @class LoadBotRunner
     * @brief 봇 실행기입니다.
     */
    class LoadBotRunner final : public IStreamEndpointListener
    {
    public:
        /** @brief 실행기 시각의 기원입니다. 봇의 시한 · 시작 순서 · 지연이 같은 단조 시각에서 잰다(나노초라 루프백 지연의 마이크로초가 남는다). */
        static constexpr MonotonicNanoseconds kRunStart{ 0 };
        /** @brief 봇 수에 더 잡는 연결 수입니다 — 다시 연결하는 동안 닫히는 연결이 자리를 잡고 있다. 봇 쪽 전송과 로컬 서버가 같은 여유를 둔다. */
        static constexpr int32 kSpareConnectionCount = 16;
        LoadBotRunner();
        ~LoadBotRunner() override;

        LoadBotRunner( const LoadBotRunner& )            = delete;
        LoadBotRunner& operator=( const LoadBotRunner& ) = delete;

        /** @brief @p pTransport 를 빌려 엔드포인트 · 요청 클라이언트를 띄웁니다. 실패하면 그 이유입니다. */
        [[nodiscard]] expected<void> initialize( IStreamTransport* pTransport, const LoadBotScenario& scenario, const LoadBotRunnerDesc& settings );
        void                         shutdown();

        /** @brief 한 틱 — 전송 · 엔드포인트 · 요청 시한을 돌고, 늘리는 중이면 봇을 더 띄우고, 봇마다 다음 단계를 본다. 시나리오가 끝났으면 false. */
        bool update();

        const LoadBotMetrics&    getMetrics() const { return _metrics; }
        const LoadBotScenario&   getScenario() const { return _scenario; }
        const LoadBotRunnerDesc& getSettings() const { return _settings; }
        int32                    getBotCount() const { return static_cast<int32>( _listBot.size() ); }
        /** @brief 실행 하나를 가르는 값(시작한 벽시계 밀리초)입니다 — 영수증 거래 id 처럼 저장소가 남는 실행 사이에서 겹치면 안 되는 글에 붙인다. */
        int64 getRunID() const { return _runID; }
        /** @brief 시작(첫 틱)부터 지난 시간입니다. */
        Duration getElapsed() const { return getNow() - kRunStart; }

        // 봇이 부른다
        LoadBotMetrics& getMutableMetrics() { return _metrics; }

        MonotonicNanoseconds   getNow() const;
        LoadBot*               findBot( int32 botIndex ) const;
        StreamConnectionHandle connectBot( int32 botIndex );
        void                   closeBot( StreamConnectionHandle handle );

        // IStreamEndpointListener — `update` 안
        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override;
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        LoadBot* findBotByConnection( StreamConnectionHandle handle ) const;
        Duration computeLaunchOffset( int32 botIndex ) const;
        /** @brief 실행기대로 이번 틱에 띄울 봇을 띄웁니다. 도착이 모두 끝났으면 true 입니다. */
        bool launchDueBots( MonotonicNanoseconds now );

    private:
        vector<unique_ptr<LoadBot>>    _listBot;
        unordered_map<uint64, int32>   _mapConnectionToBot; ///< 연결(packed) → 봇 번호
        LoadBotScenario                _scenario;
        LoadBotRunnerDesc              _settings;
        LoadBotMetrics                 _metrics;
        LoadBotArrivalSchedule         _arrivalSchedule; ///< 도착률 실행기의 시각표(그 밖에는 쓰지 않는다)
        StreamMessageEndpoint          _endpoint;
        NetRequestClient               _requestClient;
        IStreamTransport*              _pTransport;
        optional<MonotonicNanoseconds> _start; ///< 첫 갱신의 시계 시각(설정의 `_clock`)
        int64                          _runID;
        int64                          _arrivedCount; ///< 도착률 실행기 — 지금까지 도착한 수(띄운 수 + 버린 수)
        int32                          _launchedCount;
        uint8                          _bInitialized;
    };
} // namespace sw
