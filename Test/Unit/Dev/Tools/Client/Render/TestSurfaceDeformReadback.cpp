// 표면 변형 층의 사본 요청(SurfaceDeformSnapshotRequest) — 물은 때까지 넣은 자국이 다 풀린 프레임의 사본만 답한다(nogpu).
#include "pch.h"

#include "Dev/Tools/Client/Render/SurfaceDeformReadback.h"

#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSurfaceDeformReadback )

using namespace sw;

namespace
{
    struct SurfaceDeformReadbackTestUtil
    {
        static shared_ptr<SurfaceDeformLayer> makeLayer()
        {
            SurfaceDeformLayer::Desc desc;
            desc._resolution = 16;
            desc._extent     = 1.0f;
            desc._depthRange = 0.1f;
            return make_shared<SurfaceDeformLayer>( desc, float2{} );
        }
        static uint64 publishFrame( SurfaceDeformLayer& layer ) { return layer.publishFrame( 0.0f, span<const SurfaceDeformLayer::StampCommand>{} ); }
        static void   answer( SurfaceDeformSnapshotRequest& request, const shared_ptr<SurfaceDeformLayer>& pLayer, uint64 frameSerial )
        {
            SurfaceDeformSnapshot snapshot;
            snapshot._frameSerial = frameSerial;
            request.publish( pLayer, std::move( snapshot ) );
        }
    };
    using Util = SurfaceDeformReadbackTestUtil;
} // namespace

/**
 * @brief [SurfaceDeformReadbackTest] 물은 뒤에 게시한 프레임의 사본만 받고, 받은 사본은 그 게임 프레임 동안만 답하며, 층이 바뀌면 앞 층의 사본을 버린다
 * @details 변이: 물은 프레임보다 앞선 사본을 받으면 방금 낸 물결을 두고 "잔잔하다" 고 답한다.
 */
SW_TEST_CASE( SurfaceDeformReadbackTest, AnswersOnlyFramesPublishedAfterTheRequest )
{
    const shared_ptr<SurfaceDeformLayer> pLayer = Util::makeLayer();
    SurfaceDeformSnapshotRequest         request;
    uint64                               minimumSerial = 0;
    SW_EXPECT_NULL( request.findPending( minimumSerial ).get() );

    const uint64 asked = Util::publishFrame( *pLayer );
    SW_EXPECT_NULL( request.findOrRequest( pLayer ).get() );
    SW_EXPECT_TRUE( request.findPending( minimumSerial ) == pLayer );
    SW_EXPECT_EQUAL( asked + 1, minimumSerial );
    Util::answer( request, pLayer, asked );
    SW_EXPECT_NULL( request.findOrRequest( pLayer ).get() );

    const uint64 drawn = Util::publishFrame( *pLayer );
    Util::answer( request, pLayer, drawn );
    SW_EXPECT_NOT_NULL( request.findOrRequest( pLayer ).get() );
    SW_EXPECT_NOT_NULL( request.findOrRequest( pLayer ).get() ); // 같은 프레임의 다른 감시 값
    SW_EXPECT_NULL( request.findPending( minimumSerial ).get() );

    (void)Util::publishFrame( *pLayer );
    SW_EXPECT_NULL( request.findOrRequest( pLayer ).get() );
    SW_EXPECT_TRUE( request.findPending( minimumSerial ) == pLayer );

    const shared_ptr<SurfaceDeformLayer> pOther = Util::makeLayer();
    SW_EXPECT_NULL( request.findOrRequest( pOther ).get() );
    Util::answer( request, pLayer, drawn + 10 );
    SW_EXPECT_NULL( request.findOrRequest( pOther ).get() );
}

SW_TEST_FILE_END()
