// WorldSubsystemTest — 월드 사이의 이동: 수명 넷(나갔다 들어오기 · 저장 후 불러오기 · 판 끝), 게임 날짜가 되돌리는 상태, 들어갈 조건, 입구 · 데려가는 것, 저장이 막힌 동안의 기다림,
// 하위 레벨 월드의 떠 두기 · 버리기, 지운 씬의 기록, 씬이 바뀐 뒤 진 이동이 데려온 진행을 잃지 않는 것, 판의 끝이 플래그와 월드를 함께 끝내는 것, 미니게임 왕복, 넷 세션(nogpu, 임시 콘텐츠 팩, 상태 창구는 가짜).
// WorldTransitionTest — `<Transition>` 한 줄의 흐름: 나가는 시퀀스 · 카메라 → 덮기 → 이동 → 드러내기 · 도착 시퀀스(한 번만), 건너뛰기의 끝 상태, 양방향, 거절 · 취소, 다른 기계의 플레이어, 걸어서 넘는 링크 채우기(같은 픽스처).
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
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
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
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchPack.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Network/Session/LoopbackServerConfig.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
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
        void       collectOpenFlags( vector<GameFlags*>& outListFlags ) { outListFlags.push_back( &_flags ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestWorldSubsystem )

using namespace sw;

namespace
{
    /** @brief 씬 @p objects 에 진행 플래그를 둡니다. */
    WorldFlagsTestComponent* addFlags( GameObjectManager& objects, const utf8* pObjectName )
    {
        return objects.createGameObject( hashed_string( pObjectName ) )->addComponent<WorldFlagsTestComponent>();
    }

    /** @brief 이동이 상태 창구에 무엇을 시켰는지 적는 가짜입니다. 되살리기는 부른 자리에서 끝난다. */
    class RecordingStateHost final : public IGameStateHost
    {
    public:
        static constexpr const utf8* kRestoredObject = "Restored"; ///< `_restoredFlag` 를 든 오브젝트

        vector<SerializePurpose> _listRestore{}; ///< 되살린 차례
        optional<int32>          _day{ 3 };
        optional<FlagName>       _restoredFlag{};         ///< 되살린 씬이 떠날 때 켜 두었던 플래그
        hashed_string            _entranceObject{};       ///< 마지막으로 세운 입구
        const GameObject*        _pTraveler{ nullptr };   ///< 그때 이동한 사람(모두면 nullptr)
        hashed_string            _heldPreset{};           ///< 붙들고 있는 카메라 프리셋
        hashed_string            _selectedPreset{};       ///< 마지막으로 고른 카메라 프리셋
        TeleportType             _teleport{ TeleportType::WorldOriginShift }; ///< 마지막으로 세운 방식
        int32                    _applyCount{ 0 };
        uint8                    _bCarriedProgress : 1;
        uint8                    _bCarriedPlayer : 1;
        uint8                    _bRestoreFails : 1;      ///< 되살리기가 진다
        uint8                    _bRemoteTraveler : 1;    ///< 이동하는 사람이 다른 기계의 플레이어다

    public:
        explicit RecordingStateHost( SaveBlockList& saveBlockList )
            : _bCarriedProgress{ SW_FALSE }
            , _bCarriedPlayer{ SW_FALSE }
            , _bRestoreFails{ SW_FALSE }
            , _bRemoteTraveler{ SW_FALSE }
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
            if ( _restoredFlag.has_value() == false )
                return;
            WorldFlagsTestComponent* const pFlags = addFlags( *MinigameSubsystem::findActivePlayScene()->getObjectManager(), kRestoredObject );
            SW_REQUIRE_NOT_NULL( pFlags );
            pFlags->_flags.setFlag( *_restoredFlag );
        }
        StateRestoreProgress advanceRestore( const FrameTimeBudget& ) override
        {
            if ( _bRestoring == SW_FALSE )
                return StateRestoreProgress::None;
            _bRestoring = SW_FALSE;
            return _bRestoreFails == SW_TRUE ? StateRestoreProgress::Failed : StateRestoreProgress::Restored;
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
        bool applyCarried( TeleportType ) override
        {
            ++_applyCount;
            return true;
        }
        bool placePlayersAt( const GameObject& entrance, const GameObject* pTraveler, TeleportType teleport ) override
        {
            _entranceObject = entrance.getName();
            _pTraveler      = pTraveler;
            _teleport       = teleport;
            return true;
        }
        bool isRemotePlayer( const GameObject& ) const override { return _bRemoteTraveler == SW_TRUE; }
        void holdView( const GameObject*, const CatalogKey<CameraPresetDef>& preset ) override { _heldPreset = preset.key(); }
        void selectView( const GameObject*, const CatalogKey<CameraPresetDef>& preset ) override { _selectedPreset = preset.key(); }

    private:
        SaveBlockList& _saveBlockList;
        uint8          _bRestoring : 1;
    };

    /**
     * @brief 마을(활성 씬) · 동굴(바꿔 여는 씬) · 가게(마을에 얹는 하위 레벨) · 밤(마을의 데이터 레이어) · 없는 레이어를 적은 월드 `void` 가 있는 임시 팩과, 그 위에 선 월드 흐름입니다.
     * @details 씬마다 오브젝트 `Gate` 하나가 원점에 있고, 마을의 `NightGate` 는 밤 레이어에 있다. 씬을 바꾸는 미니게임 `arcade` 하나가 있다.
     */
    struct WorldFlowFixture
    {
        static constexpr const utf8* kCatalogFile  = "definitions/test.worlds.xml";
        static constexpr const utf8* kMinigameFile = "definitions/worldtest.minigames.xml";
        static constexpr const utf8* kTownFile     = "maps/town.scene.xml";
        static constexpr const utf8* kCaveFile     = "maps/cave.scene.xml";
        static constexpr const utf8* kShopFile     = "maps/shop.scene.xml";
        static constexpr const utf8* kMinigameSceneFile   = "maps/arcade.scene.xml";
        static constexpr string_view kEntranceNode     = R"(<node id="1" name="Gate"><GameObject _schemaVersion="0" _name="Gate" _bActive="true"><_listComponent><SceneComponent _localID="1" _localPosition="0,0,0" /></_listComponent></GameObject></node>)";
        static constexpr string_view kNightEntranceNode =
            R"(<node id="2" name="NightGate" layers="Night"><GameObject _schemaVersion="0" _name="NightGate" _bActive="true"><_listComponent><SceneComponent _localID="1" _localPosition="0,0,4" /></_listComponent></GameObject></node>)";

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

        /** @brief 씬 · 월드 파일을 쓰고 마을을 활성 씬으로 세웁니다. @p townParams 같은 글은 그 월드 줄의 나머지 칸이고 @p transitions 는 `<Transition>` 줄들이다. 하나라도 지면 false 입니다. */
        [[nodiscard]] bool start( string_view townParams, string_view caveParams = {}, string_view shopParams = {}, string_view transitions = {} )
        {
            const test::ScopedScratchDomain& domain = _pack.getDomain();
            (void)domain.makeDiskFolder( "definitions" ); // 못 만들면 픽스처가 케이스를 실패로 알린다
            (void)domain.makeDiskFolder( "maps" );
            StringBuilder<constant::buffer::kMax4096> catalogText;
            catalogText.append( "<Worlds>" );
            catalogText.appendFormat( R"(<World id="town" map="%#" entry="SceneSwitch" %#><Entrance name="square" object="Gate"/></World>)", makeID( kTownFile ), townParams );
            catalogText.appendFormat( R"(<World id="cave" map="%#" entry="SceneSwitch" %#><Entrance name="gate" object="Gate"/></World>)", makeID( kCaveFile ), caveParams );
            catalogText.appendFormat( R"(<World id="shop" map="%#" entry="SubLevel" position="100, 0, 0" %#><Entrance name="door" object="Gate"/></World>)", makeID( kShopFile ), shopParams );
            catalogText.appendFormat( R"(<World id="night" map="%#" entry="DataLayer" layer="Night"><Entrance name="gate" object="NightGate"/></World>)", makeID( kTownFile ) );
            catalogText.appendFormat( R"(<World id="void" map="%#" entry="DataLayer" layer="Missing"/>)", makeID( kTownFile ) );
            catalogText.append( transitions );
            catalogText.append( "</Worlds>" );
            const string minigameText = StringBuilder<constant::buffer::kMax512>{}.appendFormat( R"(<Minigames><Minigame name="arcade" map="%#" entry="SceneSwitch"/></Minigames>)", makeID( kMinigameSceneFile ) ).toString();
            test::SceneSettingsFixture townSettings;
            townSettings._extraChildren = R"(<_listDataLayer><SceneDataLayerDef _name="Night" _bInitiallyActive="false" /></_listDataLayer>)";
            const bool bScenesWritten   = write( kTownFile, test::SceneXMLTestUtil::makeGameObjectsXML( "Town", { kEntranceNode, kNightEntranceNode }, townSettings ) ) &&
                                        write( kCaveFile, test::SceneXMLTestUtil::makeGameObjectsXML( "Cave", { kEntranceNode } ) ) &&
                                        write( kShopFile, test::SceneXMLTestUtil::makeGameObjectsXML( "Shop", { kEntranceNode } ) ) &&
                                        write( kMinigameSceneFile, test::SceneXMLTestUtil::makeGameObjectsXML( "Arcade", { kEntranceNode } ) );
            const bool bWritten = bScenesWritten && write( kCatalogFile, catalogText.view() ) && write( kMinigameFile, minigameText ) && _pack.declareData( { kCatalogFile, kMinigameFile } );
            if ( bWritten == false )
                return false;
            (void)SharedAssetCache<WorldCatalog>::reloadShared( makeID( kCatalogFile ) ); // 앞 케이스의 같은 경로가 캐시에 남았으면 이 글로 바꾼다
            Scene* const pTown = _sceneManager.createEmptyActiveScene( "Town" );
            if ( pTown == nullptr )
                return false;
            pTown->setSourcePath( makeID( kTownFile ) );
            (void)pTown->getObjectManager()->createGameObject( hashed_string( "Gate" ) ); // 처음의 마을은 파일에서 열지 않는다 — 입구만 맞춰 둔다

            _timeScale.setUnscaledDeltaTime( RealSeconds{ 1.0f / 60.0f } ); // 프레임의 실제 경과는 엔진이 적는다 — 프레임 없이 부르는 테스트는 제 것을 적는다
            _minigameSettings._stackDepthLimit = 1;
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
                getObjects().getSubsystem<SceneDataLayerSubsystem>().update( GameSeconds{ 0.0f } );
                getObjects().getSubsystem<SceneSubLevelSubsystem>().update( GameSeconds{ 0.0f } );
                getObjects().mergePendingAdds();
            }
            _minigames.update();
            _worlds.update();
            _flow.update();
        }

        [[nodiscard]] bool request( const utf8* pWorld, const utf8* pEntrance = "", const GameObject* pTraveler = nullptr )
        {
            _pArrived                                       = nullptr;
            _bEnded                                         = false;
            const WorldSubsystem::ArrivedFunction onArrived = SW_DELEGATE_LAMBDA( WorldSubsystem::ArrivedFunction, [this]( Scene* pScene )
            {
                _pArrived = pScene;
                _bEnded   = true;
            } );
            return _worlds.requestTravel( hashed_string( pWorld ), hashed_string( pEntrance ), pTraveler, onArrived );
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

        [[nodiscard]] bool travel( const utf8* pWorld, const utf8* pEntrance = "", const GameObject* pTraveler = nullptr ) { return request( pWorld, pEntrance, pTraveler ) && finish(); }

        /** @brief 건 전환이 도착해 화면을 다 드러낼 때까지 돌립니다. */
        [[nodiscard]] bool finishTransition()
        {
            return test::TestRunner::waitUntil( [this]()
            {
                step();
                return _worlds.isTraveling() == false && _transition.isBusy() == false;
            } );
        }
        [[nodiscard]] bool cross( const utf8* pTransition, const GameObject* pTraveler = nullptr ) { return _worlds.requestTransition( hashed_string( pTransition ), pTraveler ) && finishTransition(); }

        /** @brief 건 이동이 씬 로드를 맡길 때까지 돌립니다. */
        [[nodiscard]] bool startSceneLoad()
        {
            return test::TestRunner::waitUntil( [this]()
            {
                step();
                return _flow.hasPendingSceneLoad();
            } );
        }
        /** @brief 맡긴 씬 로드가 끝난 프레임까지 돌립니다 — 이동은 다음 프레임에 맺는다. */
        [[nodiscard]] bool finishSceneLoad()
        {
            return test::TestRunner::waitUntil( [this]()
            {
                step();
                return _flow.hasPendingSceneLoad() == false;
            } );
        }

        /** @brief 미니게임 `arcade` 의 씬에 설 때까지 돌립니다(들어가기는 이미 걸었다). */
        [[nodiscard]] bool finishEnteringMinigame()
        {
            return test::TestRunner::waitUntil( [this]()
            {
                step();
                return _minigames.findActiveDefinition() != nullptr && _minigames.isEntering() == false;
            } );
        }
        /** @brief 지금 씬에서 `arcade` 에 들어갔다가 돌아옵니다. */
        [[nodiscard]] bool playMinigame()
        {
            const bool bLeaving = _minigames.enter( "arcade" ) && finishEnteringMinigame() && _minigames.leave();
            return bLeaving && test::TestRunner::waitUntil( [this]()
            {
                step();
                return _minigames.isLeaving() == false;
            } );
        }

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
        [[nodiscard]] GameObject* findShopDoor() { return getObjects().findGameObjectByName( hashed_string( "world:shop/Gate" ) ); }

        void shutdown()
        {
            _worlds.shutdownSubsystem();
            _minigames.shutdownSubsystem();
            _flow.shutdownSubsystem();
            _sceneManager.shutdownSubsystem();
        }

        [[nodiscard]] static string makeID( const utf8* pFile ) { return test::ScopedScratchDomain::makeID( pFile ).str(); }

    private:
        [[nodiscard]] bool write( const utf8* pFile, string_view text ) const { return FileUtil::writeFile( _pack.getDomain().makeDiskPath( pFile ), text ).has_value(); }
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

    /** @brief 문(`_pDoor`)의 X 를 0 에서 `kOpenX` 로 옮기는 시퀀스와, 그것을 든 오브젝트입니다. */
    struct DoorSequence
    {
        static constexpr float32 kOpenX = 10.0f;

        SequencePlayerComponent* _pPlayer{ nullptr };
        SceneComponent*          _pDoor{ nullptr };

        DoorSequence( GameObjectManager& objects, const utf8* pName )
        {
            constexpr int32   kFrameCount = 10;
            GameObject* const pDoor       = objects.createGameObject( hashed_string( "Door" ) );
            _pDoor                        = pDoor->addComponent<SceneComponent>();
            SequenceAsset asset;
            asset._frameMin      = 0;
            asset._frameMax      = kFrameCount;
            asset._whenFinished  = SequenceFinishPolicy::KeepState;
            const uint32 binding = asset.addBinding( "Door" );
            SequenceKeyTrack track{};
            track._type    = SequenceTrackType::Transform;
            track._binding = binding;
            track.fitChannelsToType();
            (void)track.setChannelKey( 0, 0.0f, 0.0f );
            (void)track.setChannelKey( 0, static_cast<float32>( kFrameCount ), kOpenX );
            asset._listTrack.push_back( track );
            _pPlayer = objects.createGameObject( hashed_string( pName ) )->addComponent<SequencePlayerComponent>();
            SW_REQUIRE_NOT_NULL( _pPlayer );
            _pPlayer->setAutoPlay( false );
            _pPlayer->setSequence( asset );
            _pPlayer->setBinding( binding, pDoor->getHandle() );
        }

        [[nodiscard]] float32 getDoorX() const { return _pDoor->getLocalPosition()._x; }
    };

    /** @brief 씬이 바뀐 뒤에 진 이동입니다 — 도착은 아니지만 데려온 진행은 한 번 얹혔고 저장도 풀렸다. */
    void expectLostAfterTheScene( const WorldFlowFixture& fixture )
    {
        SW_EXPECT_TRUE( fixture._bEnded );
        SW_EXPECT_NULL( fixture._pArrived );
        SW_EXPECT_EQUAL( 1, fixture._host._applyCount );
        SW_EXPECT_FALSE( fixture._saveBlockList.isBlocked() );
        SW_EXPECT_FALSE( fixture._worlds.isTraveling() );
    }

    /** @brief 행동 글 @p pText 를 @p target 을 대상으로 부릅니다. */
    ActionResult invokeText( const utf8* pText, GameObject& target )
    {
        GameActionCall call;
        SW_EXPECT_TRUE( GameActionCall::compileText( pText, "test", call ) );
        ActionContext context;
        GameplayAuthorityInfo::setActionTarget( context._world, &target );
        return call.invoke( context );
    }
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
    { SW_EXPECT_TRUE( fixture._worlds.endRun() ); };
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
    SW_EXPECT_TRUE( fixture._worlds.endRun() );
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
    WorldFlagsTestComponent* const pFlags = addFlags( fixture.getObjects(), "Progress" );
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
        SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "world:shop/Gate" ) );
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
    SW_EXPECT_TRUE( fixture._worlds.endRun() );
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
    SW_EXPECT_TRUE( invokeText( "world.travel(cave, gate)", *pVisitor ) == ActionResult::Succeeded );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&fixture]()
    {
        fixture.step();
        return fixture._worlds.isTraveling() == false;
    } ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "cave" ) );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "Gate" ) );
    fixture.shutdown();
}

/**
 * @brief [WorldSubsystemTest] 새 씬이 선 뒤에 진 이동도 데려온 진행을 얹고 끝난다 — 떠 둔 상태를 되살리지 못했을 때, 레이어를 켜지 못했을 때, 월드 목록을 읽지 못했을 때
 * @details 결함: 도착만 진행을 얹고 지는 길은 저마다 그냥 끝나, 씬은 바뀌었는데 진행이 그 씬의 옛 값 · 빈 값이 되고 그대로 저장됐다.
 */
SW_TEST_CASE( WorldSubsystemTest, TravelLostInTheNewSceneKeepsTheProgress )
{
    {
        WorldFlowFixture fixture;
        SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Save")" ) );
        SW_REQUIRE_TRUE( fixture.travel( "cave" ) );
        fixture._host._applyCount    = 0;
        fixture._host._bRestoreFails = SW_TRUE;
        SW_EXPECT_LOG( "WorldSubsystem.SceneNotRestored" );
        SW_EXPECT_FALSE( fixture.travel( "town" ) );
        expectLostAfterTheScene( fixture );
        fixture.shutdown();
    }
    {
        WorldFlowFixture fixture;
        SW_REQUIRE_TRUE( fixture.start( {} ) );
        SW_REQUIRE_TRUE( fixture.travel( "cave" ) );
        fixture._host._applyCount = 0;
        SW_EXPECT_LOG( "SceneDataLayers.LayerNotDeclared" );
        SW_EXPECT_LOG( "WorldSubsystem.NotOpened" );
        SW_EXPECT_FALSE( fixture.travel( "void" ) );
        SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "town" ) );
        expectLostAfterTheScene( fixture );
        fixture.shutdown();
    }
    {
        WorldFlowFixture fixture;
        SW_REQUIRE_TRUE( fixture.start( {} ) );
        SW_REQUIRE_TRUE( fixture.request( "cave" ) );
        SW_REQUIRE_TRUE( fixture.startSceneLoad() );
        SW_REQUIRE_TRUE( fixture.finishSceneLoad() );
        SW_REQUIRE_TRUE( fixture._worlds.isTraveling() );
        SW_REQUIRE_TRUE( PropertyTestUtil::applyText( fixture._gamePack, "_packRoot", WorldFlowFixture::makeID( "gone" ) ) );
        SW_EXPECT_LOG( "WorldSubsystem.WorldsNotListed" );
        SW_EXPECT_FALSE( fixture.finish() );
        expectLostAfterTheScene( fixture );
        fixture.shutdown();
    }
}

