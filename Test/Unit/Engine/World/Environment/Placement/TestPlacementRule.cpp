// 규칙 기반 배치(2D · 3D 공용 코어) — 결정성 · 필터 · 최소 거리 · 제외 영역 · 밀도 레이어 · 2D 타일 표면 · 월드 행렬.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Environment/Placement/PlacementRule.h"
#include "Engine/World/Environment/Placement/PlacementTileSurface.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPlacementRule )

using namespace sw;

namespace
{
    /** @struct PlacementTileSurfaceTestAccess @brief `PlacementTileSurface` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlacementTileSurfaceTestAccess
    {
        static constexpr const utf8* kGetTileAt = "getTileAt";

        static uint8 getTileAt( const PlacementTileSurface& self, const float2& planePosition ) { return test::ReflectedMethod<uint8( const float2& )>::call( self, kGetTileAt, planePosition ); }
    };

    /** @brief 테스트용 해석 표면 — x < 50 은 기울기 0.5(경사 약 26.6 도), 그 밖은 평평하다. 높이는 x × 0.5 (x < 50) 또는 25. 레이어 1 은 z > 50 이다. */
    class AnalyticSlopeSurface final : public IPlacementSurface
    {
    public:
        AnalyticSlopeSurface() = default;

        bool trySampleSurface( const float2& planePosition, PlacementSurfaceSample& outSample ) const override
        {
            outSample                    = PlacementSurfaceSample{};
            const bool bSloped           = planePosition._x < 50.0f;
            outSample._height            = bSloped ? planePosition._x * 0.5f : 25.0f;
            outSample._normal            = bSloped ? float3{ -0.5f, 1.0f, 0.0f }.normalized() : float3{ 0.0f, 1.0f, 0.0f };
            const float32 upperWeight    = planePosition._y > 50.0f ? 1.0f : 0.0f;
            outSample._layerWeight._low  = float4{ 1.0f - upperWeight, upperWeight, 0.0f, 0.0f };
            outSample._layerWeight._high = float4{ 0.0f, 0.0f, planePosition._x > 50.0f ? 1.0f : 0.0f, 0.0f }; // 레이어 6 은 x > 50
            return true;
        }
    };

    struct PlacementRuleTestUtil
    {
        static PlacementRule makeRule()
        {
            PlacementRule rule;
            rule._density     = 0.5f;
            rule._minDistance = 0.0f;
            rule._scaleMin    = 0.8f;
            rule._scaleMax    = 1.2f;
            rule._seed        = 1234u;
            return rule;
        }

        static AABB2D makeRegion( float32 size )
        {
            AABB2D region;
            region._min = float2{ 0.0f, 0.0f };
            region._max = float2{ size, size };
            return region;
        }

        static bool isSameInstance( const PlacementInstance& lhs, const PlacementInstance& rhs )
        {
            return lhs._planePosition._x == rhs._planePosition._x && lhs._planePosition._y == rhs._planePosition._y && lhs._height == rhs._height &&
                   lhs._scale == rhs._scale && lhs._yaw == rhs._yaw && lhs._entryIndex == rhs._entryIndex && lhs._hash == rhs._hash;
        }
    };
} // namespace

/**
 * @brief [PlacementRuleTest] 같은 규칙 · 씨앗이면 인스턴스가 비트까지 같고, 씨앗이 다르면 다르다 · 크기 · 요는 범위 안이다
 */
