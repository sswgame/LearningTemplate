#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/Rendering/Renderer/Lighting/LightGrid.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/GPUTestLight.h"

namespace sw
{
    /** @struct GPULightBufferTestAccess @brief `GPULightBuffer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPULightBufferTestAccess
    {
        static uint32 cullLightsToLimit( vector<GPULight>& inoutLights, uint32 limit, const vector<float4x4>& viewProjs, vector<uint32>& outSourceToKept, GPULightBuffer::LightCullScratch& inoutScratch ) { return GPULightBuffer::cullLightsToLimit( inoutLights, limit, viewProjs, outSourceToKept, inoutScratch ); }
    };

    /** @struct LightGridTestAccess @brief `LightGrid` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LightGridTestAccess
    {
        static void collectLights( const LightGrid& self, const float3& worldPosition, vector<uint32>& outLightIndices )
        {
            namespace grid = shaderslot::lightgrid;
            outLightIndices.clear();
            if ( self._words.empty() )
                return;
            const uint32 indexBase   = self._words[grid::kWordIndexBase];
            const uint32 globalCount = self._words[grid::kWordGlobalCount];
            for ( uint32 entry = 0; entry < globalCount; ++entry )
            {
                outLightIndices.push_back( self._words[indexBase + entry] );
            }
            const uint32 clusterWord = self._words[grid::kWordClusterBase] + self.computeClusterIndex( worldPosition ) * grid::kWordsPerCluster;
            const uint32 first       = self._words[clusterWord];
            const uint32 count       = self._words[clusterWord + 1u];
            for ( uint32 entry = 0; entry < count; ++entry )
            {
                outLightIndices.push_back( self._words[indexBase + first + entry] );
            }
        }

        static uint32 getGlobalLightCount( const LightGrid& self )
        {
            return self._words.empty() ? 0u : self._words[shaderslot::lightgrid::kWordGlobalCount];
        }

        static uint32 getClusterLightCount( const LightGrid& self, uint32 clusterIndex )
        {
            namespace grid = shaderslot::lightgrid;
            if ( self._words.empty() || clusterIndex >= shaderslot::lightgrid::kClusterCount )
                return 0u;
            return self._words[self._words[grid::kWordClusterBase] + clusterIndex * grid::kWordsPerCluster + 1u];
        }
        static uint32 computeClusterIndex( const LightGrid& self, const float3& worldPosition ) { return self.computeClusterIndex( worldPosition ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestLightGrid )
using namespace sw;

// 라이트 그리드(클러스터드 라이팅 CPU 생산자)를 GPU 없이 본다. 조회(`LightGrid::collectLights`)는 셰이더 커서(lighting.hlsli LightCursor::begin)와 같은 식이다.

namespace
{
    struct LightGridTestInternal
    {
        /** @brief 원근 카메라의 뷰-투영입니다(눈 · 바라보는 점 · 16:9 · 세로 60°, 근 0.1 · 원 500 m). */
        static float4x4 makePerspectiveViewProj( const float3& eye, const float3& target )
        {
            return float4x4::makeLookAt( eye, target, float3::Up ) * float4x4::makePerspectiveFieldOfView( 1.0471976f, 16.0f / 9.0f, 0.1f, 500.0f );
        }

        static bool containsLight( const vector<uint32>& lightIndices, uint32 lightIndex )
        {
            for ( const uint32 index : lightIndices )
            {
                if ( index == lightIndex )
                    return true;
            }
            return false;
        }

        static GPULight makeTyped( uint32 lightType, const float3& position, float32 radius )
        {
            GPULight light       = test::GPUTestLight::makePoint( position, radius );
            light._directionType = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( lightType ) };
            return light;
        }

        /** @brief 방향광 · 가까운 점광 · 카메라 뒤 점광 · 먼 점광 · 자유 모양 2D 빛(변 둘)의 목록입니다(원소 7). */
        static vector<GPULight> makeList()
        {
            vector<GPULight> lights;
            lights.push_back( makeTyped( shaderslot::kLightTypeDirectional, float3{}, 0.0f ) );
            lights.push_back( test::GPUTestLight::makePoint( float3{ 0.0f, 2.0f, 10.0f }, 5.0f ) );
            lights.push_back( test::GPUTestLight::makePoint( float3{ 0.0f, 2.0f, -50.0f }, 5.0f ) );
            lights.push_back( test::GPUTestLight::makePoint( float3{ 0.0f, 2.0f, 200.0f }, 5.0f ) );
            lights.push_back( makeTyped( shaderslot::kLightTypeFreeform2D, float3{ 0.0f, 2.0f, 20.0f }, 5.0f ) );
            lights.push_back( makeTyped( shaderslot::kLightTypeFreeform2DEdge, float3{}, 0.0f ) );
            lights.push_back( makeTyped( shaderslot::kLightTypeFreeform2DEdge, float3{}, 0.0f ) );
            return lights;
        }
    };
} // namespace

