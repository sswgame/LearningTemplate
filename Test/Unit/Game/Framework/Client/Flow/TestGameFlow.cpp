// GameFlowTest — 게임 흐름의 화면 없이 도는 규칙: 팁 파일 읽기, UI 시스템이 없을 때의 로딩 화면, 타이틀 씬이 없는 게임, 내용을 갈아 끼우는 씬 요청(nogpu). 화면이 뜨는 길은 시나리오 `loading_screen` 이 맡는다.
#include "pch.h"

#include "Core/Diagnostics/CacheStats.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/IClock.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)와 엔진 서비스를 직접 쓴다
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Client/Flow/GameSessionCommands.h"
#include "Game/Framework/Client/Flow/LoadingScreenSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Unit/Core/Diagnostics/CacheStatsHandleTestAccess.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

namespace sw
{
    /** @brief 시작(onBeginPlay)한 수를 칸에 세는 컴포넌트입니다(게임 모드 시작의 대역) — 칸이 씬 문서와 스냅숏에 실려, 본 인스턴스가 몇 번째 시작인지 보인다. */
    REFLECT( HideInMenu )
    struct PlayStartCountTestComponent : public Component
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _startCount = 0;

        explicit PlayStartCountTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            ++_startCount;
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGameFlow )

using namespace sw;

namespace
{
    /** @struct LoadingScreenSubsystemTestAccess @brief `LoadingScreenSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LoadingScreenSubsystemTestAccess
    {
        static constexpr const utf8* kLoadTipsFromAsset    = "loadTipsFromAsset";
        static constexpr const utf8* kBeginLoading         = "beginLoading";
        static constexpr const utf8* kUpdate               = "update";
        static constexpr const utf8* kFindLoadingScreen    = "findLoadingScreen";
        static constexpr const utf8* kIsShowingLoadFailure = "isShowingLoadFailure";

        static bool      loadTipsFromAsset( const AssetID& assetID, vector<string>& outListTip ) { return test::ReflectedMethod<bool( const AssetID&, vector<string>& )>::callStatic<LoadingScreenSubsystem>( kLoadTipsFromAsset, assetID, outListTip ); }
        static bool      beginLoading( LoadingScreenSubsystem& self ) { return test::ReflectedMethod<bool()>::call( self, kBeginLoading ); }
        static void      update( LoadingScreenSubsystem& self, float32 deltaSeconds, bool bLoading, optional<float32> loadProgress, ScreenTransitionSubsystem& transition ) { test::ReflectedMethod<void( float32, bool, optional<float32>, ScreenTransitionSubsystem& )>::call( self, kUpdate, deltaSeconds, bLoading, std::move( loadProgress ), transition ); }
        static UIScreen* findLoadingScreen( const LoadingScreenSubsystem& self ) { return test::ReflectedMethod<UIScreen*()>::call( self, kFindLoadingScreen ); }
        static bool      isShowingLoadFailure( const LoadingScreenSubsystem& self ) { return test::ReflectedMethod<bool()>::call( self, kIsShowingLoadFailure ); }
    };

    /** @brief @p scene 의 "Mode" 오브젝트가 든 시작 수 컴포넌트입니다. 없으면 nullptr 입니다. */
    const PlayStartCountTestComponent* findStartCounter( Scene& scene )
    {
        const GameObject* const pObject = scene.getObjectManager()->findGameObjectByName( hashed_string( "Mode" ) );
        return pObject != nullptr ? pObject->getComponent<PlayStartCountTestComponent>() : nullptr;
    }

    /** @brief 돌아간 씬이 활성이 된 자리에서 본 것과 한 것입니다(`GameSceneSubsystem::SceneActivatedFunction`). */
    struct ReturnTestState
    {
        GameStateSnapshot&   _snapshot;
        const vector<uint8>& _bytes;                               ///< 떠나기 전에 찍은 봉투
        optional<int32>      _documentStartCount{};                ///< 갈아 끼우기 앞, 문서에서 선 컴포넌트의 시작 수(못 찾았으면 없음)
        ManualClock          _clock{ MonotonicMilliseconds{ 0 } }; ///< 나눠 되살릴 때 예산이 재는 시계
        uint32               _callCount{ 0 };                      ///< 활성화 알림이 부른 수
        bool                 _bSliced{ false };                    ///< 여러 번에 나눠 되살린다
        bool                 _bRestored{ false };

