// LensFlareTest — 렌즈 플레어 스프라이트의 투영 · 가장자리 감쇠 · 축 위 자리 · 가림 몫과, 빛 하나가 원소 수만큼의 스프라이트로 펼쳐지는지(nogpu).
// 뷰-투영은 단위 행렬이다 — 월드 xy 가 곧 NDC 이고 z 가 깊이, w 는 1(점) · 0(방향)이다. GPU 의 가림(lens_flare.hlsl)은 이 파일의 CPU 기준 구현으로 본다.
#include "pch.h"

#include "Core/Math/MatrixMath.h"

#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Renderer/Lighting/LensFlareSpriteBuffer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLensFlare )

using namespace sw;

namespace
{
    /** @struct LensFlareSpriteBufferTestAccess @brief `LensFlareSpriteBuffer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LensFlareSpriteBufferTestAccess
    {
        static constexpr const utf8* kProjectLight         = "projectLight";
        static constexpr const utf8* kComputeEdgeFade      = "computeEdgeFade";
        static constexpr const utf8* kComputeElementCenter = "computeElementCenter";

        static bool    projectLight( const LensFlareRequest& request, const float4x4& viewProj, float3& outNdcDepth ) { return test::ReflectedMethod<bool( const LensFlareRequest&, const float4x4&, float3& )>::callStatic<LensFlareSpriteBuffer>( kProjectLight, request, viewProj, outNdcDepth ); }
        static float32 computeEdgeFade( const float2& ndc, float32 edgeFade ) { return test::ReflectedMethod<float32( const float2&, float32 )>::callStatic<LensFlareSpriteBuffer>( kComputeEdgeFade, ndc, edgeFade ); }
        static float2  computeElementCenter( const float2& lightNdc, float32 axisPosition ) { return test::ReflectedMethod<float2( const float2&, float32 )>::callStatic<LensFlareSpriteBuffer>( kComputeElementCenter, lightNdc, axisPosition ); }
    };

    struct LensFlareTestUtil
    {
        /** @brief 가림 깊이 여유입니다(셰이더 kLensFlareDepthBias 와 같은 값). */
        static constexpr float32 kDepthBias = SW_LENS_FLARE_DEPTH_BIAS;

        /** @brief 깊이 표본 중 빛을 가리지 않은 몫입니다. lens_flare.hlsl `computeVisibility` 의 CPU 기준 구현이고, 셰이더 식을 고치면 여기도 고친다. */
        static float32 computeVisibility( const float32* pSampleDepth, uint32 sampleCount, float32 lightDepth )
        {
            uint32 visibleCount = 0;
            for ( uint32 sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex )
            {
                visibleCount += pSampleDepth[sampleIndex] >= lightDepth - kDepthBias ? 1u : 0u;
            }
            return static_cast<float32>( visibleCount ) / static_cast<float32>( sampleCount );
        }

        /** @brief 원소 둘(빛 자리의 빛무리 · 가운데 너머 고스트)인 플레어입니다. */
        static shared_ptr<const LensFlareAsset> makeAsset( float32 edgeFade )
        {
            shared_ptr<LensFlareAsset> pAsset = make_shared<LensFlareAsset>();
            LensFlareElement           glow;
            glow._shape        = LensFlareShape::Glow;
            glow._axisPosition = 0.0f;
            glow._size         = 0.1f;
            glow._color        = float3{ 1.0f, 1.0f, 1.0f };
            LensFlareElement ghost;
            ghost._shape        = LensFlareShape::Disc;
            ghost._axisPosition = 1.5f;
            ghost._size         = 0.05f;
            ghost._color        = float3{ 0.5f, 0.25f, 1.0f };
            pAsset->_listElement.push_back( glow );
            pAsset->_listElement.push_back( ghost );
            pAsset->_edgeFade        = edgeFade;
            pAsset->_occlusionRadius = 0.02f;
            return pAsset;
        }

        static LensFlareRequest makePointRequest( const float3& position )
        {
            LensFlareRequest request;
            request._position = position;
            request._color    = float3{ 2.0f, 2.0f, 2.0f };
            request._pAsset   = makeAsset( 0.2f );
            return request;
        }
    };
} // namespace