/**
 * @brief [WorldSubsystemTest] 이동하는 동안 맡긴 미니게임은 도착해 진행을 얹은 뒤에 들어가고, 바로 들어가려는 쪽은 거절한다
 * @details 결함: 도착한 씬이 진행을 받기 앞에 미니게임이 그 씬을 덮어, 이동은 밀려나고 데려온 진행이 사라졌다.
 */
SW_TEST_CASE( WorldSubsystemTest, MinigameWaitsForTheArrival )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {} ) );
    SW_REQUIRE_TRUE( fixture.request( "cave" ) );
    SW_REQUIRE_TRUE( fixture.startSceneLoad() );
    SW_EXPECT_LOG( "MinigameSubsystem.Busy" );
    SW_EXPECT_FALSE( fixture._minigames.enter( "arcade" ) );
    fixture._minigames.requestEnter( "arcade", nullopt );
    SW_EXPECT_TRUE( fixture.finish() );
    SW_EXPECT_EQUAL( 1, fixture._host._applyCount );
    SW_EXPECT_TRUE( fixture._minigames.getStack().isEmpty() );
    SW_EXPECT_TRUE( fixture.finishEnteringMinigame() );
    fixture.shutdown();
}

/**
 * @brief [WorldSubsystemTest] 행동 `run.end` 하나가 판의 플래그와 판의 월드를 함께 끝낸다. 다른 수명의 플래그는 남는다
 * @details 결함: 플래그 지우기와 월드 끝내기를 따로 불러야 해, 한쪽만 부르면 지난 판의 문이 열린 채 월드만 처음이거나 그 반대였다.
 */
