// CharacterSurfaceState::clear — 풀 반환(외형 되돌리기)이 피 · 흙의 영역 값과 마스크를 모두 0 으로 돌리고, 바뀌었으면 번호를 올린다(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Fit/CharacterSurfaceState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Character/Fit/SurfaceChannelTableTestAccess.h"

SW_TEST_FILE_BEGIN( TestSurfaceStateClear )

using namespace sw;

namespace
{
    struct SurfaceStateClearTestUtil
    {
        /** @brief 피(마스크 있음)와 젖음 채널 표입니다. */
        static SurfaceChannelTable makeTable()
        {
            SurfaceChannelTable table;
            const bool          bRead = SurfaceChannelTableTestAccess::loadFromDetachedText( table, R"(<SurfaceChannels>
                <Channel name="Wet" decayPerSecond="0"/>
                <Channel name="Blood" decayPerSecond="0" maskResolution="8"/>
            </SurfaceChannels>)",
                                                                                             "test.surfacechannels.xml" );
            SW_EXPECT_TRUE( bRead );
            return table;
        }
    };
} // namespace

/** @brief [SurfaceStateClearTest] 피를 올린 상태를 비우면 갓 만든 상태와 같은 값(영역 · 마스크 0)이고 번호가 오른다. 빈 상태를 비우면 번호가 그대로다 */
SW_TEST_CASE( SurfaceStateClearTest, ClearReturnsValuesAndMasksToZero )
{
    CharacterSurfaceState state;
    state.initialize( SurfaceStateClearTestUtil::makeTable(), 2, 1 );
    const uint64 revisionFresh = state.getRevision();
    state.clear();
    SW_EXPECT_EQUAL( revisionFresh, state.getRevision() );

    SW_REQUIRE_TRUE( state.setRegionValue( 1, "Blood", 1.0f ) );
    SW_REQUIRE_TRUE( state.setRegionValue( 0, "Wet", 0.5f ) );
    SW_REQUIRE_TRUE( state.paintHit( 0, 1, "Blood", float2{ 0.5f, 0.5f }, 0.2f, 1.0f ) );
    const uint64 revisionAfterHit = state.getRevision();

    state.clear();
    SW_EXPECT_NEAR( 0.0f, state.getRegionValue( 1, "Blood" ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, state.getRegionValue( 0, "Wet" ), 1.0e-6f );
    const SurfaceMask* pBloodMask = state.findMask( 0, "Blood" );
    SW_REQUIRE_NOT_NULL( pBloodMask );
    SW_EXPECT_NEAR( 0.0f, pBloodMask->sample( float2{ 0.5f, 0.5f } ), 1.0e-6f );
    SW_EXPECT_TRUE( state.getRevision() != revisionAfterHit );
    SW_EXPECT_EQUAL( 2u, state.getRegionCount() );
}

/** @brief [SurfaceStateClearTest] 마스크 셀은 처음 칠할 때 잡고, 칠한 사각형은 비워도 남아 그 자리를 다시 올릴 수 있다 */
SW_TEST_CASE( SurfaceStateClearTest, MaskAllocatesOnFirstPaintAndKeepsPaintedRect )
{
    CharacterSurfaceState state;
    state.initialize( SurfaceStateClearTestUtil::makeTable(), 2, 1 );
    const SurfaceMask* pMask = state.findMask( 0, "Blood" );
    SW_REQUIRE_NOT_NULL( pMask );
    SW_EXPECT_EQUAL( size_t{ 0 }, pMask->getTexelCount() );
    SW_EXPECT_NEAR( 0.0f, pMask->sample( float2{ 0.5f, 0.5f } ), 1.0e-6f );
    SW_EXPECT_EQUAL( 0, pMask->getPaintedMax()._x );

    SW_REQUIRE_TRUE( state.paintHit( 0, 1, "Blood", float2{ 0.5f, 0.5f }, 0.1f, 1.0f ) );
    SW_EXPECT_EQUAL( size_t{ 64 }, pMask->getTexelCount() );
    const int2 paintedMin = pMask->getPaintedMin();
    const int2 paintedMax = pMask->getPaintedMax();
    SW_EXPECT_TRUE( 0 < paintedMin._x && paintedMin._x <= 4 && 4 < paintedMax._x && paintedMax._x < 8 );

    state.clear();
    SW_EXPECT_NEAR( 0.0f, pMask->sample( float2{ 0.5f, 0.5f } ), 1.0e-6f );
    SW_EXPECT_EQUAL( paintedMin._x, pMask->getPaintedMin()._x );
    SW_EXPECT_EQUAL( paintedMax._y, pMask->getPaintedMax()._y );
}

/**
 * @brief [SurfaceStateClearTest] 감쇠를 누적 하나로 세는 마스크는 셀마다 빼 온 값과 같고, 번호는 텍스처 한 단계(최댓값의 1/255)가 쌓일 때와 다 말랐을 때만 오른다
 * @details 칠하고 말리기를 번갈아 셀마다 직접 뺀 기대값과 견준다. 변이: 칠할 때 누적을 더하지 않으면 뒤에 칠한 셀이 옅어지고, 다 말랐을 때 누적을 지우지 않으면 다시 칠한 셀이 어긋난다.
 */
SW_TEST_CASE( SurfaceStateClearTest, AccumulatedDecayMatchesPerTexelDecay )
{
    constexpr uint16 kResolution = 8;
    constexpr float32 kMaxValue  = 2.0f;
    constexpr float32 kDecay     = 0.001f; // 한 단계(2 / 255)의 약 1/8
    struct Step
    {
        float2  _center;
        float32 _value;
        uint32  _decayCount;
    };
    const Step arrStep[] = {
        {float2{ 0.3f, 0.3f }, 1.0f,  200u},
        {float2{ 0.6f, 0.5f }, 0.5f,  100u},
        {float2{ 0.3f, 0.3f }, 0.9f, 2000u}, // 다 마른다
        {float2{ 0.5f, 0.5f }, 0.4f,   50u}
    };
    SurfaceMask mask;
    mask.initialize( kResolution, kMaxValue );
    vector<float32> listExpected( static_cast<size_t>( kResolution ) * kResolution, 0.0f );
    for ( const Step& step : arrStep )
    {
        // 칠한 모양은 갓 만든 마스크에서 얻는다(감쇠가 없는 때의 스탬프).
        SurfaceMask fresh;
        fresh.initialize( kResolution, kMaxValue );
        SW_REQUIRE_TRUE( fresh.paintCircle( step._center, 0.25f, step._value ) > 0 );
        SW_REQUIRE_TRUE( mask.paintCircle( step._center, 0.25f, step._value ) > 0 );
        for ( size_t index = 0; index < listExpected.size(); ++index )
        {
            listExpected[index] = MathUtil::max( listExpected[index], fresh.getTexel( index ) );
        }
        const uint32 revisionBefore = mask.getRevision();
        for ( uint32 count = 0; count < step._decayCount; ++count )
        {
            mask.decay( kDecay );
            for ( float32& expected : listExpected )
            {
                expected = MathUtil::max( 0.0f, expected - kDecay );
            }
        }
        for ( size_t index = 0; index < listExpected.size(); ++index )
        {
            SW_EXPECT_NEAR( listExpected[index], mask.getTexel( index ), 1.0e-3f );
        }
        const uint32 revisionCount = mask.getRevision() - revisionBefore;
        SW_EXPECT_TRUE( 0u < revisionCount && revisionCount <= step._decayCount / 7u );
    }
}

SW_TEST_FILE_END()
