#include "pch.h"

#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/Texture/TextureLayerBakeRequest.h"

#include "shared/common/root_constant_blocks.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTextureLayerBakeRequest )
using namespace sw;

namespace
{
    /** @struct TextureLayerBakeConstantsTestAccess @brief `TextureLayerBakeConstants` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextureLayerBakeConstantsTestAccess
    {
        static constexpr const utf8* kAt = "at";

        static float32 decodeUnorm16( uint32 step, float32 minValue, float32 maxValue )
        {
            return minValue + static_cast<float32>( step & TextureLayerBakeConstants::kUnorm16Max ) / static_cast<float32>( TextureLayerBakeConstants::kUnorm16Max ) * ( maxValue - minValue );
        }
        static uint32& at( TextureLayerBakeConstants& self, TextureLayerBakeConstants::RootDword dword ) { return test::ReflectedMethod<uint32&( TextureLayerBakeConstants::RootDword )>::call( self, kAt, dword ); }
    };
} // namespace

// TextureLayerBakeTest — UV 공간 층 굽기의 루트 상수 묶음(layer_bake.hlsl 과 같은 배치)과 결과 · 작업 타깃 번갈기. 디바이스 없음(nogpu).

/**
 * @brief [TextureLayerBakeTest] 층 값이 셰이더가 푸는 비트 자리에 담긴다
 * @details 색은 r 이 낮은 바이트, 이동 · 영역은 [0,1] 16 비트 둘, 크기는 [0.01, 4], 회전은 [−180, 180] 의 낮은 16 비트에 섞기 · 배치 · 대칭 깃발이 위에 붙는다.
 */
SW_TEST_CASE( TextureLayerBakeTest, PacksLayerIntoShaderLayout )
{
    using Constants = sw::TextureLayerBakeConstants;
    sw::TextureLayerBakeLayer layer{};
    layer._color           = sw::float4{ 1.0f, 0.0f, 0.5f, 0.25f };
    layer._offset          = sw::float2{ 0.25f, 0.75f };
    layer._scale           = sw::float2{ 2.0f, Constants::kMinScale };
    layer._rotationRadians = sw::MathUtil::kHalfPi;
    layer._regionMin       = sw::float2{ 0.5f, 0.0f };
    layer._regionMax       = sw::float2{ 1.0f, 0.5f };
    layer._roughness       = 0.2f;
    layer._roughnessWeight = 1.0f;
    layer._blend           = 2;
    layer._bPlaced         = SW_TRUE;
    layer._bMirror         = SW_TRUE;

    Constants constants{};
    constants.packLayer( layer );
    const uint32 color = TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Color );
    SW_EXPECT_EQUAL( 255u, color & 0xFFu );
    SW_EXPECT_EQUAL( 0u, ( color >> 8 ) & 0xFFu );
    SW_EXPECT_EQUAL( 128u, ( color >> 16 ) & 0xFFu );
    SW_EXPECT_EQUAL( 64u, color >> 24 );
    SW_EXPECT_NEAR( 0.25f, TextureLayerBakeConstantsTestAccess::decodeUnorm16( TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Offset ), 0.0f, 1.0f ), 1e-4f );
    SW_EXPECT_NEAR( 0.75f, TextureLayerBakeConstantsTestAccess::decodeUnorm16( TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Offset ) >> 16, 0.0f, 1.0f ), 1e-4f );
    SW_EXPECT_NEAR( 2.0f, TextureLayerBakeConstantsTestAccess::decodeUnorm16( TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Scale ), Constants::kMinScale, Constants::kMaxScale ), 1e-3f );
    SW_EXPECT_NEAR( Constants::kMinScale, TextureLayerBakeConstantsTestAccess::decodeUnorm16( TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Scale ) >> 16, Constants::kMinScale, Constants::kMaxScale ), 1e-4f );
    const uint32 rotationFlags = TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::RotationFlags );
    SW_EXPECT_NEAR( 90.0f, TextureLayerBakeConstantsTestAccess::decodeUnorm16( rotationFlags, -Constants::kMaxRotation, Constants::kMaxRotation ), 0.01f );
    SW_EXPECT_EQUAL( 2u, shadermath::LayerBakePacking::unpackBlend( rotationFlags ) );
    SW_EXPECT_TRUE( shadermath::LayerBakePacking::isPlaced( rotationFlags ) );
    SW_EXPECT_TRUE( shadermath::LayerBakePacking::isMirrored( rotationFlags ) );
    SW_EXPECT_NEAR( 0.5f, TextureLayerBakeConstantsTestAccess::decodeUnorm16( TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::RegionMin ), 0.0f, 1.0f ), 1e-4f );
    SW_EXPECT_NEAR( 0.5f, TextureLayerBakeConstantsTestAccess::decodeUnorm16( TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::RegionMax ) >> 16, 0.0f, 1.0f ), 1e-4f );
    SW_EXPECT_EQUAL( 51u, TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Surface ) & 0xFFu );
    SW_EXPECT_EQUAL( 255u, ( TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Surface ) >> 8 ) & 0xFFu );
    // 텍스처 칸은 그리는 쪽이 채운다 — 묶음이 건드리지 않는다.
    SW_EXPECT_EQUAL( 0u, TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Mask ) );
    SW_EXPECT_TRUE( Constants::kRootDwordCount <= 16u ); // 네 백엔드 공통 루트 상수 한도(shaderslot::kRootConstantDwords)
}