SW_TEST_CASE( WorldSubsystemTest, RunEndsItsFlagsAndItsWorlds )
{
    const FlagName   runFlag = test::TestRunner::declareTestFlag( "worldTest.runOnly", FlagLifetime::Run );
    const FlagName   kept    = test::TestRunner::declareTestFlag( "worldTest.kept" );
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Run")" ) );
    WorldFlagsTestComponent* const pFlags = addFlags( fixture.getObjects(), "Progress" );
    SW_REQUIRE_NOT_NULL( pFlags );
    pFlags->_flags.setFlag( runFlag );
    pFlags->_flags.setFlag( kept );
    fixture.step(); // 마을을 지금 판에서 들어온 것으로 본다
    SW_EXPECT_TRUE( invokeText( "run.end", pFlags->getOwner() ) == ActionResult::Succeeded );
    SW_EXPECT_FALSE( pFlags->_flags.hasFlag( runFlag ) );
    SW_EXPECT_TRUE( pFlags->_flags.hasFlag( kept ) );
    SW_EXPECT_FALSE( visitCaveAndReturn( fixture, &doNothing ).has_value() );
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 데려가는 진행이 아직 도착하지 않았거나 미니게임 안이면 판을 끝내지 않는다 — 판의 월드도 그대로 되살아난다 */
SW_TEST_CASE( WorldSubsystemTest, RunDoesNotEndInTheMiddle )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Run")" ) );
    SW_REQUIRE_TRUE( fixture.travel( "cave" ) );
    SW_REQUIRE_TRUE( fixture.request( "town" ) );
    SW_REQUIRE_TRUE( fixture.startSceneLoad() );
    SW_EXPECT_FALSE( fixture._worlds.endRun() );
    SW_EXPECT_TRUE( fixture.finish() );
    SW_EXPECT_EQUAL( size_t{ 1 }, fixture._host._listRestore.size() );

    SW_REQUIRE_TRUE( fixture._minigames.enter( "arcade" ) );
    SW_EXPECT_FALSE( fixture._worlds.endRun() );
    SW_REQUIRE_TRUE( fixture.finishEnteringMinigame() );
    SW_EXPECT_FALSE( fixture._worlds.endRun() );
    fixture.shutdown();
}

