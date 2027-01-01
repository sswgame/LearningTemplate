/**
 * @file FoliageComponent.h
 * @brief 규칙 기반 식생입니다. 배치 규칙(`PlacementRule`)으로 지형 위에 풀과 나무를 시드 고정으로 놓고, GPU 인스턴스로 그리며(셀마다 배치,
 *        거리 컬링과 페이드, 먼 셀은 팔면체 임포스터), 바람과 상호작용 휘어짐은 정점 셰이더가 줍니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/View/PrimitiveRenderFlags.h"
#include "Engine/World/Environment/Placement/PlacementRule.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CachedMaterialInstance;
    class FrameTimeBudget;
    class GameObjectManager;
    class Mesh;
    class MeshInstanceBatch;
    class PrimitiveRegistry;
    class TerrainComponent;

    /**
     * @brief 식생 레이어(`FoliageLayer`)와 소품 흩뿌리기(`PropScatterComponent`)가 비중으로 고르는 메시 하나입니다. `_meshID` 는 `.mesh` 경로이거나 내장 도형 이름(`GrassClump` 포함)입니다.
     * @details 구간이 없는 메시는 메시 전체를 레이어 · 컴포넌트의 머티리얼 하나로 그린다. 구간이 있는 메시(나무의 줄기 · 잎)는 `_listSection` 에 구간마다 머티리얼을 적고, 구간마다
     *          인스턴스 배치 하나로 그린다 — 언리얼 Foliage(HISM)가 메시의 머티리얼 슬롯마다 그리는 것과 같다. 구간을 빠뜨리거나 메시에 없는 구간을 적으면
     *          그 메시는 그리지 않고 오류다(`FoliageComponent::validateMeshSections`, 흩뿌리기는 `PropScatterPlacement::validateModels`).
     *          흩뿌리기는 첫 구간을 주 메시 컴포넌트가, 나머지를 `MeshSectionComponent` 가 같은 메시를 빌려 그린다.
     */
    REFLECT()
    struct SW_API FoliageMesh
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Mesh asset path or built-in shape name (GrassClump)" )
        AssetRef<MeshAssetFormat> _meshID;
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
        PROPERTY( Tooltip = "Section materials of a multi-material mesh (every mesh section once); empty draws a section-less mesh with the layer or component material" )
        vector<MeshSectionMaterial> _listSection{};
    };

    /** @brief 식생 레이어 하나입니다. 배치 규칙, 메시, 머티리얼, 그리기 값(페이드, 바람 반응, 색 흔들기)을 담습니다. */
    REFLECT()
    struct SW_API FoliageLayer
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY()
        PlacementRule _rule{};
        PROPERTY()
        vector<FoliageMesh> _listMesh{};
        PROPERTY( Required, Tooltip = "Material of section-less meshes: foliage.material (casts shadows) or grass.material (no shadows)" )
        AssetRef<Material> _materialPath; ///< 구간 없는 메시의 머티리얼
        PROPERTY( Tooltip = "Tint" )
        SRGBColor _tint{};
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Per-instance brightness variation" )
        float32 _tintVariation{ 0.15f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Instances start shrinking into the ground here" )
        float32 _fadeStart{ 60.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Instances are gone (and their cells culled) beyond this" )
        float32 _fadeEnd{ 80.0f };
        PROPERTY( Min = 0.0, Units = m,
                  Tooltip = "Cells farther than this draw the mesh's baked octahedral impostor (its last LOD) instead of the mesh, until the fade; 0 or a mesh without an impostor keeps the mesh" )
        float32 _impostorStart{ 0.0f }; ///< 셀이 이보다 멀면 메시 대신 임포스터 쿼드를 그린다(`MeshImpostor`). 0 이면 끔 — 메시가 페이드 끝까지 간다
        PROPERTY( Min = 0.0, Tooltip = "Multiplies the wind sway" )
        float32 _windResponse{ 1.0f };
        PROPERTY( Min = 0.01, Units = m, Tooltip = "Height at which the sway reaches full strength" )
        float32 _swayHeight{ 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "How far influencer spheres push the foliage" )
        float32 _bendStrength{ 1.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Radius each instance blocks on the navmesh (trunks, rocks); 0 does not block (grass)", Meta = "Shape=None" )
        float32 _navBlockRadius{ 0.0f }; ///< 0 보다 크면 인스턴스마다 이 반지름의 걷지 않는 상자를 베이크 기하에 넣는다
        PROPERTY( Min = 0.01, Units = m, Tooltip = "Height of the navmesh block above the root (before instance scale)" )
        float32 _navBlockHeight{ 2.0f };
        PROPERTY( Tooltip = "Blades cut the instances (grass, crops); layers left off (trees, rocks) are never cut" )
        bool _bAllowCut{ false };
    };

    /**
     * @class FoliageComponent
     * @brief 오너 위치 둘레 `_regionSize`(0 이면 아래 지형 전체)에 레이어마다 배치를 계산하고, (레이어, 메시, 셀)마다 `MeshInstanceBatch` 하나로 그립니다.
     * @details 배치는 결정적이라(같은 규칙, 시드, 지형이면 같은 인스턴스) 씬에는 규칙만 저장하고 로드할 때 다시 계산한다. 쿠킹이 인스턴스를 베이크하지
     *          않아도 같은 숲이 나온다(언리얼 PCG 의 런타임 생성에 해당한다). 표면은 오너 아래 지형(`TerrainComponent`)이고, 없으면 오너 높이의 평면이다.
     *          길 · 건물 자리처럼 비울 곳은 Foliage 채널 마스크 볼륨(`MaskVolumeComponent`)으로 정한다(언리얼 Procedural Foliage Blocking Volume 자리).
     *          셀(`_cellSize`)은 컬링 단위다. 카메라에서 레이어의 페이드 끝보다 먼 셀은 배치를 숨기고(GPUScene 에 올리지 않는다), 가까운 셀은
     *          GPU 컬링이 인스턴스마다 절두체로 거른다. 페이드 구간에서는 정점 셰이더가 인스턴스를 뿌리 쪽으로 줄여 사라지게 한다.
     *          레이어의 `_impostorStart` 보다 먼 셀은 메시 대신 그 메시의 팔면체 임포스터(쿠킹이 구운 LOD 사슬의 마지막 단계, `MeshImpostor`)를 인스턴스 쿼드로 그린다
     *          (언리얼 HLOD 임포스터 · SpeedTree 빌보드 단계 자리). 바꾸는 거리는 데이터 값이고, 돌아오는 쪽에 메시 LOD 와 같은 여유를 둔다.
     *          바람(`WindComponent`) · 페이드는 틱마다 레이어 머티리얼 인스턴스에 싣고, 카메라 위치 · 시간 · 휘게 하는 구(`FoliageInfluencerComponent`)는 모든 식생이 전역 값(`MaterialGlobals`)으로 읽는다.
     *          인스턴스마다 위상은 셰이더가 위치 해시로 정하고, 밝기 흔들기는 인스턴스 색 필드(`GPUSpriteInstanceData` 의 tint)로 받는다.
     *          지형을 고치면(`writeHeights` · `writeLayerWeights` · `reloadTerrain`) 높이장 · 스플랫 세대가 오른다. 씬 서브시스템(`FoliageTerrainFollowerSubsystem`)이 프레임마다
     *          그 변화를 보고, 세대가 `kTerrainStabilityFrames` 프레임 그대로이면(브러시 드래그가 끝나면) 배치를 다시 계산한다 — 칠하는 프레임마다 숲 전체를 다시 뿌리지 않는다.
     *          프레임으로 세는 것은 편집 모드의 씬 프레임에 흐르는 시간이 없어서다(시간으로 세면 편집 모드에서 영영 가라앉지 않았다).
     *          다시 계산은 바뀐 곳만 한다. 레이어마다 후보의 표면 판정(`PlacementCandidate`)을 들고 있다가 지형이 알려 준 편집 사각형(`TerrainComponent::tryGetEditedArea`)
     *          안의 후보만 다시 판정하고, 최소 거리부터는 전부 다시 풀어(앞 번호가 이기는 순서 규칙이라 연쇄로 바뀔 수 있다) 처음부터 계산한 것과 비트까지 같은 배치를 얻는다.
     *          그다음 셀마다 내용 해시를 비교해 바뀐 셀의 배치만 다시 만든다 — 나머지 셀 배치는 레지스트리에 그대로 남는다. 영역 · 규칙이 바뀌었거나 지형을 다시 읽었으면 통째로 다시 계산한다.
     *          계산(후보 판정 · 최소 거리 · 셀 묶기)은 씬 로드 · 메시 도착 · 지형 편집이면 백그라운드 워커가 높이장 사본으로 하고, 다 된 프레임에 서브시스템이 셀을 만든다
     *          (언리얼 PCG 의 프레임을 넘기는 생성 자리). 화면에 있던 식생을 그 자리에서 가는 쪽(프로퍼티 변경 · `rebuildFoliage`)과 결정적 실행은 부른 자리에서 끝낸다.
     *          스레드: 배치 다시 만들기(`rebuildFoliage`)는 틱 밖에서만 호출한다. 틱은 자기 배치와 자기 머티리얼 인스턴스만 쓴다. 워커는 입력 사본만 읽는다.
     */
    REFLECT( Category = "Environment", DisplayName = "Foliage", Tooltip = "Rule-placed GPU-instanced grass and trees with wind", Meta = "Icon=Foliage, IconColor=Environment" )
    class SW_API FoliageComponent : public SceneComponent
    {
    public:
        /** @brief 식생 레이어 안에서 셀 하나를 가리키는 (메시 번호, 셀 x, 셀 z)입니다. 칸마다 제 폭이라 셀이 멀어도 키가 겹치지 않는다. */
        struct CellKey
        {
            uint32 _meshIndex{ 0 };
            int32  _cellX{ 0 };
            int32  _cellZ{ 0 };

            bool operator==( const CellKey& other ) const { return _meshIndex == other._meshIndex && _cellX == other._cellX && _cellZ == other._cellZ; }
            bool operator<( const CellKey& other ) const
            {
                if ( _meshIndex != other._meshIndex )
                    return _meshIndex < other._meshIndex;
                return _cellX != other._cellX ? _cellX < other._cellX : _cellZ < other._cellZ;
            }
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( FoliageComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        /** @brief 지형 세대가 이만큼(프레임) 그대로여야 배치를 다시 계산합니다(60 Hz 에서 0.3 초). */
        static constexpr uint32 kTerrainStabilityFrames = 18;
        /** @brief 벤 자리를 코덱 상태 바이트로 싣습니다(`io.reflected`). 스트리밍 셀 · 핫 리로드가 이 코덱으로 되돌린다. */
        static constexpr bool kStateBytesRoot = true;

        explicit FoliageComponent( GameObject& owner );
        ~FoliageComponent() override;

        void onPostLoad() override;
        void onBeginPlay() override;
        void onPropertyChanged( PropertyName propertyName ) override;
        /** @brief 셀 나누기가 묻는 이 컴포넌트가 덮는 월드 상자입니다 — 피벗 셀이 아니라 덮는 자리가 로딩 반경에 들면 올라 있다. */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;
        /** @brief 지은 셀의 인스턴스와 영역을 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        void onTick( TickContext& context ) override;

        /**
         * @brief 배치를 그 자리에서 다시 계산하고 셀 배치를 다시 만듭니다. 짓는 중이던 것은 버립니다. 등록 전이면 아무것도 하지 않습니다.
         * @details 레이어 메시를 워커가 아직 읽는 중이면 셀을 비운 채 메시 도착을 기다리고(`PrimitiveRegistry::addAssetWaiter`), 다 오면 씬 프레임의 도착 단계가 다시 짓는다.
         */
        void rebuildFoliage();
        /**
         * @brief 레이어 @p layerIndex 의 배치를 계산합니다(그리지는 않으며 테스트와 도구용입니다). 표면은 오너 아래 지형입니다.
         * @return 레이어가 없으면 false 를 반환합니다.
         */
        bool tryComputeLayerPlacements( uint32 layerIndex, vector<PlacementInstance>& outListInstance ) const;
        /**
         * @brief 배치를 짓는 중이거나, 지형 위에 지었는데 지형이 그 뒤에 바뀌어 아직 다시 계산하지 않았으면 true 입니다(편집이 가라앉기를 기다리는 동안 포함).
         * @details 런타임 상태 질의다(바뀐 지형 위의 배치가 아직 옛것이다). 캡처 차단 조건 `FoliageFollowingTerrain`(`FoliageTerrainFollowerSubsystem.cpp`)이 이것으로 화면 캡처를 미룬다.
         */
        [[nodiscard]] bool isBehindTerrainEdits() const;
        /**
         * @brief 셀 거리 컬링과 머티리얼 값(바람 · 페이드)을 @p viewPosition 기준으로 갱신합니다. 틱이 호출하고 테스트가 직접 호출합니다.
         * @param bKeepHysteresis 뷰 컷이면 false — 지난 시점의 임포스터 상태를 여유의 기준으로 보지 않습니다.
         */
        void updateView( const float3& viewPosition, bool bKeepHysteresis = true );

        /** @brief 씬의 켜진 식생을 모두 벱니다(`cut`). @return 새로 벤 인스턴스 수입니다. */
        static uint32 cutAll( GameObjectManager& manager, const float3& center, float32 radius );
        /**
         * @brief 벤 자리들(이 컴포넌트 기준 자리 · 반지름 · 남은 시간)을 씁니다 · 읽습니다(`TerrainComponent` 의 편집과 같은 자리, 등록 `SW_COMPONENT_STATE_CODEC`).
         * @details 컴포넌트 기준이라 월드 원점 옮기기 · 다른 판 번호의 배치에서도 맞는다. 배치는 규칙에서 다시 계산하므로 싣지 않는다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );
        /** @brief 되돌린 벤 자리로 셀 보이기를 맞춥니다(상태 코덱, 게임 스레드, 틱 밖). */
        void onStateApplied( bool bRestored ) override;

        /**
         * @brief @p foliageMesh 의 구간 목록이 @p mesh 를 그릴 수 있는 모양인지 봅니다. 문제가 있으면 첫 문제를 @p outError 에 담고 false 입니다.
         * @details 구간 있는 메시는 구간마다 한 번씩(이름 · 머티리얼 필수, 겹침 없음) 적어야 하고, 구간 없는 메시는 목록이 비어야 한다(레이어 머티리얼로 그린다).
         *          빠뜨린 구간을 그리지 않고 넘어가면 잎 없는 나무가 조용히 남는다 — 그래서 모두 적게 한다.
         */
        [[nodiscard]] static expected<void> validateMeshSections( const FoliageMesh& foliageMesh, const Mesh& mesh );

        /** @brief 레이어를 바꿉니다. 옛 레이어로 짓던 배치는 버립니다. 새 배치는 `rebuildFoliage` 가 짓습니다. */
        void setLayers( const vector<FoliageLayer>& listLayer );
        /** @brief 레이어 수입니다. */
        uint32 getLayerCount() const { return static_cast<uint32>( _listLayer.size() ); }
        /** @brief 레이어 @p layerIndex 입니다(`getLayerCount` 보다 작아야 한다). */
        const FoliageLayer& getLayer( uint32 layerIndex ) const { return _listLayer[layerIndex]; }
        void                setRegionSize( const float2& size ) { _regionSize = size; }

        /** @brief 벤 자리 하나입니다. 상태 칸(`_listCutArea`)의 원소라 리플렉션 생성 코드가 보도록 공개한다. */
        REFLECT()
        struct CutArea
        {
            REFLECT_BODY();
            PROPERTY()
            float3 _offset{}; ///< 이 컴포넌트의 월드 자리에서 잰 구 중심
            PROPERTY()
            float32 _radius{ 0.0f };
            PROPERTY()
            Countdown _remaining{}; ///< 다시 자라기까지 남은 시간(`_regrow` 가 0 이면 쓰지 않는다)
        };

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 소유 오브젝트를 켜고 끄면 셀 배치를 더티로 표시합니다. 빌더가 다시 확인합니다. */
        void onOwnerActiveInHierarchyChanged() override;

    private:
        friend class FoliageTerrainFollowerSubsystem;

        struct PlacementLayer; ///< 레이어 하나의 배치 결과(FoliageComponent.cpp)
        struct PlacementBuild; ///< 프레임을 넘겨 계산하는 배치(FoliageComponent.cpp)

        /**
         * @brief (레이어, 메시, 셀) 하나의 배치들입니다 — 메시 구간마다 하나(구간 없는 메시는 하나). 항목(인스턴스)은 배치마다 같다.
         * @details 메시에 임포스터가 있고 레이어가 켰으면 마지막 배치가 임포스터 쿼드 배치다(`_bHasImpostor`) — 벤 자리 · 원점 옮기기 · 더티는 다른 배치와 같이 받는다.
         */
        struct Cell
        {
            vector<unique_ptr<MeshInstanceBatch>> _listBatch;
            float3                                _center{};
            float32                               _radius{ 0.0f };
            CellKey                               _key{}; ///< 레이어 안에서 하나
            uint32                                _layerIndex{ 0 };
            uint64                                _contentHash{ 0 }; ///< 셀 인스턴스들의 내용 해시 — 같으면 다시 만들지 않는다
            uint32                                _instanceCount{ 0 };
            uint8                                 _bHasImpostor{ SW_FALSE };  ///< `_listBatch` 의 마지막이 임포스터 배치다
            uint8                                 _bShowImpostor{ SW_FALSE }; ///< 지금 임포스터를 그린다(바꾸는 거리에 여유를 두는 상태)
            uint8                                 _bKeep{ SW_FALSE };         ///< 준비 중인 새 배치에도 같은 내용으로 있다(`prepareCells` 가 적고 `releaseLayerCells` 가 읽는다)
        };

        /**
         * @brief 레이어 하나의 머티리얼들입니다. 바람 · 페이드 값이 레이어 값이라 레이어마다 자기 인스턴스를 가진다.
         * @details `_layer` 는 구간 없는 메시가, `_listMeshSection[메시][구간]` 은 그 메시의 `_listSection` 순서대로 구간이 쓴다.
         *          `_listMeshImpostor[메시]` 는 그 메시의 임포스터 머티리얼(아틀라스 · 경계 구 · 프레임 수를 싣는다)과 카드 메시다 — 임포스터가 없으면 비어 있다.
         *          `_listBuiltImpostor[메시]` 는 지을 때 메시가 가진 임포스터 서술이다. 메시를 다시 읽으면 같은 메시 객체의 서술만 바뀌므로 카드 · 머티리얼은 이 값과 견줘 다시 짓는다(`hasStaleImpostor`).
         */
        struct LayerMaterials
        {
            unique_ptr<CachedMaterialInstance>                 _layer;
            vector<vector<unique_ptr<CachedMaterialInstance>>> _listMeshSection;
            vector<unique_ptr<CachedMaterialInstance>>         _listMeshImpostor;
            vector<shared_ptr<Mesh>>                           _listImpostorCard;
            vector<MeshImpostor>                               _listBuiltImpostor;
        };

        /** @brief 구(@p center, @p radius)가 셀 @p cell 의 바운드 구에 닿는지입니다. 벤 자리가 손대는 셀을 이것 하나로 고른다. */
        static bool isCellReached( const Cell& cell, const float3& center, float32 radius );
        /** @brief 바뀐 레이어 칸이 배치와 무관한 값(색 · 페이드 · 바람 반응 · 휘는 세기 · 이름)뿐이면 머티리얼에 싣고 true 입니다 — 아니면 다시 지어야 한다. */
        [[nodiscard]] bool tryApplyLayerValues();
        /** @brief 셀 @p cell 의 항목 보이기를 지금 벤 자리들에 맞춥니다. 새로 만든 셀과 다시 자란 뒤에 부릅니다. */
        void applyCuts( Cell& cell ) const;
        /** @brief 벤 자리의 시간을 흘리고, 다시 자란 자리가 있으면 셀 보이기를 맞춥니다. 자기 배치만 쓰므로 틱에서 부른다. */
        void updateRegrow( float32 deltaTime );
        /** @brief 셀들에서 숨은 항목을 다시 셉니다. */
        void updateCutInstanceCount();

        /** @brief 배치를 계산할 평면 사각형을 반환합니다. 크기가 0 이면 아래 지형 전체이고, 지형도 없으면 빈 사각형입니다. */
        AABB2D computeRegion() const;
        /** @brief 오너 자리 아래의 지형입니다. 매니저나 지형이 없으면 nullptr 입니다. */
        const TerrainComponent* findUnderlyingTerrain() const;
        /**
         * @brief 씬의 Placement 채널 마스크 볼륨 모양입니다(`MaskVolumeComponent::collectPlacedShapes`). 게임 스레드에서 짓기 앞에 한 번 모은다.
         * @details shortcut: 짓는 때의 볼륨만 본다. 뒤에 놓거나 옮긴 볼륨은 다음 `rebuildFoliage` 까지 반영되지 않는다(언리얼 Procedural Foliage Blocking Volume 도
         *          시뮬레이션 때 읽는다). 볼륨을 플레이 중에 움직이는 게임이 생기면 볼륨 세대를 `FoliageTerrainFollowerSubsystem` 이 따라가게 한다.
         */
        vector<PlacedVolumeShape> collectExclusionShapes() const;
        /** @brief 셀 배치 모두를 더티로 표시합니다. 활성 상태가 바뀌었을 때 호출합니다. */
        void markCellsDirty();
        /**
         * @brief 아래 지형의 세대 변화를 따라가다 `kTerrainStabilityFrames` 프레임 그대로이면 true 입니다 - 부르는 쪽이 이어서 `refreshFromTerrainEdits` 를 부른다.
         * @details 씬 서브시스템 `FoliageTerrainFollowerSubsystem` 가 프레임마다 부른다 - 컴포넌트 틱이 아니라서 편집 모드(플레이 전)에서도 지형 붓질을 따라간다.
         */
        [[nodiscard]] bool followTerrainEdits( const GameObjectManager& manager );
        /**
         * @brief 임포스터를 켠 레이어의 메시 중 지을 때와 임포스터 서술이 다른 것(메시를 다시 읽었다)이 있으면 true 입니다. 부르는 쪽이 이어서 `rebuildFoliage` 를 부른다.
         * @details 다시 읽기는 같은 메시 객체를 제자리에서 고쳐 메시 배치는 새 정점을 그리지만, 서술에서 만든 카드 · 머티리얼(경계 구 · 프레임 격자)은 옛 값이다. 메시를 기다리는 중이면 false 다.
         */
        [[nodiscard]] bool hasStaleImpostor() const;
        /**
         * @brief 지형 편집 뒤의 다시 계산을 넘깁니다. 들고 있는 후보 판정을 쓸 수 있으면 편집 사각형 안만, 아니면 모두 다시 판정합니다. 틱 밖에서만 부른다.
         * @details 지금 셀은 새 배치가 올 때까지 그대로 그리고, 내용이 바뀐 셀만 갈아 끼운다.
         */
        FUNCTION( TestCallable )
        void refreshFromTerrainEdits();
        /** @brief 셀을 비우고 처음부터 짓습니다(`rebuildFoliage`). @p bBackground 면 배치 계산을 워커에 넘기고 돌아옵니다. */
        void startRebuild( bool bBackground );
        /** @brief 배치가 읽은 지형(없으면 nullptr)의 세대를 적습니다. 넘길 때 적어, 짓는 사이의 편집은 받은 뒤에 다시 따라간다. */
        void recordBuiltTerrain( const TerrainComponent* pTerrain );
        /**
         * @brief 지금 레이어 · 영역의 배치를 계산해 셀에 겁니다. @p bBackground 이고 워커가 있으면 넘기고 돌아오며, `tryFinishPlacement` 가 겁니다.
         * @param pTerrain 표면 지형입니다. nullptr 이면 오너 높이의 평면입니다.
         * @param pDirtyArea 있으면 앞 계산의 후보 판정을 이어 써 이 사각형 안만 다시 판정합니다.
         */
        void launchPlacement( const TerrainComponent* pTerrain, const AABB2D* pDirtyArea, bool bBackground );
        /** @brief 넘긴 배치가 다 됐으면 이번에 모두 셀에 겁니다(예산 없는 `continuePlacement`). 아직 계산 중이면 false 입니다. */
        FUNCTION( TestCallable )
        bool tryFinishPlacement();
        /**
         * @brief 넘긴 배치가 다 됐으면 새 셀을 시작한 @p budget 이 닳을 때까지 만들고, 다 만들었으면 한꺼번에 겁니다. 걸 것이 남았으면 false 이고 다음 프레임에 다시 부릅니다. 레지스트리를 바꾸므로 틱 밖에서만 부릅니다.
         * @details 다 만들기 전에는 지금 셀을 그대로 그린다 — 반쯤 갈린 풀밭이 보이지 않는다. 예산이 닳아도 부를 때마다 셀 하나는 나아간다.
         */
        bool continuePlacement( const FrameTimeBudget& budget );
        /** @brief 넘긴 배치를 아직 셀에 걸지 않았으면 true 입니다. */
        [[nodiscard]] bool isPlacementBuilding() const;
        /** @brief 배치 @p listLayer 의 셀 가운데 내용이 바뀐 것의 배치를 @p budget 까지 만듭니다(레지스트리에는 넣지 않는다). 다 만들었으면 true 입니다. */
        [[nodiscard]] bool prepareCells( const vector<PlacementLayer>& listLayer, const FrameTimeBudget& budget );
        /** @brief 레이어 @p layerIndex 의 메시 · 임포스터 머티리얼을 잡아 셀 만들기를 시작합니다(`prepareCells`). */
        void beginPrepareLayer( uint32 layerIndex );
        /** @brief 다 준비한 배치 @p listLayer(레이어 순서)를 셀에 겁니다 — 새 셀을 레지스트리에 넣고 없어진 셀은 놓습니다. */
        void applyPlacement( const vector<PlacementLayer>& listLayer );
        /**
         * @brief 셀 하나(@p listIndex 의 인스턴스들, 모두 레이어 메시 `key._meshIndex`)의 배치를 만듭니다 — 구간이 있으면 구간마다 하나다. 그리기 깃발 · 벤 자리 · 등록은 걸 때 한다(`applyPlacement`).
         *        바운드는 인스턴스 위치 상자에 메시 반지름 × 최대 크기를 더한 구입니다.
         */
        Cell makeCell( uint32 layerIndex, const CellKey& key, uint64 contentHash, const vector<PlacementInstance>& listInstance, const vector<uint32>& listIndex,
                       const shared_ptr<Mesh>& mesh, float32 meshRadius );
        /** @brief 레이어 @p layerIndex 의 셀 중 새 배치에 없는 것(`Cell::_bKeep`)을 놓습니다(배치의 소멸자가 레지스트리에서 뺀다). 다른 레이어의 셀은 그대로입니다. */
        void releaseLayerCells( uint32 layerIndex );
        /** @brief 셀 배치를 모두 레지스트리에서 빼고 놓습니다. */
        void releaseCells();
        /**
         * @brief 레이어 메시 로드를 다시 요청합니다(`MeshCache::request` — 이미 쥔 메시는 곧바로 `Ready`). 아직 읽는 중인 메시가 없으면 true 입니다.
         * @details 새 핸들을 다 받은 뒤 옛 핸들을 놓는다 — 먼저 놓으면 약한 참조 캐시의 메시가 사라져 다시 읽는다.
         */
        [[nodiscard]] bool requestLayerMeshes();
        /** @brief 메시 도착을 기다리는 동안 씬 프레임마다 불립니다(`PrimitiveRegistry::addAssetWaiter`). 다 왔으면 다시 짓고, 아직 기다리면 true 입니다. */
        static bool updateMeshLoadCompletion( Component& component, GameSeconds deltaTime );
        /**
         * @brief 구 @p center · @p radius 에 닿는 인스턴스를 벱니다(벨 수 있는 레이어만 — `FoliageLayer::_bAllowCut`). 게임 스레드, 틱 밖에서 부릅니다.
         * @details 벤 인스턴스는 숨긴다(인스턴스 배치의 항목 하나씩 — 배치를 다시 만들지 않는다). `_regrow` 뒤에 다시 자라고, 배치를 다시 계산해도(지형 편집) 벤 자리는 벤 채다.
         *          벤 자리는 상태 칸이라 상태 스냅샷(세이브 · 핫 리로드 · 스트리밍 셀)이 싣는다(`serializeState`). 언리얼 폴리지의 인스턴스 제거, 유니티 지형 디테일 맵 지우기 자리다.
         * @return 이번에 새로 벤 인스턴스 수입니다.
         */
        uint32 cut( const float3& center, float32 radius );
        /** @brief 뿌리 @p root · 키 @p height 인 식물이 구 @p center · @p radius 에 닿는지입니다 — 수평 거리와 키 구간으로 본다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isTouchedByCut( const float3& root, float32 height, const float3& center, float32 radius );

    private:
        PROPERTY( Category = "Foliage", DisplayName = "Layers" )
        vector<FoliageLayer> _listLayer{};
        PROPERTY( Category = "Foliage", DisplayName = "Region Size", Units = m, Tooltip = "Extent around the owner; zero covers the terrain below", Meta = "Shape=Box, ShapeAxes=Ground, ShapeScale=Half" )
        float2 _regionSize{ 0.0f, 0.0f };
        PROPERTY( Category = "Foliage", DisplayName = "Regrow Time", Min = 0.0, Tooltip = "Seconds until cut instances grow back; 0 leaves them cut", Units = s )
        Duration _regrow{};
        PROPERTY( Category = "Foliage", DisplayName = "Cell Size", Min = 4.0, Units = m, Tooltip = "Culling cell (one instance batch per mesh and cell)" )
        float32 _cellSize{ 32.0f };
        PROPERTY( Category = "Rendering", DisplayName = "Render Flags", Tooltip = "Shadow, main pass and capture visibility, render layers and lighting channels of every instance" )
        PrimitiveRenderFlags _renderFlags;

        PROPERTY( RuntimeState )
        vector<CutArea> _listCutArea{}; ///< 벤 자리들(상태 스냅샷이 싣는다)
        PROPERTY( NoSave )
        vector<Cell> _listCell;
        PROPERTY( NoSave )
        vector<LayerMaterials> _listLayerMaterial; ///< 레이어마다 하나다(바람 값을 레이어마다 싣는다).
        PROPERTY( NoSave )
        unique_ptr<PlacementBuild> _pPlacementBuild; ///< 배치 계산. 결과에 후보의 표면 판정이 남아 지형 편집 뒤 부분 계산이 이어 쓴다(지형 위일 때만)
        PROPERTY( NoSave )
        vector<string> _listBuiltLayerShape; ///< 지을 때의 레이어마다 배치에 닿는 칸들(직렬화한 글, `tryApplyLayerValues`)
        PROPERTY( NoSave )
        vector<vector<MeshHandle>> _listLayerMeshLoad; ///< 레이어마다 메시 로드(레이어의 `_listMesh` 순서, 내장 도형은 빈 핸들). 준비된 메시를 쥐어 다음 짓기가 다시 읽지 않는다
        PROPERTY( NoSave )
        AABB2D             _builtRegion;        ///< 배치를 계산한 영역 — 바뀌면 후보 판정을 버린다
        PrimitiveRegistry* _pPrimitiveRegistry; ///< 등록된 매니저의 레지스트리다(구조 링크라 생포인터를 쓴다).
        PROPERTY( NoSave )
        uint32 _terrainStabilityFrames; ///< 지형 세대가 마지막으로 바뀐 뒤 지난 프레임 수 — 칠하는 동안 다시 계산하지 않는다
        PROPERTY( NoSave )
        uint32 _instanceCount; ///< 만든 인스턴스 수(모든 레이어)
        PROPERTY( NoSave, ReadOnly, Watch = "Foliage.CutCount", Tooltip = "Instances of the first foliage component hidden by cuts now" )
        uint32 _cutInstanceCount{ 0 }; ///< 지금 베여 숨은 인스턴스 수
        PROPERTY( NoSave )
        uint32 _lastRebuiltBatchCount; ///< 마지막 배치 계산이 새로 만든 인스턴스 배치 수(로그)
        PROPERTY( NoSave )
        uint32 _builtTerrainGeneration; ///< 배치를 계산할 때 지형의 높이장 세대(`TerrainComponent::getHeightfieldGeneration`)
        PROPERTY( NoSave )
        uint32 _builtSplatRevision; ///< 배치를 계산할 때 지형의 스플랫 세대(`TerrainComponent::getSplatRevision`)
        PROPERTY( NoSave )
        uint32 _seenTerrainGeneration; ///< 지난 틱에 본 높이장 세대
        PROPERTY( NoSave )
        uint32 _seenSplatRevision; ///< 지난 틱에 본 스플랫 세대
        PROPERTY( NoSave )
        uint8 _bBuiltOnTerrain : 1; ///< 마지막 계산이 지형 위였다(아니면 시작 때 지형을 다시 찾는다)
        PROPERTY( NoSave )
        uint8                  _bWaitingForMeshes : 1; ///< 레이어 메시가 와야 짓는다(`rebuildFoliage`)
        [[maybe_unused]] uint8 _reserved          : 6;
    };
} // namespace sw
