// WorldSubsystemTest — 월드 사이의 이동: 수명 넷(나갔다 들어오기 · 저장 후 불러오기 · 판 끝), 게임 날짜가 되돌리는 상태, 들어갈 조건, 입구 · 데려가는 것, 저장이 막힌 동안의 기다림,
// 하위 레벨 월드의 떠 두기 · 버리기, 지운 씬의 기록(nogpu, 임시 콘텐츠 팩, 상태 창구는 가짜).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Framework/TestWait.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 팩 픽스처(`ScopedScratchPack`)가 엔진 서비스를 직접 쓴다
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/WorldCatalog.h"
#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchPack.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

namespace sw
{
    /** @brief 떠나는 씬의 진행 플래그를 내는 컴포넌트입니다 — 판 상태(위 층)를 세우지 않고 들어갈 조건을 본다. */
    REFLECT( HideInMenu )
    struct WorldFlagsTestComponent : public Component
    {
        REFLECT_BODY();
        GameFlags                                   _flags;
        PROPERTY( Interface = IGameFlagsOwner )
        GameFlagsOwnerPort<WorldFlagsTestComponent> _gameFlagsOwnerPort{ *this };

        explicit WorldFlagsTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        /** @brief 월드 범위면 자기 `_flags` 를 냅니다(포트가 넘긴다). */
        GameFlags* findOpenFlags( FlagScope scope, const GameObject* /*pSubject*/ ) { return scope == FlagScope::World ? &_flags : nullptr; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestWorldSubsystem )

using namespace sw;

namespace
{
    /** @brief 이동이 상태 창구에 무엇을 시켰는지 적는 가짜입니다. 되살리기는 부른 자리에서 끝난다. */
    class RecordingStateHost final : public IGameStateHost
    {
    public:
        vector<SerializePurpose> _listRestore{}; ///< 되살린 차례
        optional<int32>          _day{ 3 };
        hashed_string            _entranceObject{}; ///< 마지막으로 세운 입구
        int32                    _applyCount{ 0 };
        uint8                    _bCarriedProgress : 1;
        uint8                    _bCarriedPlayer : 1;

    public:
        explicit RecordingStateHost( SaveBlockList& saveBlockList )
            : _bCarriedProgress{ SW_FALSE }
            , _bCarriedPlayer{ SW_FALSE }
            , _saveBlockList{ saveBlockList }
            , _bRestoring{ SW_FALSE }
        {
        }

        bool captureSnapshot( SerializePurpose, vector<uint8>& ) override { return false; }
        bool captureSuspendedScene( vector<uint8>& outSnapshot, SaveBody* pOutSaveBody ) override
        {
            outSnapshot = { 1, 2, 3 };
            if ( pOutSaveBody != nullptr )
                pOutSaveBody->_bytes = { 4, 5 };
            return true;
        }
        bool restoreSnapshot( SerializePurpose, const vector<uint8>&, unordered_map<uint64, uint64>* ) override { return false; }
        void beginRestore( SerializePurpose purpose, const vector<uint8>& ) override
        {
            _listRestore.push_back( purpose );
            _bRestoring = SW_TRUE;
        }
        StateRestoreProgress advanceRestore( const FrameTimeBudget& ) override
        {
            const bool bRestored = _bRestoring == SW_TRUE;
            _bRestoring          = SW_FALSE;
            return bRestored ? StateRestoreProgress::Restored : StateRestoreProgress::None;
        }
        bool            isInServerWorld() const override { return false; }
        SaveBlockList&  getSaveBlockList() override { return _saveBlockList; }
        optional<int32> findGameDay() const override { return _day; }
        bool            captureCarried( bool bProgress, bool bPlayer ) override
        {
            _bCarriedProgress = bProgress ? SW_TRUE : SW_FALSE;
            _bCarriedPlayer   = bPlayer ? SW_TRUE : SW_FALSE;
            return true;
        }
        bool applyCarried() override
        {
            ++_applyCount;
            return true;
        }
        bool placePlayersAt( const GameObject& entrance ) override
        {
            _entranceObject = entrance.getName();
            return true;
        }

    private:
        SaveBlockList& _saveBlockList;
        uint8          _bRestoring : 1;
    };

