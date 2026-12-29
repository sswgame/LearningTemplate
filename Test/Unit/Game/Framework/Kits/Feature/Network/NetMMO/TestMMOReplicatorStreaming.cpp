#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetMMO/MMOReplicator.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/Message/INetMessageHandlerTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Feature/Network/NetMMO/MMOTestTypeTable.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestMMOReplicatorStreaming )

// 스트리밍 월드의 MMO 복제(docs/agents/Gameplay.md "스트리밍 · 네트워크") — 클라이언트 보류 큐 · 정적 복제 객체 묶기 · 관찰자 소스 합집합을 손 메시지로 보고,
// 루프백 끝단 위의 서버 · 두 클라이언트(씬 셋)로 서로 다른 셀 · 경계 넘기 · 늦게 오르는 셀을 끝까지 돌린다.

using namespace sw;

namespace
{
    /** @struct MMOReplicatorTestAccess @brief `MMOReplicator` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MMOReplicatorTestAccess
    {
        static constexpr const utf8* kCollectStreamingSources = "collectStreamingSources";

        static void collectStreamingSources( const MMOReplicator& self, vector<StreamingSource>& outListSource ) { test::ReflectedMethod<void( vector<StreamingSource>& )>::call( self, kCollectStreamingSources, outListSource ); }
    };

    constexpr const utf8* kHeldCountField        = "_heldCount";        ///< `MMOClientView` 의 `PROPERTY( NoSave )` 칸
    constexpr const utf8* kStaleUpdateCountField = "_staleUpdateCount"; ///< 같은 클래스의 `DevCounter` 칸

    /** @brief 셀을 기다리며 보류 중인 복제 객체 수입니다. */
    int32 getHeldNetObjectCount( const MMOClientView& view )
    {
        return test::ReflectedFieldRead::read<int32>( view, kHeldCountField );
    }

    struct MMOReplicatorStreamingTestInternal
    {
        static constexpr Duration kTimeoutSeconds = Duration::fromSeconds( 5 );
        static constexpr float32  kTickStep       = 1.0f / 20.0f;

        /** @brief 셀 상태와 셀 오브젝트를 테스트가 정하는 클라이언트 월드입니다. */
        class FakeClientWorld final : public INetClientWorld
        {
        public:
            unordered_map<uint64, uint64> _mapStaticObject; ///< 파일 id → 런타임 id
            uint8                         _bStreamed : 1;   ///< 자리의 셀이 올랐다

            FakeClientWorld()
                : _mapStaticObject{}
                , _bStreamed{ SW_FALSE }
            {
            }

            bool isPositionStreamed( const AbsolutePosition& position ) const override
            {
                (void)position;
                return _bStreamed != SW_FALSE;
            }
            uint64 findStaticObject( uint64 staticID ) const override
            {
                const auto objectIter = _mapStaticObject.find( staticID );
                return objectIter != _mapStaticObject.end() ? objectIter->second : 0;
            }
        };

        static MMOClientViewDesc makeViewConfig()
        {
            MMOClientViewDesc settings;
            settings._cellHoldTimeout = kTimeoutSeconds;
            return settings;
        }

        /** @brief 메시지 하나를 종류 바이트부터 씁니다(월드 세대 0). */
        template <typename TKey>
        static vector<uint8> writeMessage( const typename NetMMOMessage::Table::MessageOf<TKey>::Body& body )
        {
            BitWriter writer;
            writer.writeBits( NetMMOMessage::Table::getTypeOf<TKey>(), 8 );
            writer.writeBits( 0, 8 ); // 월드 세대
            SW_EXPECT_TRUE( NetMMOMessage::Table::MessageOf<TKey>::writeBody( body, writer ) );
            return writer.getBytes();
        }

        /** @brief 새로 보임 하나(복제 객체 하나)입니다. */
        static vector<uint8> writeEnter( uint32 tick, uint32 netObjectID, uint64 staticID, const float3& position )
        {
            MMONetObjectEnterEntry entry;
            entry._update._netObjectID = netObjectID;
            entry._update._position    = position;
            entry._typeID              = test::kMMOAvatarType.getValue();
            entry._staticID            = staticID;
            MMOEnterBody body;
            body._tick = tick;
            body._listNetObject.push_back( entry );
            return writeMessage<NetMMOEnterMessage>( body );
        }

        /** @brief 갱신 하나(복제 객체 하나)입니다. */
        static vector<uint8> writeUpdate( uint32 tick, uint32 netObjectID, const float3& position )
        {
            MMONetObjectUpdateEntry entry;
            entry._netObjectID = netObjectID;
            entry._position    = position;
            MMOUpdateBody body;
            body._tick = tick;
            body._listNetObject.push_back( entry );
            return writeMessage<NetMMOUpdateMessage>( body );
        }

        static vector<uint8> writeLeave( uint32 netObjectID )
        {
            MMOLeaveBody body;
            body._listNetObjectID.push_back( netObjectID );
            return writeMessage<NetMMOLeaveMessage>( body );
        }

