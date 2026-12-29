#include "pch.h"

#include "Core/Base/expected.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackendTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAutosave )
using namespace sw;

namespace
{
    /** @struct AutosaveControllerTestAccess @brief `AutosaveController` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutosaveControllerTestAccess
    {
        static constexpr const utf8* kIsBlocked = "isBlocked";
        static constexpr const utf8* kFindLatestSlot = "findLatestSlot";
        static constexpr const utf8* kIsRestoring = "isRestoring";
        static constexpr const utf8* kIsScanning = "isScanning";

        static bool                      isBlocked( const AutosaveController& self ) { return test::ReflectedMethod<bool()>::call( self, kIsBlocked ); }
        static const AutosaveSlotRecord* findLatestSlot( const AutosaveController& self, optional<AutosaveTrigger> trigger = nullopt ) { return test::ReflectedMethod<const AutosaveSlotRecord*( optional<AutosaveTrigger> )>::call( self, kFindLatestSlot, std::move( trigger ) ); }
        static bool                      isRestoring( const AutosaveController& self ) { return test::ReflectedMethod<bool()>::call( self, kIsRestoring ); }
        static bool                      isScanning( const AutosaveController& self ) { return test::ReflectedMethod<bool()>::call( self, kIsScanning ); }
    };
} // namespace

// AutosaveTest — 자동 저장 정책(순환 슬롯 · 요청 합치기 · 최소 간격 · 막기 문 · 종료 · 체크포인트 되돌리기 · 깨진 복원). 슬롯은 메모리 로컬 저장소에 쓴다(nogpu, 디스크 없음).

namespace
{
    /**
     * @brief 상태 만들기 · 되살리기를 흉내 냅니다. 저장마다 번호를 붙인 바이트를 만들고, 되살리기는 받은 바이트를 적어 둡니다.
     * @details 게임 인스턴스처럼 세이브 막기 문을 들고, `_bBreakRestore` 면 되살리기가 "씬을 비운 뒤 졌다" 로 막기를 건다(`GameInstance::readStateEnvelope`). 성공한 되살리기가 푼다.
     */
    struct FakeGame
    {
        sw::vector<sw::string>                           _listSavedState{};
        sw::string                                       _loadedState{};
        sw::SaveBlockList                                     _saveBlockList{};
        sw::Subscription                                 _brokenRestoreBlock{};
        sw::vector<uint8>                                _deferredBytes{};
        sw::Subscription                                 _readRequest{};
        float64                                          _playTime{ 0.0 };
        sw::AutosaveController::RestoreCompletedFunction _deferredCompleted{};
        uint8                                            _bBreakRestore : 1;
        uint8                                            _bDeferRestore : 1;

        FakeGame()
            : _bBreakRestore{ SW_FALSE }
            , _bDeferRestore{ SW_FALSE }
        {
        }