    /** @brief 마을(활성 씬) · 동굴(바꿔 여는 씬) · 가게(마을에 얹는 하위 레벨)가 있는 임시 팩과, 그 위에 선 월드 흐름입니다. 씬마다 오브젝트 `Gate` 하나가 원점에 있다. */
    struct WorldFlowFixture
    {
        static constexpr const utf8* kCatalogFile = "definitions/test.worlds.xml";
        static constexpr const utf8* kTownFile    = "maps/town.scene.xml";
        static constexpr const utf8* kCaveFile    = "maps/cave.scene.xml";
        static constexpr const utf8* kShopFile    = "maps/shop.scene.xml";

        const test::ScopedScratchPack            _pack;
        const test::ScopedDeterministicRunPolicy _finishJobs{ true };
        SceneSubsystem                           _sceneManager;
        GameTimeScaleSubsystem                   _timeScale;
        GameFeatureSubsystem                     _features;
        MinigameSettings                         _minigameSettings;
        SubsystemCollection                      _scope;
        const game::ScopedGameScope              _scopedGame{ _scope };
        GameSettings                             _settings;
        ScreenTransitionSubsystem                _transition;
        SaveBlockList                            _saveBlockList;
        GameSceneSubsystem                       _flow{ _settings, _transition, nullptr, _saveBlockList };
        GamePack                                 _gamePack;
        RecordingStateHost                       _host{ _saveBlockList };
        SaveGameSubsystem                        _saves{ _host, _scope, _settings, _saveBlockList };
        MinigameSubsystem                        _minigames{ _scope, _gamePack, _host };
        WorldSubsystem                           _worlds{ _scope, _gamePack, _host };
        Scene*                                   _pArrived{ nullptr };
        bool                                     _bEnded{ false };

