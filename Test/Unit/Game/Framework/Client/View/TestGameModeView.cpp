// GameModeViewTest — 디렉터 뷰의 공통 몫(`GameModeViewComponent`): 열린 판에서만 갱신하고, 디렉터가 없으면 플레이가 시작될 때 오류다. HUD 뷰모델은 플레이가 끝나면 지워지고, 판의 결과 글은 베이스가 넣는다. 커서 점 답은 기록 · 재생된다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/GameModeTestComponent.h"

namespace sw
{
    /** @brief 갱신이 온 수와 그때의 라운드를 적는 뷰입니다. 갱신마다 HUD 뷰모델에 같은 한 줄을 적는다. */
    REFLECT( HideInMenu )
    struct GameModeViewTestComponent : public GameModeViewComponent
    {
        REFLECT_BODY();

        uint32 _updateCount;
        int32  _seenRound;
        uint32 _destroyCount;
        uint32 _rebuildCount;         ///< 디렉터의 판 번호가 바뀌어 모습을 다시 맞춘 수(`consumeViewRevision`)
        uint64 _hudSerialBeforeWrite; ///< 이번 갱신이 적기 전 HUD 뷰모델의 알림 번호(방금 만든 뷰모델이면 0)

        explicit GameModeViewTestComponent( GameObject& owner )
            : GameModeViewComponent( owner, GameModeViewBinding::of<&GameModeViewTestComponent::updateView>() )
            , _updateCount{ 0 }
            , _seenRound{ 0 }
            , _destroyCount{ 0 }
            , _rebuildCount{ 0 }
            , _hudSerialBeforeWrite{ 0 }
        {
        }

        void updateView( GameObjectManager& manager, GameModeTestComponent& gameMode )
        {
            (void)manager;
            ++_updateCount;
            if ( consumeViewRevision( gameMode ) )
                ++_rebuildCount;
            _seenRound            = gameMode._roundCount;
            RunHUDViewModel& hud  = ensureHUDViewModel<RunHUDViewModel>();
            _hudSerialBeforeWrite = hud.getChangeSerial();
            hud.setLines( string( "status" ), string{}, string{} );
        }

        bool isHoldingHUDViewModel() const { return hasHUDViewModel(); }
        void setSpawnBudgetForTest( const FrameTimeBudget& budget ) { getSpawnBudget() = budget; }
        bool resizeForTest( GameObjectManager& manager, PrefabPool& pool, size_t count, vector<GameObjectHandle>& inoutListView ) { return resizePooledViews( manager, pool, count, "Shot", inoutListView ); }

    protected:
        void destroyViews( GameObjectManager& manager ) override
        {
            (void)manager;
            ++_destroyCount;
        }
    };

    /** @brief 결과 칸을 든 뷰모델만 만드는 판 디렉터의 뷰입니다. 결과를 넣는 줄은 적지 않는다 — 베이스가 넣는다. */
    REFLECT( HideInMenu )
    struct MatchResultViewTestComponent : public GameModeViewComponent
    {
        REFLECT_BODY();

        const MatchHUDViewModel* _pShownHUD; ///< 이번 플레이의 뷰모델(베이스가 소유한다)

        explicit MatchResultViewTestComponent( GameObject& owner )
            : GameModeViewComponent( owner, GameModeViewBinding::of<&MatchResultViewTestComponent::updateView>() )
            , _pShownHUD{ nullptr }
        {
        }

        void updateView( GameObjectManager& manager, MatchGameModeTestComponent& gameMode )
        {
            (void)manager;
            (void)gameMode;
            _pShownHUD = &ensureHUDViewModel<MatchHUDViewModel>();
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGameModeView )

using namespace sw;

namespace
{
    /** @brief 디렉터 하나를 연 세계입니다. 세계마다 오브젝트 이름이 같아 상태 해시를 견줄 수 있다. */
    struct CursorCommandWorld
    {
        GameObjectManager      _manager;
        GameModeTestComponent* _pGameMode;

        CursorCommandWorld()
            : _manager{}
            , _pGameMode{ _manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeTestComponent>() }
        {
            _manager.beginPlay();
        }
        ~CursorCommandWorld() { _manager.endPlay(); }

