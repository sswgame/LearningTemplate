#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Renderer/Frame/View/RenderViewScheduler.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRenderViewScheduler )

// 추가 뷰 자리 고르기 — 카메라가 자리 수보다 많으면 보이는 뷰 먼저, 그다음 늦은 뷰 먼저 자리를 준다. 등록 순서로 자르지 않는다.

using namespace sw;

namespace
{
    /** @brief 스케줄러의 기록 목록을 `PROPERTY( NoSave )` 칸으로 읽습니다. */
    struct RenderViewSchedulerTestAccess
    {
        static constexpr const utf8* kEntryListField = "_listEntry";

        static uint32 getTrackedCount( const RenderViewScheduler& scheduler )
        {
            return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<RenderViewScheduler::Entry>>( scheduler, kEntryListField ).size() );
        }
    };

    struct RenderViewSchedulerTestUtil
    {
        static constexpr uint32 kMaxListed = 8;

        /** @brief 카메라 12 대 — 앞 6 대는 보이지 않고(모니터가 화면 밖) 뒤 6 대가 보인다. 모두 렌더 텍스처 뷰, 매 프레임 갱신. */
        static vector<RenderViewScheduler::Candidate> makeCameras()
        {
            vector<RenderViewScheduler::Candidate> listCandidate( 12 );
            for ( uint32 index = 0; index < 12u; ++index )
            {
                listCandidate[index]._viewID     = 100u + index;
                listCandidate[index]._pixelCount = 256u * 256u;
                listCandidate[index]._bVisible   = index >= 6u ? SW_TRUE : SW_FALSE;
            }
            return listCandidate;
        }
    };
} // namespace

/** @brief [RenderViewSchedulerTest] 카메라 12 대 중 뒤에 등록한 보이는 6 대는 모두 자리를 얻어 그려지고, 자리는 8 개만 나간다 */
SW_TEST_CASE( RenderViewSchedulerTest, VisibleViewsWinSlotsOverRegistrationOrder )
{
    using Util                                           = RenderViewSchedulerTestUtil;
    const vector<RenderViewScheduler::Candidate> listCam = Util::makeCameras();
    RenderViewScheduler                          scheduler;
    vector<uint8>                                listListed( listCam.size(), SW_FALSE );
    vector<uint8>                                listRender( listCam.size(), SW_FALSE );
    const uint32                                 chosen = scheduler.schedule( 0.0, listCam.data(), static_cast<uint32>( listCam.size() ), Util::kMaxListed, RenderViewBudget{}, listListed.data(), listRender.data() );

    uint32 listedCount = 0;
    for ( uint32 index = 0; index < 12u; ++index )
    {
        listedCount += listListed[index] != SW_FALSE ? 1u : 0u;
        if ( index >= 6u )
        {
            SW_EXPECT_TRUE( listListed[index] != SW_FALSE );
            SW_EXPECT_TRUE( listRender[index] != SW_FALSE );
        }
        else
        {
            SW_EXPECT_TRUE( listRender[index] == SW_FALSE ); // 보이지 않는 뷰는 그리지 않는다
        }
    }
    SW_EXPECT_EQUAL( Util::kMaxListed, listedCount );
    SW_EXPECT_EQUAL( 6u, chosen );
    SW_EXPECT_EQUAL( 12u, RenderViewSchedulerTestAccess::getTrackedCount( scheduler ) ); // 자리를 얻지 못한 뷰도 기록이 남는다
}

/** @brief [RenderViewSchedulerTest] 모두 보이면 자리를 얻지 못한 뷰가 다음 프레임에 더 늦은 채로 자리를 얻는다 — 같은 뷰가 계속 굶지 않는다 */
SW_TEST_CASE( RenderViewSchedulerTest, StarvedViewsGetSlotsNextFrame )
{
    using Util                                     = RenderViewSchedulerTestUtil;
    vector<RenderViewScheduler::Candidate> listCam = Util::makeCameras();
    for ( RenderViewScheduler::Candidate& candidate : listCam )
    {
        candidate._bVisible = SW_TRUE;
    }
    RenderViewScheduler scheduler;
    vector<uint8>       listListed( listCam.size(), SW_FALSE );
    vector<uint8>       listRender( listCam.size(), SW_FALSE );
    vector<uint8>       listEverRendered( listCam.size(), SW_FALSE );
    for ( uint32 frame = 0; frame < 2u; ++frame )
    {
        (void)scheduler.schedule( static_cast<float64>( frame ) / 60.0, listCam.data(), static_cast<uint32>( listCam.size() ), Util::kMaxListed, RenderViewBudget{}, listListed.data(), listRender.data() );
        for ( uint32 index = 0; index < 12u; ++index )
        {
            if ( listRender[index] != SW_FALSE )
                listEverRendered[index] = SW_TRUE;
        }
    }
    for ( uint32 index = 0; index < 12u; ++index )
    {
        SW_EXPECT_TRUE( listEverRendered[index] != SW_FALSE );
    }
}