SW_TEST_CASE( PlacementRuleTest, SameSeedGivesTheSameInstances )
{
    const PlacementRule       rule   = PlacementRuleTestUtil::makeRule();
    const AABB2D              region = PlacementRuleTestUtil::makeRegion( 40.0f );
    const vector<float32>     listWeight{ 1.0f, 2.0f };
    vector<PlacementInstance> listFirst;
    vector<PlacementInstance> listSecond;
    PlacementScatter::scatter( rule, region, nullptr, {}, listWeight, listFirst );
    PlacementScatter::scatter( rule, region, nullptr, {}, listWeight, listSecond );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 800 ), listFirst.size() ); // 밀도 0.5 × 40 × 40, 필터 없음
    SW_REQUIRE_EQUAL( listFirst.size(), listSecond.size() );
    bool   bSame    = true;
    bool   bInRange = true;
    uint32 arrEntryCount[2]{};
    for ( size_t index = 0; index < listFirst.size(); ++index )
    {
        const PlacementInstance& instance = listFirst[index];
        bSame                             = bSame && PlacementRuleTestUtil::isSameInstance( instance, listSecond[index] );
        bInRange                          = bInRange && 0.8f <= instance._scale && instance._scale <= 1.2f && 0.0f <= instance._yaw && instance._yaw <= 6.2831853f;
        bInRange                          = bInRange && 0.0f <= instance._planePosition._x && instance._planePosition._x <= 40.0f && 0.0f <= instance._planePosition._y && instance._planePosition._y <= 40.0f;
        ++arrEntryCount[instance._entryIndex];
    }
    SW_EXPECT_TRUE( bSame );
    SW_EXPECT_TRUE( bInRange );
    // 비중 1 : 2 — 넉넉한 표본이라 두 번째가 첫째보다 많다.
    SW_EXPECT_TRUE( arrEntryCount[1] > arrEntryCount[0] );

    PlacementRule otherRule = rule;
    otherRule._seed         = 4321u;
    vector<PlacementInstance> listOther;
    PlacementScatter::scatter( otherRule, region, nullptr, {}, listWeight, listOther );
    SW_REQUIRE_EQUAL( listFirst.size(), listOther.size() );
    SW_EXPECT_FALSE( PlacementRuleTestUtil::isSameInstance( listFirst[0], listOther[0] ) );
}

/**
 * @brief [PlacementRuleTest] 최소 거리(푸아송)를 켜면 어느 두 인스턴스도 그보다 가깝지 않고, 끄면 가까운 쌍이 있다
 */
SW_TEST_CASE( PlacementRuleTest, PoissonMinimumDistanceHolds )
{
    PlacementRule rule = PlacementRuleTestUtil::makeRule();
    rule._density      = 2.0f;
    rule._minDistance  = 1.5f;
    vector<PlacementInstance> listInstance;
    PlacementScatter::scatter( rule, PlacementRuleTestUtil::makeRegion( 30.0f ), nullptr, {}, {}, listInstance );
    SW_REQUIRE_TRUE( listInstance.size() > 100 );
    float32 closest = MathUtil::kMaxFloat;
    for ( size_t first = 0; first < listInstance.size(); ++first )
    {
        for ( size_t second = first + 1; second < listInstance.size(); ++second )
        {
            closest = MathUtil::min( closest, ( listInstance[first]._planePosition - listInstance[second]._planePosition ).getLength() );
        }
    }
    SW_EXPECT_TRUE( closest >= 1.5f );

    rule._minDistance = 0.0f;
    PlacementScatter::scatter( rule, PlacementRuleTestUtil::makeRegion( 30.0f ), nullptr, {}, {}, listInstance );
    float32 closestFree = MathUtil::kMaxFloat;
    for ( size_t first = 0; first < listInstance.size(); ++first )
    {
        for ( size_t second = first + 1; second < listInstance.size(); ++second )
        {
            closestFree = MathUtil::min( closestFree, ( listInstance[first]._planePosition - listInstance[second]._planePosition ).getLength() );
        }
    }
    SW_EXPECT_TRUE( closestFree < 1.5f );
}

/**
 * @brief [PlacementRuleTest] 경사 · 높이 필터는 표면 값으로 거른다 — 26.6 도 비탈은 20 도 상한에 걸리고, 높이 범위 밖에는 없다
 */
