// TextureStreamingDemandTest — 씬 스트리밍 (라) 우선순위 공유: 텍스처 요구는 큰 화면 크기와 급한 스트리밍 우선순위를 남긴다. 우선순위는 셀 읽기와 같은 값 그대로 IO 우선순위다.
#include "pch.h"

#include "Core/Base/AsyncLoadState.h"

#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTextureStreamingDemand )

using namespace sw;

/** @brief [TextureStreamingDemandTest] 합치면 화면 크기는 큰 값, 우선순위는 급한 값이 남는다 — 둘은 따로 고른다 */
SW_TEST_CASE( TextureStreamingDemandTest, MergeKeepsLargestSizeAndMostUrgentPriority )
{
    TextureStreamingDemand demand{ 0.25f, Priority::Normal };
    demand.merge( TextureStreamingDemand{ 0.1f, Priority::High } );
    SW_EXPECT_EQUAL( 0.25f, demand._screenSize );
    SW_EXPECT_TRUE( demand._priority == Priority::High );
    demand.merge( TextureStreamingDemand{ 0.5f, Priority::Lowest } );
    SW_EXPECT_EQUAL( 0.5f, demand._screenSize );
    SW_EXPECT_TRUE( demand._priority == Priority::High );
}

SW_TEST_FILE_END()