        /** @brief 씬 · 월드 파일을 쓰고 마을을 활성 씬으로 세웁니다. @p townParams 같은 글은 그 월드 줄의 나머지 칸이다. 하나라도 지면 false 입니다. */
        [[nodiscard]] bool start( string_view townParams, string_view caveParams = {}, string_view shopParams = {} )
        {
            const test::ScopedScratchDomain& domain = _pack.getDomain();
            (void)domain.makeDiskFolder( "definitions" ); // 못 만들면 픽스처가 케이스를 실패로 알린다
            (void)domain.makeDiskFolder( "maps" );
            StringBuilder<constant::buffer::kMax2048> catalogText;
            catalogText.append( "<Worlds>" );
            catalogText.appendFormat( R"(<World id="town" map="%#" entry="SceneSwitch" %#/>)", makeID( kTownFile ), townParams );
            catalogText.appendFormat( R"(<World id="cave" map="%#" entry="SceneSwitch" %#><Entrance name="gate" object="Gate"/></World>)", makeID( kCaveFile ), caveParams );
            catalogText.appendFormat( R"(<World id="shop" map="%#" entry="SubLevel" position="100, 0, 0" %#><Entrance name="door" object="Gate"/></World>)", makeID( kShopFile ), shopParams );
            catalogText.append( "</Worlds>" );
            const bool bWritten = writeScene( kTownFile, "Town" ) && writeScene( kCaveFile, "Cave" ) && writeScene( kShopFile, "Shop" ) &&
                                  FileUtil::writeFile( domain.makeDiskPath( kCatalogFile ), catalogText.view() ).has_value() && _pack.declareData( { kCatalogFile } );
            if ( bWritten == false )
                return false;
            (void)SharedAssetCache<WorldCatalog>::reloadShared( makeID( kCatalogFile ) ); // 앞 케이스의 같은 경로가 캐시에 남았으면 이 글로 바꾼다
            Scene* const pTown = _sceneManager.createEmptyActiveScene( "Town" );
            if ( pTown == nullptr )
                return false;
            pTown->setSourcePath( makeID( kTownFile ) );

            _timeScale.setUnscaledDeltaTime( RealSeconds{ 1.0f / 60.0f } ); // 프레임의 실제 경과는 엔진이 적는다 — 프레임 없이 부르는 테스트는 제 것을 적는다
            const bool bRegistered = _scope.registerBorrowed( &_sceneManager ) && _scope.registerBorrowed( &_timeScale ) && _scope.registerBorrowed( &_features ) &&
                                     _scope.registerBorrowed<const MinigameSettings>( &_minigameSettings );
            if ( bRegistered == false || _sceneManager.initializeSubsystem() != SubsystemInitResult::Succeeded )
                return false;
            const bool bFlowReady = _scope.registerBorrowed( &_flow ) && _flow.initializeSubsystem() == SubsystemInitResult::Succeeded &&
                                    PropertyTestUtil::applyText( _gamePack, "_packRoot", test::ScopedScratchDomain::kDomain );
            return bFlowReady && _scope.registerBorrowed( &_saves ) && _scope.registerBorrowed( &_minigames ) && _minigames.initializeSubsystem() == SubsystemInitResult::Succeeded &&
                   _scope.registerBorrowed( &_worlds ) && _worlds.initializeSubsystem() == SubsystemInitResult::Succeeded;
        }

        /** @brief 게임 한 프레임에서 월드 이동이 지나는 자리만 돌립니다(차례는 `GameInstance::update` 와 같다). */
        void step()
        {
            _sceneManager.updateTransitions();
            if ( _sceneManager.isStartingActiveScene() == false )
            {
                getObjects().getSubsystem<SceneSubLevelSubsystem>().update( GameSeconds{ 0.0f } );
                getObjects().mergePendingAdds();
            }
            _worlds.update();
            _flow.update();
        }

        [[nodiscard]] bool request( const utf8* pWorld, const utf8* pEntrance = "" )
        {
            _pArrived                                       = nullptr;
            _bEnded                                         = false;
            const WorldSubsystem::ArrivedFunction onArrived = SW_DELEGATE_LAMBDA( WorldSubsystem::ArrivedFunction, [this]( Scene* pScene )
            {
                _pArrived = pScene;
                _bEnded   = true;
            } );
            return _worlds.requestTravel( hashed_string( pWorld ), hashed_string( pEntrance ), onArrived );
        }

        /** @brief 건 이동이 끝날 때까지 돌립니다. 도착했으면 true 입니다. */
        [[nodiscard]] bool finish()
        {
            const bool bEnded = test::TestRunner::waitUntil( [this]()
            {
                step();
                return _bEnded;
            } );
            return bEnded && _pArrived != nullptr;
        }

        [[nodiscard]] bool travel( const utf8* pWorld, const utf8* pEntrance = "" ) { return request( pWorld, pEntrance ) && finish(); }

        /** @brief 지금 상태를 세이브 바이트로 썼다가 그것을 불러온 것으로 바꿉니다. */
        [[nodiscard]] bool saveAndLoad()
        {
            vector<uint8>              bytes;
            WorldSubsystem::SavedState state;
            const bool                 bRead = _worlds.writeSaveState( bytes ) && WorldSubsystem::readSaveState( bytes, state );
            _worlds.applySavedState( std::move( state ) );
            return bRead;
        }

        [[nodiscard]] GameObjectManager& getObjects() { return *_sceneManager.getActiveScene()->getObjectManager(); }
        /** @brief 가게의 `Gate` 입니다. 가게가 올라와 있지 않으면 nullptr 입니다. */
        [[nodiscard]] GameObject* findShopDoor() { return getObjects().findGameObjectByName( hashed_string( "shop/Gate" ) ); }

        void shutdown()
        {
            _worlds.shutdownSubsystem();
            _minigames.shutdownSubsystem();
            _flow.shutdownSubsystem();
            _sceneManager.shutdownSubsystem();
        }

        [[nodiscard]] static string makeID( const utf8* pFile ) { return test::ScopedScratchDomain::makeID( pFile ).str(); }

    private:
        [[nodiscard]] bool writeScene( const utf8* pFile, string_view name ) const
        {
            const string text = test::SceneXMLTestUtil::makeGameObjectsXML( name, { R"(<node id="1" name="Gate"><GameObject _schemaVersion="0" _name="Gate" _bActive="true"><_listComponent><SceneComponent _localID="1" _localPosition="0,0,0" /></_listComponent></GameObject></node>)" } );
            return FileUtil::writeFile( _pack.getDomain().makeDiskPath( pFile ), text ).has_value();
        }
    };

    /** @brief 마을을 떠나 동굴에 갔다가(그 사이 @p between 을 한다) 돌아와, 마을을 되살린 목적을 돌려줍니다. 처음부터 섰으면 nullopt 입니다. */
    template <typename TBetween>
    optional<SerializePurpose> visitCaveAndReturn( WorldFlowFixture& fixture, const TBetween& between )
    {
        const bool bLeft = fixture.travel( "cave" );
        SW_EXPECT_TRUE( bLeft );
        between();
        fixture._host._listRestore.clear();
        const bool bReturned = fixture.travel( "town" );
        SW_EXPECT_TRUE( bReturned );
        SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "town" ) );
        if ( fixture._host._listRestore.empty() )
            return nullopt;
        SW_EXPECT_EQUAL( size_t{ 1 }, fixture._host._listRestore.size() );
        return fixture._host._listRestore[0];
    }