        sw::AutosaveController::SaveDelegate makeSave()
        {
            return SW_DELEGATE_LAMBDA( sw::AutosaveController::SaveDelegate, [this]( sw::vector<uint8>& outBytes, float64& outPlayTime )
            {
                outPlayTime = _playTime;
                sw::StringBuilder<sw::constant::buffer::kMax256> stateBuilder;
                stateBuilder.appendFormat( "state%#", _listSavedState.size() );
                const sw::string state{ stateBuilder.view() };
                _listSavedState.push_back( state );
                outBytes.assign( state.begin(), state.end() );
                return true;
            } );
        }
        /** @brief 게임처럼 슬롯을 읽어 적용하고 완료를 알린다. `_bDeferRestore` 면 씬을 옮기는 게임처럼 바이트를 들고 있다가 `finishDeferredRestore` 가 적용하고 알린다. */
        sw::AutosaveController::LoadDelegate makeLoad( sw::LocalStoreSubsystem& store )
        {
            return SW_DELEGATE_LAMBDA( sw::AutosaveController::LoadDelegate, [this, &store]( const sw::string& slot, const sw::AutosaveController::RestoreCompletedFunction& onCompleted )
            {
                _deferredCompleted = onCompleted;
                _readRequest       = store.submitRead( slot, sw::LocalStoreSubsystem::kGameSaveSeal, SW_DELEGATE_METHOD( sw::LocalStoreSubsystem::CompletionFunction, &FakeGame::onSlotRead, this ) );
                return true;
            } );
        }
        void onSlotRead( const sw::LocalStoreCompletion& completion )
        {
            _deferredBytes = completion._bytes;
            if ( _bDeferRestore == SW_FALSE )
                finishDeferredRestore( completion._result == sw::LocalStoreResult::Ok );
        }
        bool apply( const sw::vector<uint8>& bytes )
        {
            if ( _bBreakRestore == SW_TRUE )
            {
                _brokenRestoreBlock = _saveBlockList.block( sw::hashed_string( "restore.broken" ) );
                return false;
            }
            _brokenRestoreBlock.reset();
            _loadedState.assign( bytes.begin(), bytes.end() );
            return true;
        }
        /** @brief 들고 있던 되살리기를 적용하고(씬이 섰다) 완료를 알립니다. @p bSceneOpened 가 false 면 씬이 열리지 않은 실패다. */
        void finishDeferredRestore( bool bSceneOpened )
        {
            const sw::AutosaveController::RestoreCompletedFunction onCompleted = _deferredCompleted;
            _deferredCompleted                                                 = sw::AutosaveController::RestoreCompletedFunction{};
            onCompleted( bSceneOpened && apply( _deferredBytes ) );
        }
    };

    /** @brief 메모리 데이터 위의 게임 로컬 저장소입니다. 같은 데이터에 새로 만들면 "다시 켠 게임" 이다. */
    sw::unique_ptr<sw::LocalStoreSubsystem> makeStore( sw::MemoryLocalStoreBackend& database )
    {
        return sw::make_unique<sw::LocalStoreSubsystem>( sw::make_unique<sw::test::ImmediateLocalStore>( &database, sw::LocalSealContext{} ) );
    }

    sw::AutosaveRules makeSettings()
    {
        sw::AutosaveRules settings;
        settings._interval  = sw::Duration::zero();
        settings._slotCount = 3;
        return settings;
    }

    /** @brief 관리자 프레임 하나와 저장소 완료 넘기기 하나 - 게임 인스턴스의 프레임 순서(관리자는 게임 프레임, 저장소는 그 앞)를 흉내 낸다. */
    void step( sw::AutosaveController& manager, sw::LocalStoreSubsystem& store, float32 deltaTime )
    {
        manager.update( sw::GameSeconds{ deltaTime } );
        store.update();
    }
} // namespace