        /** @brief 이미 닳은 예산입니다 — 부를 때마다 나눌 수 있는 가장 작은 일만 한다. */
        FrameTimeBudget makeExhaustedBudget()
        {
            FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( 1, _clock );
            budget.start();
            _clock.advance( Duration::fromMilliseconds( 1 ) );
            return budget;
        }

        /** @brief 활성이 된 @p scene 을 찍은 봉투로 갈아 끼웁니다. 남았으면 false 입니다. */
        bool restore( Scene& scene )
        {
            const uint32                             size     = static_cast<uint32>( _bytes.size() );
            const PlayStartCountTestComponent* const pCounter = _callCount == 0 ? findStartCounter( scene ) : nullptr;
            if ( pCounter != nullptr )
                _documentStartCount = pCounter->_startCount;
            ++_callCount;
            if ( _bSliced == false )
            {
                _bRestored = _snapshot.readEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, _bytes.data(), size ).has_value();
                return true;
            }
            if ( _callCount == 1 )
                _snapshot.beginRestore( SerializePurpose::Snapshot, nullptr, nullptr, _bytes.data(), size );
            const expected<bool, SnapshotRestoreFailure> advanced = _snapshot.advanceRestore( makeExhaustedBudget() );
            _bRestored                                            = advanced.has_value() && *advanced;
            return _bRestored || advanced.has_value() == false;
        }
    };

    /** @brief 활성 씬을 스냅숏 목적으로 찍습니다(벽시계가 없어 같은 상태면 같은 바이트다). 못 찍으면 비었다. */
    vector<uint8> captureActiveScene( GameStateSnapshot& snapshot )
    {
        vector<uint8> bytes;
        if ( snapshot.beginCapture() == false || snapshot.writeEnvelope( SerializePurpose::Snapshot, nullptr, nullptr, 0.0, vector<uint8>{}, bytes ) == false )
            bytes.clear();
        return bytes;
    }
} // namespace

/** @brief [GameFlowTest] 팁 파일: 적은 순서대로 읽고 먼저 비운다. 팁이 없어도 파일은 맞다 */
SW_TEST_CASE( GameFlowTest, TipsFileReads )
{
    vector<string> listTip{ "stale" };
    SW_REQUIRE_TRUE( LoadingScreenSubsystem::loadTipsFromDetachedText( "<LoadingTips><Tip text=\"first\"/><Tip text=\"second\"/></LoadingTips>", "tips", listTip ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listTip.size() );
    SW_EXPECT_EQUAL( string( "second" ), listTip[1] );

    SW_REQUIRE_TRUE( LoadingScreenSubsystem::loadTipsFromDetachedText( "<LoadingTips/>", "tips", listTip ) );
    SW_EXPECT_TRUE( listTip.empty() );
}

/** @brief [GameFlowTest] 팁 파일: 글이 빈 팁이 하나라도 있으면 오류이고 목록은 비어 있다(깨진 파일과 팁 없음을 섞지 않는다) */
SW_TEST_CASE( GameFlowTest, TipsFileRejectsEmptyText )
{
    SW_EXPECT_LOG( "LoadingScreen.TipNeedsNonEmpty" );
    vector<string> listTip;
    SW_EXPECT_FALSE( LoadingScreenSubsystem::loadTipsFromDetachedText( "<LoadingTips><Tip text=\"ok\"/><Tip text=\"\"/><Tip/></LoadingTips>", "tips", listTip ) );
    SW_EXPECT_TRUE( listTip.empty() );
}

/**
 * @brief [GameFlowTest] 팁 파일 읽기는 파일이 그대로면 다시 읽지 않고 읽어 둔 것을 베끼며, 파일이 바뀌면 새로 읽는다
 * @details 게임 인스턴스가 다시 설 때마다 같은 파일을 읽던 자리다. "다시 읽지 않았다" 는 공유 캐시의 실패(miss) 수로 본다.
 */
SW_TEST_CASE( GameFlowTest, TipsAssetIsReadOnceUntilTheFileChanges )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              tipsPath = domain.makeDiskPath( "tips.loadingtips.xml" );
    const AssetID                   tipsID   = test::ScopedScratchDomain::makeID( "tips.loadingtips.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( tipsPath, string_view( R"(<LoadingTips><Tip text="first"/></LoadingTips>)" ) ).has_value() );

    vector<string> listTip;
    SW_REQUIRE_TRUE( LoadingScreenSubsystemTestAccess::loadTipsFromAsset( tipsID, listTip ) );
    const CacheStatsCounters* const pStats = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( "LoadingTipsRead" ) );
    SW_REQUIRE_TRUE( pStats != nullptr );
    const uint64 missCount = pStats->getMissCount();

    listTip.clear();
    SW_REQUIRE_TRUE( LoadingScreenSubsystemTestAccess::loadTipsFromAsset( tipsID, listTip ) );
    SW_EXPECT_EQUAL( missCount, pStats->getMissCount() );
    SW_EXPECT_EQUAL( size_t( 1 ), listTip.size() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( tipsPath, string_view( R"(<LoadingTips><Tip text="first"/><Tip text="second"/></LoadingTips>)" ) ).has_value() );
    SW_REQUIRE_TRUE( LoadingScreenSubsystemTestAccess::loadTipsFromAsset( tipsID, listTip ) );
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() );
    SW_EXPECT_EQUAL( size_t( 2 ), listTip.size() );
}