/**
 * @brief [LightGridTest] 점광 경계 구 안의 점은 그 점의 클러스터 목록에서 그 점광을 받고, 방향광은 어디서나 전역 구간으로 받는다
 * @details 보수적 범위의 계약이다 — 빠지면 그 픽셀이 라이트를 잃는다. 구 안의 점을 격자로 훑는다(카메라 앞, 화면 안팎 모두).
 */
SW_TEST_CASE( LightGridTest, PointsInsideALightSphereSeeThatLight )
{
    using Internal                    = LightGridTestInternal;
    const sw::float4x4       viewProj = Internal::makePerspectiveViewProj( sw::float3{ 0.0f, 2.0f, -10.0f }, sw::float3{ 0.0f, 1.0f, 0.0f } );
    sw::vector<sw::GPULight> lights;
    lights.push_back( sw::test::GPUTestLight::makeDirectional( sw::float3{ 0.0f, -1.0f, 0.0f } ) );
    lights.push_back( sw::test::GPUTestLight::makePoint( sw::float3{ -3.0f, 1.0f, 4.0f }, 2.5f ) );
    lights.push_back( sw::test::GPUTestLight::makePoint( sw::float3{ 4.0f, 0.5f, 30.0f }, 6.0f ) );
    lights.push_back( sw::test::GPUTestLight::makePoint( sw::float3{ 0.0f, 2.0f, -9.0f }, 3.0f ) ); // 카메라를 감싼다

    sw::LightGrid grid;
    SW_REQUIRE_TRUE( grid.populate( viewProj, lights.data(), static_cast<uint32>( lights.size() ) ) );
    SW_EXPECT_EQUAL( LightGridTestAccess::getGlobalLightCount( grid ), 1u );
    // 단어 수는 목록 시작 + 담은 항목 수다(헤더의 항목 수 단어가 그 수다 — GPU 생산자도 같은 단어를 쓴다).
    const uint32 entryCount = grid.getWords()[sw::shaderslot::lightgrid::kWordEntryCount];
    SW_EXPECT_EQUAL( grid.getWords().size(), static_cast<size_t>( sw::shaderslot::lightgrid::kIndexBase + entryCount ) );

    sw::vector<uint32> foundList;
    for ( uint32 lightIndex = 1; lightIndex < static_cast<uint32>( lights.size() ); ++lightIndex )
    {
        const sw::float4& sphere = lights[lightIndex]._positionRadius;
        for ( int32 stepX = -3; stepX <= 3; ++stepX )
        {
            for ( int32 stepY = -3; stepY <= 3; ++stepY )
            {
                for ( int32 stepZ = -3; stepZ <= 3; ++stepZ )
                {
                    const sw::float3 offset{ static_cast<float32>( stepX ), static_cast<float32>( stepY ), static_cast<float32>( stepZ ) };
                    const sw::float3 scaled = offset * ( sphere._w * 0.3f );
                    if ( scaled.getLength() >= sphere._w )
                        continue;
                    const sw::float3 point = sw::float3{ sphere._x, sphere._y, sphere._z } + scaled;
                    LightGridTestAccess::collectLights( grid, point, foundList );
                    sw::fixed_string<sw::constant::buffer::kMax128> message;
                    formatstring( message, "light %# missing at cluster %#", lightIndex, LightGridTestAccess::computeClusterIndex( grid, point ) );
                    SW_EXPECT_TRUE_MSG( Internal::containsLight( foundList, lightIndex ), message );
                    SW_EXPECT_TRUE( Internal::containsLight( foundList, 0u ) );
                }
            }
        }
    }
}

/**
 * @brief [LightGridTest] 라이트에서 먼 클러스터는 그 라이트를 받지 않고, 카메라 뒤 · 화면 밖 라이트는 어느 클러스터에도 없다 — 컬링이 실제로 일어난다
 */