SW_TEST_CASE( PlacementRuleTest, SlopeAndHeightFiltersAreRespected )
{
    const AnalyticSlopeSurface surface;
    PlacementRule              rule = PlacementRuleTestUtil::makeRule();
    rule._slopeMax                  = Radians::fromDegrees( 20.0f );
    vector<PlacementInstance> listInstance;
    PlacementScatter::scatter( rule, PlacementRuleTestUtil::makeRegion( 100.0f ), &surface, {}, {}, listInstance );
    SW_REQUIRE_TRUE( listInstance.empty() == false );
    bool bFlatOnly = true;
    for ( const PlacementInstance& instance : listInstance )
    {
        bFlatOnly = bFlatOnly && instance._planePosition._x >= 50.0f && PlacementScatter::computeSlope( instance._normal ) <= rule._slopeMax.radians();
    }
    SW_EXPECT_TRUE( bFlatOnly );

    // 비탈만 — 경사 하한 20 도, 높이 5..15 m(x 10..30).
    rule._slopeMax  = Radians::fromDegrees( 90.0f );
    rule._slopeMin  = Radians::fromDegrees( 20.0f );
    rule._heightMin = 5.0f;
    rule._heightMax = 15.0f;
    PlacementScatter::scatter( rule, PlacementRuleTestUtil::makeRegion( 100.0f ), &surface, {}, {}, listInstance );
    SW_REQUIRE_TRUE( listInstance.empty() == false );
    bool bInBand = true;
    for ( const PlacementInstance& instance : listInstance )
    {
        bInBand = bInBand && 5.0f <= instance._height && instance._height <= 15.0f;
        bInBand = bInBand && 10.0f <= instance._planePosition._x && instance._planePosition._x <= 30.0f;
    }
    SW_EXPECT_TRUE( bInBand );
}

/**
 * @brief [PlacementRuleTest] 법선을 채우지 않은 표면은 평평한 땅으로 여겨지지 않는다 — 후보를 모두 버리고 오류를 남긴다.
 *        법선 기본값이 +Y 이면 경사 필터를 거짓으로 통과해 놓여 진다.
 */
SW_TEST_CASE( PlacementRuleTest, SurfaceWithoutANormalPlacesNothing )
{
    class NormalLessSurface final : public IPlacementSurface
    {
    public:
        bool trySampleSurface( const float2& /*planePosition*/, PlacementSurfaceSample& outSample ) const override
        {
            outSample         = PlacementSurfaceSample{};
            outSample._height = 1.0f;
            return true;
        }
    };
    const NormalLessSurface   surface;
    vector<PlacementInstance> listInstance;
    SW_EXPECT_LOG( "Placement.SurfaceNormalMissing" );
    PlacementScatter::scatter( PlacementRuleTestUtil::makeRule(), PlacementRuleTestUtil::makeRegion( 20.0f ), &surface, {}, {}, listInstance );
    SW_EXPECT_TRUE( listInstance.empty() );
}

/**
 * @brief [PlacementRuleTest] 레이어 필터와 밀도 레이어 — 레이어 1(z > 50)에만 놓고, 밀도 레이어가 0 인 곳은 비운다
 */
SW_TEST_CASE( PlacementRuleTest, LayerFilterAndDensityMap )
{
    const AnalyticSlopeSurface surface;
    PlacementRule              rule = PlacementRuleTestUtil::makeRule();
    rule._layerIndex                = 1;
    rule._layerMinWeight            = 0.5f;
    vector<PlacementInstance> listInstance;
    PlacementScatter::scatter( rule, PlacementRuleTestUtil::makeRegion( 100.0f ), &surface, {}, {}, listInstance );
    SW_REQUIRE_TRUE( listInstance.empty() == false );
    bool bUpperOnly = true;
    for ( const PlacementInstance& instance : listInstance )
    {
        bUpperOnly = bUpperOnly && instance._planePosition._y > 50.0f;
    }
    SW_EXPECT_TRUE( bUpperOnly );

    PlacementRule densityRule      = PlacementRuleTestUtil::makeRule();
    densityRule._densityLayerIndex = 1; // 가중치 0 → 확률 0, 1 → 확률 1
    vector<PlacementInstance> listDense;
    PlacementScatter::scatter( densityRule, PlacementRuleTestUtil::makeRegion( 100.0f ), &surface, {}, {}, listDense );
    SW_EXPECT_EQUAL( listInstance.size(), listDense.size() );

    // 높은 평면의 레이어(4..7)도 같은 필터를 받는다 - 레이어 6 은 x > 50 에만 있다.
    PlacementRule highRule   = PlacementRuleTestUtil::makeRule();
    highRule._layerIndex     = 6;
    highRule._layerMinWeight = 0.5f;
    vector<PlacementInstance> listHigh;
    PlacementScatter::scatter( highRule, PlacementRuleTestUtil::makeRegion( 100.0f ), &surface, {}, {}, listHigh );
    SW_REQUIRE_TRUE( listHigh.empty() == false );
    bool bRightOnly = true;
    for ( const PlacementInstance& instance : listHigh )
    {
        bRightOnly = bRightOnly && instance._planePosition._x > 50.0f;
    }
    SW_EXPECT_TRUE( bRightOnly );
}

