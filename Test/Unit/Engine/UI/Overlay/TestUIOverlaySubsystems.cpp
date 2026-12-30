// UIScreenServicesTest — 화면 없이 도는 UI 서비스 규칙: 툴팁 자리 · 커서 · 주인 찾기, 자막의 읽는 시간 · 크기 · 줄 차례, 화면의 포커스 규칙 · 명령 표(nogpu).
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Audio/AudioPublishedState.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Overlay/UISubtitleSubsystem.h"
#include "Engine/UI/Overlay/UITooltipSubsystem.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/WidgetTree/UIWidgetPath.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/UI/WidgetTree/UITestLeaf.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestUIOverlaySubsystems )

using namespace sw;

namespace
{
    /** @struct UITooltipSubsystemTestAccess @brief `UITooltipSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UITooltipSubsystemTestAccess
    {
        static constexpr const utf8* kComputePlacement = "computePlacement";
        static constexpr const utf8* kResolveCursorShape = "resolveCursorShape";
        static constexpr const utf8* kFindTooltipOwner = "findTooltipOwner";

        static float2        computePlacement( const float2& pointer, const float2& tooltipSize, const float2& screenSize ) { return test::ReflectedMethod<float2( const float2&, const float2&, const float2& )>::callStatic<UITooltipSubsystem>( kComputePlacement, pointer, tooltipSize, screenSize ); }
        static CursorShape   resolveCursorShape( const WidgetTree& tree, const UIWidgetPath& path ) { return test::ReflectedMethod<CursorShape( const WidgetTree&, const UIWidgetPath& )>::callStatic<UITooltipSubsystem>( kResolveCursorShape, tree, path ); }
        static const Widget* findTooltipOwner( const WidgetTree& tree, const UIWidgetPath& path ) { return test::ReflectedMethod<const Widget*( const WidgetTree&, const UIWidgetPath& )>::callStatic<UITooltipSubsystem>( kFindTooltipOwner, tree, path ); }
    };

    /** @struct UISubtitleSubsystemTestAccess @brief `UISubtitleSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UISubtitleSubsystemTestAccess
    {
        static constexpr const utf8* kListQueuedField = "_listQueued";
        static constexpr const utf8* kConfigure = "configure";
        static constexpr const utf8* kPost = "post";
        static constexpr const utf8* kClear = "clear";
        static constexpr const utf8* kUpdate = "update";
        static constexpr const utf8* kPostAudioCues = "postAudioCues";
        static constexpr const utf8* kComputeReadingSeconds = "computeReadingSeconds";
        static constexpr const utf8* kComputeSizeScale = "computeSizeScale";

        static uint32   getQueuedLineCount( const UISubtitleSubsystem& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<UISubtitleSubsystem::Line>>( self, kListQueuedField ).size() ); }
        static bool     configure( UISubtitleSubsystem& self, const SubtitleSettings& config ) { return test::ReflectedMethod<bool( const SubtitleSettings& )>::call( self, kConfigure, config ); }
        static uint32   post( UISubtitleSubsystem& self, string_view speaker, string_view text, Duration durationSeconds = Duration::zero() ) { return test::ReflectedMethod<uint32( string_view, string_view, Duration )>::call( self, kPost, speaker, text, durationSeconds ); }
        static void     clear( UISubtitleSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kClear ); }
        static void     update( UISubtitleSubsystem& self, RealSeconds unscaledDeltaTime ) { test::ReflectedMethod<void( RealSeconds )>::call( self, kUpdate, unscaledDeltaTime ); }
        static void     postAudioCues( UISubtitleSubsystem& self, const vector<AudioSubtitleCue>& listCue ) { test::ReflectedMethod<void( const vector<AudioSubtitleCue>& )>::call( self, kPostAudioCues, listCue ); }
        static Duration computeReadingSeconds( const UISubtitleSubsystem& self, string_view text ) { return test::ReflectedMethod<Duration( string_view )>::call( self, kComputeReadingSeconds, text ); }
        static float32  computeSizeScale( const UISubtitleSubsystem& self, int32 sizeSetting ) { return test::ReflectedMethod<float32( int32 )>::call( self, kComputeSizeScale, sizeSetting ); }
    };

    /** @brief 자막 테스트의 표시 규칙 — 커밋한 엔진 설정(`Config/Engine/EngineConfig.json` 의 `_subtitles`)과 같은 값이다(서비스는 기동 때 그 파일로 받는다). */
    SubtitleSettings makeSubtitleTestConfig()
    {
        SubtitleSettings config;
        config._maxVisibleLineCount = 2;
        config._minDisplay          = Duration::fromSeconds( 2.0 );
        config._readingPerCharacter = Duration::fromSeconds( 0.06 );
        config._arrSizeScale[0]     = 0.85f;
        config._arrSizeScale[1]     = 1.0f;
        config._arrSizeScale[2]     = 1.3f;
        return config;
    }