        /** @brief 커서 뷰(RTS · 도시 건설)와 같은 꼴로, 놓기가 발동하면 커서 점의 칸을 디렉터 상태에 적습니다. 카메라는 넘기지 않는다(재생은 카메라 · 장치를 보지 않는다). */
        void step( const GameModeInput& input )
        {
            float3     point{};
            const bool bPlace = input.wasActionTriggered( hashed_string( "Place" ) );
            if ( input.tryGetCursorPoint( nullptr, point ) && bPlace )
                _pGameMode->_listScore.push_back( static_cast<int32>( MathUtil::floor( point._x ) ) * 1000 + static_cast<int32>( MathUtil::floor( point._z ) ) );
            _manager.update( GameSeconds{ 1.0f / 60.0f } );
        }
    };
} // namespace

/** @brief [GameModeViewTest] 같은 오브젝트의 디렉터가 열린 동안에만 갱신이 오고 그 디렉터를 받는다 */
SW_TEST_CASE( GameModeViewTest, UpdatesOnlyWhileTheGameIsOpen )
{
    GameObjectManager                manager;
    GameObject*                      pObject = manager.createGameObject( hashed_string( "Director" ) );
    const GameModeTestComponent*     pGame   = pObject->addComponent<GameModeTestComponent>();
    const GameModeViewTestComponent* pView   = pObject->addComponent<GameModeViewTestComponent>();
    SW_REQUIRE_TRUE( pGame != nullptr && pView != nullptr );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pView->_updateCount );
    SW_EXPECT_EQUAL( pGame->_roundCount, pView->_seenRound );
    manager.endPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, pView->_updateCount );
}

/**
 * @brief [GameModeViewTest] 뷰는 디렉터의 판 번호가 바뀐 갱신에만 모습을 다시 맞춘다 — 첫 갱신, 디렉터가 알린 뒤, 다음 플레이의 첫 갱신
 * @details 변이: `onEndPlay` 의 `invalidateViewRevision` 을 지워도 새 판이 번호를 올려 마지막 단언은 통과한다. `consumeViewRevision` 이 번호를 적지 않으면 둘째 단언이 진다.
 */
SW_TEST_CASE( GameModeViewTest, RebuildsOnlyWhenTheViewRevisionChanges )
{
    constexpr GameSeconds            kFrame{ 1.0f / 60.0f };
    GameObjectManager                manager;
    GameObject*                      pObject = manager.createGameObject( hashed_string( "Director" ) );
    GameModeTestComponent*           pGame   = pObject->addComponent<GameModeTestComponent>();
    const GameModeViewTestComponent* pView   = pObject->addComponent<GameModeViewTestComponent>();
    SW_REQUIRE_TRUE( pGame != nullptr && pView != nullptr );
    manager.beginPlay();
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 1u, pView->_rebuildCount ); // 연 판의 첫 갱신
    manager.update( kFrame );
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 1u, pView->_rebuildCount ); // 판이 그대로면 다시 맞추지 않는다
    pGame->markViewChangedForTest();
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 2u, pView->_rebuildCount );
    manager.endPlay();
    manager.beginPlay();
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 3u, pView->_rebuildCount ); // 걷은 모습은 다음 플레이가 다시 맞춘다
    manager.endPlay();
}

/**
 * @brief [GameModeViewTest] 플레이가 끝나면 걷기(`destroyViews`)가 한 번 온다. 다시 끝내거나 오브젝트를 지워도 두 번 걷지 않는다.
 * @details 뷰의 끝내기 정리는 이 한 곳으로만 온다(`onEndPlay` 는 final). 파생이 `onEndPlay` 를 따로 재정의하던 때는 걷는 자리가 뷰마다 갈렸다.
 */
SW_TEST_CASE( GameModeViewTest, DestroyViewsRunsOnceWhenPlayEnds )
{
    GameObjectManager                manager;
    GameObject*                      pObject = manager.createGameObject( hashed_string( "Director" ) );
    const GameModeTestComponent*     pGame   = pObject->addComponent<GameModeTestComponent>(); // 디렉터를 먼저 붙인다(뷰가 붙을 때 찾는다)
    const GameModeViewTestComponent* pView   = pObject->addComponent<GameModeViewTestComponent>();
    SW_REQUIRE_TRUE( pGame != nullptr && pView != nullptr );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 0u, pView->_destroyCount );
    manager.endPlay();
    SW_EXPECT_EQUAL( 1u, pView->_destroyCount );
    manager.endPlay();
    SW_EXPECT_EQUAL( 1u, pView->_destroyCount );
}

