// MinigameReplicationTest — 서버가 들어간 하위 레벨 미니게임의 목록 복제와 준비 확인: 들어온 연결은 비었어도 목록을 받고, 서버는 월드에 있는 연결이 모두 답할 때까지(떠난 연결 · 한도 제외) 짓지 않으며,
// 클라이언트는 깨진 목록 · 경로가 될 수 있는 이름을 받지 않는다. 보던 것을 거두어도 기다리던 씬 이동은 남는다(nogpu, 연결 없음 — 가짜 상대).
// MinigameEnterTest — 맡긴 진입은 그 미니게임 전용 카탈로그를 다 읽은 뒤에 들어간다. 입구 모으기는 정의마다 파일을 찾지 않는다.
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 팩 픽스처(`ScopedScratchPack`)가 엔진 서비스를 직접 쓴다
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleCatalog.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameCatalog.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationClient.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameReplicationServer.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"

#include "Unit/Engine/Data/Content/ScopedScratchPack.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestMinigameReplication )

using namespace sw;

namespace
{
    struct MinigameReplicationTestUtil
    {
        static constexpr MonotonicNanoseconds kStart{};
        static constexpr MonotonicNanoseconds kDeadline{ 1000 };

        /** @brief 본문 앞에 종류 · 월드 세대를 붙입니다. */
        template <typename TKey>
        static vector<uint8> makeMessage( const typename MinigameNetMessage::Table::MessageOf<TKey>::Body& body )
        {
            vector<uint8>       bytes{ MinigameNetMessage::Table::getTypeOf<TKey>(), uint8{ 0 } };
            const vector<uint8> bodyBytes = test::NetBodyTestUtil::write<MinigameNetMessage::Table::MessageOf<TKey>>( body );
            bytes.insert( bytes.end(), bodyBytes.begin(), bodyBytes.end() );
            return bytes;
        }

        /** @brief 서버가 보낸 메시지(종류 · 월드 세대 · 본문)를 클라이언트 처리기에 넘깁니다. */
        static NetHandleResult deliver( MinigameReplicationClient& client, const test::FakeNetPeers::Sent& sent )
        {
            return test::NetTestUtil::dispatchTo( client, 0, sent._bytes );
        }

        static NetHandleResult sendReady( MinigameReplicationServer& server, int32 connectionID, uint32 entryID, bool bLoaded )
        {
            return test::NetTestUtil::dispatchTo( server, connectionID, makeMessage<MinigameNetReadyMessage>( MinigameReadyBody{ entryID, bLoaded } ) );
        }

        static MinigameNetEntry makeEntry( string_view name, uint32 entryID, float32 x )
        {
            return MinigameNetEntry{ string( name ), SubLevelPlacement{ float3{ x, 0.0f, 0.0f }, float3{} }, entryID, SW_TRUE };
        }

        /** @brief 항목 하나짜리 목록을 받게 합니다. */
        static NetHandleResult receiveState( MinigameReplicationClient& client, string_view name, uint32 entryID )
        {
            return test::NetTestUtil::dispatchTo( client, 0, makeMessage<MinigameNetStateMessage>( MinigameStateBody{ { makeEntry( name, entryID, 4.0f ) } } ) );
        }
    };
    using Util = MinigameReplicationTestUtil;

    /** @brief 세이브 막기 문만 있는 상태 창구입니다(찍기 · 되살리기는 부르지 않는 테스트용). */
    class SaveBlockOnlyStateHost final : public IGameStateHost
    {
    public:
        explicit SaveBlockOnlyStateHost( SaveBlockList& saveBlockList )
            : _saveBlockList{ saveBlockList }
        {
        }

        bool                 captureSnapshot( SerializePurpose, vector<uint8>& ) override { return false; }
        bool                 captureSuspendedScene( vector<uint8>&, SaveBody* ) override { return false; }
        bool                 restoreSnapshot( SerializePurpose, const vector<uint8>&, unordered_map<uint64, uint64>* ) override { return false; }
        void                 beginRestore( SerializePurpose, const vector<uint8>& ) override {}
        StateRestoreProgress advanceRestore( const FrameTimeBudget& ) override { return StateRestoreProgress::None; }
        bool                 isInServerWorld() const override { return false; }
        SaveBlockList&       getSaveBlockList() override { return _saveBlockList; }
        optional<int32>      findGameDay() const override { return nullopt; }
        bool                 captureCarried( bool, bool ) override { return false; }
        bool                 applyCarried( TeleportType ) override { return false; }
        bool                 placePlayersAt( const GameObject&, const GameObject*, TeleportType ) override { return false; }
        bool                 isRemotePlayer( const GameObject& ) const override { return false; }
        void                 holdView( const GameObject*, const CatalogKey<CameraPresetDef>& ) override {}
        void                 selectView( const GameObject*, const CatalogKey<CameraPresetDef>& ) override {}