    struct UICommandTestState
    {
        Subscription _subscription{};
        int32        _count{ 0 };

        void onCommand( const hashed_string& /*command*/, Widget& /*source*/ ) { ++_count; }

        /** @brief 명령 안에서 자기 등록을 풉니다(버튼이 자기 화면의 명령을 끊는 경우). */
        void onCommandReleasingItself( const hashed_string& /*command*/, Widget& /*source*/ )
        {
            _subscription.reset();
            ++_count;
        }
    };

    /** @brief 잎 하나를 가진 화면입니다. 시스템에 붙이지 않아 전역 명령표는 묻지 않습니다. */
    struct UIScreenFixture
    {
        UIScreen _screen;
        Widget*  _pLeaf;

        explicit UIScreenFixture( const UIScreenDef& desc = UIScreenDef{} )
            : _screen{ desc, make_unique<CanvasPanel>() }
            , _pLeaf{ nullptr }
        {
            _pLeaf = &UITestUtil::addLeaf( *TypeCastUtil::castTo<PanelWidget>( _screen.getTree().getRoot() ), float2{ 10.0f, 10.0f } );
        }
    };
} // namespace

/** @brief [UIScreenServicesTest] 툴팁은 포인터 오른쪽 아래가 기본이고, 넘치면 그 축만 뒤집으며, 화면보다 크면 왼쪽 위 변에 붙는다 */
SW_TEST_CASE( UIScreenServicesTest, TooltipPlacement )
{
    const float2      screen{ 800.0f, 600.0f };
    const float2      size{ 100.0f, 50.0f };
    constexpr float32 kOffsetX = UITooltipSubsystem::kPointerOffsetX;
    constexpr float32 kOffsetY = UITooltipSubsystem::kPointerOffsetY;

    float2 placed = UITooltipSubsystemTestAccess::computePlacement( float2{ 10.0f, 10.0f }, size, screen );
    SW_EXPECT_NEAR( 10.0f + kOffsetX, placed._x, 1.0e-4f );
    SW_EXPECT_NEAR( 10.0f + kOffsetY, placed._y, 1.0e-4f );

    placed = UITooltipSubsystemTestAccess::computePlacement( float2{ 790.0f, 10.0f }, size, screen );
    SW_EXPECT_NEAR( 790.0f - kOffsetX - 100.0f, placed._x, 1.0e-4f );
    SW_EXPECT_NEAR( 10.0f + kOffsetY, placed._y, 1.0e-4f );

    placed = UITooltipSubsystemTestAccess::computePlacement( float2{ 10.0f, 590.0f }, size, screen );
    SW_EXPECT_NEAR( 10.0f + kOffsetX, placed._x, 1.0e-4f );
    SW_EXPECT_NEAR( 590.0f - kOffsetY - 50.0f, placed._y, 1.0e-4f );

    placed = UITooltipSubsystemTestAccess::computePlacement( float2{ 400.0f, 300.0f }, float2{ 2000.0f, 2000.0f }, screen );
    SW_EXPECT_NEAR( 0.0f, placed._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, placed._y, 1.0e-4f );
}