        static int32 countEvents( const vector<MMOClientEvent>& listEvent, MMOClientEvent::Type type, uint32 netObjectID )
        {
            int32 count = 0;
            for ( const MMOClientEvent& event : listEvent )
            {
                count += event._type == type && event._netObjectID == netObjectID ? 1 : 0;
            }
            return count;
        }

        /** @brief @p netObjectID 의 첫 Bound 가 묶은 셀 오브젝트입니다. 없으면 0 입니다. */
        static uint64 findBoundObject( const vector<MMOClientEvent>& listEvent, uint32 netObjectID )
        {
            for ( const MMOClientEvent& event : listEvent )
            {
                if ( event._type == MMOClientEvent::Type::Bound && event._netObjectID == netObjectID )
                    return event._staticObjectID;
            }
            return 0;
        }

        static int32 countOfType( const vector<MMOClientEvent>& listEvent, MMOClientEvent::Type type )
        {
            int32 count = 0;
            for ( const MMOClientEvent& event : listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }
    };
    using Internal = MMOReplicatorStreamingTestInternal;

    /**
     * @brief 서버 씬 하나 · 클라이언트 씬 둘 · 루프백 끝단 셋입니다. 문서는 셀 (0,0) ~ (9,0)(한 변 20 m, 로딩 반경 25 m, 여유 0)에 상자 하나씩(파일 id x+1, 셀 가운데 x*20+10, z 10).
     * @details 서버 게임 몫(`syncStaticNetObjects`): 서버에 드러난 상자를 정적 복제 객체(id 101+x, 정적 id = 파일 id)로 올리고 내려간 것은 뺀다.
     */
    struct NetMMOStreamingFixture
    {
        static constexpr int32  kCellCount   = 10;
        static constexpr int32  kClientCount = 2;
        static constexpr uint32 kAvatarA     = 1;
        static constexpr uint32 kAvatarB     = 2;
        static constexpr uint32 kStaticBase  = 100; ///< 상자의 복제 객체 id = 이것 + 파일 id

        static SceneDocument makeDocument()
        {
            SceneDocument doc{};
            doc._name                                        = "NetStreamed";
            doc._sceneSettings._bStreaming                   = true;
            doc._sceneSettings._cellGrid._cellSize           = 20.0f;
            doc._sceneSettings._cellGrid._loadingRadius      = 25.0f;
            doc._sceneSettings._unloadMargin                 = 0.0f;
            doc._sceneSettings._maxCellLoadsPerFrame         = 16;
            doc._sceneSettings._addToWorldBudgetMicroseconds = 1'000'000'000u;
            doc._bValid                                      = true;
            for ( int32 x = 0; x < kCellCount; ++x )
            {
                SceneDocument::StreamingCell cell{};
                cell._cell = StreamingCellCoord{ x, 0 };
                sw::StringBuilder<sw::constant::buffer::kMax32> name;
                name.appendFormat( "Crate%#", x );
                sw::StringBuilder<sw::constant::buffer::kMax32> position;
                position.appendFormat( "%#,0,10", x * 20 + 10 );
                cell._listGameObjectNode.push_back( sw::test::SceneTestNode::make( static_cast<uint64>( x ) + 1, name.view(), position.view() ) );
                doc._listStreamingCell.push_back( std::move( cell ) );
            }
            return doc;
        }

        static float3 getCratePosition( int32 x ) { return float3{ static_cast<float32>( x * 20 + 10 ), 0.0f, 10.0f }; }

        Scene                  _serverScene{ "NetServer" };
        Scene                  _clientSceneA{ "NetClientA" };
        Scene                  _clientSceneB{ "NetClientB" };
        Scene*                 _arrClientScene[kClientCount]{ &_clientSceneA, &_clientSceneB };
        test::LoopbackCluster  _cluster{ 13u };
        MMOReplicator          _server;
        MMOClientView          _arrView[kClientCount]{ MMOClientView{ test::kMMOTestTypes }, MMOClientView{ test::kMMOTestTypes } };
        vector<MMOClientEvent> _arrListEvent[kClientCount];
        float3                 _arrAvatar[kClientCount]{
            float3{  5.0f, 0.0f, 10.0f},
            float3{150.0f, 0.0f, 10.0f}
        };
        bool _arrClientStreams[kClientCount]{ true, true };