    void doNothing() {}
} // namespace

/** @brief [WorldSubsystemTest] 수명 `Save`: 나갔다 들어오면 떠날 때 상태로 서고, 저장 후 불러온 뒤에도 세이브에 실린 봉투로 선다 */
SW_TEST_CASE( WorldSubsystemTest, SaveLifetimeSurvivesReturnAndSave )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Save")" ) );
    const auto saveAndLoad = [&fixture]()
    { SW_EXPECT_TRUE( fixture.saveAndLoad() ); };
    SW_EXPECT_TRUE( visitCaveAndReturn( fixture, &doNothing ) == SerializePurpose::Snapshot );
    SW_EXPECT_TRUE( visitCaveAndReturn( fixture, saveAndLoad ) == SerializePurpose::SaveGame );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 수명 `Session`: 나갔다 들어오면 떠날 때 상태로 서지만 세이브에는 싣지 않아 불러온 뒤에는 처음부터다 */
SW_TEST_CASE( WorldSubsystemTest, SessionLifetimeIsNotSaved )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Session")" ) );
    const auto saveAndLoad = [&fixture]()
    { SW_EXPECT_TRUE( fixture.saveAndLoad() ); };
    SW_EXPECT_TRUE( visitCaveAndReturn( fixture, &doNothing ) == SerializePurpose::Snapshot );
    SW_EXPECT_FALSE( visitCaveAndReturn( fixture, saveAndLoad ).has_value() );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 수명 `Run`: 판 도중에는 나갔다 들어와도, 저장 후 불러와도 남고, 판이 끝나면(`endRun`) 버린다. 다음 판의 상태는 다시 남는다 */
SW_TEST_CASE( WorldSubsystemTest, RunLifetimeEndsWithTheRun )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Run")" ) );
    const auto saveAndLoad = [&fixture]()
    { SW_EXPECT_TRUE( fixture.saveAndLoad() ); };
    const auto endRun = [&fixture]()
    { fixture._worlds.endRun(); };
    SW_EXPECT_TRUE( visitCaveAndReturn( fixture, &doNothing ) == SerializePurpose::Snapshot );
    SW_EXPECT_TRUE( visitCaveAndReturn( fixture, saveAndLoad ) == SerializePurpose::SaveGame );
    SW_EXPECT_FALSE( visitCaveAndReturn( fixture, endRun ).has_value() );
    SW_EXPECT_TRUE( visitCaveAndReturn( fixture, &doNothing ) == SerializePurpose::Snapshot );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 판이 끝난 뒤에 떠난 옛 판의 월드는 상태를 남기지 않는다 — 다음 판이 앞 판에서 턴 곳을 이어받지 않는다 */
SW_TEST_CASE( WorldSubsystemTest, WorldLeftAfterItsRunEndedKeepsNothing )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Run")" ) );
    fixture.step(); // 마을을 지금 판에서 들어온 것으로 본다
    fixture._worlds.endRun();
    SW_EXPECT_FALSE( visitCaveAndReturn( fixture, &doNothing ).has_value() );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 수명 `Discard` 와 되돌리는 때 `EveryEntry` 는 떠나면 버린다 */
SW_TEST_CASE( WorldSubsystemTest, DiscardedWorldStartsOver )
{
    for ( const string_view field : { R"(lifetime="Discard")", R"(reset="EveryEntry")" } )
    {
        WorldFlowFixture fixture;
        SW_REQUIRE_TRUE( fixture.start( field ) );
        SW_EXPECT_FALSE( visitCaveAndReturn( fixture, &doNothing ).has_value() );
        fixture.shutdown();
    }
}