/** @brief [UIScreenServicesTest] 커서와 툴팁 주인은 경로의 잎에서 루트 쪽으로 처음 정한 위젯을 따른다. 모두 부모를 따르면 화살표 · 주인 없음이다 */
SW_TEST_CASE( UIScreenServicesTest, CursorAndTooltipOwnerTraverseThePath )
{
    WidgetTree   tree;
    CanvasPanel& root  = UITestUtil::setRoot<CanvasPanel>( tree );
    CanvasPanel& panel = UITestUtil::addPanel<CanvasPanel>( root );
    UITestLeaf&  leaf  = UITestUtil::addLeaf( panel, float2{ 10.0f, 10.0f } );

    UIWidgetPath path;
    path._listWidget = { root.getID(), panel.getID(), leaf.getID() };

    SW_EXPECT_TRUE( UITooltipSubsystemTestAccess::resolveCursorShape( tree, path ) == CursorShape::Arrow );
    SW_EXPECT_TRUE( UITooltipSubsystemTestAccess::findTooltipOwner( tree, path ) == nullptr );

    panel.setCursorShape( CursorShape::Hand );
    panel.setTooltip( "panel" );
    SW_EXPECT_TRUE( UITooltipSubsystemTestAccess::resolveCursorShape( tree, path ) == CursorShape::Hand );
    SW_EXPECT_TRUE( UITooltipSubsystemTestAccess::findTooltipOwner( tree, path ) == &panel );

    leaf.setCursorShape( CursorShape::TextBeam );
    leaf.setTooltip( "leaf" );
    SW_EXPECT_TRUE( UITooltipSubsystemTestAccess::resolveCursorShape( tree, path ) == CursorShape::TextBeam );
    SW_EXPECT_TRUE( UITooltipSubsystemTestAccess::findTooltipOwner( tree, path ) == &leaf );

    leaf.setCursorShape( nullopt ); // 다시 부모를 따른다
    SW_EXPECT_TRUE( UITooltipSubsystemTestAccess::resolveCursorShape( tree, path ) == CursorShape::Hand );

    path._listWidget.push_back( kInvalidWidgetID ); // 지난 프레임의 경로에 사라진 위젯이 있어도 건너뛴다
    SW_EXPECT_TRUE( UITooltipSubsystemTestAccess::findTooltipOwner( tree, path ) == &leaf );
}

/** @brief [UIScreenServicesTest] 읽는 시간은 바이트가 아니라 글자 수로 세고 하한이 있다. 크기 설정은 범위 안으로 자른다 */
SW_TEST_CASE( UIScreenServicesTest, SubtitleReadingTimeAndSize )
{
    const SubtitleSettings config = makeSubtitleTestConfig();
    UISubtitleSubsystem    service;
    SW_REQUIRE_TRUE( UISubtitleSubsystemTestAccess::configure( service, config ) );
    SW_EXPECT_NEAR( config._minDisplay.toSecondsFloat32(), UISubtitleSubsystemTestAccess::computeReadingSeconds( service, "" ).toSecondsFloat32(), 1.0e-5f );
    const string longLatin( 100, 'a' );
    SW_EXPECT_NEAR( 100.0f * config._readingPerCharacter.toSecondsFloat32(), UISubtitleSubsystemTestAccess::computeReadingSeconds( service, longLatin ).toSecondsFloat32(), 1.0e-4f );

    string longKorean;
    for ( int32 index = 0; index < 100; ++index )
    {
        longKorean += "가";
    }
    SW_EXPECT_NEAR( 100.0f * config._readingPerCharacter.toSecondsFloat32(), UISubtitleSubsystemTestAccess::computeReadingSeconds( service, longKorean ).toSecondsFloat32(), 1.0e-4f );

    SW_EXPECT_NEAR( UISubtitleSubsystemTestAccess::computeSizeScale( service, 0 ), UISubtitleSubsystemTestAccess::computeSizeScale( service, -5 ), 1.0e-5f );
    SW_EXPECT_NEAR( UISubtitleSubsystemTestAccess::computeSizeScale( service, 2 ), UISubtitleSubsystemTestAccess::computeSizeScale( service, 99 ), 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, UISubtitleSubsystemTestAccess::computeSizeScale( service, 1 ), 1.0e-5f );
    SW_EXPECT_NEAR( 1.3f, UISubtitleSubsystemTestAccess::computeSizeScale( service, 2 ), 1.0e-5f );
}