/** @brief [GameFlowTest] UI 시스템이 없으면(전용 서버) 로딩 화면은 뜨지 않고, 넘겨받은 페이드를 건드리지 않으며 표시 시간도 흐르지 않는다 */
SW_TEST_CASE( GameFlowTest, LoadingScreenWithoutUISystem )
{
    LoadingScreenSubsystem controller;
    SW_EXPECT_NULL( controller.getUISubsystem() );
    SW_EXPECT_FALSE( LoadingScreenSubsystemTestAccess::beginLoading( controller ) );
    SW_EXPECT_FALSE( controller.isShowing() );
    SW_EXPECT_NULL( LoadingScreenSubsystemTestAccess::findLoadingScreen( controller ) );

    ScreenTransitionSubsystem transition;
    LoadingScreenSubsystemTestAccess::update( controller, 0.5f, false, sw::optional<float32>{ 0.5f }, transition );
    SW_EXPECT_NEAR( 0.0f, controller.getShownSeconds(), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, transition.getFade().getOverlayAlpha(), 1.0e-6f );
    SW_EXPECT_NULL( controller.findFadeScreen() );

    SW_REQUIRE_TRUE( transition.beginTransition( Delegate<void()>{}, Duration::fromSeconds( 0.1 ), Duration::fromSeconds( 0.1 ) ).has_value() );
    transition.update( 0.05f ); // 어두워지는 중이어도 패널을 열 UI 가 없다
    SW_EXPECT_TRUE( transition.getFade().getOverlayAlpha() > 0.0f );
    LoadingScreenSubsystemTestAccess::update( controller, 0.5f, false, sw::nullopt, transition );
    SW_EXPECT_NULL( controller.findFadeScreen() );
    SW_EXPECT_TRUE( controller.getCurrentTip().empty() );
}