/**
 * @brief [WorldSubsystemTest] 판이 끝나기 전에 떠난 `Save` 월드는 되살아나지만, 그 안에 남은 지난 판의 플래그는 되살아나지 않는다
 * @details 결함: 판을 끝낼 때 활성 씬의 플래그만 지워, 떠 둔 씬으로 돌아가면 지난 판의 플래그가 다시 켜졌다.
 */
SW_TEST_CASE( WorldSubsystemTest, KeptWorldDropsTheFlagsOfAnEndedRun )
{
    const FlagName   runFlag = test::TestRunner::declareTestFlag( "worldTest.runOnly", FlagLifetime::Run );
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Save")" ) );
    fixture._host._restoredFlag = runFlag;
    const auto endRun           = [&fixture]()
    { SW_EXPECT_TRUE( fixture._worlds.endRun() ); };
    for ( const bool bRunEnded : { false, true } )
    {
        const optional<SerializePurpose> restored = bRunEnded ? visitCaveAndReturn( fixture, endRun ) : visitCaveAndReturn( fixture, &doNothing );
        SW_EXPECT_TRUE( restored == SerializePurpose::Snapshot );
        GameObject* const pRestored = fixture.getObjects().findGameObjectByName( hashed_string( RecordingStateHost::kRestoredObject ) );
        SW_REQUIRE_NOT_NULL( pRestored );
        SW_EXPECT_EQUAL( bRunEnded == false, pRestored->getComponent<WorldFlagsTestComponent>()->_flags.hasFlag( runFlag ) );
    }
    fixture.shutdown();
}