/**
 * @brief [PlacementRuleTest] 제외 모양(수직 원기둥 · y 행이 0 인 상자 기둥) 안에는 없고, 밖의 인스턴스는 제외가 없을 때와 같다(제외가 다른 후보의 난수를 밀지 않는다).
 *        모양은 3D 라 땅(높이 0) 위에 뜬 상자는 아무것도 비우지 않는다
 */
SW_TEST_CASE( PlacementRuleTest, ExclusionAreasStayEmptyAndKeepTheRest )
{
    const PlacementRule       rule   = PlacementRuleTestUtil::makeRule();
    const AABB2D              region = PlacementRuleTestUtil::makeRegion( 40.0f );
    vector<PlacementInstance> listOpen;
    PlacementScatter::scatter( rule, region, nullptr, {}, {}, listOpen );

    PlacedVolumeShape circle; // 가운데 (10, 10), 반지름 6, 높이로 끝없는 원기둥
    circle._bSphere   = SW_TRUE;
    circle._arrRow[0] = float4{ 1.0f / 6.0f, 0.0f, 0.0f, -10.0f / 6.0f };
    circle._arrRow[2] = float4{ 0.0f, 0.0f, 1.0f / 6.0f, -10.0f / 6.0f };
    PlacedVolumeShape rect; // 가운데 (30, 25), 반폭 (4, 10), 높이로 끝없는 기둥
    rect._arrRow[0] = float4{ 0.25f, 0.0f, 0.0f, -30.0f * 0.25f };
    rect._arrRow[2] = float4{ 0.0f, 0.0f, 0.1f, -25.0f * 0.1f };
    PlacedVolumeShape floating; // 높이 5..15 에 뜬 상자 — 땅을 비우지 않는다
    floating._arrRow[0] = float4{ 0.05f, 0.0f, 0.0f, -1.0f };
    floating._arrRow[1] = float4{ 0.0f, 0.2f, 0.0f, -2.0f };
    floating._arrRow[2] = float4{ 0.0f, 0.0f, 0.05f, -1.0f };
    const vector<PlacedVolumeShape> listExclusion{ circle, rect, floating };
    vector<PlacementInstance>       listExcluded;
    PlacementScatter::scatter( rule, region, nullptr, listExclusion, {}, listExcluded );
    SW_REQUIRE_TRUE( listExcluded.size() < listOpen.size() );

    // 옛 평면 판정(원 · 축 정렬 사각형)과 같은 자리를 거른다.
    auto isInOldArea = []( const float2& point )
    {
        const float32 deltaX = point._x - 10.0f;
        const float32 deltaZ = point._y - 10.0f;
        return deltaX * deltaX + deltaZ * deltaZ <= 36.0f || ( MathUtil::abs( point._x - 30.0f ) <= 4.0f && MathUtil::abs( point._y - 25.0f ) <= 10.0f );
    };
    size_t keptCount = 0;
    bool   bOutside  = true;
    for ( const PlacementInstance& instance : listOpen )
    {
        if ( isInOldArea( instance._planePosition ) )
            continue;
        ++keptCount;
    }
    for ( const PlacementInstance& instance : listExcluded )
    {
        const float3 position{ instance._planePosition._x, instance._height, instance._planePosition._y };
        bOutside = bOutside && isInOldArea( instance._planePosition ) == false && PlacementScatter::isExcluded( listExclusion, position ) == false;
    }
    SW_EXPECT_TRUE( bOutside );
    SW_EXPECT_EQUAL( keptCount, listExcluded.size() );
}

/**
 * @brief [PlacementRuleTest] 2D — 같은 코어가 타일 맵 위에 흩뿌린다: 풀 타일(0)에만, 벽(막힘)과 맵 밖에는 없고, 최소 거리를 지키며 결정적이다
 */
