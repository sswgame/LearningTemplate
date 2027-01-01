#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Navigation/NavMeshSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestNavMeshSettings )

using namespace sw;

namespace
{
    struct NavMeshSettingsTestUtil
    {
        /** @brief 검사를 통과하는 가장 작은 표입니다(영역 하나 · 종류 하나 · 갱신당 경로 요청과 타일 하나). */
        static NavMeshSettings makeValid()
        {
            NavAgentTypeDef agentType;
            agentType._name = hashed_string{ "Walker" };
            NavAreaDef area;
            area._name = hashed_string{ "Ground" };
            NavMeshSettings settings;
            settings._listAgentType.push_back( agentType );
            settings._listArea.push_back( area );
            settings._maxPathRequestsPerUpdate = 1;
            settings._maxTileInstallsPerUpdate = 1;
            return settings;
        }

        static uint32 countRangeErrors( const NavMeshSettings& settings )
        {
            ValidationContext context( "test" );
            settings.validate( context );
            return ValidationContextTestAccess::countWithLogID( context, "NavMeshSettings.ValueOutOfRange" );
        }
    };
    using Util = NavMeshSettingsTestUtil;
} // namespace

/** @brief [NavMeshSettingsTest] 기본 값의 표는 범위 오류가 없다 */
SW_TEST_CASE( NavMeshSettingsTest, ValidTableHasNoRangeError )
{
    ValidationContext context( "test" );
    Util::makeValid().validate( context );
    SW_EXPECT_FALSE( context.hasError() );
}

/** @brief [NavMeshSettingsTest] 타일 크기는 255 까지다 - 장애물 캐시의 층 머리가 unsigned char 라 256 은 0 으로 잘렸다 */
SW_TEST_CASE( NavMeshSettingsTest, TileSizeAboveLayerHeaderIsRejected )
{
    NavMeshSettings settings                    = Util::makeValid();
    settings._listAgentType[0]._obstacleMode    = NavObstacleMode::TileCache;
    settings._listAgentType[0]._tileSize        = 255;
    SW_EXPECT_EQUAL( 0u, Util::countRangeErrors( settings ) );
    settings._listAgentType[0]._tileSize = 256;
    SW_EXPECT_EQUAL( 1u, Util::countRangeErrors( settings ) );
}

/** @brief [NavMeshSettingsTest] 범위는 PROPERTY Min · Max 가 정본이다 - NaN 과 상한을 넘는 칸(int32 로 넘치던 영역 넓이)을 거절한다 */
SW_TEST_CASE( NavMeshSettingsTest, NaNAndUnboundedValuesAreRejected )
{
    const float32 nan = std::numeric_limits<float32>::quiet_NaN();

    NavMeshSettings cost     = Util::makeValid();
    cost._listArea[0]._cost  = nan;
    SW_EXPECT_EQUAL( 1u, Util::countRangeErrors( cost ) );

    NavMeshSettings threshold        = Util::makeValid();
    threshold._obstacleMoveThreshold = nan;
    SW_EXPECT_EQUAL( 1u, Util::countRangeErrors( threshold ) );

    NavMeshSettings edge                       = Util::makeValid();
    edge._listAgentType[0]._maxEdgeLength      = -1.0f;
    SW_EXPECT_EQUAL( 1u, Util::countRangeErrors( edge ) );

    NavMeshSettings region                     = Util::makeValid();
    region._listAgentType[0]._minRegionSize    = 65536; // 넓이 2^32 가 int32 로 넘친다
    SW_EXPECT_EQUAL( 1u, Util::countRangeErrors( region ) );

    NavMeshSettings crowd                         = Util::makeValid();
    crowd._listAgentType[0]._maxCrowdAgentCount   = 0xFFFFFFFFu;
    crowd._maxPathRequestsPerUpdate               = 0xFFFFFFFFu;
    crowd._maxTileInstallsPerUpdate               = 0xFFFFFFFFu;
    SW_EXPECT_EQUAL( 3u, Util::countRangeErrors( crowd ) );
}

SW_TEST_FILE_END()