SW_TEST_CASE( LightGridTest, FarClustersAndHiddenLightsAreCulled )
{
    using Internal                    = LightGridTestInternal;
    const sw::float4x4       viewProj = Internal::makePerspectiveViewProj( sw::float3{ 0.0f, 2.0f, -10.0f }, sw::float3{ 0.0f, 1.0f, 0.0f } );
    sw::vector<sw::GPULight> lights;
    lights.push_back( sw::test::GPUTestLight::makePoint( sw::float3{ -3.0f, 1.0f, 4.0f }, 1.0f ) );
    lights.push_back( sw::test::GPUTestLight::makePoint( sw::float3{ 0.0f, 2.0f, -40.0f }, 2.0f ) ); // 카메라 뒤
    lights.push_back( sw::test::GPUTestLight::makePoint( sw::float3{ 200.0f, 2.0f, 5.0f }, 2.0f ) ); // 화면 밖
    sw::LightGrid grid;
    SW_REQUIRE_TRUE( grid.populate( viewProj, lights.data(), static_cast<uint32>( lights.size() ) ) );
    SW_EXPECT_EQUAL( LightGridTestAccess::getGlobalLightCount( grid ), 0u );

    sw::vector<uint32> foundList;
    LightGridTestAccess::collectLights( grid, sw::float3{ 5.0f, 1.0f, 60.0f }, foundList );
    SW_EXPECT_FALSE( Internal::containsLight( foundList, 0u ) );

    uint32 entryCount = 0;
    for ( uint32 cluster = 0; cluster < sw::shaderslot::lightgrid::kClusterCount; ++cluster )
    {
        entryCount += LightGridTestAccess::getClusterLightCount( grid, cluster );
    }
    SW_EXPECT_TRUE( entryCount > 0u );
    sw::fixed_string<sw::constant::buffer::kMax128> message;
    formatstring( message, "작은 점광 하나가 클러스터 %# 개를 덮는다", entryCount );
    SW_EXPECT_TRUE_MSG( entryCount < sw::shaderslot::lightgrid::kClusterCount / 8u, message );
    const sw::vector<uint32>& words  = grid.getWords();
    const uint32              indexBase = words[sw::shaderslot::lightgrid::kWordIndexBase];
    for ( uint32 entry = 0; entry < entryCount; ++entry )
    {
        SW_EXPECT_EQUAL( words[indexBase + entry], 0u ); // 숨은 두 라이트(1, 2)는 목록에 없다
    }
}

/**
 * @brief [LightGridTest] 직교 카메라도 같은 형식이다(깊이는 NDC z 의 선형 조각) — 경계 구 안의 점이 그 라이트를 받는다
 */
SW_TEST_CASE( LightGridTest, OrthographicViewUsesLinearSlices )
{
    using Internal                    = LightGridTestInternal;
    const sw::float4x4       viewProj = sw::float4x4::makeLookAt( sw::float3{ 0.0f, 50.0f, -50.0f }, sw::float3::Zero, sw::float3::Up ) *
                                        sw::float4x4::makeOrthographic( 40.0f, 22.5f, 0.1f, 200.0f );
    sw::vector<sw::GPULight> lights{ sw::test::GPUTestLight::makePoint( sw::float3{ 3.0f, 0.0f, 2.0f }, 2.0f ) };
    sw::LightGrid            grid;
    SW_REQUIRE_TRUE( grid.populate( viewProj, lights.data(), 1u ) );
    SW_EXPECT_EQUAL( grid.getWords()[sw::shaderslot::lightgrid::kWordPerspective], 0u );
    sw::vector<uint32> foundList;
    for ( const sw::float3& offset : {
              sw::float3{0.0f, 0.0f,  0.0f},
              sw::float3{1.5f, 0.0f,  0.0f},
              sw::float3{0.0f, 1.5f,  0.0f},
              sw::float3{0.0f, 0.0f, -1.5f}
    } )
    {
        LightGridTestAccess::collectLights( grid, sw::float3{ 3.0f, 0.0f, 2.0f } + offset, foundList );
        SW_EXPECT_TRUE( Internal::containsLight( foundList, 0u ) );
    }
    LightGridTestAccess::collectLights( grid, sw::float3{ -15.0f, 0.0f, -8.0f }, foundList );
    SW_EXPECT_FALSE( Internal::containsLight( foundList, 0u ) );
}

