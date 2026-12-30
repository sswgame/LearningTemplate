/**
 * @file LockstepNetSimulationGame.cpp
 * @brief 락스텝 키트(`Game_NetLockstep`)를 한 프로세스 가상 서버(`NetSimulationHarness`, 에디터 Multiplayer 창의 In process 탭)에서 돌리는 `INetSimulationGame` 입니다.
 * @details 별 전초전 · 격투(`NetLockstepDuelLink`)는 활성 씬 하나의 전역 세션에 붙어 하니스 월드에서 돌지 않는다 — 부하 시나리오(`editor.load.net_kits`)가 세션을 밟게 월드마다 세션만 세운다.
 *          - 플레이어는 둘(`kPlayerCount`)이다: 서버 월드가 0 번, 먼저 붙은 클라이언트 월드가 1 번(월드 번호 = 서버의 연결 id + 1). 클라이언트 하나로 띄운다 — 그 뒤의 클라이언트 월드는 세션 없이 돈다.
 *          - 월드마다 틱에 입력 한 바이트를 내고, 모인 틱마다 모두의 입력을 상태 하나에 접어 `kChecksumInterval` 틱마다 체크섬으로 알린다. 같은 입력을 같은 차례로 접으므로 두 월드의 상태가 같다.
 *          - 서버는 클라이언트가 붙기 전에도 입력을 예약한다(받을 쪽이 없어 사라진다). 클라이언트의 첫 입력을 받으면 세션이 예약해 둔 입력을 다시 보낸다(`LockstepSession::receive`).
 *          - 읽을 값(`Editor.NetSimulationValue`): `Tick`(진행한 락스텝 틱) · `Desynced`(체크섬이 갈렸으면 1) · `State`(접은 상태의 아래 16 비트).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchValue.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Game/Framework/Kits/Feature/Network/NetLockstep/LockstepSession.h"

namespace sw
{
    /** @brief 락스텝 키트의 한 프로세스 재생 게임입니다. 파일 머리말 참고. */
    class LockstepNetSimulationGame final : public INetSimulationGame
    {
    public:
        static constexpr const utf8* kName             = "Kit: lockstep"; ///< `NetSimulationGameRegistry` 에 등록하는 이름
        static constexpr int32       kPlayerCount      = 2;               ///< 서버 월드와 첫 클라이언트 월드
        static constexpr uint32      kMatchID          = 1;               ///< 모든 월드가 같은 판 번호를 쓴다(하니스는 판을 한 번만 연다)
        static constexpr uint32      kChecksumInterval = 8;               ///< 체크섬을 알리는 틱 간격
        static constexpr uint32      kStateMultiplier  = 16777619u;       ///< 입력을 접는 곱수(FNV-1a 32 비트 소수)
        static constexpr uint32      kStateSeed        = 2166136261u;     ///< 접기 시작 값(FNV-1a 32 비트 오프셋)
        static constexpr uint32      kStateValueMask   = 0xFFFFu;         ///< `State` 값으로 내는 비트

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override;

        /** @brief `NetSimulationGameRegistry` 에 등록할 생성 함수입니다. */
        static unique_ptr<INetSimulationGame> create();
    };

    namespace
    {
        /** @brief 월드 하나의 세션입니다 — 락스텝 세션을 세우고 틱마다 입력을 내고 모인 틱을 접는다. */
        class LockstepNetSimulationSession final : public INetSimulationSession
        {
        public:
            explicit LockstepNetSimulationSession( NetSimulationWorld& world )
                : _lockstep{}
                , _listTickInput{}
                , _input{}
                , _state{ LockstepNetSimulationGame::kStateSeed }
                , _submittedCount{ 0 }
                , _routerSubscription{}
            {
                LockstepDesc settings;
                settings._matchID = LockstepNetSimulationGame::kMatchID;
                if ( _lockstep.initialize( &world.getPeers(), LockstepNetSimulationGame::kPlayerCount, world.getWorldIndex(), settings ) )
                    _routerSubscription = world.getRouter().registerHandler( &_lockstep );
                if ( _routerSubscription.isActive() == false )
                    SW_LOG_ERROR_ID( "LockstepNetSimulation.NotStarted", "락스텝 본보기: 월드 %# 의 세션을 세우지 못했다 - 이 월드는 틱을 넘기지 않는다", world.getWorldIndex() );
            }

            void onTickBegin( NetSimulationWorld& world, float32 /*deltaTime*/ ) override
            {
                if ( _routerSubscription.isActive() == false )
                    return;
                // 클라이언트는 붙은 뒤에 낸다 — 첫 입력이 사라지면 그 뒤의 입력은 차례가 아니라 모두 버려진다.
                if ( world.isConnected() )
                {
                    _input.assign( 1, static_cast<uint8>( _submittedCount + static_cast<uint32>( world.getWorldIndex() ) ) );
                    _submittedCount += _lockstep.submitLocalInput( _input ) ? 1u : 0u; // 앞선 틱이 다 찼으면(상대가 늦다) 같은 입력을 다음 틱에 다시 낸다
                }
                while ( _lockstep.tryAdvance( _listTickInput ) )
                {
                    const uint32 tick = _lockstep.getCurrentTick() - 1;
                    for ( const vector<uint8>& listPlayerInput : _listTickInput )
                    {
                        for ( const uint8 value : listPlayerInput )
                        {
                            _state = ( _state ^ value ) * LockstepNetSimulationGame::kStateMultiplier;
                        }
                    }
                    if ( tick % LockstepNetSimulationGame::kChecksumInterval == 0 )
                        _lockstep.reportChecksum( tick, _state );
                }
            }

            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                if ( key == "Tick" )
                    outValue.setNumber( _lockstep.getCurrentTick() );
                else if ( key == "Desynced" )
                    outValue.setNumber( _lockstep.isDesynced() );
                else if ( key == "State" )
                    outValue.setNumber( _state & LockstepNetSimulationGame::kStateValueMask );
                else
                    return false;
                return true;
            }

        private:
            LockstepSession       _lockstep;
            vector<vector<uint8>> _listTickInput;      ///< `tryAdvance` 가 채우는 플레이어 순서의 입력
            vector<uint8>         _input;              ///< 낼 입력. 틱마다 새로 잡지 않는다
            uint32                _state;              ///< 지금까지의 모든 입력을 접은 값(체크섬)
            uint32                _submittedCount;     ///< 예약에 성공한 내 입력 수(다음 입력의 내용이 된다)
            Subscription          _routerSubscription; ///< 월드 라우터에 단 세션의 등록. 세션보다 뒤에 두어 먼저 떨어진다
        };

        /** @brief 게임 모듈이 로드된 동안 이 게임을 한 프로세스 재생의 게임 목록에 올립니다(만드는 함수가 이 모듈의 코드라 모듈이 내려가기 전에 빠진다). */
        const NetSimulationGameAutoRegister s_lockstepNetSimulationAutoRegister{ LockstepNetSimulationGame::kName, &LockstepNetSimulationGame::create };
    } // namespace

    unique_ptr<INetSimulationSession> LockstepNetSimulationGame::createSession( NetSimulationWorld& world )
    {
        if ( world.getWorldIndex() >= kPlayerCount )
        {
            SW_LOG_INFO_ID( "LockstepNetSimulation.NoSeat", "락스텝 본보기: 플레이어는 %# 명이다 - 월드 %# 은 세션 없이 돈다", kPlayerCount, world.getWorldIndex() );
            return nullptr;
        }
        return make_unique<LockstepNetSimulationSession>( world );
    }

    unique_ptr<INetSimulationGame> LockstepNetSimulationGame::create()
    {
        return make_unique<LockstepNetSimulationGame>();
    }
} // namespace sw
