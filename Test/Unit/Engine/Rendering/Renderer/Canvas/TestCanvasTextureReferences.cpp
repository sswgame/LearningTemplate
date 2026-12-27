// CanvasTextureLeasesTest: 렌더 텍스처 대상 크기를 float 에서 텍스처 크기로 바꾸는 입구(nogpu).
#include "pch.h"

#include "Core/Base/Constants.h"

#include "Engine/Rendering/Renderer/Canvas/CanvasTextureReferences.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestCanvasTextureReferences )

/**
 * @brief [CanvasTextureLeasesTest] 대상 크기는 1 ~ `constant::texture::kMaxDimension2D` 만 받고 음수 · 0 · NaN · 무한 · 상한 초과는 거절한다
 * @details 변이: float 를 바로 정수로 바꾸면 음수 · NaN 은 미정의 동작이고, 0 크기 대상은 캐시가 말없이 버려 대상이 그려지지 않는다.
 */
SW_TEST_CASE( CanvasTextureLeasesTest, TargetExtentRejectsInvalidFloatSizes )
{
    uint32 width  = 0;
    uint32 height = 0;
    SW_REQUIRE_TRUE( sw::CanvasTextureReferences::toTargetExtent( 256.75f, 128.0f, width, height ) );
    SW_EXPECT_EQUAL( 256u, width );
    SW_EXPECT_EQUAL( 128u, height );

    const float32 kMax          = static_cast<float32>( sw::constant::texture::kMaxDimension2D );
    const float32 invalidArray[]  = { -1.0f, 0.0f, 0.5f, kMax + 1.0f, std::numeric_limits<float32>::quiet_NaN(), std::numeric_limits<float32>::infinity() };
    for ( const float32 size : invalidArray )
    {
        SW_EXPECT_FALSE( sw::CanvasTextureReferences::toTargetExtent( size, 64.0f, width, height ) );
        SW_EXPECT_FALSE( sw::CanvasTextureReferences::toTargetExtent( 64.0f, size, width, height ) );
    }
    SW_EXPECT_TRUE( sw::CanvasTextureReferences::toTargetExtent( kMax, kMax, width, height ) );
}

SW_TEST_FILE_END()