        [[nodiscard]] bool initialize()
        {
            NetEndpointDesc settings;
            settings._sendInterval   = Duration::fromMilliseconds( 50 );
            settings._saltSeed       = 17;
            settings._maxConnections = kClientCount + 2;
            if ( _cluster.addEndpoint( 4300, settings ).has_value() == false )
                return false;
            for ( int32 index = 0; index < kClientCount; ++index )
            {
                if ( _cluster.addEndpoint( static_cast<uint16>( 5300 + index ), settings ).has_value() == false )
                    return false;
            }
            if ( _cluster.connectClients( 30 ) == false || _serverScene.instantiate( makeDocument() ) == false )
                return false;
            for ( Scene* pScene : _arrClientScene )
            {
                if ( pScene->instantiate( makeDocument() ) == false )
                    return false;
            }
            _cluster.enterWorld();
            MMOReplicatorDesc mmoSettings;
            mmoSettings._enterRadius = 15.0f;
            mmoSettings._leaveRadius = 20.0f;
            if ( _server.initialize( &_cluster.getServer(), mmoSettings, getStreaming( _serverScene ).getGrid() ) == false )
                return false;
            _server.setObserver( 0, kAvatarA );
            _server.setObserver( 1, kAvatarB );
            return true;
        }

        static SceneStreamingSubsystem& getStreaming( Scene& scene ) { return scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>(); }

        /** @brief 셀 x 가 올라 있는지 비트로 모읍니다(비트 x). */
        static uint32 collectLoadedMask( Scene& scene )
        {
            uint32 mask = 0;
            for ( int32 x = 0; x < kCellCount; ++x )
            {
                mask |= getStreaming( scene ).isCellLoaded( StreamingCellCoord{ x, 0 } ) ? ( 1u << x ) : 0u;
            }
            return mask;
        }

        /** @brief 서버 게임 몫 — 서버에 드러난 상자는 정적 복제 객체로, 내려간 상자는 뺀다. */
        void syncStaticNetObjects()
        {
            const MMOSceneClientWorld serverWorld( _serverScene ); // 파일 id → 오브젝트를 찾는 같은 규칙
            for ( int32 x = 0; x < kCellCount; ++x )
            {
                const uint64 fileID      = static_cast<uint64>( x ) + 1;
                const uint32 netObjectID = kStaticBase + static_cast<uint32>( fileID );
                if ( serverWorld.findStaticObject( fileID ) == 0 )
                {
                    _server.removeNetObject( netObjectID );
                    continue;
                }
                MMONetObject crate{ test::kMMOCrateType };
                crate._netObjectID = netObjectID;
                crate._staticID    = fileID;
                crate._position    = AbsolutePosition{ getCratePosition( x ) };
                _server.setNetObject( crate );
            }
        }

        /** @brief 서버 틱 → 망 → 클라이언트(받기 · 제 셀 스트리밍 · 보류 정리)를 @p tickCount 번 돕니다. */
        void runTicks( int32 tickCount )
        {
            SecretBuffer   buffer;
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            for ( int32 tick = 0; tick < tickCount; ++tick )
            {
                for ( int32 index = 0; index < kClientCount; ++index )
                {
                    MMONetObject avatar{ test::kMMOAvatarType };
                    avatar._netObjectID = index == 0 ? kAvatarA : kAvatarB;
                    avatar._position    = AbsolutePosition{ _arrAvatar[index] };
                    _server.setNetObject( avatar );
                }
                syncStaticNetObjects();
                _server.update( MMOReplicatorStreamingTestInternal::kTickStep );
                _server.feedStreamingSources( getStreaming( _serverScene ) );
                getStreaming( _serverScene ).update( GameSeconds{ 0.0f } );
                _cluster.step( MMOReplicatorStreamingTestInternal::kTickStep );
                for ( int32 index = 0; index < kClientCount; ++index )
                {
                    while ( _cluster.getClient( index ).receiveMessage( connectionID, channel, buffer ) )
                    {
                        SW_EXPECT_TRUE( NetHandleResult::Malformed != INetMessageHandlerTestAccess::handleMessage( _arrView[index], connectionID, buffer.data(), static_cast<int32>( buffer.size() ), channel ) );
                    }
                    if ( _arrClientStreams[index] )
                    {
                        // 클라이언트 원점 = 자기 아바타(카메라 자리, 격자 로딩 반경)
                        SceneStreamingSubsystem& clientStreaming = getStreaming( *_arrClientScene[index] );
                        const StreamingSource    clientSource{ _arrAvatar[index], clientStreaming.getLoadingRadius(), Priority::Normal };
                        SW_EXPECT_TRUE( clientStreaming.setExternalSources( span<const StreamingSource>( &clientSource, 1 ) ) );
                        clientStreaming.update( GameSeconds{ 0.0f } );
                    }
                    _arrView[index].update( MMOReplicatorStreamingTestInternal::kTickStep );
                    _arrView[index].pollEvents( _arrListEvent[index] );
                }
            }
        }

