/**
 * @file SplineRoadComponent.h
 * @brief 같은 오브젝트의 스플라인(`SplineComponent`)을 따라 길 메시를 짓는 컴포넌트입니다. 단면(포장 폭 · 갓길 · 경계석), 뱅크 조절점, 호 길이 기준 UV, 구간마다 머티리얼 슬롯을 둡니다.
 * @details 언리얼 Landscape Spline 의 세그먼트 메시 · Spline Mesh, Godot Path3D + CSGPolygon3D(Path 모드)와 같은 자리다. 다른 점은 단면을 메시 에셋이 아니라
 *          데이터(`SplineRoadProfile`)로 두는 것이다. 카트 트랙(`KartGameModeComponent` 의 Scene Spline)이 같은 폭과 구간을 읽어 그린 길과 달리는 길이 같다.
 *          메시는 스플라인이나 이 칸이 바뀔 때만 다시 짓고(`getPathRevision` 비교), 같은 오브젝트의 `MeshComponent` 마다 건다. 머티리얼 슬롯 k 는 구간 이름 `slot<k>` 이고,
 *          그 이름을 `_sectionName` 으로 가진 메시 컴포넌트가 자기 머티리얼로 그린다.
 *          지형 깎기는 지형의 높이 레이어 하나(`TerrainHeightLayer`, `buildTerrainLayer`)다. 지형은 원본만 저장하고 이 레이어는 저장된 스플라인 · 단면에서 다시 짓는다.
 *          그래서 저장 · 다시 열기 · 스플라인 이동에서 옛 자리는 원래 땅으로 돌아간다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Types.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    class SplinePath;
    struct MeshAssetData;
    class TerrainComponent;
    class TerrainHeightfield;
    struct TerrainHeightLayer;

    /** @brief 길 단면입니다. 가운데부터 바깥으로 포장, 갓길, 경계석 순서이고 좌우가 같습니다. */
    REFLECT()
    struct SW_GF_API SplineRoadProfile
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1, Units = m, Tooltip = "Paved width (the kart track width when the race reads this road)" )
        float32 _width{ 12.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Shoulder width on each side, level with the paving" )
        float32 _shoulderWidth{ 1.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Curb width on each side, outside the shoulder" )
        float32 _borderWidth{ 0.4f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Curb height above the paving" )
        float32 _borderHeight{ 0.15f };

        /** @brief 가운데부터 경계석 바깥 끝까지의 거리(m)입니다. */
        float32 getHalfExtent() const { return _width * 0.5f + _shoulderWidth + _borderWidth; }
    };
} // namespace sw

namespace sw
{
    /** @brief 뱅크 조절점 하나입니다. 곡선 비율 `_at` 에서 길을 진행 방향 둘레로 `_angle` 만큼 기울입니다(+ 면 오른쪽이 올라간다). 사이는 선형으로 섞습니다. */
    REFLECT()
    struct SW_GF_API SplineRoadBankPoint
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Position along the spline (0 start, 1 end)" )
        float32 _at{ 0.0f };
        PROPERTY( Tooltip = "Roll around the travel direction; positive raises the right edge" )
        Radians _angle{};
    };
} // namespace sw

