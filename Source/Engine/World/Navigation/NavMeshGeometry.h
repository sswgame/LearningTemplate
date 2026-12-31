/**
 * @file NavMeshGeometry.h
 * @brief 내비메시를 베이크하는 입력입니다. 월드 공간 삼각형(영역 번호 하나씩)과 오프 메시 링크를 담습니다. 영역을 덮어쓰는 볼록 부피(장애물)는 베이크에 따로 넘깁니다(`INavMesh::bakeTile`).
 * @details 씬에서 모으는 일(메시, 물리 셰이프, 파괴 조각)은 상위 계층(`SceneNavigationSubsystem`)이 하고, 여기는 값만 가진다. 베이크하는 백엔드는 이것만 읽으므로
 *          워커가 읽는 동안 바꾸지 않는다. 바꿀 일이 있으면 사본을 만들어 바꾸고 교체한다(`shared_ptr<const NavMeshGeometry>`).
 *          타일 하나에 닿는 삼각형은 XZ 셀 색인(`rebuildSpatialIndex`)으로 찾는다. 타일마다 전체를 훑지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Navigation/NavPath.h"

namespace sw
{
    struct MeshVertex;
    struct PhysicsShapeDesc3D;

    class Mesh;
    class NavMeshGeometry;

    /**
     * @brief 영역을 덮어쓰는 볼록 부피입니다. XZ 다각형(볼록이며 감는 방향은 상관없음) × [최소 Y, 최대 Y] 입니다.
     * @details 영역이 `NavigationConstant::kNotWalkableArea` 이면 그 위치를 뚫는다(장애물, 유니티의 Carve). 아니면 그 영역으로 칠한다(늪, 길).
     */
    struct SW_API NavConvexVolume
    {
        vector<float3> _listPoint; ///< Y 는 쓰지 않는다
        float32        _minY{ 0.0f };
        float32        _maxY{ 0.0f };
        uint8          _area{ NavigationConstant::kNotWalkableArea };

        /** @brief XZ 경계 상자(Y 는 부피의 높이)입니다. */
        AABB computeBounds() const;
        /** @brief 점이 셋 이상이고 점 · 높이가 모두 유한하며 최소 Y 가 최대 Y 이하면 true 입니다. */
        [[nodiscard]] bool isValid() const;
    };

    /**
     * @brief 오프 메시 링크입니다. 걸을 면으로 연결되지 않은 두 점(사다리 · 점프 · 문)을 연결합니다. 언리얼 NavLink Proxy(`FNavigationLink`) · 유니티 `NavMeshLink` 에 해당합니다.
     * @details 링크는 시작점이 포함된 타일에 함께 베이크된다(Detour 규칙). 두 끝은 걸을 면에서 `_radius` 안에 있어야 연결되고, 아니면 그 끝은 버려진다.
     *          `_userID` 는 링크를 가리키는 번호다. 경로(`NavPath::_listLinkCrossing`)와 군중 상태(`NavCrowdAgentState::_link`)가 이 번호로 알리고,
     *          `INavMesh::setOffMeshLinkEnabled` 가 이 번호로 막는다(닫힌 문). 0 은 번호 없는 링크다.
     */
    struct SW_API NavOffMeshLink
    {
        float3  _start{};
        float3  _end{};
        float32 _radius{ 0.5f }; ///< 끝을 걸을 면에 붙이는 거리(미터)
        uint32  _userID{ 0 };
        uint8   _area{ 0 };                 ///< 영역 번호(테이블 순서). 경로 비용과 질의 필터의 영역 비트가 따른다
        uint8   _bBidirectional{ SW_TRUE }; ///< 끝에서 시작으로도 건넌다

        /** @brief 두 끝을 반지름만큼 넓힌 상자입니다(바뀌면 이 상자의 타일을 다시 베이크한다). */
        AABB computeBounds() const;
    };

    /**
     * @struct NavGeometryInput
     * @brief 풀기를 미룬 입력 하나입니다(`NavMeshGeometry::queueInput`). 씬을 훑는 게임 스레드는 값 사본이나 바뀌지 않는 공유 에셋만 담고, 정점 수에 비례하는 일은 `addTo` 가 워커에서 합니다.
     */
    struct NavGeometryInput
    {
        virtual ~NavGeometryInput() = default;

        /** @brief 입력을 @p inoutGeometry 에 더합니다. 워커에서 불리므로 씬 · 컴포넌트를 읽지 않습니다. */
        virtual void addTo( NavMeshGeometry& inoutGeometry ) const = 0;
    };

    /** @class NavMeshGeometry @brief 베이크 입력 하나입니다. 파일 머리말 참고. */
    class SW_API NavMeshGeometry
    {
    public:
        NavMeshGeometry();

        /** @brief 모두 비웁니다(원점은 그대로). */
        void clear();
        /**
         * @brief 이 뒤에 더하는 것의 월드 자리가 기준한 원점을 정합니다 — 더하는 쪽은 씬의 로컬 월드 자리를 넘기고, 입력은 절대 자리로 든다(내비메시 · 쿠킹본은 절대 좌표).
         * @details 더하는 길이 모두 이 형식을 지나므로 기하를 내는 쪽(`INavGeometrySource` · `NavGeometryContribution`)은 원점을 몰라도 된다.
         */
        void               setWorldOrigin( const WorldOrigin& origin ) { _worldOrigin = origin; }
        const WorldOrigin& getWorldOrigin() const { return _worldOrigin; }

        /**
         * @brief 메시 정점 @p listVertex 의 위치로 번호 삼각형을 더합니다. 정점 구조체에서 위치만 건너 읽는다(메시마다 위치 사본을 만들지 않는다).
         * @details 첫 위치 주소는 여기서 한 번 구한다 — 부르는 쪽마다 빈 목록을 따로 거르던 식이 갈렸다. 빈 목록은 빈 입력이라 false 다.
         */
        [[nodiscard]] bool addTriangles( vector_reference<const MeshVertex> listVertex, const uint32* pIndex, uint32 indexCount, const float4x4& world, uint8 area );
        /**
         * @brief 메시 @p mesh(번호 삼각형)를 줄에 세웁니다. 정점은 `resolveQueuedInputs` 가 옮긴다 — 씬을 훑는 게임 스레드가 정점 수에 비례하는 일을 하지 않는다.
         * @details 워커가 정점을 읽으므로 `MeshCPUAccess::Keep` 이고 정점을 제자리에서 바꾸지 않는(`isDynamic` 이 아닌) 메시만 받는다. @p ownerName 은 풀다가 거절됐을 때 알릴 오브젝트다.
         */
        void queueMesh( shared_ptr<const Mesh> mesh, const float4x4& world, uint8 area, const hashed_string& ownerName );
        /** @brief 메시가 아닌 입력(지형 · 파괴 조각 · 충돌체)을 줄에 세웁니다. `resolveQueuedInputs` 가 `NavGeometryInput::addTo` 를 줄 차례로 부릅니다. */
        void queueInput( shared_ptr<const NavGeometryInput> input ) { _listQueuedInput.push_back( std::move( input ) ); }
        /**
         * @brief 줄에 선 입력을 모두 이미 든 삼각형 뒤에 더합니다 — `queueInput` 의 것을 줄 차례로, 그 뒤에 메시를 줄 차례로(메시마다 나눠 병렬로). 아무 스레드에서 부르고, 줄이 비었으면 할 일이 없습니다.
         * @details 결과는 그 차례로 바로 더한 것과 같다. 줄이 남은 채로는 해시 · 색인을 구할 수 없다(단언).
         */
        void resolveQueuedInputs();
        /** @brief 아직 풀지 않은 입력 · 메시가 줄에 있으면 true 입니다. */
        bool hasQueuedInputs() const { return _listQueuedInput.empty() == false || _listQueuedMesh.empty() == false; }
        /** @brief 번호 없는 삼각형 목록(정점 셋이 한 삼각형)을 메시 정점 @p listVertex 의 위치로 더합니다. 셋 미만이면 빈 입력이라 false 다. */
        [[nodiscard]] bool addTriangleList( vector_reference<const MeshVertex> listVertex, const float4x4& world, uint8 area );
        /** @brief 축 상자(로컬 반 크기)를 @p world 로 옮겨 열두 삼각형으로 더합니다. */
        [[nodiscard]] bool addBox( const float3& halfExtents, const float4x4& world, uint8 area );
        /**
         * @brief 물리 셰이프 하나를 추가합니다. 상자와 삼각 메시는 그대로 쓰고, 구, 캡슐, 볼록 껍질은 로컬 경계 상자로 근사합니다(복셀로 베이크하므로 발자국만 맞으면 됩니다).
         * @details 점은 물리 바디와 같이 `PhysicsShapeDesc3D::loadGeometry` 로 받는다 — 충돌 에셋으로 채우는 셰이프도 든다(그 점에는 물리처럼 배율이 들지 않는다). 셰이프의 로컬 자세(`_localPosition`, `_localRotation`)를 @p bodyWorld 앞에 곱한다.
         */
        [[nodiscard]] bool addPhysicsShape( const PhysicsShapeDesc3D& shape, const float4x4& bodyWorld, uint8 area );
        /**
         * @brief 높이장(지형)을 삼각형으로 더합니다. 샘플은 @p resolution × @p resolution(행 우선, 행이 z)이고 값은 월드 높이입니다.
         * @details 샘플 (x, z) 는 XZ ( @p origin.x + x × @p cellSize.x, @p origin.z + z × @p cellSize.y ) 다. 셀 하나는 대각선 (x, z)-(x+1, z+1) 로 나눈
         *          삼각형 둘이다(지형 렌더 메시와 같은 나눔). @p pHoleCell(없어도 된다)은 (N-1)² 셀 마스크이고 0 이 아닌 셀은 넣지 않는다(구멍).
         */
        [[nodiscard]] bool addHeightfield( const float32* pHeight, uint32 resolution, const float3& origin, const float2& cellSize, const uint8* pHoleCell, uint8 area );
        /** @brief 오프 메시 링크를 더합니다. 반지름이 0 이하이거나 끝 · 반지름이 유한하지 않으면 넣지 않고 false 입니다. */
        [[nodiscard]] bool addOffMeshLink( const NavOffMeshLink& link );
        /**
         * @brief 오브젝트 @p ownerName 의 입력(@p pWhat)이 베이크 입력에서 빠졌다고 오브젝트마다 한 번 알립니다. add 함수가 false 를 돌려준 자리에서 부릅니다.
         * @details 무엇이 틀렸는지는 add 함수가 따로 남긴다. 여기는 어느 오브젝트인지만 붙인다. 재베이크마다 같은 줄을 되풀이하지 않는다.
         */
        static void reportLeftOut( string_view ownerName, const utf8* pWhat );

        /**
         * @brief 삼각형을 XZ 셀(@p cellSize 미터)에 나눠 둡니다. 다시 호출하면 다시 만듭니다. 베이크 전에 한 번 호출합니다.
         * @details 셀 수가 상한(백만)을 넘지 않게 셀 크기를 키운다.
         */
        void rebuildSpatialIndex( float32 cellSize );
        /** @brief 타일 크기 @p tileWorldSize 의 격자를 굽는 색인 셀 크기입니다. 타일 하나가 몇 셀만 훑게 타일의 1/4 로 나누고, 1 m 아래로는 나누지 않는다. */
        static float32 computeIndexCellSize( float32 tileWorldSize );
        /**
         * @brief XZ 상자 [@p min, @p max] 와 셀이 겹치는 삼각형 번호를 @p outListTriangle 에 채웁니다(겹친 셀의 삼각형을 한 번씩 담으며, 실제 겹침은 베이크하는 쪽이 다시 확인합니다).
         * @details 색인이 없으면 모든 삼각형을 담는다. 여러 스레드가 같이 호출해도 된다(읽기만 한다).
         */
        void collectTriangles( const float2& min, const float2& max, vector<uint32>& outListTriangle ) const;

        /** @brief 입력 전체의 해시를 반환합니다(점, 번호, 영역, 링크). 쿠킹본이 낡았는지 판정할 때 씁니다. */
        uint64 computeHash() const;
        /**
         * @brief XZ 영역 @p region 에 닿는 입력(삼각형 · 링크)의 해시입니다 — 타일 하나의 입력이 쿠킹 때와 같은지 본다(`INavMesh::computeTileBakeRegion`, 언리얼 내비 타일 무효화).
         * @details 원소마다 해시를 더해 모은다 — 모은 순서와 상관없다. 스트리밍 씬은 셀이 오른 순서대로 오브젝트가 생겨 쿠킹 때와 순서가 다르다. 색인(`rebuildSpatialIndex`)이 있으면 그것으로 고른다.
         *          닿는 것이 없어도 0 이 아니다(0 은 쿠킹본의 "모름" 자리).
         */
        uint64 computeRegionHash( const AABB& region ) const;

        const vector<float3>&         getVertices() const { return _listVertex; }
        const vector<uint32>&         getIndices() const { return _listIndex; }
        const vector<uint8>&          getTriangleAreas() const { return _listTriangleArea; }
        const vector<NavOffMeshLink>& getOffMeshLinks() const { return _listLink; }
        uint32                        getTriangleCount() const { return static_cast<uint32>( _listTriangleArea.size() ); }
        /** @brief 모든 삼각형과 링크 끝을 덮는 상자를 반환합니다. 비었으면 `AABB::empty()` 입니다. */
        const AABB& getBounds() const { return _bounds; }
        bool        isEmpty() const { return _listTriangleArea.empty(); }

    private:
        /** @brief 정점을 아직 옮기지 않은 메시 하나입니다(`queueMesh`). */
        struct QueuedMesh
        {
            shared_ptr<const Mesh> _mesh;
            hashed_string          _ownerName;
            float4x4               _world;
            uint8                  _area{ 0 };
        };

        void expandBounds( const float3& point );
        /**
         * @brief `_listVertex` 의 @p base 뒤에 막 붙인 정점이 모두 유한하면 경계에 넣고 true 입니다. 하나라도 NaN · 무한이면 붙인 정점을 모두 되돌리고 오류(@p pWhat 이름)를 남긴 뒤 false 입니다.
         * @details 비유한 점이 경계에 들어가면 색인 · 타일 격자의 칸 수가 정수로 바뀌는 자리에서 UB 다. 더하는 길(삼각형 · 목록 · 높이장)이 모두 이것을 지난다.
         */
        [[nodiscard]] bool commitVerticesFrom( size_t base, const utf8* pWhat );
        /** @brief @p pFirstPoint 부터 @p stride 바이트씩 건너 위치(float3) @p pointCount 개를 @p world 로 옮겨 붙이고 `commitVerticesFrom` 으로 맺습니다. 번호 상한을 넘으면 붙이지 않고 false 입니다(삼각형 · 목록이 함께 지난다). */
        [[nodiscard]] bool appendPoints( const void* pFirstPoint, size_t pointCount, uint32 stride, const float4x4& world, const utf8* pWhat );
        /**
         * @brief 삼각형을 추가합니다. 점은 @p world(행 벡터, 로컬 × 월드)로 옮기고, 번호는 이 목록의 점 번호입니다.
         * @details 바깥 입력의 경계다. 번호가 점 수를 넘거나, 옮긴 점이 NaN · 무한이거나, 정점 번호가 uint32 를 넘으면 오류를 남기고 입력 전체를 넣지 않는다(목록 · 높이장 · 링크도 같다).
         *          더하는 함수는 모두 넣었으면 true, 빈 입력(널 · 점 수 0)이나 위 거절로 아무것도 넣지 않았으면 false 를 돌려준다. 부르는 쪽은 어느 오브젝트의 입력이 빠졌는지 알린다.
         * @param pFirstPoint 첫 점의 위치입니다. 점은 @p stride 바이트씩 건너 위치(float3)만 읽습니다(메시 정점 구조체를 사본 없이 그대로 넘긴다).
         * @param area 영역 번호(테이블 순서) 또는 `kNotWalkableArea` 입니다(그 삼각형 위는 걷지 않지만 막기는 합니다. 지붕과 벽이 그렇습니다).
         */
        [[nodiscard]] bool addTrianglePoints( const void* pFirstPoint, uint32 pointCount, uint32 stride, const uint32* pIndex, uint32 indexCount, const float4x4& world, uint8 area );

    private:
        vector<float3>                             _listVertex;
        vector<uint32>                             _listIndex;        ///< 삼각형마다 점 셋을 가진다.
        vector<uint8>                              _listTriangleArea; ///< 삼각형마다 하나를 가진다.
        vector<NavOffMeshLink>                     _listLink;
        vector<shared_ptr<const NavGeometryInput>> _listQueuedInput;
        vector<QueuedMesh>                         _listQueuedMesh;
        WorldOrigin                                _worldOrigin;   ///< 더하는 자리의 원점(`setWorldOrigin`)
        vector<uint32>                             _listCellStart; ///< 셀마다 `_listCellTriangle` 의 시작 위치다(셀 수 + 1).
        vector<uint32>                             _listCellTriangle;
        AABB                                       _bounds;
        float2                                     _indexOrigin;
        float32                                    _indexCellSize;
        GridTopology                               _indexGrid; ///< XZ 색인 셀 격자(x 가 X, y 가 Z). 색인이 없으면 0 × 0
    };
} // namespace sw