/** @brief [LensFlareTest] 점광은 화면 안이면 NDC 와 깊이를 낸다. 화면 밖 · 깊이 범위 밖은 플레어가 없다 */
SW_TEST_CASE( LensFlareTest, ProjectsPointLightInsideScreenOnly )
{
    float3 ndcDepth{};
    SW_EXPECT_TRUE( LensFlareSpriteBufferTestAccess::projectLight( LensFlareTestUtil::makePointRequest( float3{ 0.5f, -0.25f, 0.3f } ), float4x4::Identity, ndcDepth ) );
    SW_EXPECT_NEAR( 0.5f, ndcDepth._x, 1e-6f );
    SW_EXPECT_NEAR( -0.25f, ndcDepth._y, 1e-6f );
    SW_EXPECT_NEAR( 0.3f, ndcDepth._z, 1e-6f );
    SW_EXPECT_FALSE( LensFlareSpriteBufferTestAccess::projectLight( LensFlareTestUtil::makePointRequest( float3{ 1.5f, 0.0f, 0.3f } ), float4x4::Identity, ndcDepth ) );
    SW_EXPECT_FALSE( LensFlareSpriteBufferTestAccess::projectLight( LensFlareTestUtil::makePointRequest( float3{ 0.0f, 0.0f, 1.5f } ), float4x4::Identity, ndcDepth ) );
}

/** @brief [LensFlareTest] 방향광은 빛이 오는 쪽(나아가는 방향의 반대)을 무한히 먼 점으로 투영하고 깊이는 1 이다. w 가 0 이하(카메라 뒤)면 없다 */
SW_TEST_CASE( LensFlareTest, ProjectsDirectionalLightAtFarPlane )
{
    LensFlareRequest request = LensFlareTestUtil::makePointRequest( float3{} );
    request._bDirectional    = SW_TRUE;
    request._direction       = float3{ 0.0f, 0.0f, -1.0f }; // 빛은 +z 쪽에서 온다
    float3 ndcDepth{};
    // 단위 행렬에서 방향(w 0)의 투영 w 는 0 이다 — 카메라 면 위의 점이라 그릴 수 없다.
    SW_EXPECT_FALSE( LensFlareSpriteBufferTestAccess::projectLight( request, float4x4::Identity, ndcDepth ) );

    float4x4 viewProj  = float4x4::Identity;
    viewProj._34       = 1.0f; // w = z + w(원근의 w 처럼 — 방향은 w 0 이라 z 가 된다)
    request._direction = float3{ -0.2f, 0.0f, -1.0f };
    SW_REQUIRE_TRUE( LensFlareSpriteBufferTestAccess::projectLight( request, viewProj, ndcDepth ) );
    SW_EXPECT_NEAR( 0.2f, ndcDepth._x, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, ndcDepth._z, 0.0f );
    request._direction = float3{ 0.0f, 0.0f, 1.0f }; // 빛이 카메라 뒤에서 온다
    SW_EXPECT_FALSE( LensFlareSpriteBufferTestAccess::projectLight( request, viewProj, ndcDepth ) );
}

/** @brief [LensFlareTest] 가장자리 감쇠는 가운데 1, 감쇠 폭 안에서 끝까지 거리에 비례, 화면 끝에서 0 이다. 폭 0 이면 화면 안은 1 이다 */
SW_TEST_CASE( LensFlareTest, EdgeFadeFallsTowardScreenBorder )
{
    SW_EXPECT_NEAR( 1.0f, LensFlareSpriteBufferTestAccess::computeEdgeFade( float2{ 0.0f, 0.0f }, 0.2f ), 0.0f );
    SW_EXPECT_NEAR( 0.5f, LensFlareSpriteBufferTestAccess::computeEdgeFade( float2{ 0.9f, 0.1f }, 0.2f ), 1e-5f );
    SW_EXPECT_NEAR( 0.0f, LensFlareSpriteBufferTestAccess::computeEdgeFade( float2{ 0.2f, -1.0f }, 0.2f ), 1e-6f );
    SW_EXPECT_NEAR( 1.0f, LensFlareSpriteBufferTestAccess::computeEdgeFade( float2{ 0.99f, 0.0f }, 0.0f ), 0.0f );
}

/** @brief [LensFlareTest] 원소 자리는 빛(0) → 가운데(1) 축 위이고 1 너머는 반대쪽이다 */
SW_TEST_CASE( LensFlareTest, ElementCenterFollowsLightAxis )
{
    const float2 light{ 0.6f, -0.4f };
    const float2 atLight  = LensFlareSpriteBufferTestAccess::computeElementCenter( light, 0.0f );
    const float2 atCenter = LensFlareSpriteBufferTestAccess::computeElementCenter( light, 1.0f );
    const float2 mirrored = LensFlareSpriteBufferTestAccess::computeElementCenter( light, 2.0f );
    SW_EXPECT_NEAR( 0.6f, atLight._x, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, atCenter._x, 1e-6f );
    SW_EXPECT_NEAR( -0.6f, mirrored._x, 1e-6f );
    SW_EXPECT_NEAR( 0.4f, mirrored._y, 1e-6f );
}

