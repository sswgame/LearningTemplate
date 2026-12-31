/**
 * @file NavMeshSettings.h
 * @brief 사람이 고치는 내비게이션 테이블입니다. 에이전트 종류(몸 크기, 경사, 계단, 셀 크기, 타일), 영역(이름, 비용), 군중, 재베이크 예산을 담습니다.
 * @details 기본 테이블은 `engine/navigation/nav_mesh_settings.xml` 이다. 코드는 이름으로만 고른다(`findAgentType`, `findAreaIndex`).
 *          모르는 키, 겹친 이름, 범위를 벗어난 값(NaN 포함)은 읽을 때 오류다. 영역 · 에이전트 종류가 하나도 없어도 오류다(코드가 채우지 않는다).
 *          에이전트 종류마다 내비메시가 하나씩 따로 베이크된다(언리얼의 `SupportedAgents`, 유니티의 Agent Type 에 해당한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NavQueryFilter;
    class EngineDefaultAssetsSubsystem;
    class ValidationContext;
    /** @brief 움직이는 장애물(`NavMeshObstacleComponent`)이 내비메시를 바꾸는 방식입니다. */
    ENUM()
    enum class NavObstacleMode : uint8
    {
        RebakeTiles = 0, ///< 닿은 타일을 정적 기하부터 다시 베이크한다(장애물이 적고 드물게 움직일 때)
        TileCache,       ///< 정적 기하는 타일마다 높이 층으로 한 번 베이크하고, 장애물은 층 위에서만 다시 짓는다(Detour TileCache — 장애물이 많고 자주 움직일 때)
    };

    /**
     * @brief 에이전트 종류 하나입니다. 이 몸이 걸을 내비메시를 베이크하는 값입니다.
     * @code
     *     <NavAgentTypeDef _name="Humanoid" _radius="0.4" _height="1.9" _maxClimb="0.45" _maxSlope="44.999991" _cellSize="0.2" _cellHeight="0.1" _tileSize="48" />
     * @endcode
     */
    REFLECT()
    struct SW_API NavAgentTypeDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Name agents and surfaces pick it by" )
        hashed_string _name{};
        // 범위는 이 PROPERTY 표시가 정본이다(읽기 공통 끝과 `NavMeshSettings::validate` 가 같은 표시로 본다). 위 경계는 Recast 구성의 int32 칸(값 / 셀 크기, 넓이)이 넘치지 않게 잡았다.
        PROPERTY( Min = 0.0, Max = 100.0, Tooltip = "Body radius; walls are eroded by this much", Units = m )
        float32 _radius{ 0.4f };
        PROPERTY( Min = 0.01, Max = 100.0, Tooltip = "Body height; lower ceilings are not walkable", Units = m )
        float32 _height{ 2.0f };
        PROPERTY( Min = 0.0, Max = 100.0, Tooltip = "Highest step the body walks up", Units = m )
        float32 _maxClimb{ 0.4f };
        PROPERTY( Min = 0.0, Max = 89.0, Tooltip = "Steepest walkable slope" )
        Radians _maxSlope{ Radians::fromRadians( MathUtil::kHalfPi * 0.5f ) };
        PROPERTY( Min = 0.01, Max = 10.0, Tooltip = "Voxel size on XZ (smaller is more exact and slower to bake)", Units = m )
        float32 _cellSize{ 0.2f };
        PROPERTY( Min = 0.01, Max = 10.0, Tooltip = "Voxel size on Y", Units = m )
        float32 _cellHeight{ 0.1f };
        // 255 가 위 경계다: 장애물 캐시의 층 머리(`dtTileCacheLayerHeader::width` · `height`)가 unsigned char 다(Recast 샘플 `Sample_TempObstacles` 도 255 로 막는다).
        PROPERTY( Min = 8, Max = 255, Tooltip = "Tile edge in cells; a change rebakes one tile" )
        uint32 _tileSize{ 48 };
        PROPERTY( Min = 0, Max = 1024, Tooltip = "Islands smaller than this many cells (as a square side) are dropped" )
        uint32 _minRegionSize{ 4 };
        PROPERTY( Min = 0, Max = 1024, Tooltip = "Regions smaller than this many cells (as a square side) merge into neighbours" )
        uint32 _mergeRegionSize{ 16 };
        PROPERTY( Min = 0.0, Max = 1000.0, Tooltip = "Longest polygon edge along walls (0 = no limit)", Units = m )
        float32 _maxEdgeLength{ 12.0f };
        PROPERTY( Min = 0.1, Max = 100.0, Tooltip = "How far the simplified outline may stray from the voxels, in cells" )
        float32 _maxEdgeError{ 1.3f };
        PROPERTY( Min = 0.0, Max = 100.0, Tooltip = "Height detail sample spacing in cells (0 = no detail)" )
        float32 _detailSampleDistance{ 6.0f };
        PROPERTY( Min = 0.0, Max = 100.0, Tooltip = "Height detail error in cell heights" )
        float32 _detailSampleMaxError{ 1.0f };
        /**
         * @brief 이 종류의 군중이 받는 에이전트 수의 상한입니다. 칸은 든 만큼만 잡으므로(`DetourNavCrowd::reserveAgentSlots`) 크게 두어도 메모리가 늘지 않는다.
         * @details 언리얼 `UCrowdManager::MaxAgents` 자리다. 폭주한 스폰을 막는 값이고, 넘은 에이전트는 경고를 남기고 서 있는다.
         */
        PROPERTY( Min = 1, Max = 65536, Tooltip = "Most agents one crowd of this type accepts; memory grows only with the agents in use" )
        uint32 _maxCrowdAgentCount{ 512 };
        /**
         * @brief 군중 갱신 하나가 경로 줄(Detour `dtPathQueue`)에 주는 탐색 반복 수입니다. 남은 탐색은 다음 갱신이 잇는다.
         * @details 유니티 `NavMesh.pathfindingIterationsPerFrame`(기본 100) 자리다. 시간이 아니라 반복 수로 끊어서 리플레이 · 결정적 실행도 같은 자리에서 끊긴다.
         *          기본값은 Detour 노드 풀(`dtCrowd` 의 4096) 하나만큼이라, 줄이 비어 있으면 가장 긴 탐색도 한 갱신에 끝난다. 값은 시나리오 `nav_path_budget` 의 측정으로 고친다.
         *          베이크 결과를 바꾸지 않으므로 베이크 값 해시(`computeAgentTypeHash`)에 넣지 않는다.
         */
        PROPERTY( Min = 1, Max = 1048576, Tooltip = "Path search iterations one crowd update spends; searches left over continue next update" )
        uint32 _pathSearchIterationsPerUpdate{ 4096 };
        /**
         * @brief 이 종류의 내비메시가 펼치는 타일 격자 칸 수의 상한입니다. 베이크가 칸마다 작업 칸을 한 번에 잡으므로(`NavMeshAsset::bakeAllTiles`) 경계가 폭주한 입력 · 깨진 쿠킹본을 여기서 거절한다.
         * @details 베이크 결과를 바꾸지 않으므로 베이크 값 해시(`computeAgentTypeHash`)에 넣지 않는다. 기본 2^20 칸은 타일 9.6 m 에서 약 9.8 km 사방이다.
         */
        PROPERTY( Min = 1, Max = 16777216, Tooltip = "Most tiles this navmesh's grid may span; larger bounds fail to initialize" )
        uint32 _maxTileCount{ 1048576 };
        PROPERTY( Tooltip = "How moving obstacles change this navmesh: rebake touched tiles, or keep height layers and rebuild only on them (many, often moving obstacles)" )
        NavObstacleMode _obstacleMode{ NavObstacleMode::RebakeTiles };
        PROPERTY( Min = 1, Max = 65535, Tooltip = "Obstacles the tile cache holds at once (TileCache only)" )
        uint32 _maxCacheObstacleCount{ 256 };
    };

    /**
     * @brief 영역 하나입니다. 이름과 지날 때의 비용 배율을 담습니다. 테이블의 순서가 영역 번호(0..15)이고, 0 번이 보통 땅입니다.
     * @code
     *     <NavAreaDef _name="Mud" _cost="4" />
     * @endcode
     */
    REFLECT()
    struct SW_API NavAreaDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Area name" )
        hashed_string _name{};
        PROPERTY( Min = 1.0, Max = 10000.0, Tooltip = "Path cost multiplier per metre (1 = plain ground)" )
        float32 _cost{ 1.0f };
    };

    /**
     * @brief 내비게이션 테이블 하나입니다. 엔진 기본 표는 기동이 읽고(`getDefault`), 씬의 내비게이션(`SceneNavigationSubsystem`)이 덮지 않으면 그것을 쓴다.
     * @details 쿠킹본(`.navmesh`)은 베이크에 들어간 값의 해시(`computeAgentTypeHash`)를 함께 적어 두고, 테이블이 바뀌면 런타임이 다시 베이크한다.
     */
    REFLECT()
    struct SW_API NavMeshSettings : public ReflectedXMLAsset<NavMeshSettings>
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Agent types; each bakes its own navmesh" )
        vector<NavAgentTypeDef> _listAgentType;
        PROPERTY( Tooltip = "Areas in index order (at most 16); index 0 is plain ground" )
        vector<NavAreaDef> _listArea;
        PROPERTY( Tooltip = "Agent type used when an agent or surface names none (empty = the first)" )
        hashed_string _defaultAgentType{};
        PROPERTY( Min = 1, Max = 256, Tooltip = "Tile rebakes running on workers at once; more wait for the next frame" )
        uint32 _maxConcurrentTileBakeCount{ 4 };
        PROPERTY( Min = 0.0, Max = 100.0, Tooltip = "An obstacle has to move this far before the mesh around it rebakes", Units = m )
        float32 _obstacleMoveThreshold{ 0.25f };
        /** @brief 한 갱신이 워커에 넘기는 비동기 경로 요청의 상한입니다. 남은 요청은 다음 갱신이 요청 순서대로 잇는다(유니티 `pathfindingIterationsPerFrame`). 코드 기본값이 없다. */
        PROPERTY( Required, Min = 1, Max = 65536, Tooltip = "Async path requests handed to workers per navigation update; the rest wait for the next update in request order" )
        uint32 _maxPathRequestsPerUpdate{ 0 };
        /** @brief 한 갱신이 내비메시에 끼우는 타일(다시 구운 타일 + 읽은 쿠킹본 타일)의 상한입니다. 남은 타일은 다음 갱신이 잇는다. 결정적 실행은 상한이 없다(`FrameCountLimit`). 코드 기본값이 없다. */
        PROPERTY( Required, Min = 1, Max = 65536, Tooltip = "Finished tiles put into navmeshes per navigation update (rebaked and streamed in); the rest wait for the next update" )
        uint32 _maxTileInstallsPerUpdate{ 0 };

        /**
         * @brief 영역과 에이전트 종류가 하나 이상인지(데이터가 선언한다), 이름이 겹치지 않는지, 영역이 16 개 이하인지, 값이 PROPERTY 범위 안인지, 기본 종류가 있는 이름인지 검사합니다. 어긋나면 @p context 에 오류를 적습니다.
         * @details 범위는 PROPERTY 의 Min · Max 로만 본다(XML 읽기와 같은 표시). 코드로 만든 설정(테스트 · 씬 덮어쓰기)도 같은 경계를 지나게 여기서 다시 돈다.
         */
        void validate( ValidationContext& context ) const;

        /** @brief 이름의 에이전트 종류입니다. 이름이 비면 기본 종류입니다. 없으면 nullptr 입니다. */
        const NavAgentTypeDef* findAgentType( const hashed_string& name ) const;
        /** @brief 이름 없는 에이전트 · 표면이 쓰는 기본 종류의 이름입니다. 표가 비었으면 빈 이름입니다. */
        hashed_string getDefaultAgentTypeName() const
        {
            const NavAgentTypeDef* pDefault = findAgentType( hashed_string{} );
            return pDefault != nullptr ? pDefault->_name : hashed_string{};
        }
        /** @brief 이름의 영역 번호입니다. */
        [[nodiscard]] optional<uint8> findAreaIndex( const hashed_string& name ) const;
        /** @brief 테이블의 영역 비용으로 채운 기본 필터를 반환합니다. */
        NavQueryFilter makeDefaultFilter() const;
        /** @brief 에이전트 종류 하나를 베이크하는 값의 해시입니다(쿠킹본이 낡았는지 본다). */
        static uint64 computeAgentTypeHash( const NavAgentTypeDef& agentType );
        /** @brief 기동이 읽어 둔 엔진 기본 표(`EngineDefaultAssets::_navMeshSettings`)입니다. 어느 스레드에서도 부른다. 못 읽으면 기동이 멈춘다(`EngineDefaultSettings`). */
        static const NavMeshSettings& getLoaded( const EngineDefaultAssetsSubsystem& startup );
    };
} // namespace sw