    private:
        SaveBlockList& _saveBlockList;
    };

    /** @brief 씬 전환 미니게임 `arcade` 하나(맵 · 전용 상호작용 카탈로그)를 가진 임시 팩과, 빈 허브 씬 위에 선 미니게임 흐름입니다. */
    struct MinigameFlowFixture
    {
        static constexpr const utf8* kCatalogFile = "definitions/arcade.minigames.xml";
        static constexpr const utf8* kMapFile     = "minigame/arcade.scene.xml";
        static constexpr const utf8* kOwnedFile   = "minigame/arcade.contentrules.xml";

        const test::ScopedScratchPack _pack;
        SceneSubsystem                _sceneManager;
        GameTimeScaleSubsystem        _timeScale;
        GameFeatureSubsystem          _features;
        MinigameSettings              _minigameSettings;
        SubsystemCollection           _scope;
        const game::ScopedGameScope   _scopedGame{ _scope };
        GameSettings                  _settings;
        ScreenTransitionSubsystem     _transition;
        SaveBlockList                 _saveBlockList;
        GameSceneSubsystem            _flow{ _settings, _transition, nullptr, _saveBlockList };
        GamePack                      _gamePack;
        SaveBlockOnlyStateHost        _stateHost{ _saveBlockList };
        MinigameSubsystem             _minigames{ _scope, _gamePack, _stateHost };
        string                        _mapPath{ test::ScopedScratchDomain::makeID( kMapFile ).str() };