/**
 * @brief [GameModeViewTest] 플레이가 끝나면 베이스가 HUD 뷰모델을 지우고, 같은 뷰가 다시 플레이하면 새 뷰모델로 시작한다
 * @details 뷰모델은 베이스가 소유한다(`ensureHUDViewModel<T>()`). 파생이 `destroyViews` 에서 손으로 지우던 때는 지우지 않는 뷰가 앞 플레이의 값을 든 뷰모델을 다음 플레이의 HUD 에 다시 걸었다.
 */
SW_TEST_CASE( GameModeViewTest, EndPlayDestroysTheHUDViewModel )
{
    GameObjectManager                manager;
    GameObject*                      pObject = manager.createGameObject( hashed_string( "Director" ) );
    const GameModeTestComponent*     pGame   = pObject->addComponent<GameModeTestComponent>();
    const GameModeViewTestComponent* pView   = pObject->addComponent<GameModeViewTestComponent>();
    SW_REQUIRE_TRUE( pGame != nullptr && pView != nullptr );
    manager.beginPlay();
    SW_EXPECT_FALSE( pView->isHoldingHUDViewModel() ); // 첫 갱신이 만든다
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( pView->isHoldingHUDViewModel() );
    SW_EXPECT_EQUAL( uint64{ 0 }, pView->_hudSerialBeforeWrite );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( pView->_hudSerialBeforeWrite != 0 ); // 같은 플레이는 같은 뷰모델을 잇는다
    manager.endPlay();
    SW_EXPECT_FALSE( pView->isHoldingHUDViewModel() );

    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 3u, pView->_updateCount );
    SW_EXPECT_TRUE( pView->isHoldingHUDViewModel() );
    SW_EXPECT_EQUAL( uint64{ 0 }, pView->_hudSerialBeforeWrite ); // 앞 플레이의 값을 든 뷰모델이 아니다
    manager.endPlay();
}

/**
 * @brief [GameModeViewTest] 비김으로 끝난 판은 비김 글만 보인다 — 결과 칸을 든 뷰모델에는 베이스가 디렉터의 결과를 넣는다
 * @details 키트마다 이긴 글 · 진 글 칸만 두고 넣던 때는 비긴 판에 아무 글도 뜨지 않는 HUD 가 있었다. 변이: `updateOpenGame` 의 `setMatchResult` 줄을 지우면 비김 단언이 진다.
 *          칸 이름으로 남은 알림 번호도 본다 — `UIViewModel::set` 이 칸의 주소로 이름을 찾지 못하면 바인딩이 그 칸을 갱신하지 않는다.
 */
SW_TEST_CASE( GameModeViewTest, DrawnMatchShowsOnlyTheDrawText )
{
    constexpr GameSeconds               kFrame{ 1.0f / 60.0f };
    GameObjectManager                   manager;
    GameObject*                         pObject = manager.createGameObject( hashed_string( "Director" ) );
    MatchGameModeTestComponent*         pGame   = pObject->addComponent<MatchGameModeTestComponent>();
    const MatchResultViewTestComponent* pView   = pObject->addComponent<MatchResultViewTestComponent>();
    SW_REQUIRE_TRUE( pGame != nullptr && pView != nullptr );
    manager.beginPlay();
    manager.update( kFrame );
    SW_REQUIRE_NOT_NULL( pView->_pShownHUD );
    const MatchHUDViewModel& hud = *pView->_pShownHUD;
    SW_EXPECT_TRUE( hud._winVisibility == WidgetVisibility::Collapsed );
    SW_EXPECT_TRUE( hud._loseVisibility == WidgetVisibility::Collapsed );
    SW_EXPECT_TRUE( hud._drawVisibility == WidgetVisibility::Collapsed );
    SW_EXPECT_EQUAL( uint64{ 0 }, hud.getChangeSerial() ); // 도는 판은 알릴 것이 없다

    pGame->finishMatchForTest( MatchResult::Draw );
    manager.update( kFrame );
    SW_EXPECT_TRUE( hud._drawVisibility == UIViewModel::toHUDVisibility( true ) );
    SW_EXPECT_TRUE( hud._winVisibility == WidgetVisibility::Collapsed );
    SW_EXPECT_TRUE( hud._loseVisibility == WidgetVisibility::Collapsed );
    SW_EXPECT_TRUE( hud.findFieldChangeSerial( hashed_string( "_drawVisibility" ) ) != 0 );
    SW_EXPECT_EQUAL( uint64{ 0 }, hud.findFieldChangeSerial( hashed_string( "_winVisibility" ) ) ); // 그대로인 칸은 알리지 않는다
    const uint64 serial = hud.getChangeSerial();
    manager.update( kFrame );
    SW_EXPECT_EQUAL( serial, hud.getChangeSerial() ); // 같은 값은 다시 알리지 않는다
    manager.endPlay();
}