/**
 * @brief [WorldSubsystemTest] 씬을 바꾸는 미니게임에 다녀와도 그 월드에 들어온 판은 그대로다 — 이미 끝난 판의 월드는 떠나면 버리고, 지금 판의 월드는 떠 둔다
 * @details 결함: 미니게임의 씬과 되살린 씬을 새로 들어온 월드로 보아, 끝난 판의 월드가 지금 판의 것으로 바뀌어 지난 판에서 턴 곳이 되살아났다.
 */
SW_TEST_CASE( WorldSubsystemTest, MinigameDoesNotRenewTheRunOfAWorld )
{
    for ( const bool bRunEnded : { true, false } )
    {
        WorldFlowFixture fixture;
        SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Run")" ) );
        fixture.step(); // 마을을 지금 판에서 들어온 것으로 본다
        if ( bRunEnded )
            SW_EXPECT_TRUE( fixture._worlds.endRun() );
        SW_REQUIRE_TRUE( fixture.playMinigame() );
        SW_EXPECT_EQUAL( bRunEnded == false, visitCaveAndReturn( fixture, &doNothing ).has_value() );
        fixture.shutdown();
    }
}

/**
 * @brief [WorldSubsystemTest] 씬이 바뀌지 않는 이동은 행동의 대상이나 적은 사람만 입구에 세우고, 씬을 바꾼 이동은 모두 세운다
 * @details 결함: 누가 가는지 넘기지 않아 한 사람이 문을 밟으면 협동 중인 플레이어가 모두 끌려갔다.
 */