namespace sw
{
    /** @brief 길 구간 하나입니다. 곡선 비율 `_from`..`_to`(닫힌 곡선이면 끝을 넘어 감겨도 된다)를 머티리얼 슬롯 `_materialSlot` 으로 그립니다. 카트 표면 구간이 `_id` 로 이 범위를 읽습니다. */
    REFLECT()
    struct SW_GF_API SplineRoadSection
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Name other systems use to read this span (kart surface zones)" )
        hashed_string _id{};
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _from{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _to{ 1.0f };
        PROPERTY( Max = 7, Tooltip = "Mesh section slot<N> drawn by the MeshComponent whose section name is slot<N>" )
        uint32 _materialSlot{ 0 };

        /** @brief 비율 @p fraction 이 이 구간 안이면 true 입니다(감김을 허용합니다). */
        bool contains( float32 fraction ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 길 하나의 모양 전부입니다. 메시 짓기와 지형 깎기가 같은 값을 읽습니다. */
    REFLECT()
    struct SW_GF_API SplineRoadShape
    {
        REFLECT_BODY();

        /** @brief 머티리얼 슬롯 수의 상한입니다(구간 이름 `slot0`..`slot7`). */
        static constexpr uint32 kMaxMaterialSlotCount = 8;

        PROPERTY( Tooltip = "Cross section" )
        SplineRoadProfile _profile{};
        PROPERTY( Tooltip = "Bank points along the spline, in ascending position" )
        vector<SplineRoadBankPoint> _listBankPoint{};
        PROPERTY( Tooltip = "Material spans along the spline; the rest uses slot 0" )
        vector<SplineRoadSection> _listSection{};
        PROPERTY( Min = 0.1, Units = m, Tooltip = "Distance between cross sections" )
        float32 _sampleSpacing{ 2.0f };
        PROPERTY( Min = 0.1, Units = m, Tooltip = "Texture repeats once per this length, along and across the road" )
        float32 _uvTileLength{ 4.0f };

        /** @brief 뱅크 조절점이 비율 오름차순이면 true 입니다. 메시 짓기 · 깎기가 어긋난 순서를 거절한다(조용히 정렬하지 않는다). */
        bool hasOrderedBankPoints() const;
        /** @brief 곡선 비율 @p fraction 의 뱅크 각(라디안)입니다. 조절점이 없으면 0, 하나면 그 값이고, 닫힌 곡선이면 끝과 처음 사이도 섞습니다. */
        float32 computeBankAngle( float32 fraction, bool bClosed ) const;
        /** @brief 곡선 비율 @p fraction 의 머티리얼 슬롯입니다. 덮는 구간이 없으면 0, 겹치면 앞의 구간입니다. */
        uint32 findMaterialSlot( float32 fraction ) const;
        /** @brief id 가 @p id 인 구간입니다. 없으면 nullptr 입니다. */
        const SplineRoadSection* findSection( hashed_string id ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class SplineRoadComponent
     * @brief 파일 머리말 참고. 같은 오브젝트에 `SplineComponent` 가 있어야 합니다.
     */
    REFLECT( Category = "Mechanism", DisplayName = "Spline Road", Tooltip = "Builds a road mesh along the spline on this object: profile, banking, arc-length UVs, material spans" )
    class SW_GF_API SplineRoadComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SplineRoadComponent );

        /** @brief 단면 한 장의 정점 수입니다. 단면은 꺾인 선분 아홉이고 선분마다 두 정점이라 면마다 노멀이 따로다. */
        static constexpr uint32 kProfileVertexCount = 18;

        SplineRoadComponent();
        virtual ~SplineRoadComponent() override = default;

        void onPostLoad() override;
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 스플라인 곡선 번호가 바뀌었으면 메시를 다시 짓습니다(편집 중 끌기). 바뀌지 않았으면 비교 하나뿐입니다. */
        void onTick( TickContext& context ) override;

        /**
         * @brief @p path(메시 로컬)를 따라 길 메시를 @p outData 에 짓습니다. 단면 간격으로 고리를 놓고, 닫힌 곡선은 처음 고리를 끝 거리에 한 번 더 놓아 UV 가 이어집니다.
         * @details v 는 호 길이 ÷ 타일 길이, u 는 단면을 따라 잰 길이 ÷ 타일 길이다(경계석 옆면도 늘어나지 않는다). 구간은 머티리얼 슬롯마다 하나(`slot<k>`)이고 쓰는 슬롯만 넣는다.
         * @return 곡선이 비었거나 간격 · 폭이 0 이하면 false 이고 @p outData 는 비어 있습니다.
         */
        [[nodiscard]] static bool buildMesh( const SplinePath& path, const SplineRoadShape& shape, MeshAssetData& outData );
        /**
         * @brief 길 아래를 길 높이로 덮는 지형 높이 레이어(`TerrainHeightBlend::Replace`)를 @p heightfield 의 배치로 짓습니다. 길 위는 마스크 1, 경계 바깥 @p falloffWidth(m) 안은 1 에서 0 으로 섞입니다.
         * @details 월드 곡선 @p worldPath 의 호 길이 표 구간마다 닿는 샘플만 돌며 수평으로 가장 가까운 구간(`SplinePath::projectFlatOnSpan`)을 고르고, 옆 거리와 뱅크로 길 높이를 구한다
         *          (비용은 길 둘레 넓이에 비례한다). 열린 곡선의 끝 너머는 덮지 않는다. `_pSource` 는 부른 쪽이 채운다.
         * @return 높이장이 없거나 곡선이 비었거나 뱅크 조절점 순서가 어긋나면 false 입니다.
         */
        [[nodiscard]] static bool buildTerrainLayer( const SplinePath& worldPath, const SplineRoadShape& shape, float32 falloffWidth, const TerrainHeightfield& heightfield, TerrainHeightLayer& outLayer );
        /** @brief 덮던 지형에서 이 길의 높이 레이어를 뺍니다(원래 땅이 돌아온다). */
        void onUnregister( GameObjectManager& manager ) override;

        const SplineRoadShape& getShape() const { return _shape; }
        void                   setShape( const SplineRoadShape& shape );
        float32                getTerrainFalloff() const { return _terrainFalloff; }

    private:
        /** @brief 같은 오브젝트의 스플라인 로컬 곡선으로 메시를 짓고 같은 오브젝트의 메시 컴포넌트에 겁니다. 스플라인이 없으면 오류를 한 번 남깁니다. */
        void rebuildMesh();
        /** @brief 지형 깎기를 켰으면 길 아래 지형에 이 길의 높이 레이어를 넣고(바꾸고), 껐으면 뺍니다. 지형의 원본 높이는 건드리지 않습니다. */
        void flattenTerrain();
        /** @brief 길 시작점을 덮는 지형입니다. 없으면 nullptr 입니다. */
        TerrainComponent* findTerrain() const;

    private:
        PROPERTY( Category = "Road", DisplayName = "Shape", Tooltip = "Profile, banking, material spans and UV tiling" )
        SplineRoadShape _shape;
        PROPERTY( Category = "Terrain", DisplayName = "Flatten Terrain", Tooltip = "Flatten the terrain under the road to the road height (non-destructive: the original heights are kept)" )
        bool _bFlattenTerrain;
        PROPERTY( Category = "Terrain", DisplayName = "Falloff", Min = 0.0, Units = m, Tooltip = "Width outside the curb over which the carve blends back to the terrain" )
        float32 _terrainFalloff;

        SW_TRANSIENT uint32                  _lastRevision;           ///< 마지막으로 지은 스플라인 곡선 번호
        SW_TRANSIENT const TerrainComponent* _pLayerTerrain;          ///< 레이어를 넣은 지형(같은지만 견준다 — 읽지 않는다)
        SW_TRANSIENT uint32                  _layerTerrainGeneration; ///< 레이어를 넣을 때 그 지형의 높이장 세대(다시 읽기 · 해상도 바꾸기를 안다)
        SW_TRANSIENT bool                    _bReportedMissing;
    };
} // namespace sw