/**
 * @brief [GameModeViewTest] 결함: 풀에서 꺼내는 뷰가 모자란 모습을 한 프레임에 모두 새로 세웠다 — 새로 만드는 것만 스폰 예산을 묻고, 쉬는 것은 예산이 닳아도 바로 켠다
 * @details 세울 때마다 예산(1 ms)보다 긴 2 ms 가 흐르는 시계라 새로 세우기는 갱신마다 하나다. 변이: `resizePooledViews` 의 `tryStartSpawn` 줄을 지우면 첫 갱신이 셋을 모두 세운다.
 */
SW_TEST_CASE( GameModeViewTest, PooledViewsSpawnWithinTheBudgetAndReuseWithoutIt )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    ManualClock                              clock{ MonotonicMilliseconds{ 0 } };
    GameObjectManager                        manager;
    GameModeViewTestComponent*               pView = manager.createGameObject( hashed_string( "View" ) )->addComponent<GameModeViewTestComponent>();
    SW_REQUIRE_NOT_NULL( pView );
    PrefabPool pool{ string{}, 4, SpawnLifetime::Derived };
    pool.setSpawner( SW_DELEGATE_LAMBDA( PrefabPool::SpawnDelegate, [&clock]( GameObjectManager& target, const utf8* pName )
    {
        clock.advance( Duration::fromMilliseconds( 2 ) );
        return target.createGameObject( hashed_string( pName ) );
    } ) );
    const FrameTimeBudget    budget = FrameTimeBudget::fromMicroseconds( 1000, clock );
    vector<GameObjectHandle> listView;
    for ( size_t frame = 1; frame <= 3; ++frame )
    {
        pView->setSpawnBudgetForTest( budget );
        SW_EXPECT_EQUAL( frame == 3, pView->resizeForTest( manager, pool, 3, listView ) );
        SW_EXPECT_EQUAL( frame, listView.size() );
    }
    SW_EXPECT_TRUE( pView->resizeForTest( manager, pool, 1, listView ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listView.size() );
    SW_EXPECT_FALSE( pView->tryStartSpawn() ); // 마지막 프레임의 예산은 이미 닳았다
    SW_EXPECT_TRUE( pView->resizeForTest( manager, pool, 3, listView ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, listView.size() );
    SW_EXPECT_EQUAL( uint64{ 3 }, pool.getCreatedCount().get() );
}

/** @brief [GameModeViewTest] 디렉터가 없는 뷰는 플레이가 시작될 때 오류를 남기고 아무것도 하지 않는다 */
SW_TEST_CASE( GameModeViewTest, MissingGameModeIsAnErrorAtBeginPlay )
{
    GameObjectManager                manager;
    const GameModeViewTestComponent* pView = manager.createGameObject( hashed_string( "View" ) )->addComponent<GameModeViewTestComponent>();
    SW_REQUIRE_NOT_NULL( pView );
    SW_EXPECT_LOG( "GameMode.ViewWithoutGameMode" );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 0u, pView->_updateCount );
    manager.endPlay();
}

/**
 * @brief [GameModeViewTest] 커서 점으로 내린 명령을 의도에 적어 `ControlIntent::write` · `read` 를 거쳐 다시 내면 디렉터가 같은 상태 해시에 선다
 * @details 기록 쪽은 손으로 만든 의도를 답의 원천으로 쓴다(실제 장치 자리). 재생 쪽 `GameModeInput` 은 장치 없이 만들어 실제 마우스를 읽을 길이 없다.
 */