/**
 * @brief [TextureLayerBakeTest] 범위 밖 값은 끝에서 자르고 회전 · 대칭이 없는 층은 깃발이 없다
 */
SW_TEST_CASE( TextureLayerBakeTest, ClampsOutOfRangeValues )
{
    using Constants = sw::TextureLayerBakeConstants;
    SW_EXPECT_EQUAL( 0u, Constants::encodeUnorm16( -1.0f, 0.0f, 1.0f ) );
    SW_EXPECT_EQUAL( 65535u, Constants::encodeUnorm16( 9.0f, 0.0f, 1.0f ) );
    sw::TextureLayerBakeLayer plain{};
    plain._roughness = 2.0f; // 8 비트 칸도 끝에서 자른다
    Constants constants{};
    constants.packLayer( plain );
    SW_EXPECT_EQUAL( 255u, TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::Surface ) & 0xFFu );
    const uint32 rotationFlags = TextureLayerBakeConstantsTestAccess::at( constants, Constants::RootDword::RotationFlags );
    SW_EXPECT_FALSE( shadermath::LayerBakePacking::isPlaced( rotationFlags ) || shadermath::LayerBakePacking::isMirrored( rotationFlags ) );
}

/**
 * @brief [TextureLayerBakeTest] 마지막 그리기가 결과 타깃에 떨어지게 뒤에서부터 번갈아 짚는다
 * @details 층 셋이면 결과 · 작업 · 결과, 넷이면 작업 · 결과 · 작업 · 결과. 층이 없으면 밑을 옮기는 한 번이 결과다.
 */
SW_TEST_CASE( TextureLayerBakeTest, LastDrawLandsOnResult )
{
    sw::TextureLayerBakeRequest request{};
    SW_EXPECT_EQUAL( 1u, request.getDrawCount() );
    SW_EXPECT_TRUE( request.writesResult( 0 ) );
    request._listLayer.resize( 3 );
    SW_EXPECT_TRUE( request.writesResult( 0 ) );
    SW_EXPECT_FALSE( request.writesResult( 1 ) );
    SW_EXPECT_TRUE( request.writesResult( 2 ) );
    request._listLayer.resize( 4 );
    SW_EXPECT_FALSE( request.writesResult( 0 ) );
    SW_EXPECT_TRUE( request.writesResult( 3 ) );
}

