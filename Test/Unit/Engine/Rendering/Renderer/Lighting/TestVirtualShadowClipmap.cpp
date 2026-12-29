#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FrameVirtualShadow.h"
#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"
#include "Engine/Rendering/Renderer/Lighting/VirtualShadowClipmap.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestVirtualShadowClipmap )
using namespace sw;

namespace
{
    /** @struct VirtualShadowClipmapTestAccess @brief `VirtualShadowClipmap` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VirtualShadowClipmapTestAccess
    {
        static constexpr const utf8* kMapSlotField = "_mapSlot";
        static constexpr const utf8* kMakeKey = "makeKey";
        static constexpr const utf8* kComputeResolutionBias = "computeResolutionBias";

        static bool   isPageResident( const VirtualShadowClipmap& self, uint32 level, int32 pageX, int32 pageY ) { return ContainerUtil::contains( test::ReflectedFieldRead::readReference<unordered_map<uint64, uint32>>( self, kMapSlotField ), test::ReflectedMethod<uint64( uint32, int32, int32 )>::callStatic<VirtualShadowClipmap>( kMakeKey, level, pageX, pageY ) ); }
        static uint32 computeResolutionBias( const array<uint32, VirtualShadowClipmap::kLevelCount>& arrRequestCount, uint32 previousBias ) { return test::ReflectedMethod<uint32( const array<uint32, VirtualShadowClipmap::kLevelCount>&, uint32 )>::callStatic<VirtualShadowClipmap>( kComputeResolutionBias, arrRequestCount, previousBias ); }
    };
} // namespace

// 가상 그림자 클립맵의 CPU 규칙(주소 · 상한 · LRU · 무효화)을 GPU 없이 본다. 그림은 시나리오 game.lighting.virtual_shadow 가 본다.

namespace
{
    struct VirtualShadowClipmapTestInternal
    {
        static constexpr float32 kShadowDistance = 80.0f;
        static constexpr uint32  kCoarsest       = VirtualShadowClipmap::kLevelCount - 1u;

        /** @brief 거의 곧게 내려오는 빛과, @p eye 에서 +Z 를 살짝 내려다보는 원근 카메라입니다. 카메라를 XZ 로 옮기면 빛 깊이가 그대로다(빛이 -Y 일 때). */
        static VirtualShadowInput makeInput( const float3& eye )
        {
            VirtualShadowInput input{};
            input._lightViewProj  = float4x4::makeLookAt( float3{ 0.0f, 100.0f, 0.0f }, float3::Zero, float3::UnitZ ) * float4x4::makeOrthographic( 100.0f, 100.0f, 0.1f, 300.0f );
            input._cameraViewProj = float4x4::makeLookAt( eye, eye + float3{ 0.0f, -0.3f, 1.0f }, float3::Up ) * float4x4::makePerspectiveFieldOfView( 1.0471976f, 16.0f / 9.0f, 0.1f, 500.0f );
            input._cameraPosition = eye;
            input._shadowDistance = kShadowDistance;
            return input;
        }

        static uint32 countDraws( const VirtualShadowClipmap& clipmap, bool bCoarsest )
        {
            uint32 count = 0;
            for ( const VirtualShadowPageDraw& draw : clipmap.getPageDraws() )
            {
                if ( ( draw._level == kCoarsest ) == bCoarsest )
                    ++count;
            }
            return count;
        }

        static uint64 makeName( const VirtualShadowPageDraw& draw )
        {
            return ( static_cast<uint64>( draw._level ) << 40u ) | ( static_cast<uint64>( draw._pageX + 1000 ) << 20u ) | static_cast<uint64>( draw._pageY + 1000 );
        }

        /** @brief 더 그릴 페이지가 없을 때까지 같은 입력을 돌립니다. 끝내 남으면 false 입니다. */
        static bool updateUntilResident( VirtualShadowClipmap& clipmap, const VirtualShadowInput& input )
        {
            for ( uint32 frame = 0; frame < 64; ++frame )
            {
                clipmap.update( input );
                if ( clipmap.getPageDraws().empty() )
                    return true;
            }
            return false;
        }
    };
} // namespace

/**
 * @brief [VirtualShadowClipmapTest] 첫 프레임은 가장 거친 레벨을 모두 그려 바로 켜지고, 고운 레벨은 상한까지만 그린다. 서 있는 카메라는 몇 프레임 뒤 그리는 페이지가 없다
 */