/** @brief [UIScreenServicesTest] 자막 규칙이 비었거나 0 이면(설정 파일에 칸이 없다) 받지 않고 알린다 — 코드 값으로 대신하지 않는다 */
SW_TEST_CASE( UIScreenServicesTest, SubtitleSettingsMustBeComplete )
{
    SW_EXPECT_LOG( "UISubtitle.InvalidConfig" );
    UISubtitleSubsystem service;
    SW_EXPECT_FALSE( UISubtitleSubsystemTestAccess::configure( service, SubtitleSettings{} ) );
    SubtitleSettings noScale = makeSubtitleTestConfig();
    noScale._arrSizeScale[2] = 0.0f;
    SW_EXPECT_FALSE( UISubtitleSubsystemTestAccess::configure( service, noScale ) );
    SW_EXPECT_TRUE( UISubtitleSubsystemTestAccess::configure( service, makeSubtitleTestConfig() ) );
    SW_EXPECT_EQUAL( uint32( 2 ), service.getConfig()._maxVisibleLineCount );
}

/** @brief [UIScreenServicesTest] 줄 번호로 일찍 내린다(시퀀서 자막 구간을 나갈 때) — 보이는 줄이든 기다리는 줄이든, 없는 번호는 아무 일도 없다 */
SW_TEST_CASE( UIScreenServicesTest, SubtitleRemoveByLineID )
{
    GlobalVariableInfo* pSubtitles = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_subtitles" );
    SW_REQUIRE_NOT_NULL( pSubtitles );
    const test::ScopedGlobalVariableValue subtitlesValue{ *pSubtitles, "false" }; // 화면을 열지 않고 차례만 본다 — 케이스가 어떻게 끝나도 되돌린다
    SW_REQUIRE_TRUE( subtitlesValue.isApplied() );
    {
        UISubtitleSubsystem service;
        SW_REQUIRE_TRUE( UISubtitleSubsystemTestAccess::configure( service, makeSubtitleTestConfig() ) );
        ISubtitleSink& sink    = service.getSubtitleSink();
        const uint32   firstID = sink.postSubtitle( "", "first", Duration::fromSeconds( 5.0 ) );
        (void)sink.postSubtitle( "", "second", Duration::fromSeconds( 5.0 ) );
        const uint32 thirdID = sink.postSubtitle( "", "third", Duration::fromSeconds( 5.0 ) );
        UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 0.1f } );
        SW_EXPECT_EQUAL( uint32( 2 ), service.getActiveLineCount() );
        SW_EXPECT_EQUAL( uint32( 1 ), UISubtitleSubsystemTestAccess::getQueuedLineCount( service ) );

        sink.removeSubtitle( thirdID ); // 기다리는 줄
        SW_EXPECT_EQUAL( uint32( 0 ), UISubtitleSubsystemTestAccess::getQueuedLineCount( service ) );
        sink.removeSubtitle( firstID ); // 보이는 줄
        SW_EXPECT_EQUAL( uint32( 1 ), service.getActiveLineCount() );
        SW_EXPECT_TRUE( service.getActiveLine( 0 )._text == "second" );
        sink.removeSubtitle( firstID ); // 이미 내려간 번호
        SW_EXPECT_EQUAL( uint32( 1 ), service.getActiveLineCount() );

        sink.clearSubtitles();
        SW_EXPECT_EQUAL( uint32( 0 ), service.getActiveLineCount() );
    }
}