/** @brief [LensFlareTest] 가림 몫은 빛 깊이 - 여유 이상인 표본의 비율이다 — 모두 앞에 있으면 0, 하늘(1)이면 방향광이 다 보인다 */
SW_TEST_CASE( LensFlareTest, VisibilityCountsUnoccludedSamples )
{
    const float32 arrHalf[4]{ 0.2f, 0.9f, 0.9f, 0.2f };
    SW_EXPECT_NEAR( 0.5f, LensFlareTestUtil::computeVisibility( arrHalf, 4, 0.5f ), 1e-6f );
    const float32 arrSky[3]{ 1.0f, 1.0f, 1.0f };
    SW_EXPECT_NEAR( 1.0f, LensFlareTestUtil::computeVisibility( arrSky, 3, 1.0f ), 0.0f );
    const float32 arrBlocked[2]{ 0.3f, 0.3f };
    SW_EXPECT_NEAR( 0.0f, LensFlareTestUtil::computeVisibility( arrBlocked, 2, 0.6f ), 0.0f );
    // 빛 자리의 표면(같은 깊이)은 가리지 않는다 — 여유 안이다.
    const float32 arrSame[1]{ 0.5f - LensFlareTestUtil::kDepthBias * 0.5f };
    SW_EXPECT_NEAR( 1.0f, LensFlareTestUtil::computeVisibility( arrSame, 1, 0.5f ), 0.0f );
}

/** @brief [LensFlareTest] 화면 안 빛 하나는 원소 수만큼의 스프라이트가 되고(색 = 빛 × 원소, 크기는 화면비로 가로를 줄인다), 화면 밖 빛은 스프라이트가 없다 */
SW_TEST_CASE( LensFlareTest, BuildsOneSpritePerElement )
{
    vector<LensFlareRequest> listRequest;
    listRequest.push_back( LensFlareTestUtil::makePointRequest( float3{ 0.4f, 0.2f, 0.5f } ) );
    listRequest.push_back( LensFlareTestUtil::makePointRequest( float3{ 3.0f, 0.0f, 0.5f } ) ); // 화면 밖
    vector<LensFlareSprite>                    listSprite;
    vector<LensFlareSpriteBuffer::DrawRange>   listRange;
    vector<LensFlareSpriteBuffer::ImageSprite> listImage;
    LensFlareSpriteBuffer::computeSprites( listRequest, float4x4::Identity, 2.0f, listSprite, listRange, listImage );
    SW_REQUIRE_EQUAL( size_t( 2 ), listSprite.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRange.size() ); // 절차적 모양뿐이라 텍스처 없는 구간 하나
    SW_EXPECT_TRUE( listRange[0]._pTexturePath == nullptr );
    SW_EXPECT_EQUAL( 2u, listRange[0]._spriteCount );
    const LensFlareSprite& glow  = listSprite[0];
    const LensFlareSprite& ghost = listSprite[1];
    SW_EXPECT_NEAR( 0.4f, glow._centerHalfSize._x, 1e-6f );
    SW_EXPECT_NEAR( 0.2f, glow._centerHalfSize._w, 1e-6f );   // 반지름 0.1 × NDC 높이 2
    SW_EXPECT_NEAR( 0.1f, glow._centerHalfSize._z, 1e-6f );   // 화면비 2 로 가로를 줄인다
    SW_EXPECT_NEAR( -0.2f, ghost._centerHalfSize._x, 1e-6f ); // 축 위 1.5
    SW_EXPECT_NEAR( 0.5f, ghost._colorShape._y, 1e-6f );      // 빛 2 × 원소 0.25
    SW_EXPECT_NEAR( static_cast<float32>( LensFlareShape::Disc ), ghost._colorShape._w, 0.0f );
    SW_EXPECT_NEAR( 0.7f, glow._lightUVKernel._x, 1e-6f ); // u = 0.4 / 2 + 0.5
    SW_EXPECT_NEAR( 0.4f, glow._lightUVKernel._y, 1e-6f ); // v = 0.5 - 0.2 / 2
    SW_EXPECT_NEAR( 0.5f, glow._depthFade._x, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, glow._depthFade._y, 0.0f );
}

/**
 * @brief [LensFlareTest] 빛이 모두 화면 밖인 프레임은 스프라이트 수가 0 이다 — 뷰 패스 고르기가 이 수로 렌즈 플레어 패스를 뺀다(`ViewPassSceneState::_bLensFlares`)
 * @details 변이: `prepare` 가 지난 수를 남기면 빛이 화면 밖으로 나간 프레임에도 지난 스프라이트를 그린다.
 */