        /** @brief 클라이언트 @p index 의 이벤트 가운데 Entered(게임이 스폰하는 것)가 동적 아바타뿐이고 아바타마다 한 번씩인지 봅니다. */
        int32 countStaticSpawns( int32 index ) const
        {
            int32 count = 0;
            for ( const MMOClientEvent& event : _arrListEvent[index] )
            {
                count += event._type == MMOClientEvent::Type::Entered && event._netObjectID > kStaticBase ? 1 : 0;
            }
            return count;
        }
    };
}

/** @brief [NetMMOStreamingTest] 셀이 오르지 않은 자리의 새로 보임은 보류되고, 보류 중 갱신은 틱 규칙대로 들었다가 셀이 오르면 마지막 상태로 한 번 보인다 */
SW_TEST_CASE( NetMMOStreamingTest, ClientHoldsEnterUntilCellStreamed )
{
    Internal::FakeClientWorld world;
    MMOClientView             view{ test::kMMOTestTypes };
    SW_REQUIRE_TRUE( view.setWorld( world, Internal::makeViewConfig() ) );

    SW_EXPECT_TRUE( NetHandleResult::Handled == INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 7, 42, 0, float3{ 1.0f, 0.0f, 1.0f } ) ) );
    SW_EXPECT_EQUAL( 0, view.getNetObjectCount() );
    SW_EXPECT_EQUAL( 1, getHeldNetObjectCount( view ) );
    // 보류 중 갱신: 새 틱은 받아 두고 오래된 틱은 버린다. 사건은 없다.
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeUpdate( 9, 42, float3{ 3.0f, 0.0f, 3.0f } ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeUpdate( 8, 42, float3{ 2.0f, 0.0f, 2.0f } ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), test::ReflectedFieldRead::readReference<DevCounter>( view, kStaleUpdateCountField ).get() );
    view.update( Internal::kTickStep );
    vector<MMOClientEvent> listEvent;
    view.pollEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );

    world._bStreamed = SW_TRUE;
    view.update( Internal::kTickStep );
    view.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == MMOClientEvent::Type::Entered && listEvent[0]._netObjectID == 42u );
    SW_EXPECT_EQUAL( 0, getHeldNetObjectCount( view ) );
    const MMONetObject* pNetObject = view.findNetObject( 42 );
    SW_REQUIRE_TRUE( pNetObject != nullptr );
    SW_EXPECT_EQUAL( 3.0f, pNetObject->_position._value._x );

    // 셀이 이미 올라 있으면 보류 없이 곧바로 보인다. 보류 중 사라짐은 사건 없이 버린다.
    SW_EXPECT_TRUE( NetHandleResult::Handled == INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 10, 43, 0, float3{} ) ) );
    SW_EXPECT_TRUE( view.findNetObject( 43 ) != nullptr );
    world._bStreamed = SW_FALSE;
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 11, 44, 0, float3{} ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeLeave( 44 ) );
    listEvent.clear();
    view.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, Internal::countEvents( listEvent, MMOClientEvent::Type::Entered, 43 ) );
    SW_EXPECT_EQUAL( 0, Internal::countEvents( listEvent, MMOClientEvent::Type::Entered, 44 ) );
    SW_EXPECT_EQUAL( 0, Internal::countEvents( listEvent, MMOClientEvent::Type::Left, 44 ) );
    SW_EXPECT_EQUAL( 0, getHeldNetObjectCount( view ) );
}

/** @brief [NetMMOStreamingTest] 셀이 끝내 오르지 않으면 시한 뒤 경고하고 동적 복제 객체는 보이고 정적 복제 객체는 사라짐이 올 때까지 계속 보류한다(경고는 한 번) — 시한 전에는 그대로 보류한다 */
SW_TEST_CASE( NetMMOStreamingTest, ClientHoldTimesOutWithWarning )
{
    SW_EXPECT_LOG( "MMOClientView.CellHoldTimedOut" );
    SW_EXPECT_LOG( "MMOClientView.StaticNetObjectUnresolved" );
    Internal::FakeClientWorld world;
    MMOClientView             view{ test::kMMOTestTypes };
    SW_REQUIRE_TRUE( view.setWorld( world, Internal::makeViewConfig() ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 1, 50, 0, float3{} ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 1, 51, 9, float3{} ) );
    view.update( Internal::kTimeoutSeconds.toSecondsFloat32() * 0.5f );
    SW_EXPECT_EQUAL( 2, getHeldNetObjectCount( view ) );
    view.update( Internal::kTimeoutSeconds.toSecondsFloat32() * 0.5f );
    view.update( Internal::kTimeoutSeconds.toSecondsFloat32() ); // 시한을 이미 넘겼다 — 경고를 되풀이하지 않는다
    SW_EXPECT_EQUAL( 1, getHeldNetObjectCount( view ) );
    SW_EXPECT_TRUE( view.findNetObject( 50 ) != nullptr );
    SW_EXPECT_TRUE( view.findNetObject( 51 ) == nullptr );
    vector<MMOClientEvent> listEvent;
    view.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, Internal::countEvents( listEvent, MMOClientEvent::Type::Entered, 50 ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( listEvent.size() ) ); // 정적 복제 객체는 스폰하지도 묶지도 않는다
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeLeave( 51 ) );
    SW_EXPECT_EQUAL( 0, getHeldNetObjectCount( view ) );
    SW_EXPECT_EQUAL( 1, view.getNetObjectCount() );
}