SW_TEST_CASE( WorldSubsystemTest, TravelWithinTheSceneMovesTheTraveler )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {} ) );
    GameObject* const pVisitor = fixture.getObjects().createGameObject( hashed_string( "Visitor" ) );
    SW_REQUIRE_NOT_NULL( pVisitor );
    SW_EXPECT_TRUE( invokeText( "world.travel(town, square)", *pVisitor ) == ActionResult::Succeeded );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&fixture]()
    {
        fixture.step();
        return fixture._worlds.isTraveling() == false;
    } ) );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "Gate" ) );
    SW_EXPECT_TRUE( fixture._host._pTraveler == pVisitor );

    fixture._host._pTraveler = nullptr;
    SW_REQUIRE_TRUE( fixture.travel( "shop", "door", pVisitor ) );
    SW_EXPECT_TRUE( fixture._host._pTraveler == pVisitor );

    SW_REQUIRE_TRUE( fixture.travel( "cave", "gate", pVisitor ) );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "Gate" ) );
    SW_EXPECT_NULL( fixture._host._pTraveler ); // 떠난 씬의 오브젝트는 새 씬에 없다
    fixture.shutdown();
}

/** @brief [WorldSubsystemTest] 넷 세션이 열렸으면 누가 가는지 모르는 입구 이동과 복제되지 않는 `layer.set` 을 거절한다. 사람을 적은 같은 씬의 이동은 간다 */
SW_TEST_CASE( WorldSubsystemTest, NetSessionTravelNeedsATraveler )
{
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    const ServerConfig               config = test::LoopbackServerConfig::make();
    const optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {} ) );
    GameObject* const pVisitor = fixture.getObjects().createGameObject( hashed_string( "Visitor" ) );
    SW_REQUIRE_NOT_NULL( pVisitor );
    SW_REQUIRE_TRUE( fixture._scope.registerBorrowed( &session ) );
    SW_REQUIRE_TRUE( session.initialize( *params ) );

    SW_EXPECT_FALSE( fixture.request( "town", "square" ) );
    SW_EXPECT_TRUE( fixture.travel( "town", "square", pVisitor ) );
    SW_EXPECT_TRUE( fixture._host._pTraveler == pVisitor );
    SW_EXPECT_LOG( "SceneGameActions.LayerSetInNetSession" );
    SW_EXPECT_TRUE( invokeText( "layer.set(Night, true)", *pVisitor ) == ActionResult::Failed );
    SW_EXPECT_FALSE( fixture.getObjects().getSubsystem<SceneDataLayerSubsystem>().isLayerActive( "Night" ) );
    session.shutdown();
    fixture.shutdown();
}

/**
 * @brief [WorldSubsystemTest] 데이터 레이어 월드는 켠 레이어의 오브젝트가 선 뒤에 도착한다 — 입구가 그 레이어에 있어도 선다
 * @details 결함: 레이어를 켠 프레임에 바로 도착으로 쳐, 아직 없는 입구 오브젝트를 찾다가 자리를 옮기지 못했다.
 */
SW_TEST_CASE( WorldSubsystemTest, LayerWorldArrivesWhenItsObjectsStand )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {} ) );
    SW_REQUIRE_TRUE( fixture.travel( "cave" ) ); // 처음의 마을에는 레이어가 없다 — 파일로 다시 연다
    SW_REQUIRE_TRUE( fixture.travel( "town" ) );
    SW_REQUIRE_TRUE( fixture.travel( "night", "gate" ) );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "NightGate" ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "night" ) );
    SW_REQUIRE_TRUE( fixture.travel( "town" ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "town" ) );
    fixture.shutdown();
}

/**
 * @brief [WorldTransitionTest] 나가는 시퀀스가 끝나야 덮고 떠난다 — 건너뛰면 시퀀스의 끝 상태가 적용되고 바로 다음 걸음으로 간다. 나가는 카메라는 떠날 때 놓고, 도착 카메라는 도착해 고른다
 * @details 변이: 시퀀스를 기다리지 않으면 문이 열리기 전에 덮이고, 건너뛰기를 멈춤으로 바꾸면 문이 닫힌 채 남는다.
 */
SW_TEST_CASE( WorldTransitionTest, ExitPlaysOutThenTheCoveredTravelArrives )
{
    constexpr uint32 kPlayingFrameCount = 8;
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, {}, {}, R"(<Transition id="to_cave" from="town" to="cave" entrance="gate"><Exit sequence="Leave" camera="doorClose"><Effect type="Wipe"/></Exit><Arrive camera="wide"/></Transition>)" ) );
    const DoorSequence leave{ fixture.getObjects(), "Leave" };
    SW_REQUIRE_TRUE( fixture._worlds.requestTransition( hashed_string( "to_cave" ), nullptr ) );
    for ( uint32 frame = 0; frame < kPlayingFrameCount; ++frame )
    {
        fixture.step();
    }
    SW_EXPECT_TRUE( leave._pPlayer->isPlaying() );
    SW_EXPECT_TRUE( fixture._worlds.isTraveling() );
    SW_EXPECT_FALSE( fixture._transition.isBusy() );
    SW_EXPECT_TRUE( fixture._host._heldPreset == hashed_string( "doorClose" ) );
    SW_EXPECT_FALSE( fixture.request( "shop" ) ); // 연출 중에도 이동 중이다

    SW_REQUIRE_TRUE( leave._pPlayer->requestSkip() );
    SW_EXPECT_NEAR( DoorSequence::kOpenX, leave.getDoorX(), 1.0e-3f );
    fixture.step();
    SW_EXPECT_TRUE( fixture._transition.getPhase() == FadePhase::FadingOut );
    SW_EXPECT_TRUE( fixture._transition.getFade().getEffect()._type == ScreenEffectType::Wipe );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "town" ) ); // 다 덮이기 전에는 씬이 그대로다

    SW_REQUIRE_TRUE( fixture.finishTransition() );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "cave" ) );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "Gate" ) );
    SW_EXPECT_TRUE( fixture._host._teleport == TeleportType::TeleportPhysics );
    SW_EXPECT_TRUE( fixture._host._heldPreset.empty() );
    SW_EXPECT_TRUE( fixture._host._selectedPreset == hashed_string( "wide" ) );
    fixture.shutdown();
}