SW_TEST_CASE( VirtualShadowClipmapTest, CoarseLevelIsImmediateAndFineLevelsAreBudgeted )
{
    using Internal = VirtualShadowClipmapTestInternal;
    const sw::VirtualShadowInput input = Internal::makeInput( sw::float3{ 0.0f, 5.0f, 0.0f } );
    sw::VirtualShadowClipmap     clipmap;
    clipmap.update( input );
    SW_EXPECT_TRUE( clipmap.isActive() );
    SW_EXPECT_TRUE( Internal::countDraws( clipmap, true ) > 0u );
    SW_EXPECT_TRUE( Internal::countDraws( clipmap, false ) <= sw::VirtualShadowClipmap::kFinePagesPerFrame );
    SW_EXPECT_EQUAL( clipmap.getResidentPageCount(), static_cast<uint32>( clipmap.getPageDraws().size() ) );
    for ( const sw::VirtualShadowPageDraw& draw : clipmap.getPageDraws() )
    {
        SW_EXPECT_TRUE( VirtualShadowClipmapTestAccess::isPageResident( clipmap, draw._level, draw._pageX, draw._pageY ) );
    }

    clipmap.update( input );
    SW_EXPECT_EQUAL( Internal::countDraws( clipmap, true ), 0u );
    SW_REQUIRE_TRUE( Internal::updateUntilResident( clipmap, input ) );
    SW_EXPECT_TRUE( clipmap.isActive() );
    sw::float4x4 cullViewProj{};
    SW_EXPECT_FALSE( clipmap.tryMakeLevelCullViewProj( Internal::kCoarsest, cullViewProj ) );
}

/**
 * @brief [VirtualShadowClipmapTest] 같은 월드 페이지는 카메라가 움직여도 같은 뷰-투영이다(텍셀이 기어 다니지 않는다). 컬링 뷰-투영은 그 레벨의 페이지를 덮는다
 */
SW_TEST_CASE( VirtualShadowClipmapTest, PagesStayFixedInTheWorldWhenTheCameraMoves )
{
    using Internal = VirtualShadowClipmapTestInternal;
    sw::VirtualShadowClipmap first;
    first.update( Internal::makeInput( sw::float3{ 0.0f, 5.0f, 0.0f } ) );
    sw::unordered_map<uint64, sw::float4x4> mapViewProj;
    for ( const sw::VirtualShadowPageDraw& draw : first.getPageDraws() )
    {
        mapViewProj.emplace( Internal::makeName( draw ), draw._viewProj );
    }

    sw::VirtualShadowClipmap second;
    second.update( Internal::makeInput( sw::float3{ 3.0f, 5.0f, 2.0f } ) );
    uint32       shared = 0;
    sw::float4x4 cullViewProj{};
    SW_REQUIRE_TRUE( second.tryMakeLevelCullViewProj( Internal::kCoarsest, cullViewProj ) );
    for ( const sw::VirtualShadowPageDraw& draw : second.getPageDraws() )
    {
        const auto it = mapViewProj.find( Internal::makeName( draw ) );
        if ( it != mapViewProj.end() )
        {
            SW_EXPECT_TRUE( sw::Memory::compare( &it->second, &draw._viewProj, sizeof( sw::float4x4 ) ) == 0 );
            ++shared;
        }
        if ( draw._level != Internal::kCoarsest )
            continue;
        const sw::float4 center = sw::float4::transform( sw::float4{ 0.0f, 0.0f, 0.5f, 1.0f }, draw._viewProj.inverse() );
        const sw::float4 inCull = sw::float4::transform( center, cullViewProj );
        SW_EXPECT_TRUE( -1.0f <= inCull._x && inCull._x <= 1.0f );
        SW_EXPECT_TRUE( -1.0f <= inCull._y && inCull._y <= 1.0f );
    }
    SW_EXPECT_TRUE( shared > 0u );
}

/**
 * @brief [VirtualShadowClipmapTest] 풀이 차면 가장 오래 안 쓴 페이지를 밀어낸다. 이번 프레임의 거친 페이지는 늘 자리를 받는다
 */
SW_TEST_CASE( VirtualShadowClipmapTest, PoolEvictsTheOldestPages )
{
    using Internal = VirtualShadowClipmapTestInternal;
    sw::VirtualShadowClipmap clipmap;
    clipmap.update( Internal::makeInput( sw::float3{ 0.0f, 5.0f, 0.0f } ) );
    SW_REQUIRE_TRUE( clipmap.getPageDraws().empty() == false );
    const sw::VirtualShadowPageDraw first = clipmap.getPageDraws().front();

    for ( uint32 step = 1; step <= 40; ++step )
    {
        clipmap.update( Internal::makeInput( sw::float3{ 500.0f * static_cast<float32>( step ), 5.0f, 0.0f } ) );
        SW_EXPECT_TRUE( clipmap.isActive() );
        SW_EXPECT_TRUE( clipmap.getResidentPageCount() <= sw::VirtualShadowClipmap::kPoolSlotCount );
    }
    SW_EXPECT_FALSE( VirtualShadowClipmapTestAccess::isPageResident( clipmap, first._level, first._pageX, first._pageY ) );
}

