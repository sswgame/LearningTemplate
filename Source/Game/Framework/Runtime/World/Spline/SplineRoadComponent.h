/**
 * @file SplineRoadComponent.h
 * @brief 같은 오브젝트의 스플라인(`SplineComponent`)을 따라 놓는 길의 정의입니다. 단면(포장 폭 · 갓길 · 경계석), 뱅크 조절점, 호 길이 기준 UV, 구간마다 머티리얼 슬롯을 둡니다.
 * @details 언리얼 Landscape Spline 의 세그먼트 메시 · Spline Mesh, Godot Path3D + CSGPolygon3D(Path 모드)와 같은 자리다. 다른 점은 단면을 메시 에셋이 아니라
 *          데이터(`SplineRoadProfile`)로 두는 것이다. 카트 트랙(`KartGameModeComponent` 의 Scene Spline)이 같은 폭과 구간을 읽어 그린 길과 달리는 길이 같다.
 *          메시 짓기는 도구의 일이라 개발 전용 모듈(GameFrameworkDev 의 `SplineRoadBuilder`)에 있고 배포 구성에 없다. 런타임은 둘 중 하나다.
 *          - 쿠킹본: 쿠킹 변환이 씬의 길을 구운 메시(`_bakedMesh` 의 구간 `_bakedSection`)와 삼각 메시 충돌로 바꿔 두었다. 시작할 때 같은 오브젝트의 `MeshComponent` 에 그 메시를 건다.
 *          - 소스 실행 · 에디터: 미리보기 창구(`ISplineRoadPreview`, 개발 모듈이 건다)가 짓는다. 머티리얼 슬롯 k 는 구간 이름 `slot<k>` 이고,
 *            그 이름을 `_sectionName` 으로 가진 메시 컴포넌트가 자기 머티리얼로 그린다. 지형 깎기도 미리보기의 몫이다(지형의 높이 레이어 — 지형 쿠킹은 아직 없다).
 *          구운 메시도 창구도 없으면(배포의 쿠킹하지 않은 길) 오류를 남기고 짓지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MeshAssetFormat;
    class TerrainComponent;

    /** @brief 길 단면입니다. 가운데부터 바깥으로 포장, 갓길, 경계석 순서이고 좌우가 같습니다. */
    REFLECT()
    struct SW_GAME_API SplineRoadProfile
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
    struct SW_GAME_API SplineRoadBankPoint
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
    struct SW_GAME_API SplineRoadSection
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
    };
} // namespace sw

namespace sw
{
    /** @brief 길 하나의 모양 전부입니다. 메시 짓기와 지형 깎기가 같은 값을 읽습니다. */
    REFLECT()
    struct SW_GAME_API SplineRoadShape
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

        /** @brief id 가 @p id 인 구간입니다. 없으면 nullptr 입니다. 카트 표면 구간이 읽는다(배포에도 있다). */
        const SplineRoadSection* findSection( hashed_string id ) const;
    };
} // namespace sw

namespace sw
{
    class SplineRoadComponent;

    /**
     * @class ISplineRoadPreview
     * @brief 구운 메시가 없는 길을 그 자리에서 짓는 쪽입니다(소스 실행 · 에디터 미리보기). 게임 스레드 · 씬 로드 워커에서 부릅니다.
     * @details 구현은 개발 전용 모듈 GameFrameworkDev(`Dev/Game/World/Spline/SplineRoadBuilder.cpp`)가 정적 등록으로 하나 건다. 배포는 그 소스를 짓지 않아 창구가 없다
     *          (`IGameSettingsOverride` 와 같은 갈림). GameFramework 는 리로드하지 않는 공유 모듈이라 등록은 이미지 수명 동안 하나다.
     */
    class SW_GAME_API ISplineRoadPreview
    {
    public:
        virtual ~ISplineRoadPreview() = default;

        /** @brief 같은 오브젝트의 스플라인으로 메시를 지어 같은 오브젝트의 메시 컴포넌트에 걸고, 지형 깎기를 켰으면 지형 레이어를 넣습니다(바꿉니다). */
        virtual void rebuild( SplineRoadComponent& road ) = 0;
        /** @brief 스플라인 곡선 · 덮는 지형이 바뀌었으면 틱 뒤에 다시 짓습니다(편집 중 끌기). 바뀌지 않았으면 비교뿐입니다. */
        virtual void onTick( SplineRoadComponent& road, TickContext& context ) = 0;
        /** @brief 길이 사라질 때 덮던 지형에서 이 길의 레이어를 뺍니다. */
        virtual void release( SplineRoadComponent& road, GameObjectManager& manager ) = 0;

        /** @brief 등록된 창구입니다. 개발 전용 소스가 없으면(배포) nullptr 입니다. */
        [[nodiscard]] static ISplineRoadPreview* find();
        /** @brief 창구를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다. */
        [[nodiscard]] static Subscription subscribe( ISplineRoadPreview* pPreview );