/** @brief [NetMMOStreamingTest] 정적 복제 객체는 셀 오브젝트가 드러날 때 Bound 로 묶이고 사라지면 Unbound 다 — Entered 가 없어 게임이 스폰할 길이 없다. 월드 없이 오면 오류를 남기고 보류한다 */
SW_TEST_CASE( NetMMOStreamingTest, StaticNetObjectBindsToCellObjectWithoutSpawn )
{
    SW_EXPECT_LOG( "MMOClientView.StaticNetObjectWithoutWorld" );
    constexpr uint64          kFileID   = 77;
    constexpr uint64          kObjectID = 5000;
    Internal::FakeClientWorld world;
    world._bStreamed = SW_TRUE; // 바닥은 올랐지만 셀 오브젝트는 아직 드러나지 않았다
    MMOClientView view{ test::kMMOTestTypes };
    SW_REQUIRE_TRUE( view.setWorld( world, Internal::makeViewConfig() ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 1, 60, kFileID, float3{} ) );
    SW_EXPECT_EQUAL( 1, getHeldNetObjectCount( view ) );
    world._mapStaticObject[kFileID] = kObjectID;
    view.update( Internal::kTickStep );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeUpdate( 2, 60, float3{ 1.0f, 0.0f, 0.0f } ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeLeave( 60 ) );

    vector<MMOClientEvent> listEvent;
    view.pollEvents( listEvent );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == MMOClientEvent::Type::Bound && listEvent[0]._staticObjectID == kObjectID );
    SW_EXPECT_TRUE( listEvent[1]._type == MMOClientEvent::Type::Updated && listEvent[1]._staticObjectID == kObjectID );
    SW_EXPECT_TRUE( listEvent[2]._type == MMOClientEvent::Type::Unbound && listEvent[2]._staticObjectID == kObjectID );
    SW_EXPECT_EQUAL( 0, Internal::countOfType( listEvent, MMOClientEvent::Type::Entered ) );

    MMOClientView noWorld{ test::kMMOTestTypes };
    SW_EXPECT_TRUE( NetHandleResult::Handled == INetMessageHandlerTestAccess::handleMessage( noWorld, 0, Internal::writeEnter( 1, 61, kFileID, float3{} ) ) );
    SW_EXPECT_EQUAL( 0, noWorld.getNetObjectCount() );
    SW_EXPECT_EQUAL( 1, getHeldNetObjectCount( noWorld ) );
}

/** @brief [NetMMOStreamingTest] 보류 시한이 없는 설정(기본값 0)은 거절된다 — 기본값으로 메우지 않는다. 월드를 떼면 보류한 동적 복제 객체는 보이고 정적 복제 객체는 계속 보류한다 */
SW_TEST_CASE( NetMMOStreamingTest, WorldRequiresTimeoutAndDetachReleasesDynamic )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    Internal::FakeClientWorld world;
    MMOClientView             view{ test::kMMOTestTypes };
    SW_EXPECT_FALSE( view.setWorld( world, MMOClientViewDesc{} ) );
    SW_REQUIRE_TRUE( view.setWorld( world, Internal::makeViewConfig() ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 1, 70, 0, float3{} ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 1, 71, 9, float3{} ) );
    SW_EXPECT_EQUAL( 2, getHeldNetObjectCount( view ) );
    view.detachWorld();
    SW_EXPECT_EQUAL( 1, getHeldNetObjectCount( view ) );
    SW_EXPECT_TRUE( view.findNetObject( 70 ) != nullptr );
    SW_EXPECT_TRUE( view.findNetObject( 71 ) == nullptr );
}

/**
 * @brief [NetMMOStreamingTest] 한 id 는 보류 · 보임 중 하나다 — 보이는 복제 객체의 새로 보임이 셀이 안 오른 자리로 다시 와도 보류로 갈라지지 않고(상태만 새로),
 *        사라짐 한 번이 그 복제 객체를 지우며 Entered · Left 는 한 번씩이다
 */