/** @brief [RenderViewSchedulerTest] 그린 적 없는 뷰만 예산에서 빼면(미리보기 씬 뷰) 처음 본 뷰는 바로 모두 그리고, 그 뒤는 프레임마다 하나씩 번갈아 그린다 */
SW_TEST_CASE( RenderViewSchedulerTest, RenderedViewsShareTheBudgetAndNewViewsDrawAtOnce )
{
    RenderViewScheduler scheduler;
    RenderViewBudget    budget;
    budget._maxViewCount = 1;
    float64    now       = 0.0;
    const auto drawFrame = [&scheduler, &budget, &now]( const vector<uint64>& listViewID ) -> vector<uint64>
    {
        vector<RenderViewScheduler::Candidate> listCandidate( listViewID.size() );
        for ( size_t index = 0; index < listViewID.size(); ++index )
        {
            listCandidate[index]._viewID    = listViewID[index];
            listCandidate[index]._bBudgeted = scheduler.hasRendered( listViewID[index] ) ? SW_TRUE : SW_FALSE;
        }
        vector<uint8> listListed( listViewID.size(), SW_FALSE );
        vector<uint8> listRender( listViewID.size(), SW_FALSE );
        (void)scheduler.schedule( now, listCandidate.data(), static_cast<uint32>( listCandidate.size() ), RenderViewSchedulerTestUtil::kMaxListed, budget, listListed.data(), listRender.data() );
        now += 1.0;
        vector<uint64> listDrawn;
        for ( size_t index = 0; index < listViewID.size(); ++index )
        {
            if ( listRender[index] != SW_FALSE )
                listDrawn.push_back( listViewID[index] );
        }
        return listDrawn;
    };

    SW_EXPECT_FALSE( scheduler.hasRendered( 1 ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, drawFrame( { 1, 2 } ).size() );
    SW_EXPECT_TRUE( scheduler.hasRendered( 1 ) );
    const vector<uint64> listFirst  = drawFrame( { 1, 2 } );
    const vector<uint64> listSecond = drawFrame( { 1, 2 } );
    const vector<uint64> listThird  = drawFrame( { 1, 2 } );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listFirst.size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSecond.size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listThird.size() );
    SW_EXPECT_TRUE( listFirst[0] != listSecond[0] );
    SW_EXPECT_EQUAL( listFirst[0], listThird[0] );

    // 새 뷰는 예산을 쓰지 않는다 — 기다리던 뷰도 같은 프레임에 그린다.
    SW_EXPECT_EQUAL( size_t{ 2 }, drawFrame( { 1, 2, 3 } ).size() );
    SW_EXPECT_TRUE( scheduler.hasRendered( 3 ) );

    // 후보에서 빠진 뷰(창을 닫았다)는 잊어, 다시 보이면 처음 본 뷰다.
    (void)drawFrame( { 1 } );
    SW_EXPECT_FALSE( scheduler.hasRendered( 3 ) );
}

/**
 * @brief [RenderViewSchedulerTest] 갱신 주기가 있는 뷰(미리보기 씬 뷰 60 Hz)는 프레임이 빨라도 그 빈도로만, 프레임이 60 fps 근처에서 흔들려도 거르지 않고 그려진다
 * @details 변이: 그린 시각을 그대로 적으면 흔들리는 프레임에서 절반만 그려 지고, 밀린 주기를 이어 세면 멈췄다 돌아온 뒤 잇따라 그려 진다.
 */
SW_TEST_CASE( RenderViewSchedulerTest, RatedViewKeepsItsAverageRateWithoutBursts )
{
    static constexpr float32 kRate       = 60.0f;
    const auto               countDrawn = []( RenderViewScheduler& scheduler, float64& inoutNow, uint32 frameCount, float64 evenDelta, float64 oddDelta ) -> uint32
    {
        RenderViewScheduler::Candidate candidate;
        candidate._viewID     = 1;
        candidate._updateRate = kRate;
        uint32 drawnCount     = 0;
        for ( uint32 frame = 0; frame < frameCount; ++frame )
        {
            uint8 bListed = SW_FALSE;
            uint8 bRender = SW_FALSE;
            drawnCount += scheduler.schedule( inoutNow, &candidate, 1, RenderViewSchedulerTestUtil::kMaxListed, RenderViewBudget{}, &bListed, &bRender );
            inoutNow   += ( frame % 2u ) == 0u ? evenDelta : oddDelta;
        }
        return drawnCount;
    };

    RenderViewScheduler fast;
    float64             fastNow = 0.0;
    SW_EXPECT_EQUAL( 60u, countDrawn( fast, fastNow, 480u, 1.0 / 480.0, 1.0 / 480.0 ) ); // 480 fps 1 초

    RenderViewScheduler jittered;
    float64             jitteredNow = 0.0;
    SW_EXPECT_TRUE( countDrawn( jittered, jitteredNow, 120u, 0.0155, 0.0178 ) >= 110u ); // 평균 60 fps, 짝수 프레임은 주기에 조금 못 미친다

    fastNow += 1.0;
    SW_EXPECT_EQUAL( 1u, countDrawn( fast, fastNow, 4u, 1.0 / 480.0, 1.0 / 480.0 ) ); // 1 초 멈춘 뒤 — 밀린 60 번을 몰아 그리지 않는다
}

SW_TEST_FILE_END()