/**
 * @brief [TextureLayerBakeTest] 결과를 놓은 굽기는 버리고, 고르지 않은 굽기는 그릴 목록에 들지 않는다
 * @details 변이: 놓은 결과를 미루면 다시 오지 않을 굽기가 줄에 영영 남고, 고르기 없이 바로 가져가면 이번 프레임에 끝난 텍스처(셰이더에는 아직 로드 중 텍스처)로 구워 굳는다.
 */
SW_TEST_CASE( TextureLayerBakeTest, OnlySelectedBakesAreTaken )
{
    sw::TextureCache            cache;
    sw::TextureLayerBakeRequest request;
    request._base          = "textures/base.dds";
    request._albedoTarget  = "rendertarget/test_bake_albedo";
    request._surfaceTarget = "rendertarget/test_bake_surface";
    cache.getLayerBakes().request( request );
    SW_EXPECT_EQUAL( 1u, cache.countLoadsInFlight() ); // 사진은 굽기를 기다린다
    sw::vector<sw::TextureLayerBakeRequest> listTaken;
    cache.getLayerBakes().take( listTaken );
    SW_EXPECT_TRUE( listTaken.empty() ); // 아직 고르지 않았다
    cache.getLayerBakes().selectReady( cache ); // 결과 타깃을 쥔 곳이 없다
    cache.getLayerBakes().take( listTaken );
    SW_EXPECT_TRUE( listTaken.empty() );
}

/**
 * @brief [TextureLayerBakeTest] 같은 결과의 굽기는 하나만 남고, 미룬 옛 굽기는 그사이 맡긴 새 굽기를 덮지 않는다
 * @details 변이: 미루기가 같은 결과를 보지 않고 넣으면 굽기가 둘이 되어 옛 층이 새 층 위에 그려진다. 결과 타깃이 다르면 따로 남는다.
 */
SW_TEST_CASE( TextureLayerBakeTest, OneBakePerResultTarget )
{
    sw::TextureLayerBakeQueue   queue;
    sw::TextureLayerBakeRequest request;
    queue.request( request ); // 결과 타깃이 없는 굽기는 받지 않는다
    SW_EXPECT_EQUAL( 0u, queue.getWaitingCount() );
    request._albedoTarget = "rendertarget/test_bake_first";
    queue.request( request );
    queue.request( request );
    queue.defer( request );
    SW_EXPECT_EQUAL( 1u, queue.getWaitingCount() );
    request._albedoTarget = "rendertarget/test_bake_second";
    queue.defer( request );
    SW_EXPECT_EQUAL( 2u, queue.getWaitingCount() );
}

/**
 * @brief [TextureLayerBakeTest] 구운 기록은 맡길 때 적어 둔 번호 뒤에 그린 같은 결과만 알리고, 최근 `kHistoryCount` 개만 남는다
 * @details 변이: 번호를 보지 않으면 앞서 구운 옛 결과를 새 결과로 알려 머티리얼을 먼저 바꾼다.
 */
SW_TEST_CASE( TextureLayerBakeTest, BakedHistoryFollowsSerial )
{
    sw::TextureLayerBakeQueue queue;
    const sw::string          target = "rendertarget/test_bake_history";
    const uint32              before = queue.getSerial();
    queue.recordBaked( target );
    SW_EXPECT_TRUE( queue.wasBakedAfter( target, before ) );
    SW_EXPECT_FALSE( queue.wasBakedAfter( target, queue.getSerial() ) );
    SW_EXPECT_FALSE( queue.wasBakedAfter( "rendertarget/test_bake_other", before ) );
    for ( uint32 index = 0; index < sw::TextureLayerBakeQueue::kHistoryCount; ++index )
    {
        queue.recordBaked( "rendertarget/test_bake_other" );
    }
    SW_EXPECT_FALSE( queue.wasBakedAfter( target, before ) );
}

SW_TEST_FILE_END()