        /** @brief 파일을 쓰고 서브시스템을 세웁니다. 하나라도 지면 false 입니다. */
        [[nodiscard]] bool start()
        {
            const test::ScopedScratchDomain& domain = _pack.getDomain();
            (void)domain.makeDiskFolder( "definitions" ); // 못 만들면 픽스처가 케이스를 실패로 알린다
            (void)domain.makeDiskFolder( "minigame" );
            const string catalogText = StringBuilder<constant::buffer::kMax512>{}.appendFormat( R"(<Minigames><Minigame name="arcade" map="%#" entry="SceneSwitch"/></Minigames>)", _mapPath ).toString();
            const bool   bWritten    = _sceneManager.createEmptyActiveScene( "Hub" ) != nullptr && _sceneManager.saveActiveSceneCopy( domain.makeDiskPath( kMapFile ) ) &&
                                  FileUtil::writeFile( domain.makeDiskPath( kCatalogFile ), catalogText ).has_value() &&
                                  FileUtil::writeFile( domain.makeDiskPath( kOwnedFile ), R"(<ContentRuleCatalog><Rule id="difficulty" minValue="0" maxValue="2" defaultValue="1" listChoice="Easy, Normal, Hard"/></ContentRuleCatalog>)" ).has_value() &&
                                  _pack.declareData( { kCatalogFile }, { { "arcade", kOwnedFile } } );
            if ( bWritten == false )
                return false;
            _timeScale.setUnscaledDeltaTime( RealSeconds{ 1.0f / 60.0f } ); // 프레임의 실제 경과는 엔진이 적는다 — 프레임 없이 부르는 테스트는 제 것을 적는다
            _minigameSettings._stackDepthLimit = 1;
            const bool bRegistered             = _scope.registerBorrowed( &_sceneManager ) && _scope.registerBorrowed( &_timeScale ) && _scope.registerBorrowed( &_features ) &&
                                     _scope.registerBorrowed<const MinigameSettings>( &_minigameSettings );
            if ( bRegistered == false || _sceneManager.initializeSubsystem() != SubsystemInitResult::Succeeded )
                return false;
            return _scope.registerBorrowed( &_flow ) && _flow.initializeSubsystem() == SubsystemInitResult::Succeeded &&
                   PropertyTestUtil::applyText( _gamePack, "_packRoot", test::ScopedScratchDomain::kDomain ) && _minigames.initializeSubsystem() == SubsystemInitResult::Succeeded;
        }

        /** @brief 맡긴 씬 로드가 끝날 때까지 씬 전환을 돌립니다. 시한을 넘기면 false 입니다. */
        [[nodiscard]] bool finishSceneLoad()
        {
            return test::TestRunner::waitUntil( [&]()
            {
                _sceneManager.updateTransitions();
                _flow.update();
                return _flow.hasPendingSceneLoad() == false;
            } );
        }

        void shutdown()
        {
            _minigames.shutdownSubsystem();
            _flow.shutdownSubsystem();
            _sceneManager.shutdownSubsystem();
        }
    };
} // namespace

/** @brief [MinigameReplicationTest] 월드에 들어온 연결은 목록이 비었어도 한 번 받고, 늦게 들어오면 이미 들어간 하위 레벨을 자리 · 짓기 여부까지 그대로 받는다 */
SW_TEST_CASE( MinigameReplicationTest, JoiningPeersReceiveTheWholeList )
{
    test::FakeNetPeers        serverPeers{ NetPeerRole::Server };
    test::FakeNetPeers        clientPeers{ NetPeerRole::Client };
    MinigameReplicationServer server;
    MinigameReplicationClient client;
    server.initialize( &serverPeers );
    client.initialize( &clientPeers );
    serverPeers.connectInWorld( 0 );
    server.onPeerEnteredWorld( 0 );
    server.update();
    vector<test::FakeNetPeers::Sent> listSent = serverPeers.takeSent();
    SW_REQUIRE_EQUAL( size_t( 1 ), listSent.size() );
    SW_EXPECT_FALSE( client.isKnown() );
    SW_REQUIRE_TRUE( Util::deliver( client, listSent[0] ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( client.isKnown() );
    SW_EXPECT_TRUE( client.getEntries().empty() );

    SubLevelPlacement placement;
    placement._position = float3{ 1.0f, 2.0f, 3.0f };
    placement._rotation = float3{ 0.0f, 0.5f, 0.0f };
    SW_REQUIRE_TRUE( server.addEntry( "cardtable", placement, true, Util::kDeadline ) );
    server.update();
    (void)serverPeers.takeSent();
    server.update();
    SW_EXPECT_TRUE( serverPeers.takeSent().empty() ); // 바뀐 것이 없으면 보내지 않는다

    serverPeers.connectInWorld( 1 );
    server.onPeerEnteredWorld( 1 );
    server.update();
    listSent = serverPeers.takeSent();
    SW_REQUIRE_EQUAL( size_t( 1 ), listSent.size() ); // 들어온 연결에만
    SW_EXPECT_EQUAL( 1, listSent[0]._connectionID );
    client.onWorldOpened( 2 );
    SW_EXPECT_FALSE( client.isKnown() );
    SW_REQUIRE_TRUE( Util::deliver( client, listSent[0] ) == NetHandleResult::Handled );
    SW_REQUIRE_EQUAL( size_t( 1 ), client.getEntries().size() );
    SW_EXPECT_EQUAL( string( "cardtable" ), client.getEntries()[0]._name );
    SW_EXPECT_TRUE( client.getEntries()[0]._placement._position == placement._position );
    SW_EXPECT_TRUE( client.getEntries()[0]._placement._rotation == placement._rotation );
    SW_EXPECT_TRUE( client.getEntries()[0]._bReleased == SW_TRUE );

    server.removeEntry( "cardtable" );
    server.update();
    SW_EXPECT_EQUAL( size_t( 2 ), serverPeers.takeSent().size() ); // 둘 다
}

/** @brief [MinigameReplicationTest] 서버는 월드에 있는 연결이 모두 답해야 짓는다 — 읽지 못했다는 답 · 떠남도 답이고, 모르는 번호 · 다른 연결의 답은 세지 않는다. 답하지 않는 연결은 한도까지만 기다린다 */
SW_TEST_CASE( MinigameReplicationTest, ServerWaitsForEveryPeerWithinTheLimit )
{
    SW_EXPECT_LOG( "MinigameReplication.ClientNotLoaded" );
    SW_EXPECT_LOG( "MinigameReplication.NotEveryoneReady" );
    test::FakeNetPeers        peers{ NetPeerRole::Server };
    MinigameReplicationServer server;
    server.initialize( &peers );
    for ( const int32 connectionID : { 0, 1, 2 } )
    {
        peers.connectInWorld( connectionID );
        server.onPeerEnteredWorld( connectionID );
    }
    SW_REQUIRE_TRUE( server.addEntry( "cardtable", SubLevelPlacement{}, false, Util::kDeadline ) );
    const uint32 entryID = server.getEntries()[0]._entryID;
    SW_EXPECT_FALSE( server.isReady( "cardtable", Util::kStart ) );
    SW_EXPECT_TRUE( Util::sendReady( server, 0, entryID, true ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( Util::sendReady( server, 0, entryID, true ) == NetHandleResult::Handled ); // 두 번째 답
    SW_EXPECT_TRUE( Util::sendReady( server, 1, entryID + 7u, true ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( Util::sendReady( server, 9, entryID, true ) == NetHandleResult::Handled );
    SW_EXPECT_FALSE( server.isReady( "cardtable", Util::kStart ) );
    SW_EXPECT_TRUE( Util::sendReady( server, 1, entryID, false ) == NetHandleResult::Handled ); // 읽지 못했다 — 기다리지 않는다
    SW_EXPECT_FALSE( server.isReady( "cardtable", Util::kStart ) );
    server.onPeerLeftWorld( 2 );
    SW_EXPECT_TRUE( server.isReady( "cardtable", Util::kStart ) );
    server.releaseEntry( "cardtable" );
    SW_EXPECT_TRUE( server.getEntries()[0]._bReleased == SW_TRUE );

    // 답하지 않는 연결 하나가 서버를 붙잡지 못한다.
    SW_REQUIRE_TRUE( server.addEntry( "themepark", SubLevelPlacement{}, false, Util::kDeadline ) );
    SW_EXPECT_FALSE( server.isReady( "themepark", Util::kDeadline - Duration::fromNanoseconds( 1 ) ) );
    SW_EXPECT_TRUE( server.isReady( "themepark", Util::kDeadline ) );
    server.releaseEntry( "themepark" );
    SW_EXPECT_TRUE( server.getEntries()[1]._bReleased == SW_TRUE );
}

/** @brief [MinigameReplicationTest] 기다리는 동안 들어온 연결도 함께 기다린다 */
SW_TEST_CASE( MinigameReplicationTest, PeerJoiningDuringTheWaitIsAwaited )
{
    test::FakeNetPeers        peers{ NetPeerRole::Server };
    MinigameReplicationServer server;
    server.initialize( &peers );
    SW_REQUIRE_TRUE( server.addEntry( "cardtable", SubLevelPlacement{}, false, Util::kDeadline ) );
    SW_EXPECT_TRUE( server.isReady( "cardtable", Util::kStart ) ); // 아무도 없다
    peers.connectInWorld( 0 );
    server.onPeerEnteredWorld( 0 );
    SW_EXPECT_FALSE( server.isReady( "cardtable", Util::kStart ) );
    SW_EXPECT_TRUE( Util::sendReady( server, 0, server.getEntries()[0]._entryID, true ) == NetHandleResult::Handled );
    SW_EXPECT_TRUE( server.isReady( "cardtable", Util::kStart ) );
}

/** @brief [MinigameReplicationTest] 클라이언트는 경로가 될 수 있는 이름 · 번호 없거나 겹치는 항목을 받지 않고, 받아 둔 목록은 그대로다. 서버도 그런 이름을 싣지 않는다 */
SW_TEST_CASE( MinigameReplicationTest, HostileListIsRefused )
{
    SW_EXPECT_LOG( "MinigameReplication.EntryRefused" );
    MinigameReplicationClient client;
    SW_REQUIRE_TRUE( Util::receiveState( client, "cardtable", 1 ) == NetHandleResult::Handled );
    for ( const string_view name : { string_view( "../secret" ), string_view( "a/b" ), string_view( "" ), string_view( "Card" ), string_view( "c:d" ) } )
    {
        SW_EXPECT_TRUE( Util::receiveState( client, name, 2 ) == NetHandleResult::Malformed );
    }
    SW_EXPECT_TRUE( Util::receiveState( client, "cardtable", 0 ) == NetHandleResult::Malformed );
    const MinigameStateBody twice{
        { Util::makeEntry( "cardtable", 2, 0.0f ), Util::makeEntry( "themepark", 2, 0.0f ) }
    };
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( client, 0, Util::makeMessage<MinigameNetStateMessage>( twice ) ) == NetHandleResult::Malformed );
    SW_REQUIRE_EQUAL( size_t( 1 ), client.getEntries().size() );
    SW_EXPECT_EQUAL( 1u, client.getEntries()[0]._entryID );

    test::FakeNetPeers        peers{ NetPeerRole::Server };
    MinigameReplicationServer server;
    server.initialize( &peers );
    SW_EXPECT_FALSE( server.addEntry( "../secret", SubLevelPlacement{}, true, Util::kDeadline ) );
}

/** @brief [MinigameReplicationTest] 본문은 빈 목록 · 채운 목록 모두 그대로 돌아오고 잘림 · 남는 바이트를 거절하며, 상한을 넘는 목록 · 이름과 유한하지 않은 자리는 쓰지 않는다 */
SW_TEST_CASE( MinigameReplicationTest, BodiesAreStrict )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    using Bodies = test::NetBodyTestUtil;
    Bodies::expectStrict<MinigameNetMessage::Table::MessageOf<MinigameNetReadyMessage>>( MinigameReadyBody{ 300u, true } );
    Bodies::expectStrict<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( MinigameStateBody{} );
    Bodies::expectStrict<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( MinigameStateBody{ { Util::makeEntry( "cardtable", 1, 1.0f ), Util::makeEntry( "themepark", 2, -1.0f ) } } );
    MinigameStateBody tooMany;
    tooMany._listEntry.resize( MinigameNetMessage::kMaxEntry + 1u );
    Bodies::expectWriteRefused<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( tooMany );
    const string longName( static_cast<size_t>( MinigameNetMessage::kMaxNameLength ) + 1u, 'a' );
    Bodies::expectWriteRefused<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( MinigameStateBody{ { Util::makeEntry( longName, 1, 0.0f ) } } );
    Bodies::expectWriteRefused<MinigameNetMessage::Table::MessageOf<MinigameNetStateMessage>>( MinigameStateBody{ { Util::makeEntry( "cardtable", 1, std::numeric_limits<float32>::infinity() ) } } );
}

/**
 * @brief [MinigameReplicationTest] 서버의 하위 레벨을 보던 클라이언트가 세이브의 미니게임으로 옮기는 중에 세션이 닫히면, 보던 것만 거두고 기다리던 맵은 그대로 기다려 도착을 처리한다
 * @details 음성 대조: 거두면서 흐름의 `deactivateScope` 로 기다리는 맵 번호까지 지우던 때는 이동이 남았는데도 `isEntering` 이 false 가 되고 도착 처리(`onSavedMapLoaded`)가 빠졌다.
 */
SW_TEST_CASE( MinigameReplicationTest, LosingTheObservedListKeepsTheAwaitedMap )
{
    SW_EXPECT_LOG( "MinigameSubsystem.NotDeclared" ); // 보는 것은 이 피어에 없는 미니게임이다 — 켤 수 없어도 본 목록에는 든다
    SW_EXPECT_LOG( "MinigameSubsystem.ObservedNotUsable" );
    MinigameFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    MinigameSubsystem& minigames = fixture._minigames;
    {
        SceneNetLinkTestBinding link{ *fixture._sceneManager.getActiveScene()->getObjectManager(), NetPeerRole::Client };
        minigames.update(); // 처리기를 단다
        SW_REQUIRE_TRUE( link.deliver( Util::makeMessage<MinigameNetStateMessage>( MinigameStateBody{ { Util::makeEntry( "missing", 1, 0.0f ) } } ) ) == NetHandleResult::Handled );
        minigames.update();
        SW_REQUIRE_TRUE( minigames.isObserving() );

        SW_REQUIRE_TRUE( minigames.travelToSavedMinigame( { MinigameSavedFrame{ hashed_string( "arcade" ), MinigameReturnPoint{ MinigameEntranceReturn{} } } }, fixture._mapPath, {}, GameSceneSubsystem::kGameplayTravel, {} ) );
        SW_REQUIRE_TRUE( minigames.isEntering() );
        link.closeSession();
        minigames.update();
        SW_EXPECT_FALSE( minigames.isObserving() );
        SW_EXPECT_TRUE( minigames.isEntering() );
    } // 링크는 바탕 씬의 매니저를 빌린다 — 씬이 바뀌기 앞에 내린다

    SW_REQUIRE_TRUE( fixture.finishSceneLoad() );
    SW_EXPECT_FALSE( minigames.isEntering() );
    const MinigameDef* const pActive = minigames.findActiveDefinition();
    SW_REQUIRE_NOT_NULL( pActive );
    SW_EXPECT_EQUAL( string_view( "arcade" ), pActive->_name.view() );
    fixture.shutdown();
}

/**
 * @brief [MinigameEnterTest] 미리 읽기 볼륨을 지나지 않고 맡긴 진입은 그 미니게임 전용 카탈로그가 공유 캐시에 든 뒤에 들어가고, 읽는 동안 같은 진입을 또 맡겨도 하나다
 * @details 음성 대조: 맡긴 다음 `update` 가 바로 들어가던 때는 켜기(`ScopedGameFeature::registerCatalog`)가 플레이 중 게임 스레드에서 카탈로그 파일을 읽었다.
 */
SW_TEST_CASE( MinigameEnterTest, RequestedEntryWaitsForItsOwnedCatalog )
{
    SW_EXPECT_LOG( "MinigameSubsystem.SceneNotSuspendable" ); // 허브는 파일에서 열지 않은 빈 씬이라 돌아올 자리가 입구 씬이다
    MinigameFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    const string                ownedID = test::ScopedScratchDomain::makeID( MinigameFlowFixture::kOwnedFile ).str();
    const AssetCacheBase* const pCache  = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().findAssetCache( SharedAssetCache<ContentRuleCatalog>::kAssetTypeName );
    SW_REQUIRE_TRUE( pCache != nullptr );
    SW_REQUIRE_FALSE( pCache->isCached( ownedID ) );

    MinigameSubsystem& minigames = fixture._minigames;
    minigames.requestEnter( "arcade", nullopt );
    bool bEnteredBeforeRead = false;
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    {
        minigames.requestEnter( "arcade", nullopt ); // 볼륨에 계속 닿아 있다
        minigames.update();
        bEnteredBeforeRead = bEnteredBeforeRead || ( minigames.isEntering() && pCache->isCached( ownedID ) == false );
        return minigames.isEntering();
    } ) );
    SW_EXPECT_FALSE( bEnteredBeforeRead );
    SW_REQUIRE_TRUE( fixture.finishSceneLoad() );
    const MinigameDef* const pActive = minigames.findActiveDefinition();
    SW_REQUIRE_NOT_NULL( pActive );
    SW_EXPECT_EQUAL( string_view( "arcade" ), pActive->_name.view() );
    fixture.shutdown();
}

/**
 * @brief [MinigameEnterTest] 입구 모으기는 정의의 맵 · UI 파일이 있는지 보지 않는다 — 맵이 없는 정의도 오류 없이 든다. 검사는 입구를 하나씩 세우는 쪽이 한다
 * @details 결함: 모으는 자리에서 정의를 모두 검사해 허브의 첫 시작 조각이 7.8 ms 였다. 변이: 모으기가 `validateInGame` 을 부르면 `SceneEntryDef.MapMissing` 오류가 남고 목록이 비어 진다.
 */
SW_TEST_CASE( MinigameEnterTest, CollectingPortalsDoesNotLookForFiles )
{
    MinigameFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    const string missingMap  = test::ScopedScratchDomain::makeID( "minigame/gone.scene.xml" ).str();
    const string catalogText = StringBuilder<constant::buffer::kMax512>{}.appendFormat( R"(<Minigames><Minigame name="gone" map="%#" entry="SceneSwitch" portalSlot="0"/></Minigames>)", missingMap ).toString();
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._pack.getDomain().makeDiskPath( MinigameFlowFixture::kCatalogFile ), catalogText ).has_value() );
    (void)SharedAssetCache<MinigameCatalog>::reloadShared( test::ScopedScratchDomain::makeID( MinigameFlowFixture::kCatalogFile ).str() ); // 아직 읽지 않았으면 할 일이 없다

    vector<MinigameDef> listPortal;
    fixture._minigames.collectPortals( listPortal );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPortal.size() );
    SW_EXPECT_EQUAL( string_view( "gone" ), listPortal[0]._name.view() );
    fixture.shutdown();
}

SW_TEST_FILE_END()