/** @brief [WorldSubsystemTest] `reset="GameDay"`: 같은 날 돌아오면 떠날 때 상태이고, 날짜가 바뀌었으면 처음부터다. 시계가 없는 곳에서 오면 날짜를 몰라 되돌리지 않는다 */
SW_TEST_CASE( WorldSubsystemTest, GameDayResetsTheKeptState )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(reset="GameDay")" ) );
    const auto passDay = [&fixture]()
    { fixture._host._day = 4; };
    const auto loseClock = [&fixture]()
    { fixture._host._day = nullopt; };
    SW_EXPECT_TRUE( visitCaveAndReturn( fixture, &doNothing ).has_value() );
    SW_EXPECT_FALSE( visitCaveAndReturn( fixture, passDay ).has_value() );
    SW_EXPECT_TRUE( visitCaveAndReturn( fixture, loseClock ).has_value() );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 도착하면 입구 오브젝트 자리에 세우고, 데려가지 않는 월드는 들어갈 때도 나올 때도 데려가지 않는다. 없는 월드 · 입구는 오류다 */
SW_TEST_CASE( WorldSubsystemTest, ArrivesAtTheEntranceWithWhatItCarries )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, R"(carryPlayer="false")" ) );
    SW_REQUIRE_TRUE( fixture.travel( "cave", "gate" ) );
    SW_EXPECT_TRUE( fixture._pArrived == fixture._sceneManager.getActiveScene() );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "Gate" ) );
    SW_EXPECT_TRUE( fixture._host._bCarriedProgress == SW_TRUE );
    SW_EXPECT_TRUE( fixture._host._bCarriedPlayer == SW_FALSE );
    SW_EXPECT_EQUAL( 1, fixture._host._applyCount );
    SW_EXPECT_FALSE( fixture._saveBlockList.isBlocked() );

    SW_REQUIRE_TRUE( fixture.travel( "town" ) );
    SW_EXPECT_TRUE( fixture._host._bCarriedPlayer == SW_FALSE ); // 동굴의 플레이어 상태가 마을 것을 덮지 않는다

    SW_EXPECT_LOG( "WorldSubsystem.TravelInvalid" );
    SW_EXPECT_FALSE( fixture.request( "nowhere" ) );
    SW_EXPECT_LOG( "WorldSubsystem.TravelInvalid" );
    SW_EXPECT_FALSE( fixture.request( "cave", "roof" ) );
    SW_EXPECT_LOG( "WorldSubsystem.SceneWithoutWorld" );
    SW_EXPECT_FALSE( fixture._worlds.requestTravelToMap( "testproject/maps/nowhere.scene.xml", {} ) );
    SW_EXPECT_FALSE( fixture._worlds.isTraveling() );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 이동 중에 또 건 이동은 받지 않고, 맵으로 거는 이동은 그 씬을 여는 월드로 간다 */
SW_TEST_CASE( WorldSubsystemTest, OneTravelAtATime )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {} ) );
    SW_REQUIRE_TRUE( fixture._worlds.requestTravelToMap( WorldFlowFixture::makeID( WorldFlowFixture::kCaveFile ), {} ) );
    SW_EXPECT_FALSE( fixture.request( "shop" ) );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&fixture]()
    {
        fixture.step();
        return fixture._worlds.isTraveling() == false;
    } ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "cave" ) );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 들어갈 조건이 거짓이면 떠나지 않고, 떠나는 씬의 플래그가 채우면 간다 */
SW_TEST_CASE( WorldSubsystemTest, WhenGatesTheTravel )
{
    const FlagName   open = test::TestRunner::declareTestFlag( "worldTest.caveOpen" );
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, R"(when="worldTest.caveOpen")" ) );
    WorldFlagsTestComponent* const pFlags = fixture.getObjects().createGameObject( hashed_string( "Progress" ) )->addComponent<WorldFlagsTestComponent>();
    SW_REQUIRE_NOT_NULL( pFlags );
    SW_EXPECT_FALSE( fixture.request( "cave" ) );
    SW_EXPECT_FALSE( fixture._worlds.isTraveling() );
    pFlags->_flags.setFlag( open );
    SW_EXPECT_TRUE( fixture.travel( "cave" ) );
    fixture.shutdown();
}

