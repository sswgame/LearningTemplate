// DevOverlayScreensSubsystemTest — 게임 UI 스택 밖의 개발 화면: 열기 → 틱 · 칠하기 → 닫기, 화면 그리기를 막은 동안 칠하지 않기, 서브시스템이 먼저 내려가도 소유 값이 안전한지 본다(화면 없음, nogpu).
#include "pch.h"

#include "Dev/Tools/Client/DevOverlay/DevOverlayScreensSubsystem.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasOverlays.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/UISubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestDevOverlayScreensSubsystem )

using namespace sw;

/** @brief 틱 수와 소멸을 바깥 변수에 적는 개발 화면입니다. */
class TrackedDevScreen final : public UIScreen
{
public:
    TrackedDevScreen( uint32& tickCount, bool& bDestroyed )
        : UIScreen{ UIScreenDef{}, make_unique<CanvasPanel>() }
        , _tickCount{ tickCount }
        , _bDestroyed{ bDestroyed }
        , _pReleaseOnTick{ nullptr }
    {
    }
    ~TrackedDevScreen() override { _bDestroyed = true; }

    /** @brief 이 화면의 틱이 @p owned(다른 화면의 소유 값)를 풀게 합니다. */
    void releaseOnTick( DevOverlayOwnedScreen& owned ) { _pReleaseOnTick = &owned; }

    void onTick( float32 deltaSeconds ) override
    {
        (void)deltaSeconds;
        ++_tickCount;
        if ( _pReleaseOnTick != nullptr )
            _pReleaseOnTick->reset();
    }

private:
    uint32&                _tickCount;
    bool&                  _bDestroyed;
    DevOverlayOwnedScreen* _pReleaseOnTick;
};

/** @brief 창 없는 입력 관리자 위의 UI 시스템과 개발 화면 목록입니다. 소멸자가 거꾸로 내립니다. */
struct DevOverlayFixture
{
    InputSubsystem             _input{};
    UISubsystem                _ui{};
    DevOverlayScreensSubsystem _overlay{ _ui };
    bool                       _bInputUp{ false };
    bool                       _bUIUp{ false };
    bool                       _bOverlayUp{ false };

    bool start()
    {
        _bInputUp = InputSubsystemTestAccess::initialize( _input, sw::test::InputTestUtil::makeSettings() );
        if ( _bInputUp == false )
            return false;
        _bUIUp = UISubsystemTestAccess::initialize( _ui, _input, nullptr, AssetID{} );
        if ( _bUIUp == false )
            return false;
        _bOverlayUp = _overlay.initializeSubsystem() == SubsystemInitResult::Succeeded;
        return _bOverlayUp;
    }

    ~DevOverlayFixture()
    {
        if ( _bOverlayUp )
            _overlay.shutdownSubsystem();
        if ( _bUIUp )
            UISubsystemTestAccess::shutdown( _ui );
        if ( _bInputUp )
            InputSubsystemTestAccess::shutdown( _input );
    }

    /** @brief UI 갱신의 화면 틱 뒤 칸을 한 번 부릅니다(`UISubsystem::update` 가 하는 일 — 서브시스템이 건 구독을 지난다). */
    void tickFrame() { _ui.onUpdateAfterScreens().broadcast( RealSeconds{ 0.1f } ); }

    /** @brief 개발 겹치기 층에 한 프레임을 @p outFrame 으로 칠합니다(`CanvasOverlays::paintAll` 이 하는 층 지정까지 같다). */
    void paintFrame( CanvasFrameData& outFrame ) const
    {
        CanvasOverlayTarget target{ outFrame, float2{ 640.0f, 360.0f }, false };
        target.setLayer( CanvasOverlayLayer::DevOverlay );
        _overlay.paint( target );
    }
};

/** @brief [DevOverlayScreensSubsystemTest] 열면 틱 · 칠하기가 돌고, 소유 값을 풀면 화면이 지워져 더는 틱도 칠하기도 하지 않는다 */
SW_TEST_CASE( DevOverlayScreensSubsystemTest, OpenTickPaintClose )
{
    DevOverlayFixture harness;
    SW_REQUIRE_TRUE( harness.start() );
    uint32 tickCount  = 0;
    bool   bDestroyed = false;

    DevOverlayOwnedScreen owned = harness._overlay.open( sw::make_unique<TrackedDevScreen>( tickCount, bDestroyed ) );
    SW_EXPECT_TRUE( owned.isHeld() );
    SW_REQUIRE_NOT_NULL( owned.find() );
    SW_EXPECT_TRUE( owned.find()->getUISubsystem() == nullptr ); // 게임 UI 스택에 들지 않는다

    harness.tickFrame();
    SW_EXPECT_EQUAL( uint32( 1 ), tickCount );
    CanvasFrameData painted{};
    harness.paintFrame( painted );
    SW_EXPECT_TRUE( painted._pDevOverlay != nullptr );

    owned.reset();
    SW_EXPECT_TRUE( bDestroyed );
    SW_EXPECT_FALSE( owned.isHeld() );
    SW_EXPECT_TRUE( owned.find() == nullptr );
    harness.tickFrame();
    SW_EXPECT_EQUAL( uint32( 1 ), tickCount );
    CanvasFrameData empty{};
    harness.paintFrame( empty );
    SW_EXPECT_TRUE( empty._pDevOverlay == nullptr ); // 칠할 화면이 없으면 목록을 베끼지도 않는다
}