/**
 * @brief [LightGridTest] 상한 안이면 빛 목록과 번호가 그대로다
 */
SW_TEST_CASE( LightGridTest, FrameLightCullKeepsListWithinLimit )
{
    using Internal                           = LightGridTestInternal;
    sw::vector<sw::GPULight>       lights = Internal::makeList();
    sw::vector<uint32>             maps{ 9u };
    sw::GPULightBuffer::LightCullScratch scratch;
    const sw::vector<sw::float4x4> viewProjs{ LightGridTestInternal::makePerspectiveViewProj( sw::float3{ 0.0f, 2.0f, 0.0f }, sw::float3{ 0.0f, 2.0f, 10.0f } ) };
    SW_EXPECT_EQUAL( GPULightBufferTestAccess::cullLightsToLimit( lights, 7u, viewProjs, maps, scratch ), 7u );
    SW_EXPECT_EQUAL( lights.size(), static_cast<size_t>( 7 ) );
    SW_EXPECT_TRUE( maps.empty() );
}

/**
 * @brief [LightGridTest] 상한을 넘으면 뷰 밖의 빛을 빼고 중요도 순서로 고르며, 꼬리 원소(자유 모양 2D 빛의 변)는 머리와 함께 남거나 빠진다(감사 RN-3)
 * @details 상한 5 — 방향광(늘) · 가까운 점광 · 2D 빛(셋) 이 남고, 카메라 뒤 점광은 뷰 밖이라 빠지고, 먼 점광은 중요도가 낮아 자리가 없다.
 *          상한 4 — 2D 빛(셋)은 들어가지 않아 통째로 빠지고 먼 점광이 그 자리에 든다. 남은 원소는 원래 순서다.
 */
SW_TEST_CASE( LightGridTest, FrameLightCullDropsOutsideViewAndLeastImportant )
{
    using Internal                       = LightGridTestInternal;
    const uint32                   kNone = sw::constant::invalid_index::kUint32;
    const sw::vector<sw::float4x4> viewProjs{ LightGridTestInternal::makePerspectiveViewProj( sw::float3{ 0.0f, 2.0f, 0.0f }, sw::float3{ 0.0f, 2.0f, 10.0f } ) };

    sw::vector<sw::GPULight> lights = Internal::makeList();
    sw::vector<uint32>       maps;
    sw::GPULightBuffer::LightCullScratch scratch;
    SW_REQUIRE_EQUAL( GPULightBufferTestAccess::cullLightsToLimit( lights, 5u, viewProjs, maps, scratch ), 5u );
    SW_REQUIRE_EQUAL( maps.size(), static_cast<size_t>( 7 ) );
    SW_EXPECT_EQUAL( maps[0], 0u );
    SW_EXPECT_EQUAL( maps[1], 1u );
    SW_EXPECT_EQUAL( maps[2], kNone ); // 카메라 뒤
    SW_EXPECT_EQUAL( maps[3], kNone ); // 자리 없음
    SW_EXPECT_EQUAL( maps[4], 2u );
    SW_EXPECT_EQUAL( maps[5], 3u );
    SW_EXPECT_EQUAL( maps[6], 4u );
    SW_EXPECT_NEAR( lights[2]._directionType._w, static_cast<float32>( sw::shaderslot::kLightTypeFreeform2D ), 1e-6f );
    SW_EXPECT_NEAR( lights[4]._directionType._w, static_cast<float32>( sw::shaderslot::kLightTypeFreeform2DEdge ), 1e-6f );

    sw::vector<sw::GPULight> smallList = Internal::makeList();
    SW_REQUIRE_EQUAL( GPULightBufferTestAccess::cullLightsToLimit( smallList, 4u, viewProjs, maps, scratch ), 3u );
    SW_EXPECT_EQUAL( maps[3], 2u ); // 먼 점광이 든다
    SW_EXPECT_EQUAL( maps[4], kNone );
    SW_EXPECT_EQUAL( maps[5], kNone );
    SW_EXPECT_EQUAL( maps[6], kNone );
    SW_EXPECT_NEAR( smallList[2]._positionRadius._z, 200.0f, 1e-4f );
}