/**
 * @brief [VirtualShadowClipmapTest] 정적 메시 세대 · 빛 방향이 바뀌면 모두 다시 그리고, 빠진 배치가 있던 페이지는 다음 프레임에 다시 그린다
 */
SW_TEST_CASE( VirtualShadowClipmapTest, SceneAndLightChangesInvalidate )
{
    using Internal = VirtualShadowClipmapTestInternal;
    sw::VirtualShadowInput   input = Internal::makeInput( sw::float3{ 0.0f, 5.0f, 0.0f } );
    sw::VirtualShadowClipmap clipmap;
    SW_REQUIRE_TRUE( Internal::updateUntilResident( clipmap, input ) );

    input._staticGeneration = 1;
    clipmap.update( input );
    SW_EXPECT_TRUE( Internal::countDraws( clipmap, true ) > 0u );
    SW_EXPECT_EQUAL( clipmap.getResidentPageCount(), static_cast<uint32>( clipmap.getPageDraws().size() ) );

    const uint32 drawn = static_cast<uint32>( clipmap.getPageDraws().size() );
    clipmap.markIncomplete();
    SW_EXPECT_EQUAL( clipmap.getResidentPageCount(), 0u );
    clipmap.update( input );
    SW_EXPECT_EQUAL( static_cast<uint32>( clipmap.getPageDraws().size() ), drawn );

    SW_REQUIRE_TRUE( Internal::updateUntilResident( clipmap, input ) );
    // 거리의 끝자리 흔들림은 페이지를 버리지 않는다
    input._shadowDistance *= 1.001f;
    clipmap.update( input );
    SW_EXPECT_TRUE( clipmap.getPageDraws().empty() );

    input._lightViewProj = sw::float4x4::makeLookAt( sw::float3{ 30.0f, 100.0f, 20.0f }, sw::float3::Zero, sw::float3::UnitZ ) * sw::float4x4::makeOrthographic( 100.0f, 100.0f, 0.1f, 300.0f );
    clipmap.update( input );
    SW_EXPECT_TRUE( Internal::countDraws( clipmap, true ) > 0u );

    input._shadowDistance = 0.0f;
    clipmap.update( input );
    SW_EXPECT_FALSE( clipmap.isActive() );
    SW_EXPECT_EQUAL( clipmap.getResidentPageCount(), 0u );
}

/** @brief [VirtualShadowClipmapTest] 풀은 엔진 텍스처 칸으로 읽으므로 고정 칸 백엔드(DX11 · GL)도 켜고, 단계 텍스처 한도가 16 인 WebGPU 만 끈다 */
SW_TEST_CASE( VirtualShadowClipmapTest, OnlyWebLacksTheTexturesForThePool )
{
    for ( const sw::RHIBackend backend : { sw::RHIBackend::DirectX11, sw::RHIBackend::DirectX12, sw::RHIBackend::Vulkan, sw::RHIBackend::OpenGL } )
    {
        SW_EXPECT_TRUE( sw::FrameVirtualShadow::isSupported( backend ) );
    }
    SW_EXPECT_FALSE( sw::FrameVirtualShadow::isSupported( sw::RHIBackend::WebGPU ) );
}

/**
 * @brief [VirtualShadowClipmapTest] 셰이더가 읽는 원소는 `kElementCount` 개이고, 페이지 표의 0 아닌 칸은 창 안의 상주 페이지 수다
 */