/** @brief [WorldTransitionTest] 양방향 전환 하나로 들어갔다 나온다 — 도착 월드에서 부르면 떠나온 월드의 입구로 되돌아가고, 들어갈 조건은 나올 때 보지 않는다 */
SW_TEST_CASE( WorldTransitionTest, TwoWayTransitionReturns )
{
    const FlagName   open = test::TestRunner::declareTestFlag( "worldTest.shopOpen" );
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, {}, {}, R"(<Transition id="shop_door" from="town" fromEntrance="square" to="shop" entrance="door" twoWay="true" keepVelocity="false" when="worldTest.shopOpen"/>)" ) );
    WorldFlagsTestComponent* const pFlags = addFlags( fixture.getObjects(), "Progress" );
    SW_REQUIRE_NOT_NULL( pFlags );
    SW_EXPECT_FALSE( fixture._worlds.requestTransition( hashed_string( "shop_door" ), nullptr ) );
    pFlags->_flags.setFlag( open );
    SW_REQUIRE_TRUE( fixture.cross( "shop_door" ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "shop" ) );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "world:shop/Gate" ) );
    SW_EXPECT_TRUE( fixture._host._teleport == TeleportType::ResetPhysics );

    (void)pFlags->_flags.clearFlag( open );
    SW_REQUIRE_TRUE( fixture.cross( "shop_door" ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "town" ) );
    SW_EXPECT_TRUE( fixture._host._entranceObject == hashed_string( "Gate" ) );
    fixture.shutdown();
}

/** @brief [WorldTransitionTest] 도착 시퀀스는 도착해 드러낼 때 틀고, `once` 를 적으면 처음 한 번만 튼다. 행동 `world.transition` 이 같은 흐름을 건다 */
SW_TEST_CASE( WorldTransitionTest, ArriveSequencePlaysOnce )
{
    const FlagName   seen = test::TestRunner::declareTestFlag( "worldTest.seenSquare" );
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, {}, {}, R"(<Transition id="to_square" from="town" to="town" entrance="square" once="worldTest.seenSquare"><Arrive sequence="Overview"/></Transition>)" ) );
    WorldFlagsTestComponent* const pFlags = addFlags( fixture.getObjects(), "Progress" );
    SW_REQUIRE_NOT_NULL( pFlags );
    GameObject* const pVisitor = fixture.getObjects().createGameObject( hashed_string( "Visitor" ) );
    SW_REQUIRE_NOT_NULL( pVisitor );
    const DoorSequence arriveView{ fixture.getObjects(), "Overview" };
    SW_EXPECT_TRUE( invokeText( "world.transition(to_square)", *pVisitor ) == ActionResult::Succeeded );
    SW_EXPECT_FALSE( arriveView._pPlayer->isPlaying() );
    SW_REQUIRE_TRUE( fixture.finishTransition() );
    SW_EXPECT_TRUE( arriveView._pPlayer->isPlaying() );
    SW_EXPECT_TRUE( pFlags->_flags.hasFlag( seen ) );
    SW_EXPECT_TRUE( fixture._host._pTraveler == pVisitor );

    arriveView._pPlayer->stop();
    SW_REQUIRE_TRUE( fixture.cross( "to_square", pVisitor ) );
    SW_EXPECT_FALSE( arriveView._pPlayer->isPlaying() );
    fixture.shutdown();
}

/** @brief [WorldTransitionTest] 없는 전환 · 다른 월드의 전환 · 걸어서 넘는 전환은 오류로 거절하고, 시퀀스 오브젝트가 없으면 오류를 남기고 이동은 한다 */
SW_TEST_CASE( WorldTransitionTest, InvalidTransitionIsRefused )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, {}, {}, R"(<Transition id="cave_out" from="cave" to="town" entrance="square"/>
<Transition id="walk_in" from="town" to="shop" entrance="door"><Seamless seeThrough="true"/></Transition>
<Transition id="no_sequence" from="town" to="cave"><Exit sequence="Nowhere"/></Transition>)" ) );
    for ( const utf8* const pTransition : { "nowhere", "cave_out", "walk_in" } )
    {
        SW_EXPECT_LOG( "WorldSubsystem.TravelInvalid" );
        SW_EXPECT_FALSE( fixture._worlds.requestTransition( hashed_string( pTransition ), nullptr ) );
    }
    SW_EXPECT_FALSE( fixture._worlds.isTraveling() );
    SW_EXPECT_LOG( "WorldSubsystem.SequenceNotLoaded" );
    SW_EXPECT_TRUE( fixture.cross( "no_sequence" ) );
    SW_EXPECT_TRUE( fixture._worlds.findCurrentWorldID() == hashed_string( "cave" ) );
    fixture.shutdown();
}