SW_TEST_CASE( GameModeViewTest, RecordedCursorCommandsReplayTheSameState )
{
    CursorCommandWorld recordedWorld;
    CursorCommandWorld replayedWorld;
    CursorCommandWorld idleWorld;
    SW_REQUIRE_TRUE( recordedWorld._pGameMode != nullptr && replayedWorld._pGameMode != nullptr && idleWorld._pGameMode != nullptr );

    for ( int32 tick = 0; tick < 8; ++tick )
    {
        ControlIntent source;
        source._cursorPoint = float3{ 12.75f + static_cast<float32>( tick ) * 1.3f, 0.0f, -4.2f + static_cast<float32>( tick ) * 0.7f };
        if ( tick % 3 == 1 )
            source.addTrigger( 0, 0.0f, 0.0f, ControlViewTick::makePresent() ); // 놓기(처음 읽은 발동 = 칸 0)

        ControlIntent recorded;
        recordedWorld.step( GameModeInput( source, recorded, nullptr, recordedWorld._manager, 0 ) );
        SW_REQUIRE_TRUE( recorded._cursorPoint.has_value() );

        BitWriter writer;
        SW_REQUIRE_TRUE( recorded.write( writer ) );
        BitReader     reader( writer.getBytes().data(), writer.getByteCount() );
        ControlIntent replayed;
        SW_REQUIRE_TRUE( replayed.read( reader ) );
        SW_EXPECT_TRUE( replayed == recorded ); // 커서 점은 비트 그대로 지난다

        ControlIntent answered;
        replayedWorld.step( GameModeInput( replayed, answered, nullptr, replayedWorld._manager, 0 ) );
        SW_EXPECT_TRUE( answered == recorded );

        const ControlIntent idle;
        ControlIntent       idleAnswered;
        idleWorld.step( GameModeInput( idle, idleAnswered, nullptr, idleWorld._manager, 0 ) );
        SW_EXPECT_FALSE( idleAnswered._cursorPoint.has_value() ); // 가리킨 땅이 없으면 커서도 없다
    }
    SW_EXPECT_EQUAL( size_t{ 3 }, recordedWorld._pGameMode->_listScore.size() - idleWorld._pGameMode->_listScore.size() );
    SW_EXPECT_TRUE( recordedWorld._pGameMode->_listScore == replayedWorld._pGameMode->_listScore );
    SW_EXPECT_EQUAL( ControlSystem::computeStateHash( recordedWorld._manager ), ControlSystem::computeStateHash( replayedWorld._manager ) );
    SW_EXPECT_TRUE( ControlSystem::computeStateHash( recordedWorld._manager ) != ControlSystem::computeStateHash( idleWorld._manager ) ); // 해시가 디렉터 상태를 덮는다
}

/** @brief [GameModeViewTest] 사용자가 장치를 쥐었는지는 누름 액션과 칸이 갈려 의도에 적히고, 파일을 거친 재생이 같은 답을 낸다 */
SW_TEST_CASE( GameModeViewTest, UserPresenceIsRecordedNextToTheHeldActions )
{
    CursorCommandWorld  world;
    const hashed_string use( "Use" );
    for ( const bool bPresent : { true, false } )
    {
        ControlIntent source;
        source.setButton( 0, bPresent ); // 처음 읽은 누름 = 칸 0
        source.setButton( 1, bPresent == false );
        ControlIntent       recorded;
        const GameModeInput input( source, recorded, nullptr, world._manager, 1 );
        SW_EXPECT_EQUAL( bPresent, input.isUserPresent() );
        SW_EXPECT_EQUAL( bPresent == false, input.isActionDown( use ) );
        SW_EXPECT_EQUAL( bPresent, input.isUserPresent() ); // 다시 물어도 같은 칸이다

        BitWriter writer;
        SW_REQUIRE_TRUE( recorded.write( writer ) );
        BitReader     reader( writer.getBytes().data(), writer.getByteCount() );
        ControlIntent replayed;
        SW_REQUIRE_TRUE( replayed.read( reader ) );
        ControlIntent       answered;
        const GameModeInput playback( replayed, answered, nullptr, world._manager, 1 );
        SW_EXPECT_EQUAL( bPresent, playback.isUserPresent() );
        SW_EXPECT_EQUAL( bPresent == false, playback.isActionDown( use ) );
    }
}