SW_TEST_CASE( NetMMOStreamingTest, ReenterOfVisibleNetObjectNeverSplitsOrDoublesEvents )
{
    Internal::FakeClientWorld world;
    MMOClientView             view{ test::kMMOTestTypes };
    SW_REQUIRE_TRUE( view.setWorld( world, Internal::makeViewConfig() ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 1, 80, 0, float3{} ) );
    world._bStreamed = SW_TRUE;
    view.update( Internal::kTickStep );
    SW_REQUIRE_TRUE( view.findNetObject( 80 ) != nullptr );

    world._bStreamed = SW_FALSE; // 다시 온 새로 보임의 자리 셀은 오르지 않았다
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 2, 80, 0, float3{ 4.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( 0, getHeldNetObjectCount( view ) );
    SW_EXPECT_EQUAL( 1, view.getNetObjectCount() );
    SW_EXPECT_EQUAL( 4.0f, view.findNetObject( 80 )->_position._value._x );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeLeave( 80 ) );
    world._bStreamed = SW_TRUE;
    view.update( Internal::kTickStep ); // 남은 보류가 없어 다시 보이지 않는다
    SW_EXPECT_EQUAL( 0, view.getNetObjectCount() );
    SW_EXPECT_EQUAL( 0, getHeldNetObjectCount( view ) );

    vector<MMOClientEvent> listEvent;
    view.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, Internal::countEvents( listEvent, MMOClientEvent::Type::Entered, 80 ) );
    SW_EXPECT_EQUAL( 1, Internal::countEvents( listEvent, MMOClientEvent::Type::Left, 80 ) );
}

/** @brief [NetMMOStreamingTest] 두 복제 객체가 한 셀 오브젝트를 가리키면 둘째 묶기는 받지 않고(시한에 오류) 앞 복제 객체가 풀린 뒤에야 묶는다 */
SW_TEST_CASE( NetMMOStreamingTest, SecondBindToSameCellObjectIsRefused )
{
    SW_EXPECT_LOG( "MMOClientView.StaticObjectAlreadyBound" );
    constexpr uint64          kFileID   = 77;
    constexpr uint64          kObjectID = 5000;
    Internal::FakeClientWorld world;
    world._mapStaticObject[kFileID] = kObjectID;
    MMOClientView view{ test::kMMOTestTypes };
    SW_REQUIRE_TRUE( view.setWorld( world, Internal::makeViewConfig() ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 1, 90, kFileID, float3{} ) );
    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeEnter( 1, 91, kFileID, float3{} ) );
    SW_EXPECT_TRUE( view.findNetObject( 90 ) != nullptr );
    SW_EXPECT_EQUAL( 1, getHeldNetObjectCount( view ) );
    view.update( Internal::kTimeoutSeconds.toSecondsFloat32() );
    SW_EXPECT_TRUE( view.findNetObject( 91 ) == nullptr );

    (void)INetMessageHandlerTestAccess::handleMessage( view, 0, Internal::writeLeave( 90 ) );
    view.update( Internal::kTickStep );
    SW_EXPECT_TRUE( view.findNetObject( 91 ) != nullptr );
    vector<MMOClientEvent> listEvent;
    view.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 1, Internal::countEvents( listEvent, MMOClientEvent::Type::Bound, 90 ) );
    SW_EXPECT_EQUAL( 1, Internal::countEvents( listEvent, MMOClientEvent::Type::Unbound, 90 ) );
    SW_EXPECT_EQUAL( 1, Internal::countEvents( listEvent, MMOClientEvent::Type::Bound, 91 ) );
}

/** @brief [NetMMOStreamingTest] 관찰자 소스: 기본 반경은 격자 로딩 반경, 나가는 반경보다 작거나 유한하지 않은 반경 · 없는 관찰자는 거절된다 */
SW_TEST_CASE( NetMMOStreamingTest, ObserverStreamingSourceIsValidated )
{
    SW_EXPECT_LOG( "MMOReplicator.ObserverStreamingRadius" );
    SW_EXPECT_LOG( "MMOReplicator.ObserverStreamingTooLarge" );
    SW_EXPECT_LOG( "MMOReplicator.ObserverStreamingUnknown" );
    NetEndpointDesc settings;
    settings._sendInterval   = Duration::fromMilliseconds( 50 );
    settings._saltSeed       = 11;
    settings._maxConnections = 4;
    test::LoopbackCluster cluster( 3u );
    SW_REQUIRE_TRUE( cluster.addEndpoint( 4200, settings ).has_value() );
    MMOReplicatorDesc mmoSettings;
    mmoSettings._enterRadius = 15.0f;
    mmoSettings._leaveRadius = 20.0f;
    // `_maxStreamingRadius` 는 아래에서 준다 — 주기 전(0)에는 어떤 반경도 받지 않는다.
    StreamingCellGridDef cellGridDef;
    cellGridDef._cellSize      = 20.0f;
    cellGridDef._loadingRadius = 25.0f;
    StreamingCellGrid cellGrid;
    SW_REQUIRE_TRUE( StreamingCellGrid::tryCreate( cellGridDef, cellGrid ) );
    MMOReplicator server;
    SW_REQUIRE_TRUE( server.initialize( &cluster.getServer(), mmoSettings, cellGrid ) );
    MMONetObject avatar{ test::kMMOAvatarType };
    avatar._netObjectID = 1;
    avatar._position    = AbsolutePosition{
        float3{ 5.0f, 0.0f, 10.0f }
    };
    server.setNetObject( avatar );
    avatar._netObjectID = 2;
    avatar._position    = AbsolutePosition{
        float3{ 150.0f, 0.0f, 10.0f }
    };
    server.setNetObject( avatar );
    server.setObserver( 0, 1 );
    server.setObserver( 1, 2 );

    SW_EXPECT_FALSE( server.setObserverStreaming( 1, 200.0f, Priority::High ) ); // 상한을 주지 않았다
    mmoSettings._maxStreamingRadius = 300.0f;
    SW_REQUIRE_TRUE( server.initialize( &cluster.getServer(), mmoSettings, cellGrid ) );
    server.setNetObject( avatar );
    avatar._netObjectID = 1;
    avatar._position    = AbsolutePosition{
        float3{ 5.0f, 0.0f, 10.0f }
    };
    server.setNetObject( avatar );
    server.setObserver( 0, 1 );
    server.setObserver( 1, 2 );
    SW_EXPECT_TRUE( server.setObserverStreaming( 1, 200.0f, Priority::High ) );
    SW_EXPECT_FALSE( server.setObserverStreaming( 0, 301.0f, Priority::Highest ) );                                   // 상한 300 을 넘는다
    SW_EXPECT_FALSE( server.setObserverStreaming( 0, 19.0f, Priority::Highest ) );                                    // 나가는 반경 20 보다 작다
    SW_EXPECT_FALSE( server.setObserverStreaming( 0, std::numeric_limits<float32>::infinity(), Priority::Highest ) ); // 유한하지 않다(상한에 걸린다)
    SW_EXPECT_FALSE( server.setObserverStreaming( 5, 30.0f, Priority::Highest ) );                                    // 관찰자가 없다

    vector<StreamingSource> listSource;
    MMOReplicatorTestAccess::collectStreamingSources( server, listSource );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listSource.size() );
    SW_EXPECT_EQUAL( 25.0f, listSource[0]._loadingRadius );
    SW_EXPECT_TRUE( listSource[0]._priority == Priority::Normal );
    SW_EXPECT_EQUAL( 5.0f, listSource[0]._position._x );
    SW_EXPECT_EQUAL( 200.0f, listSource[1]._loadingRadius );
    SW_EXPECT_TRUE( listSource[1]._priority == Priority::High );
}