/** @brief [WorldTransitionTest] 저장이 막힌 동안에는 덮지 않고 기다리고, 그 사이 새 게임(`clear`)이 오면 카메라를 놓고 버린다. 덮은 뒤에 버리면 화면을 드러낸다 */
SW_TEST_CASE( WorldTransitionTest, WaitsUncoveredAndCancelsCleanly )
{
    constexpr uint32 kBlockedFrameCount = 8;
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( R"(lifetime="Save")", {}, {}, R"(<Transition id="to_cave" to="cave"><Exit camera="doorClose"/></Transition>)" ) );
    {
        const Subscription block = fixture._saveBlockList.block( "test.cutscene" );
        SW_REQUIRE_TRUE( fixture._worlds.requestTransition( hashed_string( "to_cave" ), nullptr ) );
        for ( uint32 frame = 0; frame < kBlockedFrameCount; ++frame )
        {
            fixture.step();
        }
        SW_EXPECT_TRUE( fixture._worlds.isTraveling() );
        SW_EXPECT_FALSE( fixture._transition.isBusy() );
        fixture._worlds.clear();
        SW_EXPECT_FALSE( fixture._worlds.isTraveling() );
        SW_EXPECT_TRUE( fixture._host._heldPreset.empty() );
    }
    SW_REQUIRE_TRUE( fixture._worlds.requestTransition( hashed_string( "to_cave" ), nullptr ) );
    SW_REQUIRE_TRUE( fixture.startSceneLoad() );
    SW_EXPECT_TRUE( fixture._transition.getPhase() == FadePhase::HoldBlack );
    fixture._worlds.clear();
    SW_EXPECT_TRUE( fixture._transition.getPhase() == FadePhase::FadingIn );
    SW_EXPECT_TRUE( fixture.finishSceneLoad() );
    fixture.shutdown();
}

/** @brief [WorldTransitionTest] 다른 기계의 플레이어가 밟은 전환은 이 기계의 화면 · 카메라를 건드리지 않고 그 사람만 옮긴다 */
SW_TEST_CASE( WorldTransitionTest, RemoteTravelerMovesWithoutCovering )
{
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, {}, {}, R"(<Transition id="to_square" to="town" entrance="square"><Exit camera="doorClose"/></Transition>)" ) );
    GameObject* const pVisitor = fixture.getObjects().createGameObject( hashed_string( "Visitor" ) );
    SW_REQUIRE_NOT_NULL( pVisitor );
    fixture._host._bRemoteTraveler = SW_TRUE;
    SW_REQUIRE_TRUE( fixture._worlds.requestTransition( hashed_string( "to_square" ), pVisitor ) );
    fixture.step();
    SW_EXPECT_FALSE( fixture._transition.isBusy() );
    SW_REQUIRE_TRUE( fixture.finishTransition() );
    SW_EXPECT_TRUE( fixture._host._heldPreset.empty() );
    SW_EXPECT_TRUE( fixture._host._pTraveler == pVisitor );
    fixture.shutdown();
}

/** @brief [WorldTransitionTest] 걸어서 넘는 전환은 링크의 너머를 데이터로 채운다 — 떠나는 쪽은 도착 월드의 하위 레벨과 입구를, 도착 월드 안의 링크는 바탕 씬의 입구를 가리킨다. 조건이 거짓이면 넘기지 않는다 */
SW_TEST_CASE( WorldTransitionTest, SeamlessTransitionFillsTheLink )
{
    (void)test::TestRunner::declareTestFlag( "worldTest.shopOpen" );
    WorldFlowFixture fixture;
    SW_REQUIRE_TRUE( fixture.start( {}, {}, {}, R"(<Transition id="walk_in" from="town" fromEntrance="square" to="shop" entrance="door" twoWay="true" when="worldTest.shopOpen"><Seamless preloadDistance="12" seeThrough="false"/></Transition>
<Transition id="to_cave" to="cave"/>)" ) );
    SW_REQUIRE_NOT_NULL( addFlags( fixture.getObjects(), "Progress" ) );
    GameObject* const         pOutside = fixture.getObjects().createGameObject( hashed_string( "ShopDoor" ) );
    SceneLinkComponent* const pIn      = pOutside->addComponent<SceneLinkComponent>();
    GameObject* const         pInside  = fixture.getObjects().createGameObject( hashed_string( "world:shop/Exit" ) );
    SceneLinkComponent* const pOut     = pInside->addComponent<SceneLinkComponent>();
    SW_REQUIRE_NOT_NULL( pIn );
    SW_REQUIRE_NOT_NULL( pOut );
    SW_REQUIRE_TRUE( fixture._worlds.connectSeamlessLink( hashed_string( "walk_in" ), *pIn ) );
    SW_EXPECT_TRUE( pIn->isWorldLink() );
    SW_EXPECT_FALSE( pIn->isSeeThrough() );
    SW_EXPECT_EQUAL( string( "world:shop" ), test::ReflectedFieldRead::read<string>( *pIn, "_worldName" ) );
    SW_EXPECT_EQUAL( string( "Gate" ), test::ReflectedFieldRead::read<string>( *pIn, "_exitName" ) );
    SW_EXPECT_EQUAL( 12.0f, test::ReflectedFieldRead::read<float32>( *pIn, "_preloadDistance" ) );

    SW_REQUIRE_TRUE( fixture._worlds.connectSeamlessLink( hashed_string( "walk_in" ), *pOut ) );
    SW_EXPECT_FALSE( pOut->isWorldLink() );
    SW_EXPECT_TRUE( pOut->hasExit() );
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<string>( *pOut, "_worldName" ).empty() );

    SW_EXPECT_FALSE( fixture._worlds.crossSeamless( hashed_string( "walk_in" ), *pIn, *pInside ) ); // 플래그가 꺼져 있다
    SW_EXPECT_LOG( "WorldSubsystem.TravelInvalid" );
    SW_EXPECT_FALSE( fixture._worlds.connectSeamlessLink( hashed_string( "to_cave" ), *pIn ) ); // 로딩 화면으로 가는 전환이다
    fixture.shutdown();
}

SW_TEST_FILE_END()

#include "TestWorldSubsystem.cpp.gen.inl"
