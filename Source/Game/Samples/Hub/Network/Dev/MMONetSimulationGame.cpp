/**
 * @file MMONetSimulationGame.cpp
 * @brief MMO 복제 키트(`Game_NetMMO`)를 한 프로세스 가상 서버(`NetSimulationHarness`, 에디터 Multiplayer 창의 In process 탭)에서 돌리는 `INetSimulationGame` 입니다.
 * @details 허브 서버의 MMO 복제(`HubSimulationComponent`)는 서버 프로세스의 전역 세션에 붙어 하니스 월드에서 돌지 않는다 — 부하 시나리오(`editor.load.net_kits`)가 복제기를 밟게 월드마다 복제기만 세운다.
 *          - 서버 월드: 복제기 하나. 연결마다 아바타 하나를 원점에 두어 그 연결의 관찰자로 삼고, 생물 `kCreatureCount` 마리가 관심 반경 안의 원을 돈다 — 틱마다 모든 생물의 자리가 바뀌어
 *            갱신 예산(`MMOReplicatorDesc::_updateBudgetBytes`)보다 보낼 것이 많다(우선도 누적이 고르게 돌린다).
 *          - 클라이언트 월드: 보기(`MMOClientView`) 하나. 스트리밍하지 않으므로 월드를 걸지 않는다(새로 보인 복제 객체가 곧바로 보인다).
 *          - 타입 번호는 허브의 표(`HubNetTypeTable`)에서 받는다. 격자는 스트리밍하지 않는 게임의 자기 데이터다(`kCellSize` · `kLoadingRadius`).
 *          - 읽을 값(`Editor.NetSimulationValue`): 서버 `NetObjects`(올린 복제 객체 수) · `Visible`(첫 연결에 보이는 수), 클라이언트 `NetObjects`(보이는 수) · `Updates`(받은 갱신 수).
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchValue.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Game/Framework/Kits/Feature/Network/NetMMO/MMOReplicator.h"
#include "Game/Samples/Hub/Network/HubNetTypeTable.h"

namespace sw
{
    /** @brief MMO 복제 키트의 한 프로세스 재생 게임입니다. 파일 머리말 참고. */
    class MMONetSimulationGame final : public INetSimulationGame
    {
    public:
        static constexpr const utf8* kName           = "Kit: mmo"; ///< `NetSimulationGameRegistry` 에 등록하는 이름
        static constexpr uint32      kCreatureCount  = 64;         ///< 원을 도는 생물 수
        static constexpr uint32      kCreatureBaseID = 1000;       ///< 생물 복제 객체 id 의 시작(아바타 id = 연결 id + 1 과 겹치지 않는다)
        static constexpr float32     kOrbitRadius    = 30.0f;      ///< 생물이 도는 원의 반지름(m). 들어오는 반경(기본 60 m) 안이다
        static constexpr float32     kOrbitSpeed     = 0.5f;       ///< 각속도(rad/s)
        static constexpr float32     kCellSize       = 32.0f;      ///< 관심 영역 격자의 칸(m)
        static constexpr float32     kLoadingRadius  = 100.0f;     ///< 격자의 로딩 반경(m). 나가는 반경(기본 70 m)보다 커야 복제기가 받는다

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override;

        /** @brief `NetSimulationGameRegistry` 에 등록할 생성 함수입니다. */
        static unique_ptr<INetSimulationGame> create();
    };

    namespace
    {
        constexpr NetObjectTypeID  kAvatarType   = HubNetTypeTable::get<HubAvatarNetType>();
        constexpr NetObjectTypeID  kCreatureType = HubNetTypeTable::get<HubCreatureNetType>();
        constexpr NetObjectTypeSet kAcceptedTypes{ kAvatarType, kCreatureType };

        /** @brief 서버 월드의 세션입니다 — 연결마다 관찰자를 두고 생물을 돌려 복제기에 올린다. */
        class MMOServerSession final : public INetSimulationSession
        {
        public:
            explicit MMOServerSession( NetSimulationWorld& world )
                : _cellGrid{}
                , _replicator{}
                , _listObserver{}
                , _listConnectionScratch{}
                , _angle{ 0.0f }
                , _routerSubscription{}
            {
                StreamingCellGridDef gridDef;
                gridDef._cellSize      = MMONetSimulationGame::kCellSize;
                gridDef._loadingRadius = MMONetSimulationGame::kLoadingRadius;
                const bool bStarted    = StreamingCellGrid::tryCreate( gridDef, _cellGrid ) && _replicator.initialize( &world.getPeers(), MMOReplicatorDesc{}, _cellGrid );
                if ( bStarted )
                    _routerSubscription = world.getRouter().registerHandler( &_replicator );
                if ( _routerSubscription.isActive() == false )
                    SW_LOG_ERROR_ID( "MMONetSimulation.ServerNotStarted", "MMO 본보기: 복제기를 세우지 못했다 - 아무것도 보내지 않는다" );
            }

            void onTickBegin( NetSimulationWorld& world, float32 deltaTime ) override
            {
                if ( _routerSubscription.isActive() == false )
                    return;
                syncObserverList( world );
                _angle = MathUtil::wrapAngle( _angle + MMONetSimulationGame::kOrbitSpeed * deltaTime );
                for ( uint32 index = 0; index < MMONetSimulationGame::kCreatureCount; ++index )
                {
                    const float32 angle = _angle + MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( MMONetSimulationGame::kCreatureCount );
                    MMONetObject  creature{ kCreatureType };
                    creature._netObjectID = MMONetSimulationGame::kCreatureBaseID + index;
                    creature._position    = AbsolutePosition{
                        float3{ MathUtil::cos( angle ) * MMONetSimulationGame::kOrbitRadius, 0.0f, MathUtil::sin( angle ) * MMONetSimulationGame::kOrbitRadius }
                    };
                    _replicator.setNetObject( creature );
                }
            }

            void onTickEnd( NetSimulationWorld& /*world*/, float32 deltaTime ) override
            {
                if ( _routerSubscription.isActive() )
                    _replicator.update( deltaTime );
            }

            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                if ( key == "NetObjects" )
                    outValue.setNumber( MMONetSimulationGame::kCreatureCount + _listObserver.size() );
                else if ( key == "Visible" )
                    outValue.setNumber( _listObserver.empty() ? 0 : _replicator.getVisibleCount( _listObserver.front() ) );
                else
                    return false;
                return true;
            }

        private:
            /** @brief 붙은 연결마다 아바타를 원점에 올려 관찰자로 삼고, 떠난 연결의 아바타를 내립니다(관찰자는 복제기가 연결이 닫힐 때 스스로 지운다). */
            void syncObserverList( NetSimulationWorld& world )
            {
                vector<int32>& listConnection = _listConnectionScratch; // 틱마다 부르므로 저장 공간을 다시 쓴다
                world.getPeers().collectConnected( listConnection );
                VectorUtil::removeIf( _listObserver, [this, &listConnection]( int32 connectionID )
                {
                    if ( VectorUtil::contains( listConnection, connectionID ) )
                        return false;
                    _replicator.removeNetObject( makeAvatarID( connectionID ) );
                    return true;
                } );
                for ( const int32 connectionID : listConnection )
                {
                    if ( VectorUtil::contains( _listObserver, connectionID ) )
                        continue;
                    MMONetObject avatar{ kAvatarType };
                    avatar._netObjectID = makeAvatarID( connectionID );
                    _replicator.setNetObject( avatar );
                    _replicator.setObserver( connectionID, avatar._netObjectID );
                    _listObserver.push_back( connectionID );
                }
            }

            static uint32 makeAvatarID( int32 connectionID ) { return static_cast<uint32>( connectionID ) + 1u; }

        private:
            StreamingCellGrid _cellGrid; ///< 복제기가 든 격자의 원본. 복제기보다 앞에 두어 더 오래 산다
            MMOReplicator     _replicator;
            vector<int32>     _listObserver;          ///< 아바타를 올린 연결(붙은 순서)
            vector<int32>     _listConnectionScratch; ///< `syncObserverList` 가 틱마다 채우는 연결 목록
            float32           _angle;                 ///< 첫 생물의 각(rad)
            Subscription      _routerSubscription;    ///< 월드 라우터에 단 복제기의 등록. 복제기보다 뒤에 두어 먼저 떨어진다
        };

        /** @brief 클라이언트 월드의 세션입니다 — 보기를 세우고 받은 사건을 센다. */
        class MMOClientSession final : public INetSimulationSession
        {
        public:
            explicit MMOClientSession( NetSimulationWorld& world )
                : _view{ kAcceptedTypes }
                , _listEvent{}
                , _updateCount{ 0 }
                , _routerSubscription{}
            {
                _routerSubscription = world.getRouter().registerHandler( &_view );
                if ( _routerSubscription.isActive() == false )
                    SW_LOG_ERROR_ID( "MMONetSimulation.ClientNotStarted", "MMO 본보기: 보기를 라우터에 달지 못했다 - 아무것도 보이지 않는다" );
            }

            void onTickBegin( NetSimulationWorld& /*world*/, float32 /*deltaTime*/ ) override
            {
                _view.pollEvents( _listEvent );
                for ( const MMOClientEvent& event : _listEvent )
                {
                    _updateCount += event._type == MMOClientEvent::Type::Updated ? 1u : 0u;
                }
                _listEvent.clear();
            }

            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                if ( key == "NetObjects" )
                    outValue.setNumber( _view.getNetObjectCount() );
                else if ( key == "Updates" )
                    outValue.setNumber( _updateCount );
                else
                    return false;
                return true;
            }

        private:
            MMOClientView          _view;
            vector<MMOClientEvent> _listEvent;
            uint64                 _updateCount;        ///< 받은 갱신 사건 수
            Subscription           _routerSubscription; ///< 월드 라우터에 단 보기의 등록. 보기보다 뒤에 두어 먼저 떨어진다
        };

        /** @brief 게임 모듈이 로드된 동안 이 게임을 한 프로세스 재생의 게임 목록에 올립니다(만드는 함수가 이 모듈의 코드라 모듈이 내려가기 전에 빠진다). */
        const NetSimulationGameAutoRegister s_mmoNetSimulationAutoRegister{ MMONetSimulationGame::kName, &MMONetSimulationGame::create };
    } // namespace

    unique_ptr<INetSimulationSession> MMONetSimulationGame::createSession( NetSimulationWorld& world )
    {
        if ( world.isServer() )
            return make_unique<MMOServerSession>( world );
        return make_unique<MMOClientSession>( world );
    }

    unique_ptr<INetSimulationGame> MMONetSimulationGame::create()
    {
        return make_unique<MMONetSimulationGame>();
    }
} // namespace sw