/** @brief [UIScreenServicesTest] 자막 차례: 두 줄까지 보이고 나머지는 기다린다. 기다리는 동안 시간이 흐르지 않고, 앞줄이 끝나면 먼저 온 줄이 올라온다. 꺼 두어도 시간은 흐른다 */
SW_TEST_CASE( UIScreenServicesTest, SubtitleQueueOrder )
{
    GlobalVariableInfo* pSubtitles = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_subtitles" );
    SW_REQUIRE_NOT_NULL( pSubtitles );
    const test::ScopedGlobalVariableValue subtitlesValue{ *pSubtitles, "false" }; // 화면을 열지 않고 차례만 본다 — 케이스가 어떻게 끝나도 되돌린다
    SW_REQUIRE_TRUE( subtitlesValue.isApplied() );
    {
        const SubtitleSettings config = makeSubtitleTestConfig();
        UISubtitleSubsystem    service;
        SW_REQUIRE_TRUE( UISubtitleSubsystemTestAccess::configure( service, config ) );
        const uint32 firstID = UISubtitleSubsystemTestAccess::post( service, "", "first", Duration::fromSeconds( 1.0 ) );
        (void)UISubtitleSubsystemTestAccess::post( service, "", "second", Duration::fromSeconds( 3.0 ) );
        (void)UISubtitleSubsystemTestAccess::post( service, "", "third", Duration::fromSeconds( 1.0 ) );
        SW_EXPECT_EQUAL( uint32( 3 ), UISubtitleSubsystemTestAccess::getQueuedLineCount( service ) );

        UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 0.1f } );
        SW_EXPECT_EQUAL( config._maxVisibleLineCount, service.getActiveLineCount() );
        SW_EXPECT_EQUAL( uint32( 1 ), UISubtitleSubsystemTestAccess::getQueuedLineCount( service ) );

        UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 1.0f } ); // 첫 줄이 끝났다
        SW_EXPECT_EQUAL( uint32( 2 ), service.getActiveLineCount() );
        SW_EXPECT_EQUAL( uint32( 0 ), UISubtitleSubsystemTestAccess::getQueuedLineCount( service ) );

        UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 1.0f } ); // 세 번째 줄은 올라온 뒤로 1 초를 다 썼다
        SW_EXPECT_EQUAL( uint32( 1 ), service.getActiveLineCount() );

        UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 2.0f } );
        SW_EXPECT_EQUAL( uint32( 0 ), service.getActiveLineCount() );

        const uint32 nextID = UISubtitleSubsystemTestAccess::post( service, "", "again", Duration::zero() ); // 0 이면 읽는 시간으로 정한다
        SW_EXPECT_FALSE( nextID == firstID );
        UISubtitleSubsystemTestAccess::update( service, RealSeconds{ config._minDisplay.toSecondsFloat32() - 0.5f } );
        SW_EXPECT_EQUAL( uint32( 1 ), service.getActiveLineCount() );

        UISubtitleSubsystemTestAccess::clear( service );
        SW_EXPECT_EQUAL( uint32( 0 ), service.getActiveLineCount() );
        SW_EXPECT_EQUAL( uint32( 0 ), UISubtitleSubsystemTestAccess::getQueuedLineCount( service ) );
    }
}

/**
 * @brief [UIScreenServicesTest] 게임이 멈춘 동안 자막 시간이 서고, 멈추지 않는 버스의 음성이 낸 줄만 흐른다 — 다시 시작하면 남은 시간부터 잇는다
 * @details 변이: 멈춤을 보지 않으면 첫 줄이 멈춘 동안 사라지고, 모든 줄을 세우면 UI 음성의 줄이 남아 진다.
 */
SW_TEST_CASE( UIScreenServicesTest, SubtitlesStandWhileTheGameIsPaused )
{
    GlobalVariableInfo* pSubtitles = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_subtitles" );
    SW_REQUIRE_NOT_NULL( pSubtitles );
    const test::ScopedGlobalVariableValue subtitlesValue{ *pSubtitles, "false" }; // 화면을 열지 않고 시간만 본다
    SW_REQUIRE_TRUE( subtitlesValue.isApplied() );
    UISubtitleSubsystem service;
    SW_REQUIRE_TRUE( UISubtitleSubsystemTestAccess::configure( service, makeSubtitleTestConfig() ) );
    const uint32 sequenceLine = UISubtitleSubsystemTestAccess::post( service, "", "sequence", Duration::fromSeconds( 3.0 ) );
    UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 0.1f } ); // 보이기 시작한다
    AudioSubtitleCue uiVoice{};
    uiVoice._bPlaysInGamePause = true;
    UISubtitleSubsystemTestAccess::postAudioCues( service, vector<AudioSubtitleCue>{ uiVoice } ); // 재생 id 가 없어 시간만 따른다
    UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 0.1f } );
    SW_REQUIRE_EQUAL( uint32( 2 ), service.getActiveLineCount() );

    service.setGamePaused( true );
    UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 100.0f } );
    SW_REQUIRE_EQUAL( uint32( 1 ), service.getActiveLineCount() );
    SW_EXPECT_EQUAL( sequenceLine, service.getActiveLine( 0 )._id );

    service.setGamePaused( false );
    UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 2.0f } );
    SW_EXPECT_EQUAL( uint32( 1 ), service.getActiveLineCount() ); // 2.9 초 가운데 2 초를 썼다
    UISubtitleSubsystemTestAccess::update( service, RealSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( uint32( 0 ), service.getActiveLineCount() );
}