SW_TEST_CASE( PlacementRuleTest, ScatterOnTwoDimensionalTiles )
{
    // 8 × 4 타일(한 변 2): 왼쪽 반은 풀(0), 오른쪽 반은 모래(1), 가운데 한 줄은 벽.
    vector<uint8> listTile( size_t{ 8 } * 4, 0u );
    for ( uint32 tileY = 0; tileY < 4; ++tileY )
    {
        for ( uint32 tileX = 4; tileX < 8; ++tileX )
        {
            listTile[tileY * 8 + tileX] = 1u;
        }
        listTile[tileY * 8 + 3] = PlacementTileSurface::kBlockedTile;
    }
    PlacementTileSurface surface;
    SW_REQUIRE_TRUE( surface.setTiles( 8, 4, 2.0f, listTile ) );
    SW_EXPECT_LOG( "Placement.TilesRefused" );                   // 거절 이유를 알리는 로그가 이 확인이 보려는 것이다
    SW_EXPECT_FALSE( surface.setTiles( 8, 5, 2.0f, listTile ) ); // 타일 수가 맞지 않으면 거절한다

    PlacementRule rule   = PlacementRuleTestUtil::makeRule();
    rule._density        = 3.0f;
    rule._minDistance    = 0.4f;
    rule._layerIndex     = 0;
    rule._layerMinWeight = 0.5f;
    AABB2D region;
    region._min = float2{ -4.0f, -4.0f }; // 맵 밖까지 덮는다 — 밖은 표면이 아니다
    region._max = float2{ 20.0f, 12.0f };
    vector<PlacementInstance> listInstance;
    PlacementScatter::scatter( rule, region, &surface, {}, {}, listInstance );
    SW_REQUIRE_TRUE( listInstance.size() > 20 );
    bool    bOnGrass = true;
    float32 closest  = MathUtil::kMaxFloat;
    for ( size_t first = 0; first < listInstance.size(); ++first )
    {
        bOnGrass = bOnGrass && PlacementTileSurfaceTestAccess::getTileAt( surface, listInstance[first]._planePosition ) == 0u && listInstance[first]._height == 0.0f;
        for ( size_t second = first + 1; second < listInstance.size(); ++second )
        {
            closest = MathUtil::min( closest, ( listInstance[first]._planePosition - listInstance[second]._planePosition ).getLength() );
        }
    }
    SW_EXPECT_TRUE( bOnGrass );
    SW_EXPECT_TRUE( closest >= 0.4f );

    vector<PlacementInstance> listAgain;
    PlacementScatter::scatter( rule, region, &surface, {}, {}, listAgain );
    SW_REQUIRE_EQUAL( listInstance.size(), listAgain.size() );
    SW_EXPECT_TRUE( PlacementRuleTestUtil::isSameInstance( listInstance.back(), listAgain.back() ) );
}

/**
 * @brief [PlacementRuleTest] 월드 행렬 — 높이 · 요 · 크기를 싣고, 노멀 맞춤 1 이면 위쪽 축이 표면 노멀이다
 */
SW_TEST_CASE( PlacementRuleTest, WorldMatrixAlignsToTheNormal )
{
    PlacementInstance instance;
    instance._planePosition = float2{ 3.0f, -2.0f };
    instance._height        = 7.0f;
    instance._scale         = 2.0f;
    instance._yaw           = 0.0f;
    instance._normal        = float3{ 0.6f, 0.8f, 0.0f };
    instance._alignToNormal = 1.0f;
    const float4x4 world    = PlacementScatter::makeWorldMatrix( instance, float3{ 10.0f, 99.0f, 20.0f } );
    const float3   position = world.getTranslation();
    SW_EXPECT_NEAR( 13.0f, position._x, 1.0e-5f );
    SW_EXPECT_NEAR( 7.0f, position._y, 1.0e-5f );
    SW_EXPECT_NEAR( 18.0f, position._z, 1.0e-5f );
    const float3 upAxis = float3{ world._21, world._22, world._23 } * 0.5f; // 크기 2 를 덜어 낸다
    SW_EXPECT_NEAR( 0.6f, upAxis._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.8f, upAxis._y, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, upAxis._z, 1.0e-4f );
}

SW_TEST_FILE_END()