        /** @struct Registrar @brief 개발 전용 소스가 정적 객체로 창구를 겁니다(이미지에 하나). */
        SW_DEFINE_STATIC_REGISTRAR( Registrar, ISplineRoadPreview*, &ISplineRoadPreview::subscribe );
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 미리보기가 길마다 쥐는 일시 상태입니다. 길이 들고 미리보기(`ISplineRoadPreview`)만 읽고 쓴다.
     * @details 창구 구현 쪽 표에 두면 가변 정적 상태가 되어 길 컴포넌트에 둔다. 배포에서는 쓰이지 않는 16 바이트다.
     */
    struct SplineRoadPreviewState
    {
        /** @brief 짓지 못한 까닭입니다. 까닭마다 한 번 알린다 — 깃발 하나를 함께 쓰면 앞 까닭을 알린 뒤 다른 까닭이 묻혔다. */
        ENUM()
        enum class Problem : uint8
        {
            None,
            SplineMissing, ///< 같은 오브젝트에 스플라인이 없다
            ShapeUnusable, ///< 곡선 · 폭 · 간격 · 뱅크 점으로 메시를 짓지 못한다
        };

        uint32                  _lastRevision{ 0 };                ///< 마지막으로 지은 스플라인 곡선 번호
        const TerrainComponent* _pLayerTerrain{ nullptr };         ///< 레이어를 넣은 지형(같은지만 견준다 — 읽지 않는다)
        uint32                  _layerTerrainGeneration{ 0 };      ///< 레이어를 넣을 때 그 지형의 높이장 세대(다시 읽기 · 해상도 바꾸기를 안다)
        Problem                 _reportedProblem{ Problem::None }; ///< 마지막으로 알린 까닭(지으면 None)
    };

    /**
     * @class SplineRoadComponent
     * @brief 파일 머리말 참고. 같은 오브젝트에 `SplineComponent` 가 있어야 합니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Spline Road", Tooltip = "Builds a road mesh along the spline on this object: profile, banking, arc-length UVs, material spans" )
    class SW_GAME_API SplineRoadComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SplineRoadComponent );

        /** @brief 틱은 미리보기가 있을 때만 켠다(배포 · 쿠킹본은 틱하지 않는다). */
        explicit SplineRoadComponent( GameObject& owner );
        ~SplineRoadComponent() override;

        void onPostLoad() override;
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 구운 메시를 같은 오브젝트의 메시 컴포넌트에 겁니다. 쿠킹이 씬을 지을 때는 시작하지 않으므로 아직 없는 구운 파일을 읽지 않는다. */
        void onBeginPlay() override;
        /** @brief 구운 메시가 없으면 미리보기의 틱입니다(스플라인 곡선 번호 비교). */
        void onTick( TickContext& context ) override;

        const SplineRoadShape& getShape() const { return _shape; }
        void                   setShape( const SplineRoadShape& shape );
        bool                   isTerrainFlattened() const { return _bFlattenTerrain; }
        float32                getTerrainFalloff() const { return _terrainFalloff; }
        /** @brief 쿠킹이 구운 메시입니다(씬마다 파일 하나). 비었으면 쿠킹하지 않은 길입니다. */
        const AssetRef<MeshAssetFormat>& getBakedMesh() const { return _bakedMesh; }
        /** @brief 구운 메시에서 이 길의 구간 이름 앞말입니다. 길 전체는 이 이름, 슬롯 k 는 `<앞말>_slot<k>` 입니다. */
        const hashed_string& getBakedSection() const { return _bakedSection; }
        /** @brief 미리보기의 일시 상태입니다(`ISplineRoadPreview` 구현만 쓴다). */
        SplineRoadPreviewState& getPreviewState() { return _previewState; }

    protected:
        /** @brief 미리보기가 덮던 지형에서 이 길의 높이 레이어를 뺍니다(원래 땅이 돌아온다). */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 구운 메시가 없으면 미리보기로 짓고, 미리보기도 없으면(배포) 오류를 한 번 남깁니다. 구운 메시가 있으면 시작할 때 건다. */
        void refreshPreview();

    private:
        PROPERTY( Category = "Road", DisplayName = "Shape", Tooltip = "Profile, banking, material spans and UV tiling" )
        SplineRoadShape _shape{};
        PROPERTY( Category = "Terrain", DisplayName = "Falloff", Min = 0.0, Units = m, Tooltip = "Width outside the curb over which the carve blends back to the terrain" )
        float32 _terrainFalloff{ 4.0f };
        PROPERTY( ReadOnly, Category = "Cook", DisplayName = "Baked Mesh", Tooltip = "Mesh the cook baked for this road (written by the cook, empty in source scenes)" )
        AssetRef<MeshAssetFormat> _bakedMesh;
        PROPERTY( ReadOnly, Category = "Cook", DisplayName = "Baked Section", Tooltip = "Section name prefix of this road in the baked mesh (written by the cook)" )
        hashed_string _bakedSection{};

        PROPERTY( Transient )
        SplineRoadPreviewState _previewState;
        PROPERTY( Category = "Terrain", DisplayName = "Flatten Terrain", Tooltip = "Flatten the terrain under the road to the road height (non-destructive: the original heights are kept)" )
        uint8 _bFlattenTerrain : 1;
        PROPERTY( Transient )
        uint8 _bReportedBakeMissing : 1; ///< 구운 메시도 미리보기도 없다는 오류를 한 번 남겼다
    };
} // namespace sw