/** @brief [GameFlowTest] 씬 로드 실패 이벤트는 UI 가 없는 호스트(전용 서버 · 헤드리스)에서 아무 화면도 열지 않고, 컨트롤러가 내려간 뒤에는 받지 않는다 */
SW_TEST_CASE( GameFlowTest, FailedSceneLoadWithoutUISystem )
{
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope  scopedScope( scope );
    LoadingScreenSubsystem controller;
    SW_REQUIRE_TRUE( controller.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SceneLoadCompletedEvent failed;
    failed._bSuccess = false;
    GameEventUtil::send( failed );
    SW_EXPECT_FALSE( LoadingScreenSubsystemTestAccess::isShowingLoadFailure( controller ) );
    controller.shutdownSubsystem();
    GameEventUtil::send( failed );
    SW_EXPECT_FALSE( LoadingScreenSubsystemTestAccess::isShowingLoadFailure( controller ) );
}

/** @brief [GameFlowTest] 타이틀 씬이 활성인 동안 세이브가 막힌다 — 타이틀을 저장하면 이어 하기가 타이틀을 연다. 다른 씬이 서면 풀린다 */
SW_TEST_CASE( GameFlowTest, SavingIsBlockedOnTheTitleScene )
{
    SW_EXPECT_LOG( "GameSceneSubsystem.TravelDuringSessionTravel" ); // 플레이어가 고른 이동이 도는 동안의 게임 이동
    const test::ScopedScratchDomain domain;
    SceneSubsystem                  sceneManager;
    SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Title" ) );
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "title.scene.xml" ) ) );
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "map.scene.xml" ) ) );

    GameTimeScaleSubsystem timeScale; // 프레임의 실제 경과는 엔진이 적는다 — 프레임 없이 부르는 테스트는 제 것을 적는다
    timeScale.setUnscaledDeltaTime( RealSeconds{ 1.0f / 60.0f } );
    SubsystemCollection         scope;
    const game::ScopedGameScope scopedGame{ scope };
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &timeScale ) );
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const string                             titlePath = test::ScopedScratchDomain::makeID( "title.scene.xml" ).str();
    const string                             mapPath   = test::ScopedScratchDomain::makeID( "map.scene.xml" ).str();
    GameSettings                             settings;
    StringBuilder<constant::buffer::kMax512> settingsText;
    settingsText.appendFormat( "<GameSettings startMap=\"%#\" titleScene=\"%#\" defaultLanguage=\"ko_kr\" />", mapPath, titlePath );
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( settingsText.view(), "GameFlowTest" ) );
    ScreenTransitionSubsystem transition;
    SaveBlockList             saveBlockList;
    GameSceneSubsystem        flow( settings, transition, nullptr, saveBlockList );
    SW_REQUIRE_TRUE( flow.initializeSubsystem() == SubsystemInitResult::Succeeded );

    const auto travel = [&]()
    {
        return test::TestRunner::waitUntil( [&]()
        {
            sceneManager.updateTransitions();
            flow.update();
            return flow.hasPendingSceneLoad() == false;
        } );
    };
    SW_REQUIRE_TRUE( flow.requestTitleScene() );
    SW_EXPECT_TRUE( flow.hasPendingSceneLoad() );
    SW_REQUIRE_TRUE( travel() );
    SW_EXPECT_TRUE( saveBlockList.isBlocked() ); // 로드는 끝났다 — 타이틀이라 막혀 있다
    SW_REQUIRE_TRUE( flow.requestEntranceScene() );
    // 플레이어가 고른 이동이 도는 동안 게임 이동(포털)은 받지 않는다.
    SW_EXPECT_FALSE( flow.requestSceneLoad( titlePath, {}, GameSceneSubsystem::kGameplayTravel ) );
    SW_REQUIRE_TRUE( travel() );
    SW_EXPECT_FALSE( saveBlockList.isBlocked() );
    // 마지막에 고른 이동이 이긴다 — 불러오기를 기다리다 타이틀로 나가면 불러오기는 물린다.
    const uint32 load = flow.beginSessionTravel();
    SW_EXPECT_TRUE( flow.isSessionTravelCurrent( load ) );
    SW_REQUIRE_TRUE( flow.requestTitleScene() );
    SW_EXPECT_FALSE( flow.isSessionTravelCurrent( load ) );
    flow.endSessionTravel( load ); // 물린 이동을 닫아도 지금 이동은 그대로다
    SW_EXPECT_FALSE( flow.requestSceneLoad( mapPath, {}, GameSceneSubsystem::kGameplayTravel ) );
    SW_REQUIRE_TRUE( travel() );
    SW_EXPECT_TRUE( flow.requestSceneLoad( mapPath, {}, GameSceneSubsystem::kGameplayTravel ) ); // 끝난 이동은 닫혔다
    SW_REQUIRE_TRUE( travel() );
    flow.shutdownSubsystem();
    sceneManager.shutdownSubsystem();
}