/**
 * @brief [LightGridTest] 3D 빛의 확장 원소는 머리와 한 단위로 남거나 빠지고, 남은 머리의 `_extra.w` 는 당긴 뒤의 확장 원소 자리를 가리킨다
 * @details 앞의 약한 점광이 빠지면 뒤 스폿 · 확장 원소가 한 칸 당겨진다. 번호를 다시 적지 않으면 셰이더가 엉뚱한 원소를 확장으로 읽는다.
 */
SW_TEST_CASE( LightGridTest, FrameLightCullKeepsExtensionWithItsLightAndRelinks )
{
    using Internal = LightGridTestInternal;
    sw::vector<sw::GPULight> lights;
    lights.push_back( test::GPUTestLight::makePoint( sw::float3{ 0.0f, 0.0f, 0.0f }, 0.5f ) ); // 약해서 빠진다
    sw::GPULight spot = Internal::makeTyped( sw::shaderslot::kLightTypeSpot, sw::float3{ 0.0f, 0.0f, 5.0f }, 8.0f );
    sw::GPULightExtension::linkHead( spot, 2u );
    lights.push_back( spot );
    sw::GPULightExtension extension{};
    extension._lightingChannels = 0b10u;
    lights.push_back( extension.makeElement() );
    lights.push_back( test::GPUTestLight::makePoint( sw::float3{ 0.0f, 0.0f, 9.0f }, 4.0f ) );

    sw::vector<uint32> maps;
    sw::GPULightBuffer::LightCullScratch scratch;
    SW_REQUIRE_EQUAL( GPULightBufferTestAccess::cullLightsToLimit( lights, 3u, sw::vector<sw::float4x4>{}, maps, scratch ), 3u );
    SW_EXPECT_EQUAL( maps[0], sw::constant::invalid_index::kUint32 );
    SW_EXPECT_EQUAL( maps[1], 0u );
    SW_EXPECT_EQUAL( maps[2], 1u );
    SW_EXPECT_NEAR( lights[0]._extra._w, 1.0f, 0.0f ); // 당긴 뒤의 확장 자리
    SW_EXPECT_NEAR( lights[1]._directionType._w, static_cast<float32>( sw::shaderslot::kLightTypeExtension ), 0.0f );
    SW_EXPECT_NEAR( lights[1]._positionRadius._x, 2.0f, 0.0f );

    // 상한이 확장을 포함한 단위보다 작으면 단위가 통째로 빠진다(머리만 남아 확장 번호가 버퍼 밖을 가리키지 않는다).
    sw::vector<sw::GPULight> tightList;
    tightList.push_back( spot );
    tightList.push_back( extension.makeElement() );
    tightList.push_back( test::GPUTestLight::makePoint( sw::float3{ 0.0f, 0.0f, 9.0f }, 0.1f ) );
    SW_REQUIRE_EQUAL( GPULightBufferTestAccess::cullLightsToLimit( tightList, 1u, sw::vector<sw::float4x4>{}, maps, scratch ), 1u );
    SW_EXPECT_NEAR( tightList[0]._directionType._w, static_cast<float32>( sw::shaderslot::kLightTypePoint ), 0.0f );
}

/**
 * @brief [LightGridTest] 뷰가 없으면 절두체 판정 없이 세기 × 반경 순서다 — 카메라 뒤 자리의 빛도 남을 수 있다
 */
SW_TEST_CASE( LightGridTest, FrameLightCullWithoutViewsUsesPowerTimesRadius )
{
    sw::vector<sw::GPULight> lights;
    lights.push_back( test::GPUTestLight::makePoint( sw::float3{ 0.0f, 0.0f, 0.0f }, 2.0f ) );
    lights.push_back( test::GPUTestLight::makePoint( sw::float3{ 0.0f, 0.0f, -50.0f }, 8.0f ) );
    lights.push_back( test::GPUTestLight::makePoint( sw::float3{ 0.0f, 0.0f, 9.0f }, 4.0f ) );
    sw::vector<uint32> maps;
    sw::GPULightBuffer::LightCullScratch scratch;
    SW_REQUIRE_EQUAL( GPULightBufferTestAccess::cullLightsToLimit( lights, 2u, sw::vector<sw::float4x4>{}, maps, scratch ), 2u );
    SW_EXPECT_EQUAL( maps[0], sw::constant::invalid_index::kUint32 );
    SW_EXPECT_EQUAL( maps[1], 0u );
    SW_EXPECT_EQUAL( maps[2], 1u );
}

SW_TEST_FILE_END()
