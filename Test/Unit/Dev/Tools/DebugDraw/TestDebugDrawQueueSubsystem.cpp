// DebugDrawQueueSubsystem — 프레임 끝 확정 · 지속 시간 · 일시정지, 카테고리 끄기, 상자(3D · 2D · 회전) · 화살표 펼치기.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Engine/Base/WorldOrigin.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/DebugDraw/DebugDrawQueueSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestDebugDrawQueueSubsystem )

using namespace sw;

namespace
{
    const float4 kWhite{ 1.0f, 1.0f, 1.0f, 1.0f };
} // namespace

/**
 * @brief [DebugDrawQueueSubsystemTest] 넣은 것은 프레임 끝에 보이고, 지속 시간 0 은 한 프레임 뒤 사라진다
 * @details 그리는 쪽(에디터 UI)은 씬 틱보다 먼저 돈다. 넣자마자 보이는 목록에 두고 프레임 끝에 비우면 씬 틱에서 넣은 것이 한 번도 그려지지
 *          않는다 — 그래서 확정은 `endFrame` 이 한다.
 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, ItemsBecomeVisibleAtFrameEndAndOneFrameItemsExpire )
{
    DebugDrawQueueSubsystem queue;
    DebugDrawQueueSubsystemTestAccess::drawLine( queue, float3{ 0.0f, 0.0f, 0.0f }, float3{ 1.0f, 0.0f, 0.0f }, kWhite );
    SW_EXPECT_TRUE( DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).empty() );

    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );

    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).empty() );

    // 일시정지(델타 0)에는 한 프레임짜리도 남는다 — 멈춘 화면에서 마지막 프레임의 디버그 도형을 본다.
    DebugDrawQueueSubsystemTestAccess::drawLine( queue, float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, kWhite );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    SW_EXPECT_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );
}

/**
 * @brief [DebugDrawQueueSubsystemTest] 지속 시간을 준 도형은 그 시간만큼 남고, 일시정지(델타 0)에는 줄지 않는다
 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, DurationKeepsItemsAndPauseFreezesThem )
{
    DebugDrawQueueSubsystem queue;
    queue.drawSphere( float3{}, 1.0f, kWhite, Duration::fromSeconds( 0.25f ) );
    queue.drawText( float3{}, "hp 10", kWhite, Duration::fromSeconds( 0.25f ) );

    for ( uint32 frameIndex = 0; frameIndex < 2; ++frameIndex )
    {
        DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.1f } );
        SW_EXPECT_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue ).size() );
        SW_REQUIRE_EQUAL( size_t( 1 ), queue.getVisibleTexts().size() );
        SW_EXPECT_EQUAL( string( "hp 10" ), queue.getVisibleTexts()[0]._text );
    }
    // 0.2 초가 흘렀다. 일시정지 프레임은 시간을 흘리지 않는다.
    for ( uint32 frameIndex = 0; frameIndex < 5; ++frameIndex )
    {
        DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
        SW_EXPECT_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue ).size() );
    }
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.1f } ); // 0.3 초 — 이 프레임까지 보이고 지난다
    SW_EXPECT_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue ).size() );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue ).empty() );
    SW_EXPECT_TRUE( queue.getVisibleTexts().empty() );
}

/**
 * @brief [DebugDrawQueueSubsystemTest] 멈춘 동안 한 카테고리에 한 프레임짜리를 프레임마다 다시 넣어도 쌓이지 않고, 다시 넣지 않는 카테고리는 마지막 것이 남는다
 * @details 변이: 멈춘 프레임에 아무것도 빼지 않으면 멈춘 동안에도 도는 그리기(디버그 HUD 섹션)가 넣은 도형이 프레임 수만큼 쌓인다.
 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, PausedRedrawsReplaceOneFrameItems )
{
    DebugDrawQueueSubsystem queue;
    DebugDrawQueueSubsystemTestAccess::drawLine( queue, float3{}, float3{ 1.0f, 0.0f, 0.0f }, kWhite, Duration::zero(), "Frozen" );
    for ( uint32 frameIndex = 0; frameIndex < 5; ++frameIndex )
    {
        DebugDrawQueueSubsystemTestAccess::drawLine( queue, float3{}, float3{ 0.0f, 1.0f, 0.0f }, kWhite, Duration::zero(), "HUD" );
        queue.drawSphere( float3{}, 1.0f, kWhite, Duration::zero(), "HUD" );
        queue.drawText( float3{}, "hp", kWhite, Duration::zero(), "HUD" );
        DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
        SW_EXPECT_EQUAL( size_t( 2 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() ); // 멈춘 "Frozen" 하나와 이번 프레임의 "HUD" 하나
        SW_EXPECT_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue ).size() );
        SW_EXPECT_EQUAL( size_t( 1 ), queue.getVisibleTexts().size() );
    }
}

/**
 * @brief [DebugDrawQueueSubsystemTest] 끈 카테고리는 보이는 목록에서 빠지고, 빈 카테고리는 Default 다
 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, DisabledCategoryIsHidden )
{
    DebugDrawQueueSubsystem queue;
    DebugDrawQueueSubsystemTestAccess::drawLine( queue, float3{}, float3{ 1.0f, 0.0f, 0.0f }, kWhite, Duration::fromSeconds( 1.0f ), "AI" );
    DebugDrawQueueSubsystemTestAccess::drawLine( queue, float3{}, float3{ 0.0f, 1.0f, 0.0f }, kWhite, Duration::fromSeconds( 1.0f ) );

    vector<hashed_string> listCategory;
    queue.collectCategories( listCategory );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCategory.size() );
    SW_EXPECT_EQUAL( string( "AI" ), string( listCategory[0].c_str() ) );
    SW_EXPECT_EQUAL( string( DebugDrawQueueSubsystem::kDefaultCategoryName ), string( listCategory[1].c_str() ) );

    queue.setCategoryEnabled( "AI", false );
    SW_EXPECT_FALSE( queue.isCategoryEnabled( "ai" ) ); // 이름은 대소문자를 가리지 않는다
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.1f } );
    SW_REQUIRE_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );
    SW_EXPECT_NEAR( 1.0f, DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue )[0]._to._y, 1e-6f );

    // 다시 켜면 남은 시간 안의 도형이 돌아온다.
    queue.setCategoryEnabled( "AI", true );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( size_t( 2 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );
}

/** @brief [DebugDrawQueueSubsystemTest] 도구 상태 되돌리기(자동화 단계 사이)는 끈 카테고리를 다시 켠다. 게임 인스턴스 끝(`resetGameInstanceState`)은 켜짐을 두는 것과 다르다 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, ResetToolStateEnablesCategories )
{
    DebugDrawQueueSubsystem queue;
    queue.setCategoryEnabled( "AI", false );
    queue.resetGameInstanceState( GameInstanceBoundary::Ended );
    SW_EXPECT_FALSE( queue.isCategoryEnabled( "AI" ) );
    queue.resetToolState();
    SW_EXPECT_TRUE( queue.isCategoryEnabled( "AI" ) );
}

/** @brief [DebugDrawQueueSubsystemTest] 화면 고정 메시지는 같은 키면 제자리에서 바뀌고 키가 비면 줄이 늘며, 시간이 지나면 사라지고 카테고리로 숨긴다 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, ScreenMessagesReplaceTheLineWithTheSameKey )
{
    DebugDrawQueueSubsystem queue;
    queue.getEngineDebugDrawQueue().showScreenMessage( "score", "score 1", kWhite, Duration::fromSeconds( 1.0f ) );
    queue.showScreenMessage( {}, "saved", kWhite, Duration::fromSeconds( 0.1f ) );
    queue.showScreenMessage( {}, "saved", kWhite, Duration::fromSeconds( 0.1f ) );
    queue.showScreenMessage( "score", "score 2", kWhite, Duration::fromSeconds( 1.0f ) );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.05f } );
    SW_REQUIRE_EQUAL( size_t( 3 ), queue.getVisibleScreenMessages().size() );
    SW_EXPECT_EQUAL( string( "score 2" ), queue.getVisibleScreenMessages()[0]._text );

    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.3f } ); // 짧은 두 줄이 이 프레임까지 보이고 지난다
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( size_t( 1 ), queue.getVisibleScreenMessages().size() );

    queue.setCategoryEnabled( hashed_string( DebugDrawQueueSubsystem::kScreenMessageCategoryName ), false );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( queue.getVisibleScreenMessages().empty() );
    queue.resetGameInstanceState( GameInstanceBoundary::Ended );
    SW_EXPECT_TRUE( queue.findGameInstanceStateName() == nullptr );
}

/**
 * @brief [DebugDrawQueueSubsystemTest] 상자는 모서리 열둘, 반 크기 0 인 축이 있으면(2D) 사각형 넷이고 회전을 받는다
 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, BoxExpandsToEdges )
{
    DebugDrawQueueSubsystem queue;
    queue.drawBox( float3{ 0.0f, 0.0f, 0.0f }, float3{ 1.0f, 2.0f, 3.0f }, kWhite );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    SW_REQUIRE_EQUAL( size_t( 12 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );
    float32 edgeLengthSum{ 0.0f };
    for ( const DebugLine& line : DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ) )
    {
        edgeLengthSum += ( line._to - line._from ).getLength();
    }
    SW_EXPECT_NEAR( 4.0f * ( 2.0f + 4.0f + 6.0f ), edgeLengthSum, 1e-4f );

    DebugDrawQueueSubsystemTestAccess::clear( queue );
    queue.drawBox( float3{ 5.0f, 5.0f, 0.0f }, float3{ 1.0f, 1.0f, 0.0f }, kWhite );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    SW_REQUIRE_EQUAL( size_t( 4 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );
    for ( const DebugLine& line : DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ) )
    {
        SW_EXPECT_NEAR( 2.0f, ( line._to - line._from ).getLength(), 1e-5f );
        SW_EXPECT_NEAR( 0.0f, line._from._z, 1e-6f );
    }

    // X 반 크기가 0 이면 YZ 평면의 사각형이다(변 길이 2 · 4).
    DebugDrawQueueSubsystemTestAccess::clear( queue );
    queue.drawBox( float3{}, float3{ 0.0f, 1.0f, 2.0f }, kWhite );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    SW_REQUIRE_EQUAL( size_t( 4 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );
    float32 flatLengthSum{ 0.0f };
    for ( const DebugLine& line : DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ) )
    {
        flatLengthSum += ( line._to - line._from ).getLength();
        SW_EXPECT_NEAR( 0.0f, line._from._x, 1e-6f );
    }
    SW_EXPECT_NEAR( 12.0f, flatLengthSum, 1e-4f );

    // Z 축으로 90 도 돌린 상자의 X 반 크기는 Y 방향으로 간다.
    DebugDrawQueueSubsystemTestAccess::clear( queue );
    const quaternion rotation = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kPi * 0.5f );
    DebugDrawQueueSubsystemTestAccess::drawOrientedBox( queue, float3{}, float3{ 3.0f, 0.5f, 0.0f }, rotation, kWhite );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    float32 maxAbsY{ 0.0f };
    for ( const DebugLine& line : DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ) )
    {
        maxAbsY = MathUtil::max( maxAbsY, MathUtil::abs( line._from._y ) );
    }
    SW_EXPECT_NEAR( 3.0f, maxAbsY, 1e-4f );
}

/**
 * @brief [DebugDrawQueueSubsystemTest] 화살표는 몸통 하나와 머리 넷이고, 머리 한 쌍은 XY 평면 안에 있다(2D 뷰의 화살촉)
 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, ArrowHasAShaftAndAPlanarHead )
{
    DebugDrawQueueSubsystem queue;
    queue.drawArrow( float3{ 0.0f, 0.0f, 0.0f }, float3{ 10.0f, 0.0f, 0.0f }, kWhite, Duration::zero(), "Nav" );
    queue.drawArrow( float3{ 1.0f, 1.0f, 1.0f }, float3{ 1.0f, 1.0f, 1.0f }, kWhite ); // 길이 0 은 넣지 않는다
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    const vector<DebugLine>& listLine = DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue );
    SW_REQUIRE_EQUAL( size_t( 5 ), listLine.size() );
    SW_EXPECT_NEAR( 10.0f, listLine[0]._to._x, 1e-6f );

    uint32 planarHeadCount{ 0 };
    for ( size_t lineIndex = 1; lineIndex < listLine.size(); ++lineIndex )
    {
        const DebugLine& head = listLine[lineIndex];
        SW_EXPECT_NEAR( 10.0f, head._from._x, 1e-5f );
        SW_EXPECT_NEAR( 10.0f * ( 1.0f - DebugDrawQueueSubsystem::kArrowHeadRatio ), head._to._x, 1e-4f );
        SW_EXPECT_EQUAL( string( "Nav" ), string( head._category.c_str() ) );
        if ( MathUtil::abs( head._to._z ) < 1e-6f && MathUtil::abs( head._to._y ) > 1e-3f )
            ++planarHeadCount;
    }
    SW_EXPECT_EQUAL( 2u, planarHeadCount );
}

/** @brief [DebugDrawQueueSubsystemTest] 절대 자리의 도형은 원점만큼 옮겨 넣고, 남은 도형은 원점이 옮겨질 때 함께 옮긴다 */
SW_TEST_CASE( DebugDrawQueueSubsystemTest, AbsoluteShapesFollowTheWorldOrigin )
{
    sw::DebugDrawQueueSubsystem queue;
    const sw::WorldOrigin       origin{
        sw::double3{ 1000.0, 0.0, -2000.0 }
    };
    const sw::float4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
    queue.drawLine( origin, sw::AbsolutePosition{
                                sw::float3{ 1001.0f, 2.0f, -2000.0f }
    },
                    sw::AbsolutePosition{ sw::float3{ 1003.0f, 2.0f, -2000.0f } }, color, sw::Duration::fromSeconds( 10.0f ) );
    queue.drawSphere( origin, sw::AbsolutePosition{
                                  sw::float3{ 1000.0f, 0.0f, -1995.0f }
    },
                      1.0f, color, sw::Duration::fromSeconds( 10.0f ) );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    SW_REQUIRE_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue ).size() );
    SW_EXPECT_NEAR( 1.0f, DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue )[0]._from._x, 1e-4f );
    SW_EXPECT_NEAR( 3.0f, DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue )[0]._to._x, 1e-4f );
    SW_EXPECT_NEAR( 5.0f, DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue )[0]._center._z, 1e-4f );

    DebugDrawQueueSubsystemTestAccess::applyWorldOffset( queue, sw::float3{ -100.0f, 0.0f, 0.0f } );
    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{} );
    SW_REQUIRE_EQUAL( size_t( 1 ), DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() );
    SW_EXPECT_NEAR( -99.0f, DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue )[0]._from._x, 1e-4f );
    SW_EXPECT_NEAR( -100.0f, DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue )[0]._center._x, 1e-4f );
}

SW_TEST_FILE_END()