/** @brief [GameFlowTest] 타이틀 씬이 없는 게임은 타이틀 요청이 false 이고 "타이틀로" 명령을 걸지 않는다("시작" 은 건다) */
SW_TEST_CASE( GameFlowTest, GameWithoutTitleScene )
{
    GameSettings              settings;
    ScreenTransitionSubsystem transition;
    LoadingScreenSubsystem    loading;
    SaveBlockList             saveBlockList;
    GameSceneSubsystem        flow( settings, transition, &loading.getLoadingScreen(), saveBlockList );
    SW_EXPECT_FALSE( flow.requestTitleScene() );

    UIGlobalCommandRegistrySubsystem commands;
    GameSessionCommands::registerCommands( flow, commands );
    SW_EXPECT_FALSE( commands.hasCommand( hashed_string( UIGlobalCommandRegistrySubsystem::kReturnToTitle ) ) );
    // "시작" 은 타이틀 씬과 무관하게 걸리고(메인 메뉴), 거두면 함께 빠진다.
    SW_EXPECT_TRUE( commands.hasCommand( hashed_string( UIGlobalCommandRegistrySubsystem::kStartGame ) ) );
    flow.unregisterSessionCommands();
    SW_EXPECT_FALSE( commands.hasCommand( hashed_string( UIGlobalCommandRegistrySubsystem::kStartGame ) ) );
}

/**
 * @brief [GameFlowTest] 타이틀 복귀는 하던 게임을 먼저 끝내고 타이틀 씬을 요청한다 — 요청 뒤에 시작한 것(로딩 화면 · 타이틀의 음악)은 남는다
 * @details 결함이면 타이틀 씬이 시작한 음악 · 화면이 게임을 끝내는 비우기에 함께 꺼진다. 엔진 이벤트 큐(게임 인스턴스 수명)를 표지로 본다.
 */
SW_TEST_CASE( GameFlowTest, TitleEndsTheGameBeforeItRequestsTheScene )
{
    const test::ScopedScratchDomain domain;
    SceneSubsystem                  sceneManager;
    SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Title" ) );
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "title.scene.xml" ) ) );

    SubsystemCollection         scope;
    const game::ScopedGameScope scopedGame{ scope };
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    GameSettings                             settings;
    StringBuilder<constant::buffer::kMax512> settingsText;
    settingsText.appendFormat( "<GameSettings startMap=\"%#\" titleScene=\"%#\" defaultLanguage=\"ko_kr\" />",
                               test::ScopedScratchDomain::makeID( "title.scene.xml" ).str(), test::ScopedScratchDomain::makeID( "title.scene.xml" ).str() );
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( settingsText.view(), "GameFlowTest" ) );
    ScreenTransitionSubsystem transition;
    LoadingScreenSubsystem    loading;
    SaveBlockList             saveBlockList;
    GameSceneSubsystem        flow( settings, transition, &loading.getLoadingScreen(), saveBlockList );

    EventDispatcherSubsystem& dispatcher = engine::EngineScopeUtil::getSubsystem<EventDispatcherSubsystem>();
    dispatcher.push( hashed_string{ "GameFlowTest" }, SceneLoadCompletedEvent{} ); // 하던 게임이 남긴 것
    bool               bEndedBeforeRequest = false;
    const Subscription subscription        = sceneManager.onSceneLoadRequested().add( SW_DELEGATE_LAMBDA( SceneLoadRequestedHandler, [&]( const string& scenePath, SceneLoadType type, const TaskFuture<SceneHandle>& future )
    {
        (void)scenePath;
        (void)type;
        (void)future;
        bEndedBeforeRequest = dispatcher.findGameInstanceStateName() == nullptr;
        dispatcher.push( hashed_string{ "GameFlowTest" }, SceneLoadCompletedEvent{} ); // 타이틀이 시작한 것
    } ) );
    SW_EXPECT_TRUE( flow.requestTitleScene() );
    SW_EXPECT_TRUE( bEndedBeforeRequest );
    SW_EXPECT_TRUE( dispatcher.findGameInstanceStateName() != nullptr );
    dispatcher.resetGameInstanceState( GameInstanceBoundary::Ended );
}