SW_TEST_CASE( LensFlareTest, OffScreenLightsLeaveNoSprites )
{
    test::FakeRHIDevice   device;
    LensFlareSpriteBuffer buffer;
    const RHIUploadPhase  phase = RHIUploadPhaseTestAccess::open( device );
    buffer.prepare( phase, { LensFlareTestUtil::makePointRequest( float3{ 0.4f, 0.2f, 0.5f } ) }, float4x4::Identity, 2.0f );
    SW_EXPECT_EQUAL( 2u, buffer.getSpriteCount() );
    buffer.prepare( phase, { LensFlareTestUtil::makePointRequest( float3{ 3.0f, 0.0f, 0.5f } ) }, float4x4::Identity, 2.0f );
    SW_EXPECT_EQUAL( 0u, buffer.getSpriteCount() );
    SW_EXPECT_TRUE( buffer.getDrawRanges().empty() );
    buffer.release( &device );
}

/** @brief [LensFlareTest] Image 원소는 절차적 구간 뒤에 텍스처 경로마다 한 구간으로 묶인다 — 같은 텍스처는 빛이 달라도 한 그리기다 */
SW_TEST_CASE( LensFlareTest, GroupsImageSpritesByTexture )
{
    const auto makeImage = []( const char* pPath )
    {
        LensFlareElement element;
        element._shape        = LensFlareShape::Image;
        element._axisPosition = 0.5f;
        element._size         = 0.05f;
        element._color        = float3{ 1.0f, 1.0f, 1.0f };
        const bool bParsed    = ValueSerializer::parseTextValue( MutableValueAddress{ &element._texture }, hashed_string( "DataPath" ), pPath,
                                                                 SerializeContext::getDefault( SerializePurpose::Authoring ) );
        SW_EXPECT_TRUE( bParsed );
        return element;
    };
    shared_ptr<LensFlareAsset> pAsset = make_shared<LensFlareAsset>();
    pAsset->_listElement.push_back( makeImage( "engine/textures/test/flare_b.dds" ) );
    pAsset->_listElement.push_back( LensFlareTestUtil::makeAsset( 0.2f )->_listElement[0] ); // 빛무리(절차적)
    pAsset->_listElement.push_back( makeImage( "engine/textures/test/flare_a.dds" ) );
    pAsset->_listElement.push_back( makeImage( "engine/textures/test/flare_b.dds" ) );
    pAsset->_edgeFade        = 0.2f;
    pAsset->_occlusionRadius = 0.02f;

    vector<LensFlareRequest> listRequest;
    LensFlareRequest         request = LensFlareTestUtil::makePointRequest( float3{ 0.1f, 0.1f, 0.5f } );
    request._pAsset                  = pAsset;
    listRequest.push_back( request );
    listRequest.push_back( request ); // 둘째 빛도 같은 텍스처를 쓴다

    vector<LensFlareSprite>                    listSprite;
    vector<LensFlareSpriteBuffer::DrawRange>   listRange;
    vector<LensFlareSpriteBuffer::ImageSprite> listImage;
    LensFlareSpriteBuffer::computeSprites( listRequest, float4x4::Identity, 1.0f, listSprite, listRange, listImage );
    SW_REQUIRE_EQUAL( size_t( 8 ), listSprite.size() );
    SW_REQUIRE_EQUAL( size_t( 3 ), listRange.size() );
    SW_EXPECT_TRUE( listRange[0]._pTexturePath == nullptr );
    SW_EXPECT_EQUAL( 0u, listRange[0]._firstSprite );
    SW_EXPECT_EQUAL( 2u, listRange[0]._spriteCount );
    SW_REQUIRE_TRUE( listRange[1]._pTexturePath != nullptr );
    SW_EXPECT_TRUE( *listRange[1]._pTexturePath == string_view( "engine/textures/test/flare_a.dds" ) );
    SW_EXPECT_EQUAL( 2u, listRange[1]._firstSprite );
    SW_EXPECT_EQUAL( 2u, listRange[1]._spriteCount );
    SW_REQUIRE_TRUE( listRange[2]._pTexturePath != nullptr );
    SW_EXPECT_TRUE( *listRange[2]._pTexturePath == string_view( "engine/textures/test/flare_b.dds" ) );
    SW_EXPECT_EQUAL( 4u, listRange[2]._firstSprite );
    SW_EXPECT_EQUAL( 4u, listRange[2]._spriteCount );
}

SW_TEST_FILE_END()