/** @brief [DevOverlayScreensSubsystemTest] 화면 그리기를 막은 동안에는 칠하지 않고(목록을 베끼지도 않는다) 틱은 돈다 */
SW_TEST_CASE( DevOverlayScreensSubsystemTest, SuppressedPaintsNothing )
{
    DevOverlayFixture harness;
    SW_REQUIRE_TRUE( harness.start() );
    uint32 tickCount  = 0;
    bool   bDestroyed = false;
    DevOverlayOwnedScreen owned = harness._overlay.open( sw::make_unique<TrackedDevScreen>( tickCount, bDestroyed ) );
    SW_REQUIRE_TRUE( owned.isHeld() );

    UISubsystemTestAccess::setOnScreenSuppressed( harness._ui, true );
    harness.tickFrame();
    SW_EXPECT_EQUAL( uint32( 1 ), tickCount );
    CanvasFrameData suppressed{};
    harness.paintFrame( suppressed );
    SW_EXPECT_TRUE( suppressed._pDevOverlay == nullptr );

    UISubsystemTestAccess::setOnScreenSuppressed( harness._ui, false );
    CanvasFrameData resumed{};
    harness.paintFrame( resumed );
    SW_EXPECT_TRUE( resumed._pDevOverlay != nullptr );
}

/** @brief [DevOverlayScreensSubsystemTest] 틱이 뒤에 있는 다른 개발 화면을 지워도 그 화면은 틱 · 스타일 · 레이아웃을 건너뛰고 남은 화면은 계속 돈다 */
SW_TEST_CASE( DevOverlayScreensSubsystemTest, TickMayReleaseAnotherScreen )
{
    DevOverlayFixture harness;
    SW_REQUIRE_TRUE( harness.start() );
    uint32 firstTicks   = 0;
    uint32 secondTicks  = 0;
    uint32 thirdTicks   = 0;
    bool   bFirstGone   = false;
    bool   bSecondGone  = false;
    bool   bThirdGone   = false;
    unique_ptr<TrackedDevScreen> first = sw::make_unique<TrackedDevScreen>( firstTicks, bFirstGone );
    TrackedDevScreen&            head  = *first;
    DevOverlayOwnedScreen        ownedFirst  = harness._overlay.open( std::move( first ) );
    DevOverlayOwnedScreen        ownedSecond = harness._overlay.open( sw::make_unique<TrackedDevScreen>( secondTicks, bSecondGone ) );
    DevOverlayOwnedScreen        ownedThird  = harness._overlay.open( sw::make_unique<TrackedDevScreen>( thirdTicks, bThirdGone ) );
    SW_REQUIRE_TRUE( ownedFirst.isHeld() && ownedSecond.isHeld() && ownedThird.isHeld() );
    head.releaseOnTick( ownedSecond );

    harness.tickFrame();
    SW_EXPECT_EQUAL( uint32( 1 ), firstTicks );
    SW_EXPECT_EQUAL( uint32( 0 ), secondTicks ); // 앞 화면의 틱이 먼저 지웠다
    SW_EXPECT_TRUE( bSecondGone );
    SW_EXPECT_EQUAL( uint32( 1 ), thirdTicks );
    SW_EXPECT_TRUE( ownedFirst.isHeld() );
    SW_EXPECT_TRUE( ownedThird.isHeld() );
}

/** @brief [DevOverlayScreensSubsystemTest] 서브시스템이 먼저 내려가면 화면이 지워지고 소유 값은 빈 값이 된다. 그 뒤 풀기 · 열기도 안전하다(콘솔 뷰는 서브시스템보다 오래 살 수 있다) */
SW_TEST_CASE( DevOverlayScreensSubsystemTest, OwnerOutlivesSubsystem )
{
    DevOverlayFixture harness;
    SW_REQUIRE_TRUE( harness.start() );
    uint32 tickCount  = 0;
    bool   bDestroyed = false;
    DevOverlayOwnedScreen owned = harness._overlay.open( sw::make_unique<TrackedDevScreen>( tickCount, bDestroyed ) );
    SW_REQUIRE_TRUE( owned.isHeld() );

    harness._overlay.shutdownSubsystem();
    SW_EXPECT_TRUE( bDestroyed );
    SW_EXPECT_FALSE( owned.isHeld() );
    SW_EXPECT_TRUE( owned.find() == nullptr );
    owned.reset(); // 서브시스템이 없어도 아무 일도 없다

    uint32 lateTickCount  = 0;
    bool   bLateDestroyed = false;
    const DevOverlayOwnedScreen late = harness._overlay.open( sw::make_unique<TrackedDevScreen>( lateTickCount, bLateDestroyed ) );
    SW_EXPECT_FALSE( late.isHeld() );
    SW_EXPECT_TRUE( bLateDestroyed ); // 받은 화면은 목록에 들지 못하고 지워진다
}

SW_TEST_FILE_END()