/**
 * @brief [GameFlowTest] 내용을 갈아 끼우는 씬 요청은 문서 내용을 시작시키지 않고, 되살린 내용만 한 번 시작한다(미니게임에서 허브로 돌아오기 · 세이브 불러오기)
 * @details 결함이면 연 씬이 먼저 시작해(게임 모드 시작 · 다음 틱의 내비메시 굽기) 한 프레임 돈 뒤 복원이 지우고 되살린 내용이 또 시작했다 — 허브로 돌아올 때마다 1.4 초 멈췄다.
 *          변이: 활성화 알림(`SceneSubsystem::onSceneActivated`)을 `beginPlay` 뒤로 옮기면 갈아 끼우는 자리에서 본 시작 수가 1 이 된다.
 *          복원이 비운 매니저를 시작시키지 않고 씬 매니저도 시작시키지 않으면 끝 값이 1, 둘 다 시작시키는데 시작 표시가 걸러 내지 못하면 3 이다.
 */
SW_TEST_CASE( GameFlowTest, ReplacedSceneContentStartsOnce )
{
    const test::ScopedScratchDomain domain;
    SceneSubsystem                  sceneManager;
    Scene* const                    pAuthored = sceneManager.createEmptyActiveScene( "Hub" );
    SW_REQUIRE_NOT_NULL( pAuthored );
    SW_REQUIRE_NOT_NULL( pAuthored->getObjectManager()->createGameObject( hashed_string( "Mode" ) )->addComponent<PlayStartCountTestComponent>() );
    pAuthored->getObjectManager()->mergePendingAdds();
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "hub.scene.xml" ) ) );
    SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Away" ) ); // 플레이를 켤 때 시작할 내용이 없다

    GameTimeScaleSubsystem timeScale; // 프레임의 실제 경과는 엔진이 적는다 — 프레임 없이 부르는 테스트는 제 것을 적는다
    timeScale.setUnscaledDeltaTime( RealSeconds{ 1.0f / 60.0f } );
    SubsystemCollection         scope;
    const game::ScopedGameScope scopedGame{ scope };
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &timeScale ) );
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    GameSettings              settings; // 타이틀 씬이 없는 게임
    ScreenTransitionSubsystem transition;
    SaveBlockList             saveBlockList;
    GameSceneSubsystem        flow( settings, transition, nullptr, saveBlockList );
    SW_REQUIRE_TRUE( flow.initializeSubsystem() == SubsystemInitResult::Succeeded );
    sceneManager.setScenePlaying( true );

    const auto travel = [&]()
    {
        return test::TestRunner::waitUntil( [&]()
        {
            sceneManager.updateTransitions();
            flow.update();
            return flow.hasPendingSceneLoad() == false;
        } );
    };
    // 처음 연 허브는 문서 내용이 시작한다.
    const string hubPath = test::ScopedScratchDomain::makeID( "hub.scene.xml" ).str();
    SW_REQUIRE_TRUE( flow.requestSceneLoad( hubPath, {}, GameSceneSubsystem::kGameplayTravel ) );
    SW_REQUIRE_TRUE( travel() );
    SW_REQUIRE_NOT_NULL( sceneManager.getActiveScene() );
    const PlayStartCountTestComponent* const pFirst = findStartCounter( *sceneManager.getActiveScene() );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_EQUAL( 1, pFirst->_startCount );

    // 허브를 찍고 떠난다(미니게임 맵으로 씬 전환).
    GameStateSnapshot   snapshot;
    const vector<uint8> bytes = captureActiveScene( snapshot );
    SW_REQUIRE_FALSE( bytes.empty() );

    // 돌아온다 — 찍은 허브를 그 씬이 활성이 된 자리에서 되살린다. 한 번에 되살린 것과 여러 갱신에 나눠 되살린 것이 같아야 한다.
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    vector<uint8>                            fullBytes; // 한 번에 되살린 뒤 다시 찍은 것
    for ( const bool bSliced : { false, true } )
    {
        SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Minigame" ) );
        ReturnTestState returnState{ snapshot, bytes };
        returnState._bSliced                                     = bSliced;
        const GameSceneSubsystem::SceneActivatedFunction restore = SW_DELEGATE_LAMBDA( GameSceneSubsystem::SceneActivatedFunction, [&returnState]( Scene& scene, const FrameTimeBudget& /*budget*/ )
        { return returnState.restore( scene ); } );
        SW_REQUIRE_TRUE( flow.requestSceneLoad( hubPath, {}, GameSceneSubsystem::kGameplayTravel, restore ) );
        SW_REQUIRE_TRUE( travel() );
        SW_EXPECT_TRUE( returnState._bRestored );
        SW_EXPECT_TRUE( ( returnState._callCount > 1 ) == bSliced ); // 남았다고 답하면 다시 불리고, 다 했다고 답하면 더 불리지 않는다
        SW_REQUIRE_TRUE( returnState._documentStartCount.has_value() );
        SW_EXPECT_EQUAL( 0, *returnState._documentStartCount ); // 문서 내용은 시작한 적이 없다
        Scene* const pReturned = sceneManager.getActiveScene();
        SW_REQUIRE_NOT_NULL( pReturned );
        SW_EXPECT_EQUAL( hubPath, pReturned->getSourcePath() );
        SW_EXPECT_TRUE( pReturned->getObjectManager()->hasBegunPlay() );
        const PlayStartCountTestComponent* const pRestored = findStartCounter( *pReturned );
        SW_REQUIRE_NOT_NULL( pRestored );
        SW_EXPECT_EQUAL( 2, pRestored->_startCount ); // 찍힌 1 에 되살린 내용의 시작 한 번
        if ( bSliced == false )
            fullBytes = captureActiveScene( snapshot );
        else
            SW_EXPECT_TRUE( captureActiveScene( snapshot ) == fullBytes );
    }
    SW_EXPECT_FALSE( fullBytes.empty() );

    // 되살리는 사이에 맡긴 같은 경로의 요청은 지금 서는 씬이 아니라 제 씬이 활성이 될 때 불린다.
    SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Minigame" ) );
    ReturnTestState firstState{ snapshot, bytes };
    firstState._bSliced       = true;
    uint64 firstSceneSerial  = 0;
    uint64 secondSceneSerial = 0;
    const GameSceneSubsystem::SceneActivatedFunction second = SW_DELEGATE_LAMBDA( GameSceneSubsystem::SceneActivatedFunction, [&secondSceneSerial]( Scene& scene, const FrameTimeBudget& /*budget*/ )
    {
        secondSceneSerial = scene.getHandleSerial();
        return true;
    } );
    const GameSceneSubsystem::SceneActivatedFunction first = SW_DELEGATE_LAMBDA( GameSceneSubsystem::SceneActivatedFunction, [&]( Scene& scene, const FrameTimeBudget& /*budget*/ )
    {
        firstSceneSerial     = scene.getHandleSerial();
        const bool bRestored = firstState.restore( scene );
        if ( firstState._callCount == 1 )
            SW_EXPECT_TRUE( flow.requestSceneLoad( hubPath, {}, GameSceneSubsystem::kGameplayTravel, second ) );
        return bRestored;
    } );
    SW_REQUIRE_TRUE( flow.requestSceneLoad( hubPath, {}, GameSceneSubsystem::kGameplayTravel, first ) );
    SW_REQUIRE_TRUE( travel() );
    SW_EXPECT_TRUE( firstState._bRestored );
    SW_EXPECT_TRUE( firstState._callCount > 1 );
    SW_EXPECT_TRUE( firstSceneSerial != 0 && secondSceneSerial > firstSceneSerial );

    sceneManager.setScenePlaying( false );
    flow.shutdownSubsystem();
    sceneManager.shutdownSubsystem();
}

SW_TEST_FILE_END()

#include "TestGameFlow.cpp.gen.inl"