/** @brief [UIScreenServicesTest] HUD 와 오버레이는 설정과 상관없이 포커스를 받지 않고, 시스템에 붙지 않은 화면을 닫으면 닫는 중이 된다 */
SW_TEST_CASE( UIScreenServicesTest, ScreenFocusRuleAndClose )
{
    UIScreenDef desc;
    desc._layer       = UILayer::HUD;
    desc._bTakesFocus = true;
    SW_EXPECT_FALSE( UIScreenFixture( desc )._screen.canTakeFocus() );
    desc._layer = UILayer::Overlay;
    SW_EXPECT_FALSE( UIScreenFixture( desc )._screen.canTakeFocus() );
    desc._layer = UILayer::Menu;
    SW_EXPECT_TRUE( UIScreenFixture( desc )._screen.canTakeFocus() );
    desc._bTakesFocus = false;
    SW_EXPECT_FALSE( UIScreenFixture( desc )._screen.canTakeFocus() );

    UIScreenFixture fixture;
    SW_EXPECT_FALSE( fixture._screen.isClosing() );
    SW_EXPECT_TRUE( fixture._screen.onBack() );
    SW_EXPECT_TRUE( fixture._screen.isClosing() );
}

/** @brief [UIScreenServicesTest] 명령 표: 등록한 함수를 부르고, 구독을 풀면 사라진다. 같은 이름을 다시 등록한 뒤 옛 구독을 풀어도 새 등록은 남는다 */
SW_TEST_CASE( UIScreenServicesTest, CommandSubscriptions )
{
    UIScreenFixture     fixture;
    UICommandTestState      first;
    UICommandTestState      second;
    const hashed_string command( "Do" );
    first._subscription = fixture._screen.registerCommand( command, SW_DELEGATE_METHOD( UICommandDelegate, &UICommandTestState::onCommand, &first ) );
    fixture._screen.dispatchCommand( command, *fixture._pLeaf );
    SW_EXPECT_EQUAL( 1, first._count );

    second._subscription = fixture._screen.registerCommand( command, SW_DELEGATE_METHOD( UICommandDelegate, &UICommandTestState::onCommand, &second ) );
    first._subscription.reset(); // 옛 구독이다
    fixture._screen.dispatchCommand( command, *fixture._pLeaf );
    SW_EXPECT_EQUAL( 1, first._count );
    SW_EXPECT_EQUAL( 1, second._count );

    second._subscription.reset();
    fixture._screen.dispatchCommand( command, *fixture._pLeaf ); // 이제 아무도 받지 않는다(스택 밖 화면이라 Info 로 남는다)
    SW_EXPECT_EQUAL( 1, second._count );

    fixture._screen.dispatchCommand( hashed_string{}, *fixture._pLeaf ); // 빈 명령은 조용히 지나간다
}

/** @brief [UIScreenServicesTest] 명령 함수가 자기 등록을 풀어도(표에서 지워져도) 돌고 있는 함수는 끝까지 돈다 */
SW_TEST_CASE( UIScreenServicesTest, CommandMayReleaseItself )
{
    UIScreenFixture     fixture;
    UICommandTestState      testState;
    const hashed_string command( "Once" );
    testState._subscription = fixture._screen.registerCommand( command, SW_DELEGATE_METHOD( UICommandDelegate, &UICommandTestState::onCommandReleasingItself, &testState ) );
    fixture._screen.dispatchCommand( command, *fixture._pLeaf );
    SW_EXPECT_EQUAL( 1, testState._count );
    SW_EXPECT_FALSE( fixture._screen.onCommand( command, *fixture._pLeaf ) );
}

SW_TEST_FILE_END()