/**
 * @brief [WorldSubsystemTest] 저장이 막힌 동안에는 세이브에 실을 씬을 떠나지 않고, 풀리면 간다. 세이브에 싣지 않는 씬은 기다리지 않는다
 * @details 변이: 기다리지 않으면 연출 도중에 떠난 곳의 진행이 다음 세이브에서 빠진다.
 */
SW_TEST_CASE( WorldSubsystemTest, LeavingASavedWorldWaitsForTheSaveBlock )
{
    constexpr uint32 kBlockedFrameCount = 8;
    {
        WorldFlowFixture fixture;
        SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Save")" ) );
        Subscription block = fixture._saveBlockList.block( "test.cutscene" );
        SW_REQUIRE_TRUE( fixture.request( "cave" ) );
        for ( uint32 frame = 0; frame < kBlockedFrameCount; ++frame )
        {
            fixture.step();
        }
        SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "town" ) );
        SW_EXPECT_FALSE( fixture._flow.hasPendingSceneLoad() );
        block.reset();
        SW_EXPECT_TRUE( fixture.finish() );
        fixture.shutdown();
    }
    {
        WorldFlowFixture fixture;
        SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Session")" ) );
        const Subscription block = fixture._saveBlockList.block( "test.cutscene" );
        SW_EXPECT_TRUE( fixture.travel( "cave" ) );
        fixture.shutdown();
    }
}

/** @brief [WorldSubsystemTest] 하위 레벨 월드는 활성 씬 위에 얹고, 나오면 내린다. 떠 두는 수명이면 다시 들어갔을 때 바꾼 상태 그대로이고 `Discard` 면 문서대로 선다 */
SW_TEST_CASE( WorldSubsystemTest, SubLevelWorldKeepsItsStateByLifetime )
{
    constexpr float32 kPlacedX = 100.0f;
    constexpr float32 kMovedX  = 5.0f;
    for ( const bool bKept : { true, false } )
    {
        WorldFlowFixture fixture;
        SW_REQUIRE_TRUE( fixture.start( {}, {}, bKept ? R"(lifetime="Save")" : R"(lifetime="Discard")" ) );
        const Scene* const pTown = fixture._sceneManager.getActiveScene();
        SW_REQUIRE_TRUE( fixture.travel( "shop", "door" ) );
        SW_EXPECT_TRUE( fixture._pArrived == pTown );
        SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "shop" ) );
        SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "shop/Gate" ) );
        SW_EXPECT_EQUAL( 0, fixture._host._applyCount ); // 같은 씬이라 옮길 것이 없다
        GameObject* const pDoor = fixture.findShopDoor();
        SW_REQUIRE_NOT_NULL( pDoor );
        SW_EXPECT_EQUAL( kPlacedX, pDoor->getPrimarySceneComponent()->getWorldPosition()._x );
        pDoor->getPrimarySceneComponent()->setLocalPosition( float3{ kMovedX, 0.0f, 0.0f } );

        SW_REQUIRE_TRUE( fixture.travel( "town" ) );
        fixture.step(); // 내리기는 다음 `DestroyPost` 다
        SW_EXPECT_NULL( fixture.findShopDoor() );
        SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "town" ) );
        SW_EXPECT_TRUE( fixture._host._listRestore.empty() ); // 바탕 씬은 바뀌지 않았다

        SW_REQUIRE_TRUE( fixture.travel( "shop" ) );
        GameObject* const pAgain = fixture.findShopDoor();
        SW_REQUIRE_NOT_NULL( pAgain );
        SW_EXPECT_EQUAL( bKept ? kPlacedX + kMovedX : kPlacedX, pAgain->getPrimarySceneComponent()->getWorldPosition()._x );
        fixture.shutdown();
    }
}