/**
 * @brief [NetMMOStreamingTest] 루프백 서버 · 두 클라이언트: 서버의 오른 셀 = 관찰자 반경 합집합, 다른 셀의 두 클라이언트는 서로 보이지 않고, 늦게 오르는 클라이언트 셀은 보류 뒤 보이며,
 *        경계를 넘어 다가오면 서로 보이고 셀 상자는 제 셀 오브젝트에 묶일 뿐 스폰되지 않는다
 */
SW_TEST_CASE( NetMMOStreamingTest, TwoClientsAcrossCellsReplicateOnlyRelevantWithoutDuplicateSpawn )
{
    NetMMOStreamingFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize() );
    const MMOSceneClientWorld worldA( fixture._clientSceneA );
    const MMOSceneClientWorld worldB( fixture._clientSceneB );
    SW_REQUIRE_TRUE( fixture._arrView[0].setWorld( worldA, MMOReplicatorStreamingTestInternal::makeViewConfig() ) );
    SW_REQUIRE_TRUE( fixture._arrView[1].setWorld( worldB, MMOReplicatorStreamingTestInternal::makeViewConfig() ) );

    // 1) A 는 셀 0(x 5), B 는 셀 7(x 150). B 의 클라이언트 씬은 아직 스트리밍하지 않는다(셀이 늦게 오른다).
    fixture._arrClientStreams[1] = false;
    fixture.runTicks( 10 );
    // 서버: A 둘레 25 m = 셀 0 · 1, B 둘레 = 셀 6 · 7 · 8 — 합집합만 올랐다.
    SW_EXPECT_EQUAL( ( 1u << 0 ) | ( 1u << 1 ) | ( 1u << 6 ) | ( 1u << 7 ) | ( 1u << 8 ), NetMMOStreamingFixture::collectLoadedMask( fixture._serverScene ) );
    SW_EXPECT_EQUAL( 2, fixture._server.getVisibleCount( 0 ) ); // 자기 + 셀 0 상자
    SW_EXPECT_EQUAL( 2, fixture._server.getVisibleCount( 1 ) ); // 자기 + 셀 7 상자
    SW_EXPECT_TRUE( fixture._arrView[0].findNetObject( NetMMOStreamingFixture::kAvatarA ) != nullptr );
    SW_EXPECT_TRUE( fixture._arrView[0].findNetObject( NetMMOStreamingFixture::kAvatarB ) == nullptr ); // 다른 셀 — 보이지 않는다
    const MMONetObject* pCrate0 = fixture._arrView[0].findNetObject( NetMMOStreamingFixture::kStaticBase + 1 );
    SW_REQUIRE_TRUE( pCrate0 != nullptr );
    SW_EXPECT_EQUAL( 1, MMOReplicatorStreamingTestInternal::countEvents( fixture._arrListEvent[0], MMOClientEvent::Type::Bound, NetMMOStreamingFixture::kStaticBase + 1 ) );
    // 묶인 것은 클라이언트 A 씬이 셀 0 에서 지은 그 상자다(새 오브젝트가 아니다).
    SW_EXPECT_TRUE( worldA.findStaticObject( 1 ) != 0 );
    SW_EXPECT_EQUAL( worldA.findStaticObject( 1 ), MMOReplicatorStreamingTestInternal::findBoundObject( fixture._arrListEvent[0], NetMMOStreamingFixture::kStaticBase + 1 ) );
    // B 는 셀 7 이 오르지 않아 자기 아바타 · 셀 7 상자를 보류 중이다.
    SW_EXPECT_EQUAL( 0, fixture._arrView[1].getNetObjectCount() );
    SW_EXPECT_EQUAL( 2, getHeldNetObjectCount( fixture._arrView[1] ) );

    // 2) B 의 셀이 오르면 보류가 풀려 보인다.
    fixture._arrClientStreams[1] = true;
    fixture.runTicks( 3 );
    SW_EXPECT_EQUAL( 0, getHeldNetObjectCount( fixture._arrView[1] ) );
    SW_EXPECT_TRUE( fixture._arrView[1].findNetObject( NetMMOStreamingFixture::kAvatarB ) != nullptr );
    SW_EXPECT_TRUE( fixture._arrView[1].findNetObject( NetMMOStreamingFixture::kAvatarA ) == nullptr );
    SW_EXPECT_EQUAL( 1, MMOReplicatorStreamingTestInternal::countEvents( fixture._arrListEvent[1], MMOClientEvent::Type::Entered, NetMMOStreamingFixture::kAvatarB ) );
    SW_EXPECT_EQUAL( 1, MMOReplicatorStreamingTestInternal::countEvents( fixture._arrListEvent[1], MMOClientEvent::Type::Bound, NetMMOStreamingFixture::kStaticBase + 8 ) );

    // 3) B 가 경계를 넘어 A 곁(x 14, 셀 0)으로 온다. 서버 셀은 A · B 둘레 합집합(셀 0 · 1)로 줄고, 셀 7 상자는 풀린다.
    fixture._arrAvatar[1] = float3{ 14.0f, 0.0f, 10.0f };
    fixture.runTicks( 10 );
    SW_EXPECT_EQUAL( ( 1u << 0 ) | ( 1u << 1 ), NetMMOStreamingFixture::collectLoadedMask( fixture._serverScene ) );
    SW_EXPECT_TRUE( fixture._arrView[0].findNetObject( NetMMOStreamingFixture::kAvatarB ) != nullptr );
    SW_EXPECT_TRUE( fixture._arrView[1].findNetObject( NetMMOStreamingFixture::kAvatarA ) != nullptr );
    SW_EXPECT_TRUE( fixture._arrView[1].findNetObject( NetMMOStreamingFixture::kStaticBase + 8 ) == nullptr );
    SW_EXPECT_EQUAL( 1, MMOReplicatorStreamingTestInternal::countEvents( fixture._arrListEvent[1], MMOClientEvent::Type::Unbound, NetMMOStreamingFixture::kStaticBase + 8 ) );
    SW_EXPECT_EQUAL( 1, MMOReplicatorStreamingTestInternal::countEvents( fixture._arrListEvent[1], MMOClientEvent::Type::Bound, NetMMOStreamingFixture::kStaticBase + 1 ) );
    SW_EXPECT_EQUAL( worldB.findStaticObject( 1 ), MMOReplicatorStreamingTestInternal::findBoundObject( fixture._arrListEvent[1], NetMMOStreamingFixture::kStaticBase + 1 ) );
    // 중복 스폰 0: 상자는 어느 클라이언트에서도 Entered 가 아니고, A 의 셀 0 상자는 B 가 와도 다시 묶이지 않으며, 아바타는 한 번씩만 들어왔다.
    for ( int32 index = 0; index < NetMMOStreamingFixture::kClientCount; ++index )
    {
        SW_EXPECT_EQUAL( 0, fixture.countStaticSpawns( index ) );
        SW_EXPECT_EQUAL( 1, MMOReplicatorStreamingTestInternal::countEvents( fixture._arrListEvent[index], MMOClientEvent::Type::Entered, NetMMOStreamingFixture::kAvatarA ) );
        SW_EXPECT_EQUAL( 1, MMOReplicatorStreamingTestInternal::countEvents( fixture._arrListEvent[index], MMOClientEvent::Type::Entered, NetMMOStreamingFixture::kAvatarB ) );
    }
    SW_EXPECT_EQUAL( 1, MMOReplicatorStreamingTestInternal::countEvents( fixture._arrListEvent[0], MMOClientEvent::Type::Bound, NetMMOStreamingFixture::kStaticBase + 1 ) );
}

SW_TEST_FILE_END()