/** @brief [GameModeViewTest] 발동 액션이 누름 비트 수(32)보다 많아도(RTS 45) 칸을 받고, 그 칸의 발동이 파일을 거쳐 같은 답을 낸다 */
SW_TEST_CASE( GameModeViewTest, MoreEventActionsThanButtonBitsKeepTheirSlots )
{
    static constexpr int32 kActionCount  = 45;
    static constexpr int32 kPressedIndex = 40;
    CursorCommandWorld     world;

    ControlIntent source;
    SW_REQUIRE_TRUE( source.addTrigger( kPressedIndex, 0.0f, 0.0f, ControlViewTick::makePresent() ) );
    ControlIntent recorded;
    {
        const GameModeInput input( source, recorded, nullptr, world._manager, 0 );
        for ( int32 actionIndex = 0; actionIndex < kActionCount; ++actionIndex )
        {
            fixed_string<32> name;
            formatstring( name, "Action%#", actionIndex );
            SW_EXPECT_EQUAL( actionIndex == kPressedIndex, input.wasActionTriggered( hashed_string( name.c_str() ) ) );
        }
    }

    BitWriter writer;
    SW_REQUIRE_TRUE( recorded.write( writer ) );
    BitReader     reader( writer.getBytes().data(), writer.getByteCount() );
    ControlIntent replayed;
    SW_REQUIRE_TRUE( replayed.read( reader ) );
    SW_EXPECT_TRUE( replayed.wasTriggered( kPressedIndex ) );
}

/**
 * @brief [GameModeViewTest] 고정 카메라의 겨눔 포인터는 고른 평면 위의 점이고, 게임패드를 쓰는 동안은 없다
 * @details 창이 없으면 화면 점은 왼쪽 위다. 앞(+Z)을 보는 카메라의 광선은 바닥 평면과 나란해 옆에서 보는 판은 x · y 평면을 골라야 한다.
 */
SW_TEST_CASE( GameModeViewTest, PointerAimUsesTheChosenPlaneAndYieldsToTheGamepad )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        CursorCommandWorld     world;
        GameObject* const      pCameraObject = world._manager.createGameObject( hashed_string( "Camera" ) );
        CameraComponent* const pCamera       = pCameraObject->addComponent<CameraComponent>();
        SW_REQUIRE_NOT_NULL( pCamera );
        pCamera->setOrthographic( true );
        pCamera->setOrthoHeight( 10.0f );
        pCamera->setWorldPosition( float3{ 0.0f, 0.0f, -10.0f } );
        const GameObjectHandle camera = pCameraObject->getHandle();
        const GameInputView    view( input.getInputMap(), nullptr );
        float3                 point{};

        ControlIntent       groundAnswered;
        const GameModeInput ground( view, groundAnswered, &input, world._manager, 0 );
        SW_EXPECT_FALSE( ground.tryGetCursorPoint( camera, float3::Up, point ) );

        ControlIntent       sideAnswered;
        const GameModeInput side( view, sideAnswered, &input, world._manager, 0 );
        SW_REQUIRE_TRUE( side.tryGetCursorPoint( camera, float3::UnitZ, point ) );
        SW_EXPECT_NEAR( -5.0f * CameraPose::computeAspectRatio( *pCamera ), point._x, 0.001f );
        SW_EXPECT_NEAR( 5.0f, point._y, 0.001f );
        SW_EXPECT_NEAR( 0.0f, point._z, 0.001f );

        input.setActiveGlyphStyle( InputGlyphStyle::GamepadXbox );
        ControlIntent       padAnswered;
        const GameModeInput pad( view, padAnswered, &input, world._manager, 0 );
        SW_EXPECT_FALSE( pad.tryGetCursorPoint( camera, float3::UnitZ, point ) );
        SW_EXPECT_FALSE( padAnswered._cursorPoint.has_value() ); // 재생도 같은 틱에 포인터가 없다
    }
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()

#include "TestGameModeView.cpp.gen.inl"