/** @brief [WorldSubsystemTest] 판 수명의 하위 레벨은 판이 끝나면 떠 둔 상태를 버리고, 하위 레벨에서 바로 다른 씬으로 떠나면 내린 뒤에 간다 */
SW_TEST_CASE( WorldSubsystemTest, SubLevelWorldFollowsTheRunAndClosesBeforeLeaving )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, {}, R"(lifetime="Run")" ) );
    SW_REQUIRE_TRUE( fixture.travel( "shop" ) );
    GameObject* const pDoor = fixture.findShopDoor();
    SW_REQUIRE_NOT_NULL( pDoor );
    const float32 placedX = pDoor->getPrimarySceneComponent()->getWorldPosition()._x;
    pDoor->getPrimarySceneComponent()->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );
    SW_REQUIRE_TRUE( fixture.travel( "town" ) );
    fixture._worlds.endRun();
    SW_REQUIRE_TRUE( fixture.travel( "shop" ) );
    GameObject* const pAgain = fixture.findShopDoor();
    SW_REQUIRE_NOT_NULL( pAgain );
    SW_EXPECT_EQUAL( placedX, pAgain->getPrimarySceneComponent()->getWorldPosition()._x );

    SW_REQUIRE_TRUE( fixture.travel( "cave" ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "cave" ) );
    SW_EXPECT_NULL( fixture.findShopDoor() );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 새 게임(`clear`)은 떠난 곳의 상태와 하던 이동을 버리고, 하던 이동은 졌다고 알린다 */
SW_TEST_CASE( WorldSubsystemTest, ClearForgetsEverything )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Save")" ) );
    const auto clear = [&fixture]()
    { fixture._worlds.clear(); };
    SW_EXPECT_FALSE( visitCaveAndReturn( fixture, clear ).has_value() );
    SW_REQUIRE_TRUE( fixture.request( "cave" ) );
    fixture._worlds.clear();
    SW_EXPECT_TRUE( fixture._bEnded );
    SW_EXPECT_NULL( fixture._pArrived );
    SW_EXPECT_FALSE( fixture._worlds.isTraveling() );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 업데이트가 지운 씬의 기록 하나는 경고하고 그것만 뺀다 — 들른 곳이 모두 든 세이브를 거절하지 않는다. 잘린 바이트는 세이브째 거절한다 */
SW_TEST_CASE( WorldSubsystemTest, RecordOfADeletedSceneIsSkipped )
{
    WorldSubsystem::SavedState written;
    written._runSerial = 2;
    for ( const string_view scenePath : { "guid:0000000000000000000000000000dead", "testproject/maps/town.scene.xml" } )
    {
        WorldSubsystem::WorldRecord record;
        record._world            = hashed_string( "shop" );
        record._leftDay          = 3;
        record._bSubLevel        = SW_TRUE;
        record._scene._scenePath = string( scenePath );
        written._listRecord.push_back( std::move( record ) );
    }
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    WorldSubsystem::SavedState read;
    SW_EXPECT_LOG( "WorldSubsystem.RecordNotRead" );
    SW_REQUIRE_TRUE( WorldSubsystem::readSaveState( bytes, read ) );
    SW_EXPECT_EQUAL( uint32{ 2 }, read._runSerial );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._listRecord.size() );
    SW_EXPECT_EQUAL( string( "testproject/maps/town.scene.xml" ), read._listRecord[0]._scene._scenePath );
    SW_EXPECT_TRUE( read._listRecord[0]._leftDay == optional<int32>{ 3 } );

    bytes.pop_back();
    SW_EXPECT_LOG( "WorldSubsystem.SaveStateNotRead" );
    SW_EXPECT_FALSE( WorldSubsystem::readSaveState( bytes, read ) );
}

/** @brief [WorldSubsystemTest] 행동 `world.travel` 은 이 흐름에 이동을 건다 */
SW_TEST_CASE( WorldSubsystemTest, TravelActionStartsTheTravel )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {} ) );
    GameObject* const pVisitor = fixture.getObjects().createGameObject( hashed_string( "Visitor" ) );
    SW_REQUIRE_NOT_NULL( pVisitor );
    GameActionCall call;
    SW_REQUIRE_TRUE( GameActionCall::compileText( "world.travel(cave, gate)", "test", call ) );
    ActionContext context;
    context._world.set<ActionTargetContextKey>( pVisitor );
    SW_EXPECT_TRUE( call.invoke( context ) == ActionResult::Succeeded );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&fixture]()
    {
        fixture.step();
        return fixture._worlds.isTraveling() == false;
    } ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "cave" ) );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "Gate" ) );
    fixture.shutdown();
}

SW_TEST_FILE_END()

#include "TestWorldSubsystem.cpp.gen.inl"