SW_TEST_CASE( VirtualShadowClipmapTest, PageTableListsResidentPages )
{
    using Internal = VirtualShadowClipmapTestInternal;
    sw::VirtualShadowClipmap clipmap;
    clipmap.update( Internal::makeInput( sw::float3{ 0.0f, 5.0f, 0.0f } ) );
    sw::vector<sw::GPULight> listElement;
    clipmap.appendElements( listElement );
    SW_REQUIRE_EQUAL( listElement.size(), static_cast<size_t>( sw::VirtualShadowClipmap::kElementCount ) );

    uint32 entryCount = 0;
    for ( size_t index = sw::VirtualShadowClipmap::kHeaderElements; index < listElement.size(); ++index )
    {
        const sw::GPULight& element = listElement[index];
        for ( const sw::float4* pVector : { &element._positionRadius, &element._colorIntensity, &element._directionType, &element._params, &element._extra } )
        {
            entryCount += pVector->_x > 0.0f ? 1u : 0u;
            entryCount += pVector->_y > 0.0f ? 1u : 0u;
            entryCount += pVector->_z > 0.0f ? 1u : 0u;
            entryCount += pVector->_w > 0.0f ? 1u : 0u;
        }
    }
    SW_EXPECT_EQUAL( entryCount, clipmap.getResidentPageCount() );
}

/**
 * @brief [VirtualShadowClipmapTest] 해상도 바이어스는 풀에 넘치면 바로 오르고, 여유(풀의 3/4)가 생길 때까지 내리지 않으며, 가장 거친 레벨은 남긴다
 */
SW_TEST_CASE( VirtualShadowClipmapTest, ResolutionBiasRisesAtOnceAndFallsWithHeadroom )
{
    using Clipmap = sw::VirtualShadowClipmap;
    constexpr uint32 kPool = Clipmap::kPoolSlotCount;
    using Counts           = sw::array<uint32, Clipmap::kLevelCount>;
    SW_EXPECT_EQUAL( VirtualShadowClipmapTestAccess::computeResolutionBias( Counts{ 10, 10, 10, 10 }, 0u ), 0u );
    SW_EXPECT_EQUAL( VirtualShadowClipmapTestAccess::computeResolutionBias( Counts{ kPool, 10, 10, 10 }, 0u ), 1u );
    // 고운 레벨을 다시 받으면 풀의 3/4 를 넘는다 — 그대로 둔다
    SW_EXPECT_EQUAL( VirtualShadowClipmapTestAccess::computeResolutionBias( Counts{ kPool - 40u, 10, 10, 10 }, 1u ), 1u );
    SW_EXPECT_EQUAL( VirtualShadowClipmapTestAccess::computeResolutionBias( Counts{ 20, 10, 10, 10 }, 1u ), 0u );
    SW_EXPECT_EQUAL( VirtualShadowClipmapTestAccess::computeResolutionBias( Counts{ kPool, kPool, kPool, kPool }, 0u ), Clipmap::kLevelCount - 1u );
}

/**
 * @brief [VirtualShadowClipmapTest] 깊이 타일이 하늘뿐이면 고운 페이지를 요청하지 않고(거친 레벨은 남는다), 가까운 면을 덮으면 그 둘레만 요청한다
 */
SW_TEST_CASE( VirtualShadowClipmapTest, DepthTilesKeepOnlyVisibleFinePages )
{
    using Internal = VirtualShadowClipmapTestInternal;
    sw::VirtualShadowInput   input = Internal::makeInput( sw::float3{ 0.0f, 5.0f, 0.0f } );
    sw::OcclusionTileSnapshot tiles;
    tiles._viewProj         = input._cameraViewProj;
    tiles._columns          = 1;
    tiles._rows             = 1;
    tiles._tileSize         = 16;
    tiles._depthWidth       = 16.0f;
    tiles._depthHeight      = 16.0f;
    tiles._listTileDepth    = { 1.0f };
    tiles._listTileMinDepth = { 1.0f };
    input._pDepthTiles      = &tiles;

    sw::VirtualShadowClipmap sky;
    sky.update( input );
    SW_EXPECT_TRUE( sky.isActive() );
    SW_EXPECT_EQUAL( Internal::countDraws( sky, false ), 0u );

    const sw::float4 ahead  = sw::float4::transform( sw::float4{ 0.0f, 3.5f, 5.0f, 1.0f }, input._cameraViewProj );
    tiles._listTileDepth    = { ahead._z / ahead._w };
    tiles._listTileMinDepth = tiles._listTileDepth;
    sw::VirtualShadowClipmap marked;
    SW_REQUIRE_TRUE( Internal::updateUntilResident( marked, input ) );
    input._pDepthTiles = nullptr;
    sw::VirtualShadowClipmap unmarked;
    SW_REQUIRE_TRUE( Internal::updateUntilResident( unmarked, input ) );
    SW_EXPECT_TRUE( marked.getResidentPageCount() <= unmarked.getResidentPageCount() );
    SW_EXPECT_TRUE( marked.getResidentPageCount() > sky.getResidentPageCount() );
}

SW_TEST_FILE_END()
