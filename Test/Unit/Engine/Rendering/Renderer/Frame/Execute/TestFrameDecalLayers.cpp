// FrameDecalLayersTest — 데칼의 렌더 레이어: 컴포넌트 값이 그리기 값으로 가고, Decal 패스는 뷰 레이어에 들지 않는 데칼에서 인스턴스 묶음을 끊는다.
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameDecalLayers )

using namespace sw;

namespace
{
    struct FrameDecalLayersTestUtil
    {
        static FrameRenderState::FrameDecalDraw makeDraw( uint32 renderLayerMask, uint32 albedoSRV )
        {
            FrameRenderState::FrameDecalDraw draw;
            draw._renderLayerMask  = renderLayerMask;
            draw._arrTextureSRV[0] = RHITextureSRVIndex{ albedoSRV };
            return draw;
        }
    };
    using Util = FrameDecalLayersTestUtil;
} // namespace

/** @brief [FrameDecalLayersTest] 데칼은 메시와 같이 레이어 0 에 들고, 컴포넌트에 적은 레이어가 그리기 값으로 간다 */
SW_TEST_CASE( FrameDecalLayersTest, DecalDrawDataCarriesRenderLayers )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Decal" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    DecalComponent* pDecal = pObject->addComponent<DecalComponent>();
    SW_REQUIRE_NOT_NULL( pDecal );
    DecalDrawData data;
    pDecal->writeDrawData( data );
    SW_EXPECT_EQUAL( 1u, data._renderLayerMask );
    SW_EXPECT_EQUAL( PrimitiveRenderFlags{}._renderLayerMask, data._renderLayerMask ); // 메시 기본값과 같은 레이어
}

/** @brief [FrameDecalLayersTest] 인스턴스 묶음은 뷰 레이어에 들지 않는 데칼에서 끊기고, 에뮬 백엔드는 텍스처가 다른 이웃에서도 끊긴다 */
SW_TEST_CASE( FrameDecalLayersTest, DrawRunsStopAtDecalsOutsideTheViewLayers )
{
    // 레이어: 0, 0, 1, 0 — 뷰는 레이어 0 만 본다(마스크 1).
    const vector<FrameRenderState::FrameDecalDraw> listDecal = { Util::makeDraw( 1u, 7u ), Util::makeDraw( 1u, 8u ), Util::makeDraw( 2u, 7u ), Util::makeDraw( 1u, 7u ) };
    constexpr uint32                               kViewMask = 1u;
    SW_EXPECT_TRUE( listDecal[0].isInLayers( kViewMask ) );
    SW_EXPECT_FALSE( listDecal[2].isInLayers( kViewMask ) );
    SW_EXPECT_TRUE( listDecal[2].isInLayers( 0xFFFFFFFFu ) ); // 모든 레이어를 보는 카메라(기본값)는 다 그린다

    // 네이티브 bindless: 텍스처와 상관없이 뷰에 드는 이웃을 묶고, 레이어 1 데칼에서 끊는다.
    SW_EXPECT_EQUAL( 2u, FrameRenderState::FrameDecalDraw::findDrawRunEnd( listDecal, 0, kViewMask, true ) );
    SW_EXPECT_EQUAL( 4u, FrameRenderState::FrameDecalDraw::findDrawRunEnd( listDecal, 3, kViewMask, true ) );
    // 에뮬 백엔드: 텍스처가 다른 둘째에서 끊는다.
    SW_EXPECT_EQUAL( 1u, FrameRenderState::FrameDecalDraw::findDrawRunEnd( listDecal, 0, kViewMask, false ) );
    // 모든 레이어를 보는 뷰는 레이어 1 데칼도 이어 묶는다.
    SW_EXPECT_EQUAL( 4u, FrameRenderState::FrameDecalDraw::findDrawRunEnd( listDecal, 0, 0xFFFFFFFFu, true ) );
}

SW_TEST_FILE_END()