/** @brief [AutosaveTest] 슬롯은 찍을 때의 플레이 시간을 들고, 되돌리면 앞 진행의 체크포인트 · 요청을 잊는다 — 되돌린 뒤 같은 체크포인트에 닿으면 다시 저장한다 */
SW_TEST_CASE( AutosaveTest, RestoredProgressForgetsThePreviousRun )
{
    sw::MemoryLocalStoreBackend                   database;
    FakeGame                                      game;
    const sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    sw::AutosaveController                        manager;
    SW_REQUIRE_TRUE( manager.initialize( makeSettings(), *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    step( manager, *store, 0.0f );
    game._playTime = 100.0;
    SW_REQUIRE_TRUE( manager.saveNow( sw::AutosaveTrigger::Manual ) );
    step( manager, *store, 0.0f );
    SW_REQUIRE_TRUE( AutosaveControllerTestAccess::findLatestSlot( manager ) != nullptr );
    SW_EXPECT_NEAR( 100.0, AutosaveControllerTestAccess::findLatestSlot( manager )->_playTime, 1.0e-9 );

    manager.reachCheckpoint( sw::hashed_string( "Gate" ) );
    SW_REQUIRE_TRUE( manager.restoreLatest() );
    manager.update( sw::GameSeconds{ 60.0f } ); // 되돌리는 중에는 쌓인 요청을 저장하지 않는다(버릴 진행이다)
    SW_EXPECT_EQUAL( size_t{ 1 }, game._listSavedState.size() );
    store->update();
    SW_REQUIRE_FALSE( AutosaveControllerTestAccess::isRestoring( manager ) );
    SW_EXPECT_TRUE( manager.getLastCheckpointID().empty() );
    SW_EXPECT_FALSE( manager.hasPendingRequest() );
    manager.reachCheckpoint( sw::hashed_string( "Gate" ) );
    SW_EXPECT_TRUE( manager.hasPendingRequest() );
    manager.beginNewGame();
    SW_EXPECT_FALSE( manager.hasPendingRequest() );
}

/** @brief [AutosaveTest] 이미 찍은 바이트를 맡기면 저장 델리게이트를 부르지 않고 그 바이트와 플레이 시간을 슬롯에 쓰며, 앞 저장이 끝나기 전에는 맡지 않는다 */
SW_TEST_CASE( AutosaveTest, SaveCapturedWritesGivenBytesWithoutCapturing )
{
    sw::MemoryLocalStoreBackend                   database;
    FakeGame                                      game;
    const sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    sw::AutosaveController                        manager;
    SW_REQUIRE_TRUE( manager.initialize( makeSettings(), *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    step( manager, *store, 0.0f );

    const sw::string captured{ "captured" };
    SW_REQUIRE_TRUE( manager.saveCaptured( sw::AutosaveTrigger::AreaChanged, sw::hashed_string{}, sw::SaveEnvelope{ sw::vector<uint8>( captured.begin(), captured.end() ), 42.0 } ) );
    SW_EXPECT_FALSE( manager.saveCaptured( sw::AutosaveTrigger::AreaChanged, sw::hashed_string{}, sw::SaveEnvelope{ sw::vector<uint8>( captured.begin(), captured.end() ), 43.0 } ) );
    SW_EXPECT_FALSE( manager.saveNow( sw::AutosaveTrigger::Manual ) );
    store->update();
    SW_EXPECT_TRUE( game._listSavedState.empty() ); // 델리게이트로 다시 찍지 않았다
    SW_REQUIRE_EQUAL( 1u, manager.getSaveCount() );
    SW_REQUIRE_TRUE( AutosaveControllerTestAccess::findLatestSlot( manager ) != nullptr );
    SW_EXPECT_NEAR( 42.0, AutosaveControllerTestAccess::findLatestSlot( manager )->_playTime, 1.0e-9 );
    SW_EXPECT_TRUE( AutosaveControllerTestAccess::findLatestSlot( manager )->_trigger == sw::AutosaveTrigger::AreaChanged );

    SW_REQUIRE_TRUE( manager.restoreLatest() );
    store->update();
    SW_EXPECT_EQUAL( captured, game._loadedState ); // 맡긴 바이트가 그대로 돌아온다
}

/**
 * @brief [AutosaveTest] 새 저장은 가장 새 슬롯의 다음에 쓰고(가장 새 것을 건드리지 않는다), 다시 시작한 관리자는 저장소의 슬롯 기록에서 순번과 슬롯을 잇는다
 */
SW_TEST_CASE( AutosaveTest, RotatesSlotsAndContinuesAcrossRuns )
{
    const sw::AutosaveRules     settings = makeSettings();
    sw::MemoryLocalStoreBackend database;
    FakeGame                    game;
    {
        sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
        sw::AutosaveController                  manager;
        SW_REQUIRE_TRUE( manager.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
        manager.update( sw::GameSeconds{ 0.0f } ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
        SW_EXPECT_TRUE( AutosaveControllerTestAccess::isScanning( manager ) );
        store->update();
        SW_REQUIRE_FALSE( AutosaveControllerTestAccess::isScanning( manager ) );
        for ( int32 saveIndex = 0; saveIndex < 4; ++saveIndex )
        {
            SW_REQUIRE_TRUE( manager.saveNow( sw::AutosaveTrigger::Manual ) );
            SW_EXPECT_FALSE( manager.saveNow( sw::AutosaveTrigger::Manual ) ); // 앞 저장이 끝나기 전에는 맡지 않는다
            store->update();
        }
        SW_REQUIRE_EQUAL( 4u, manager.getSaveCount() );
        SW_REQUIRE_TRUE( AutosaveControllerTestAccess::findLatestSlot( manager ) != nullptr );
        SW_EXPECT_EQUAL( settings.makeSlotName( 0 ), AutosaveControllerTestAccess::findLatestSlot( manager )->_slotName ); // 0, 1, 2 다음은 다시 0
        SW_EXPECT_EQUAL( uint64( 4 ), AutosaveControllerTestAccess::findLatestSlot( manager )->_sequence );
    }

    sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    sw::AutosaveController                  next;
    SW_REQUIRE_TRUE( next.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    next.update( sw::GameSeconds{ 0.0f } ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
    store->update();
    SW_REQUIRE_TRUE( AutosaveControllerTestAccess::findLatestSlot( next ) != nullptr );
    SW_EXPECT_EQUAL( uint64( 4 ), AutosaveControllerTestAccess::findLatestSlot( next )->_sequence );
    SW_REQUIRE_TRUE( next.saveNow( sw::AutosaveTrigger::Manual ) );
    store->update();
    SW_EXPECT_EQUAL( settings.makeSlotName( 1 ), AutosaveControllerTestAccess::findLatestSlot( next )->_slotName );
    SW_EXPECT_EQUAL( uint64( 5 ), AutosaveControllerTestAccess::findLatestSlot( next )->_sequence );

    SW_REQUIRE_TRUE( next.restoreLatest() );
    store->update();
    SW_EXPECT_EQUAL( game._listSavedState.back(), game._loadedState ); // 슬롯 바이트가 그대로 돌아온다
}

/**
 * @brief [AutosaveTest] 한 프레임의 요청은 하나로 합쳐 더 중요한 까닭으로 남고, 최소 간격 안의 요청은 버리지 않고 기다렸다 저장한다. 막기 문이 막힌 동안은 기다리고 종료도 쓰지 않는다
 */
SW_TEST_CASE( AutosaveTest, MergesWaitsAndBlocks )
{
    sw::AutosaveRules settings = makeSettings();
    settings._minimumGap       = sw::Duration::fromSeconds( 30 );
    sw::MemoryLocalStoreBackend             database;
    sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    FakeGame                                game;
    sw::AutosaveController                  manager;
    SW_REQUIRE_TRUE( manager.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    manager.update( sw::GameSeconds{ 0.0f } ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
    store->update();

    manager.requestSave( sw::AutosaveTrigger::AreaChanged, sw::hashed_string( "forest" ) );
    manager.reachCheckpoint( sw::hashed_string( "gate" ) );
    step( manager, *store, 0.1f );
    SW_REQUIRE_EQUAL( 1u, manager.getSaveCount() );
    SW_EXPECT_TRUE( AutosaveControllerTestAccess::findLatestSlot( manager )->_trigger == sw::AutosaveTrigger::Checkpoint );
    SW_EXPECT_EQUAL( sw::hashed_string( "gate" ), AutosaveControllerTestAccess::findLatestSlot( manager )->_label );

    manager.requestSave( sw::AutosaveTrigger::AreaChanged, sw::hashed_string( "cave" ) );
    step( manager, *store, 10.0f );
    SW_EXPECT_EQUAL( 1u, manager.getSaveCount() ); // 최소 간격 안 — 기다린다
    SW_EXPECT_TRUE( manager.hasPendingRequest() );
    step( manager, *store, 25.0f );
    SW_EXPECT_EQUAL( 2u, manager.getSaveCount() );

    sw::Subscription cinematicBlock = game._saveBlockList.block( sw::hashed_string( "cinematic" ) );
    manager.requestSave( sw::AutosaveTrigger::BeforeBoss, sw::hashed_string( "dragon" ) );
    step( manager, *store, 60.0f );
    SW_EXPECT_EQUAL( 2u, manager.getSaveCount() );
    SW_EXPECT_FALSE( manager.notifyQuit() ); // 종료는 기다릴 수 없어 막힌 동안은 쓰지 않는다 — 마지막 좋은 슬롯이 남는다
    store->update();
    SW_EXPECT_EQUAL( 2u, manager.getSaveCount() );
    SW_EXPECT_TRUE( manager.hasPendingRequest() );
    cinematicBlock.reset(); // 범위형 막기 — 구독을 놓으면 풀린다
    step( manager, *store, 0.1f );
    SW_EXPECT_EQUAL( 3u, manager.getSaveCount() ); // 기다린 요청이 저장됐다
    SW_EXPECT_TRUE( AutosaveControllerTestAccess::findLatestSlot( manager )->_trigger == sw::AutosaveTrigger::BeforeBoss );
}

/** @brief [AutosaveTest] 정책 데이터의 listSkippedTrigger 에 적은 까닭만 저장하지 않고, 없는 까닭 이름은 읽기 실패다 */
SW_TEST_CASE( AutosaveTest, SkipsOnlyListedTriggers )
{
    sw::AutosaveRules settings;
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( R"(<Autosave interval="0" listSkippedTrigger="AreaChanged,Quit"/>)", "AutosaveTest" ) );
    sw::MemoryLocalStoreBackend                   database;
    const sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    FakeGame                                      game;
    sw::AutosaveController                        manager;
    SW_REQUIRE_TRUE( manager.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    step( manager, *store, 0.0f );

    manager.requestSave( sw::AutosaveTrigger::AreaChanged );
    SW_EXPECT_FALSE( manager.hasPendingRequest() );
    SW_EXPECT_FALSE( manager.notifyQuit() );
    manager.requestSave( sw::AutosaveTrigger::BeforeBoss );
    SW_EXPECT_TRUE( manager.hasPendingRequest() );

    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( R"(<Autosave listSkippedTrigger="NoSuchTrigger"/>)", "AutosaveTest" ) );
}

/**
 * @brief [AutosaveTest] 체크포인트 되돌리기는 가장 새 체크포인트 슬롯을 불러오고, 되돌린 체크포인트에 다시 서도 저장하지 않는다
 */
SW_TEST_CASE( AutosaveTest, RestoresTheLatestCheckpoint )
{
    sw::AutosaveRules settings = makeSettings();
    settings._minimumGap       = sw::Duration::zero();
    sw::MemoryLocalStoreBackend             database;
    sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    FakeGame                                game;
    sw::AutosaveController                  manager;
    SW_REQUIRE_TRUE( manager.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    manager.update( sw::GameSeconds{ 0.0f } ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
    store->update();

    manager.reachCheckpoint( sw::hashed_string( "gate" ) );
    step( manager, *store, 1.0f );
    const sw::string checkpointState = game._listSavedState.back();
    manager.requestSave( sw::AutosaveTrigger::AreaChanged, sw::hashed_string( "cave" ) );
    step( manager, *store, 1.0f );
    SW_REQUIRE_EQUAL( 2u, manager.getSaveCount() );

    SW_REQUIRE_TRUE( manager.restoreCheckpoint() );
    store->update();
    SW_EXPECT_EQUAL( checkpointState, game._loadedState );
    manager.reachCheckpoint( sw::hashed_string( "gate" ) );
    step( manager, *store, 1.0f );
    SW_EXPECT_EQUAL( 2u, manager.getSaveCount() );

    SW_REQUIRE_TRUE( manager.restoreLatest() );
    store->update();
    SW_EXPECT_EQUAL( game._listSavedState.back(), game._loadedState );
}

/**
 * @brief [AutosaveTest] 상태 슬롯 쓰기가 실패하면 저장 수는 그대로이고, 그 칸의 기록을 지워 다시 켠 관리자가 옛 상태를 새 순번으로 보지 않는다
 */
SW_TEST_CASE( AutosaveTest, FailedWriteLeavesNoStaleSlotInfo )
{
    SW_EXPECT_LOG( "Autosave.WriteFailed" );

    const sw::AutosaveRules     settings = makeSettings();
    sw::MemoryLocalStoreBackend database;
    FakeGame                    game;
    {
        sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
        sw::AutosaveController                  manager;
        SW_REQUIRE_TRUE( manager.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
        manager.update( sw::GameSeconds{ 0.0f } ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
        store->update();
        sw::MemoryLocalStoreBackendTestAccess::failNextWrite( database ); // 상태 슬롯 쓰기가 도중에 꺼진다
        SW_REQUIRE_TRUE( manager.saveNow( sw::AutosaveTrigger::Manual ) );
        store->update();
        store->update(); // 지우기 완료
        SW_EXPECT_EQUAL( 0u, manager.getSaveCount() );
        SW_EXPECT_TRUE( AutosaveControllerTestAccess::findLatestSlot( manager ) == nullptr );
    }
    sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    sw::AutosaveController                  next;
    SW_REQUIRE_TRUE( next.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    next.update( sw::GameSeconds{ 0.0f } ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
    store->update();
    SW_EXPECT_TRUE( AutosaveControllerTestAccess::findLatestSlot( next ) == nullptr );
}

/**
 * @brief [AutosaveTest] 씬을 비운 뒤 진 복원은 세이브 막기를 들고, 그동안 간격 · 직접 · 종료 저장이 슬롯을 덮지 않는다. 다음 성공한 복원이 막기를 풀면 기다린 요청이 저장된다
 * @details 감사 P0-6 — 예전에는 실패를 경고만 하고 간격 저장이 깨진 씬을 순환 슬롯 모두에 썼다.
 */
SW_TEST_CASE( AutosaveTest, FailedRestoreBlocksSaving )
{
    sw::AutosaveRules settings = makeSettings();
    settings._interval         = sw::Duration::fromSeconds( 10 );
    settings._minimumGap       = sw::Duration::zero();
    sw::MemoryLocalStoreBackend             database;
    sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    FakeGame                                game;
    sw::AutosaveController                  manager;
    SW_REQUIRE_TRUE( manager.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    manager.update( sw::GameSeconds{ 0.0f } ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
    store->update();
    SW_REQUIRE_TRUE( manager.saveNow( sw::AutosaveTrigger::Manual ) );
    store->update();
    SW_REQUIRE_EQUAL( 1u, manager.getSaveCount() );

    game._bBreakRestore = SW_TRUE;
    SW_EXPECT_LOG( "Autosave.AutosaveSlotReadBut" );
    SW_REQUIRE_TRUE( manager.restoreLatest() );
    store->update();
    SW_REQUIRE_TRUE( AutosaveControllerTestAccess::isBlocked( manager ) );

    step( manager, *store, 15.0f ); // 간격이 지났다 — 요청은 기다린다
    SW_EXPECT_EQUAL( 1u, manager.getSaveCount() );
    SW_EXPECT_TRUE( manager.hasPendingRequest() );
    SW_EXPECT_FALSE( manager.saveNow( sw::AutosaveTrigger::Manual ) );
    SW_EXPECT_FALSE( manager.notifyQuit() );
    store->update();
    SW_EXPECT_EQUAL( 1u, manager.getSaveCount() );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( game._listSavedState.size() ) ); // 상태를 찍지도 않았다

    game._bBreakRestore = SW_FALSE;
    SW_REQUIRE_TRUE( manager.restoreLatest() );
    store->update();
    SW_EXPECT_FALSE( AutosaveControllerTestAccess::isBlocked( manager ) );
    step( manager, *store, 0.1f );
    SW_EXPECT_EQUAL( 1u, manager.getSaveCount() ); // 막힌 동안 쌓인 요청은 버린 진행의 것이다
    step( manager, *store, 15.0f );
    SW_EXPECT_EQUAL( 2u, manager.getSaveCount() );
}

/**
 * @brief [AutosaveTest] 게임이 씬을 옮긴 뒤 적용하는 체크포인트 되돌리기(감사 G-7): 완료 전에는 체크포인트를 지난 것으로 두지 않고 다음 되돌리기를 받지 않는다.
 *        완료가 성공이면 그 체크포인트에 다시 서도 저장하지 않고, 씬이 열리지 않은 실패면 표시하지 않는다
 */
SW_TEST_CASE( AutosaveTest, DeferredRestoreMarksCheckpointOnCompletion )
{
    sw::AutosaveRules settings = makeSettings();
    settings._minimumGap       = sw::Duration::zero();
    sw::MemoryLocalStoreBackend             database;
    sw::unique_ptr<sw::LocalStoreSubsystem> store = makeStore( database );
    FakeGame                                game;
    sw::AutosaveController                  manager;
    SW_REQUIRE_TRUE( manager.initialize( settings, *store, game._saveBlockList, game.makeSave(), game.makeLoad( *store ) ) );
    manager.update( sw::GameSeconds{ 0.0f } ); // 첫 프레임이 슬롯 기록 읽기를 맡긴다
    store->update();
    manager.reachCheckpoint( sw::hashed_string( "gate" ) );
    step( manager, *store, 1.0f );
    const sw::string checkpointState = game._listSavedState.back();
    manager.requestSave( sw::AutosaveTrigger::AreaChanged, sw::hashed_string( "cave" ) );
    step( manager, *store, 1.0f );
    SW_REQUIRE_EQUAL( 2u, manager.getSaveCount() );
    manager.reachCheckpoint( sw::hashed_string( "bridge" ) ); // 아직 저장 전 — 요청만 쌓였다(가장 새 체크포인트 슬롯은 gate 다)
    SW_REQUIRE_TRUE( manager.hasPendingRequest() );

    // 씬을 옮기는 중 — 바이트는 받았지만 적용 전이다
    game._bDeferRestore = SW_TRUE;
    SW_REQUIRE_TRUE( manager.restoreCheckpoint() );
    store->update();
    SW_REQUIRE_TRUE( AutosaveControllerTestAccess::isRestoring( manager ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "bridge" ), manager.getLastCheckpointID() );
    SW_EXPECT_FALSE( manager.restoreLatest() ); // 앞 되돌리기가 끝나지 않았다

    // 씬이 열리지 않았다 — 실패, 체크포인트 표시 없음
    SW_EXPECT_LOG( "Autosave.AutosaveSlotReadBut" );
    game.finishDeferredRestore( false );
    SW_EXPECT_FALSE( AutosaveControllerTestAccess::isRestoring( manager ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "bridge" ), manager.getLastCheckpointID() );
    SW_EXPECT_TRUE( manager.hasPendingRequest() );
    SW_EXPECT_TRUE( game._loadedState.empty() );

    // 다시 — 이번에는 씬이 섰다: 적용 뒤 체크포인트를 지난 것으로 둔다
    SW_REQUIRE_TRUE( manager.restoreCheckpoint() );
    store->update();
    game.finishDeferredRestore( true );
    SW_EXPECT_FALSE( AutosaveControllerTestAccess::isRestoring( manager ) );
    SW_EXPECT_EQUAL( checkpointState, game._loadedState );
    SW_EXPECT_EQUAL( sw::hashed_string( "gate" ), manager.getLastCheckpointID() );
    SW_EXPECT_FALSE( manager.hasPendingRequest() ); // 되돌린 판 위에 쌓인 요청은 버린다
    manager.reachCheckpoint( sw::hashed_string( "gate" ) );
    step( manager, *store, 1.0f );
    SW_EXPECT_EQUAL( 2u, manager.getSaveCount() );
}

SW_TEST_FILE_END()
