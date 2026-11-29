/**
 * @file TerrainComponent.h
 * @brief 높이장 지형입니다. 청크 LOD 메시, 스플랫 레이어 머티리얼, 구멍, CPU 높이와 노멀 질의를 제공합니다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Environment/EnvironmentMaterial.h"
#include "Engine/Environment/EnvironmentUtil.h"
#include "Engine/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Environment/Terrain/TerrainLayerRule.h"
#include "Engine/Environment/Terrain/TerrainMeshBuilder.h"
#include "Engine/Object/GameObject/Registry/PrimitiveComponent.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    struct LayerWeightsAsset;
    class Material;
    class Texture2D;
    struct HeightfieldAsset;
    class GameObjectManager;
    class Mesh;
    class MeshInstanceBatch;
    class PrimitiveRegistry;
    class ValidationContext;

    /**
     * @brief 지형 레이어 하나(풀, 흙, 진흙, 바위, 모래, 눈 등)입니다. 스플랫 맵의 한 채널이며 최대 여덟입니다.
     * @details 언리얼 랜드스케이프 레이어(Layer Info + 레이어 블렌드 노드의 한 줄)와 같은 자리다. 표면 값(색 · 거칠기 · 다공성 · 늘 젖음 · 반짝이)과 자동 규칙(`_rule`)을
     *          데이터로 두고 셰이더(`terrain.hlsl`)는 하나다 — 레이어를 더해도 셰이더 · 순열이 늘지 않는다.
     */
    REFLECT()
    struct SW_API TerrainLayer
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY( Tooltip = "Linear RGB tint; alpha is unused" )
        float4 _color{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "How strongly the detail texture channel modulates the tint" )
        float32 _detailStrength{ 0.5f };
        PROPERTY( Tooltip = "Project the detail texture from three axes (cliffs do not stretch)" )
        bool _bTriplanar{ false };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Surface roughness of this layer (wet mud 0.5, grass 0.9, dry dirt 1)" )
        float32 _roughness{ 1.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "How much rain darkens this layer (soil 1, rock 0.3, ice 0)" )
        float32 _porosity{ 1.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Wetness this layer always has regardless of weather; puddles form on flat wet ground (mud 0.8)" )
        float32 _wetness{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Fraction of tiny mirror cells that glint in the sun (snow, ice, mica sand)" )
        float32 _sparkle{ 0.0f };
        PROPERTY( Tooltip = "Auto rule: slope and height band that override the painted weights toward this layer (strength 0 = off)" )
        TerrainLayerRule _rule{};
        /**
         * @brief 이 레이어가 뜻하는 물리 재질 이름입니다(언리얼 랜드스케이프 레이어의 Physical Material). 표면 질의(`SurfaceSample`)가 가장 무거운 레이어의 이 이름으로
         *        표면 종류(발소리 · 이동 계수 · 발자국)를 고른다. 비면 지형 콜라이더의 재질이 그대로 표면이다 — 레이어가 뜻을 적지 않았다는 선언이다.
         */
        PROPERTY( Tooltip = "Physics material this layer stands for (footsteps, footprints, move scale). Empty: the terrain collider's material" )
        hashed_string _physicsMaterial{};
    };
} // namespace sw

namespace sw
{
    /** @brief 높이 레이어가 아래 높이에 섞이는 방식입니다. */
    enum class TerrainHeightBlend : uint8
    {
        Replace, ///< 마스크만큼 레이어 높이로 덮는다(길 깎기 · 평탄화)
        Add,     ///< 마스크만큼 레이어 높이를 더한다(둔덕 · 도랑)
    };

    /**
     * @brief 비파괴 높이 레이어 하나입니다. 원본 높이(에셋 + 브러시 편집) 위에 순서대로 덮이고, 합친 높이는 파생 값입니다.
     * @details 언리얼 Landscape Edit Layers(비파괴 Landscape Spline 레이어)와 같은 자리다. 레이어 값은 낸 쪽(`SplineRoadComponent` 같은 정의 컴포넌트)이
     *          자기 저장된 정의(스플라인 · 단면)에서 다시 짓는다. 지형은 원본만 저장하므로 저장 · 다시 열기 · 정의 이동에서 원래 땅이 남는다.
     */
    struct SW_API TerrainHeightLayer
    {
        const void*        _pSource{ nullptr }; ///< 레이어를 낸 쪽입니다. 레이어는 저장하지 않는 일시 값이라 주소가 열쇠다
        int32              _order{ 0 };         ///< 작은 것부터 덮는다(같으면 넣은 순서)
        TerrainHeightBlend _blend{ TerrainHeightBlend::Replace };
        vector<float32>    _listHeight; ///< 샘플마다 레이어 높이(월드 m, 높이장과 같은 N × N 배치)
        vector<float32>    _listWeight; ///< 샘플마다 마스크(0..1, 같은 배치)
        TerrainSampleRect  _rect{};     ///< 마스크가 0 이 아닌 샘플을 덮는 사각형. 밖은 읽지 않는다

        /** @brief @p inoutListHeight(같은 배치)의 @p rect 와 이 레이어 사각형이 겹치는 샘플에 이 레이어를 덮습니다. 크기가 맞지 않으면 아무것도 하지 않습니다. */
        void applyTo( vector<float32>& inoutListHeight, uint32 resolution, const TerrainSampleRect& rect ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class TerrainComponent
     * @brief 높이장(`.heightfield`)을 청크로 나눠 거리 LOD 메시로 그리고, 스플랫 맵 둘(RGBA 한 장에 레이어 넷 - 레이어 0..7 가중치)로 레이어를 칠합니다.
     * @details 지형은 오너의 월드 위치에서 x 와 z 방향으로 `_size` 만큼 펼쳐진다(회전과 크기는 보지 않는다). 청크마다 `MeshInstanceBatch`
     *          하나(항목 하나)를 프리미티브 레지스트리에 넣어, 메시 컴포넌트와 같은 경로(GPUScene, GPU 컬링)로 그린다. 청크를 오브젝트로
     *          만들지 않으므로 씬에 저장되지 않고 계층 창에도 보이지 않는다. 틱마다 카메라 거리로 청크 LOD 를 고르고, LOD 나 이웃 LOD 가 바뀐
     *          청크만 메시를 다시 만들어 배치에 교체한다(`MeshInstanceBatch::setMesh`). 이웃이 더 거친 변은 정점을 접어 틈이 없다(`TerrainMeshBuilder`).
     *
     *          레이어 가중치 맵(`_layerWeightsPath`, `.layerweights` 데이터 에셋 — `LayerWeightsAsset`)은 클라이언트와 전용 서버가 같은 파일을 CPU 로 읽는다.
     *          텍스처가 아니므로 서버 패키지에 남아 서버의 레이어 질의(발소리 · 표면 재질 · 이동 속도)도 정확하다. 그리는 쪽의 GPU 텍스처는 읽은 바이트로
     *          지형마다 둘(평면마다 하나) 만든다(`getCPUSplatPath`). `computeLayerWeightsAt` 이 셰이더와 같은 값을 주므로 배치 규칙의 레이어 필터와 밀도 맵에 쓸 수 있다.
     *          레이어 색, 디테일, 3 축 투영은 `_listLayer` 가 머티리얼 인스턴스에 싣는다.
     *
     *          스레드: 질의(`findHeightAt` 등)는 읽기만 하므로 병렬 틱과 배치 계산이 동시에 호출해도 된다. 다시 읽기(`reloadTerrain`)는 틱 밖에서만 호출한다.
     */
    REFLECT( Category = "Environment", DisplayName = "Terrain", Tooltip = "Heightfield terrain with LOD chunks and splat-painted layers", Meta = "Icon=Heightfield, IconColor=Environment" )
    class SW_API TerrainComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TerrainComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        /** @brief 레이어 수의 상한(스플랫 RGBA 둘)입니다. `SurfaceLayerWeights::kLayerCount` 가 정본이다. */
        static constexpr uint32 kMaxLayerCount = SurfaceLayerWeights::kLayerCount;

        TerrainComponent();
        ~TerrainComponent() override;

        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        void onPostLoad() override;
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 셀 나누기가 묻는 이 컴포넌트가 덮는 월드 상자입니다 — 피벗 셀이 아니라 덮는 자리가 로딩 반경에 들면 올라 있다. */
        bool computeStreamingBounds( AABB& outBox ) const override;
        /** @brief 소유 오브젝트를 켜고 끄면 청크 배치를 더티로 표시합니다. 빌더가 다시 확인합니다. */
        void onOwnerActiveInHierarchyChanged() override;
        void onTick( TickContext& context ) override;
        /** @brief 오너가 움직였다고 표시만 합니다(여러 스레드에서 불린다). 다음 틱이 틱 뒤로 다시 읽기를 미룹니다. */
        void onWorldTransformUpdated() override;
        /** @brief 높이장과 청크를 그 자리에서 옮깁니다 — 높이장 에셋을 다시 읽지 않는다. */
        void onWorldOriginShifted( const float3& delta ) override;

        /**
         * @brief 높이장과 스플랫을 다시 읽고 청크를 다시 만듭니다. 등록 전이면 데이터만 읽습니다.
         * @details 디스크 값으로 돌아간다 — 저장하지 않은 높이 · 스플랫 편집은 버린다. 트랜스폼 · 프로퍼티가 바뀌어 다시 읽을 때는 편집을 넘기는
         *          `reloadTerrainKeepingEdits` 를 쓴다.
         * @return 높이장과(정했으면) 레이어 가중치를 읽었으면 true 를 반환합니다(경로가 비었거나 읽지 못하면 false 이며, 그리지 않습니다).
         */
        [[nodiscard]] bool reloadTerrain();
        /**
         * @brief 카메라 위치 @p viewPosition 으로 청크 LOD 를 고르고, 바뀐 청크의 메시를 바꿉니다. 틱이 부르고 테스트가 직접 부릅니다.
         * @details 청크마다 최근 메시 몇 벌(`kChunkMeshCacheCount`)을 (LOD, 유효 이웃 LOD) 열쇠로 들고 있어, 돌아온 LOD 는 CPU 로 다시 만들지 않고 꺼내 쓴다(감사 RN-7 —
         *          고리 근처 왕복 · 카메라 컷 되돌림이 공짜다). 높이 · 구멍을 쓴 청크는 들고 있던 메시를 버린다.
         * @return 메시를 바꾼 청크 수입니다(들고 있던 메시를 꺼낸 것 포함). 새로 만든 수는 `getChunkMeshBuildCount` 가 센다.
         */
        uint32 updateLODs( const float3& viewPosition );
        /**
         * @brief 높이 쓰기로 낡은 청크 메시를 앞에서부터 최대 @p maxCount 개 다시 만듭니다. 틱이 프레임마다 부르고(쓰기도 한 번 부른다) 테스트가 직접 부릅니다.
         * @return 다시 만든 청크 수입니다. 남은 것은 `getStaleChunkCount` 입니다.
         */
        uint32 rebuildStaleChunkMeshes( uint32 maxCount );
        /** @brief 낡은 청크 메시를 엔진 설정(`EngineConfig::_terrain`)의 프레임 한도만큼 다시 만듭니다. 설정 없는 씬이면 오류를 남기고 그대로 둡니다. */
        void rebuildStaleChunkMeshes();
        /** @brief 높이를 썼지만 메시를 아직 다시 만들지 않은 청크 수입니다. */
        uint32 getStaleChunkCount() const { return static_cast<uint32>( _listStaleChunk.size() ); }

        /** @brief 월드 (x, z) 의 지형 높이를 구합니다. 지형 밖이거나 구멍이면 false 를 반환합니다. */
        [[nodiscard]] bool findHeightAt( float32 worldX, float32 worldZ, float32& outHeight ) const { return _heightfield.findHeightAt( worldX, worldZ, outHeight ); }
        /** @brief 월드 (x, z) 의 지형 노멀입니다. 지형 밖이면 false 입니다. */
        [[nodiscard]] bool findNormalAt( float32 worldX, float32 worldZ, float3& outNormal ) const { return _heightfield.findNormalAt( worldX, worldZ, outNormal ); }
        /** @brief 월드 (x, z) 가 구멍이면 true 입니다. */
        bool isHoleAt( float32 worldX, float32 worldZ ) const { return _heightfield.isHoleAt( worldX, worldZ ); }
        /** @brief 월드 (x, z) 의 레이어 가중치(합 1)를 반환합니다. */
        SurfaceLayerWeights computeLayerWeightsAt( float32 worldX, float32 worldZ ) const { return _heightfield.computeLayerWeightsAt( worldX, worldZ ); }
        /** @brief CPU 높이장을 반환합니다(물리 충돌 `TerrainColliderComponent` 와 배치 표면이 읽습니다). */
        const TerrainHeightfield& getHeightfield() const { return _heightfield; }
        /** @brief 높이 범위의 아래 끝(m)입니다. 높이장 파일은 이 범위로 양자화한다(`TerrainHeightfield::makeHeightfieldAsset`). */
        float32 getHeightMin() const { return _heightMin; }
        /** @brief 높이 범위의 위 끝(m)입니다. */
        float32 getHeightMax() const { return _heightMax; }
        /** @brief 높이장을 다시 읽거나 높이를 쓸 때마다(`reloadTerrain`, `writeHeights`) 오르는 세대입니다. 높이장에서 만든 것(물리 바디)이 낡았는지 비교합니다. */
        uint32 getHeightfieldGeneration() const { return _heightfieldGeneration; }
        /**
         * @brief 청크마다(`getChunkLayout` 순서, z 가 바깥) 그 청크의 높이를 마지막으로 바꾼 세대(`getHeightfieldGeneration` 의 그때 값)입니다.
         * @details `writeHeights` 는 바뀐 샘플을 쓰는 청크만 올리고 `reloadTerrain` 은 모두 올린다. 물리 바디처럼 청크 단위로 만든 것이 낡은 청크만 다시 만든다.
         */
        const vector<uint32>& getChunkGenerations() const { return _listChunkGeneration; }
        /**
         * @brief 높이 샘플 전부(`getHeightfield().getHeightSamples()` 를 복사해 고친 사본)에서 @p rect 의 샘플을 반영합니다(월드 높이, m).
         * @details 바뀐 샘플이 닿는 청크(노멀이 이웃 샘플을 읽으므로 한 샘플 바깥까지)의 바운드를 고치고 메시는 앞의 넷까지 지금, 나머지는 다음 틱들에 나눠 다시 만들고, `getHeightfieldGeneration` 과 바뀐 샘플을 쓰는
         *          청크의 `getChunkGenerations` 를 올려 그 청크의 물리 바디만 다시 만들어지게 한다. 되돌리기는 편집 전에 복사해 둔 사본과 같은 @p rect 로 이 함수를 다시 부르면 된다.
         *          틱 밖에서만 부른다(`reloadTerrain` 과 같다 — 락이 없다). 메시를 다시 만드는 것이라 스트로크마다가 아니라 프레임에 한 번 부른다.
         *          이 지형을 읽어 만든 배치 결과(식생 등)는 다시 계산하지 않는다. 속성 변경 · 오너 이동의 다시 읽기는 쓴 값을 넘기고(`reloadTerrainKeepingEdits`),
         *          `reloadTerrain` 을 직접 부르면 에셋 값으로 돌아간다.
         * @return 반영했으면 true 입니다(지형이 없거나 크기 · 범위가 틀리면 false 이고 아무것도 바꾸지 않습니다).
         */
        [[nodiscard]] bool writeHeights( const vector<float32>& listHeight, const TerrainSampleRect& rect );
        /**
         * @brief 원본 높이(N × N, 에셋 + `writeHeights` 편집)입니다. 높이 레이어가 없으면 `getHeightfield().getHeightSamples()` 와 같습니다.
         * @details 브러시 · 상태 · 저장은 이 값을 고친다(`writeHeights` 의 입력은 원본이다). 그려진 땅 · 충돌 · 질의는 레이어를 덮은 높이장을 읽는다.
         *          원본 사본은 레이어가 있는 동안만 둔다(개발 구성). 레이어가 없으면 높이장이 곧 원본이라 배포 지형은 높이를 두 벌 들지 않는다.
         */
        const vector<float32>& getBaseHeights() const { return _listHeightLayer.empty() ? _heightfield.getHeightSamples() : _listBaseHeight; }
        /** @brief 원본 높이로 높이장 에셋 값을 만듭니다(에디터 저장. 레이어가 덮은 높이는 싣지 않는다). 개발 구성에만 정의된다(`Terrain/Dev/TerrainComponentHeightLayers.cpp`). */
        void makeBaseHeightfieldAsset( HeightfieldAsset& outData ) const;
        /**
         * @brief 높이 레이어를 넣거나(같은 `_pSource` 면 바꾼다) 높이장을 다시 합칩니다. 옛 사각형과 새 사각형을 합친 자리만 다시 합치고 그 청크만 낡힌다.
         * @details 레이어 스택(이 함수 · `removeHeightLayer` · `removeHeightLayerExcept`)은 개발 구성에만 정의된다(`Terrain/Dev/TerrainComponentHeightLayers.cpp`). 레이어를 내는 쪽이 개발 전용 미리보기라
         *          배포에서 부르면 링크되지 않는다.
         * @return 지형이 없거나 레이어 크기가 높이장과 맞지 않으면 오류를 남기고 false 이며 아무것도 바꾸지 않습니다. 틱 밖에서만 부른다.
         */
        [[nodiscard]] bool setHeightLayer( TerrainHeightLayer layer );
        /** @brief @p pSource 의 레이어를 빼고 그 자리를 다시 합칩니다. 없으면 false 입니다. 틱 밖에서만 부른다(개발 구성만). */
        bool removeHeightLayer( const void* pSource );
        /** @brief 높이 레이어들입니다(덮는 순서). */
        const vector<TerrainHeightLayer>& getHeightLayers() const { return _listHeightLayer; }
        /**
         * @brief 레이어 가중치 전부(`getHeightfield().readSplatWeights` 로 읽어 고친 사본)에서 @p rect(스플랫 텍셀 좌표)를 CPU 스플랫에 반영하고 `getSplatRevision` 을 올립니다.
         * @details 텍스처는 읽을 때 지형마다 하나 만든 CPU 텍스처(`getCPUSplatPath`, `TextureCache::createCPUTexture`)라 같은 에셋을 쓰는 다른 지형은 칠해지지 않고,
         *          디바이스를 다시 만들어도 칠한 값이 남는다(언리얼 랜드스케이프 가중치 맵처럼 지형마다 자기 텍스처를 둔다). @p rect 만 한 번에 맡긴다
         *          (`TextureCache::requestRegionUpdate` — 렌더 스레드가 다음 프레임 기록 전에 올린다). 디스크 에셋은 `saveSplat` 전까지 그대로이고
         *          `reloadTerrain` 은 디스크 값으로 돌아간다. 틱 밖에서만 부른다.
         */
        [[nodiscard]] bool writeLayerWeights( const vector<SurfaceLayerWeights>& listWeight, const TerrainSampleRect& rect );
        /**
         * @brief 구멍 마스크 전부(`getHeightfield().readHoleCells` 로 읽어 고친 사본)에서 @p cellRect(셀 좌표)를 반영합니다.
         * @details 구멍은 렌더 메시(`TerrainMeshBuilder`) · 충돌(`TerrainColliderComponent`) · 내비(`TerrainNavGeometry`) · 높이 질의가 모두 같은 마스크로 건너뛴다.
         *          그래서 바뀐 셀이 든 청크의 메시를 다시 만들고 그 청크의 `getChunkGenerations` 를 올리며(물리 바디), 그 자리의 내비 타일을 무효로 한다. 틱 밖에서만 부른다.
         * @return 반영했으면 true 입니다(지형이 없거나 크기 · 범위가 틀리면 false 이고 아무것도 바꾸지 않습니다).
         */
        [[nodiscard]] bool writeHoles( const vector<uint8>& listHole, const TerrainSampleRect& cellRect );
        /**
         * @brief 높이장을 해상도 @p resolution 의 값으로 통째로 바꿉니다(높이 @p resolution², 구멍 (@p resolution − 1)² 또는 빈 것). 넓이 · 스플랫 · 머티리얼은 그대로다.
         * @details 청크 배치를 새로 세우고(청크 칸 `_chunkCells` 가 해상도 − 1 을 나눠야 한다) 모든 청크의 세대를 올린다(물리 바디는 청크 수가 바뀌어 모두 다시 만든다).
         *          높이 · 구멍은 쓴 편집으로 쳐서 `writeState` 가 새 해상도째 싣는다. 크기 바꾸기 · 그 되돌리기 · 다른 해상도 상태 복원하기가 이 한 길을 쓴다. 틱 밖에서만 부른다.
         * @return 바꿨으면 true 입니다. 지형이 없거나 크기가 맞지 않거나 청크 칸이 나누지 못하면 알리고 false 이며 아무것도 바꾸지 않습니다.
         */
        [[nodiscard]] bool replaceHeightfield( uint32 resolution, const vector<float32>& listHeight, const vector<uint8>& listHole );
        /**
         * @brief 지금 높이 · 구멍을 해상도 @p resolution 으로 다시 표본화해 `replaceHeightfield` 로 바꿉니다(`TerrainHeightfield::resampleHeights` · `resampleHoles`).
         * @return 바꿨으면 true 입니다. 같은 해상도면 아무것도 하지 않고 false 입니다.
         */
        [[nodiscard]] bool resampleHeightfield( uint32 resolution );
        /** @brief 해상도 @p resolution 이 이 지형의 청크 칸(`_chunkCells`)으로 나뉘는지 봅니다(`replaceHeightfield` 가 받는 해상도). */
        bool isResolutionUsable( uint32 resolution ) const;
        /** @brief `writeLayerWeights` 마다 오르는 세대입니다(`reloadTerrain` 은 0 으로 돌립니다). 가중치로 만든 것(레이어 필터 배치)이 낡았는지 비교합니다. */
        uint32 getSplatRevision() const { return _splatRevision; }
        /**
         * @brief 높이장 세대 @p sinceGeneration 뒤에 높이를 썼거나 스플랫 세대 @p sinceSplatRevision 뒤에 가중치를 쓴 청크를 모두 덮는 월드 평면 사각형(x, z)입니다.
         * @details 청크 단위로 잡고 둘레로 두 칸 더 넓힌다(노멀 중앙 차분과 쌍선형 보간이 이웃 샘플 · 텍셀을 읽는다). 이 사각형 밖의 높이 · 노멀 · 레이어 가중치 질의 값은
         *          그 세대들 뒤로 그대로다. `reloadTerrain` 은 모든 청크의 높이 세대를 올리고 스플랫 세대를 0 으로 돌린다 — 스플랫 세대가 줄었으면 쓰는 쪽이 통째로 다시 계산한다.
         * @return 그 뒤에 바뀐 청크가 있으면 true 입니다.
         */
        [[nodiscard]] bool findEditedArea( uint32 sinceGeneration, uint32 sinceSplatRevision, float2& outMin, float2& outMax ) const;
        /** @brief 이 지형이 그리는 자기 스플랫 텍스처 평면 @p plane (0 = 레이어 0..3, 1 = 4..7, `SurfaceLayerWeights::kPlaneCount` 미만)의 캐시 경로(`cpu/terrain/...`)입니다. 가중치가 없거나 엔진 서비스가 없으면(CPU 테스트) 비어 있습니다. */
        const string& getCPUSplatPath( uint32 plane ) const { return _arrCPUSplatPath[plane]; }

        /**
         * @brief 상태 스냅샷 계약(`ComponentStateCodec`) — 마지막 `reloadTerrain` 뒤에 쓴 높이 · 구멍 · 스플랫을 씁니다(`writeState`). 쓴 것이 없으면 버전과 빈 표시만 씁니다.
         * @details 모듈 리로드와 백엔드 교체는 씬을 속성으로 복원하고 `onPostLoad` 가 디스크 에셋을 다시 읽으므로, 저장하지 않은 편집은 여기로만 넘어간다.
         *          상태가 아니라 저장하지 않은 편집 버퍼라 사본에 읽지 않는다(`SW_DECLARE_STATE_IO_IN_PLACE`) — 읽기는 다시 읽은 지형에 편집 API(`writeHeights` ·
         *          `replaceHeightfield` · `writeHoles` · `writeLayerWeights`)로 되돌려 쓰고, 맞지 않는 묶음은 알리고 거기서 멈춘다(앞 묶음은 쓴 채, 나머지는 디스크 값).
         */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 마지막 `reloadTerrain` 뒤에 높이나 스플랫을 썼으면 true 입니다(`writeState` 가 싣는 것이 있다). 저장해도 다시 읽기 전까지는 true 로 남는다. */
        bool hasWrittenEdits() const { return _bHeightsWritten || _bHolesWritten || _splatRevision > 0; }

        /** @brief 청크 배치입니다. */
        const TerrainChunkLayout& getChunkLayout() const { return _layout; }
        /** @brief 청크 (x, z) 의 지금 LOD 입니다. 범위 밖이면 0 입니다. */
        uint32 getChunkLOD( uint32 chunkX, uint32 chunkZ ) const;
        /** @brief 지금까지 CPU 로 새로 만든 청크 메시 수입니다(들고 있던 메시를 꺼낸 것은 세지 않는다 — 테스트 · 측정). */
        const DevCounter& getChunkMeshBuildCount() const { return _chunkMeshBuildCount; }

        /**
         * @brief @p manager 의 지형 가운데 월드 (x, z) 를 덮는 첫 지형입니다. 없으면 nullptr 입니다.
         * @details 포인터는 이 호출 안에서만 씁니다(빌린 것). 병렬 틱 안에서 불러도 됩니다(읽기만 합니다).
         */
        static TerrainComponent* findTerrainAt( const GameObjectManager& manager, float32 worldX, float32 worldZ );
        /**
         * @brief @p manager 의 지형 가운데 @p pKeep 이 아닌 모든 지형에서 @p pSource 의 높이 레이어를 뺍니다. 뺀 지형 수를 돌려줍니다. 틱 밖에서만 부른다.
         * @details 레이어를 낸 쪽이 넣은 지형 포인터를 들고 있지 않게 한다 — 지형이 먼저 사라져도 레지스트리를 돌아 살아 있는 지형만 본다.
         */
        static uint32 removeHeightLayerExcept( const GameObjectManager& manager, const void* pSource, const TerrainComponent* pKeep );

        const string& getHeightfieldPath() const { return _heightfieldPath.path(); }
        const string& getLayerWeightsPath() const { return _layerWeightsPath.path(); }
        void          setHeightfieldPath( string_view path ) { _heightfieldPath = path; }
        void          setLayerWeightsPath( string_view path ) { _layerWeightsPath = path; }
        void          setDetailTexturePath( string_view path ) { _detailTexturePath = path; }
        void          setMaterialPath( string_view path ) { _materialPath = path; }
        void          setSize( const float2& size ) { _size = size; }
        void          setHeightRange( float32 heightMin, float32 heightMax );
        void          setChunkCells( uint32 chunkCells ) { _chunkCells = chunkCells; }
        void          setLODDistance( float32 lodDistance ) { _lodDistance = lodDistance; }
        /** @brief 지오모프(LOD 교체 때의 튐을 정점 셰이더가 거친 LOD 높이로 섞어 없앤다 - E4)를 켜고 끕니다. 켜면 지오모프 머티리얼을 쓰고 정점이 섞기 값을 담습니다. 읽기 전(`reloadTerrain`)에 정합니다. */
        void setGeomorph( bool bGeomorph ) { _bGeomorph = bGeomorph ? SW_TRUE : SW_FALSE; }
        bool isGeomorph() const { return _bGeomorph == SW_TRUE; }
        void setLayers( const vector<TerrainLayer>& listLayer ) { _listLayer = listLayer; }
        /** @brief 레이어들입니다(스플랫 채널 순서). */
        const vector<TerrainLayer>& getLayers() const { return _listLayer; }

    private:
        friend struct TerrainComponentTestAccess; ///< 테스트만 안을 본다 — 배포 공개 API 에 진단 조회를 두지 않는다
        /**
         * @brief 청크 하나가 들고 있는 최근 메시 수입니다. 고리 하나를 사이에 둔 왕복(LOD l ↔ l+1)과 이웃 이음매 한 번 바뀜을 덮는다.
         * @details 상용 엔진(언리얼 랜드스케이프)은 청크 정점 한 벌에 (LOD, 이웃) 공유 인덱스를 쓴다 — 여기서는 메시 구간이 인덱스 버퍼를 나누지 못하고 구멍 · 지오모프 값이
         *          청크 · LOD 마다 달라 만든 메시를 들고 있는 쪽을 골랐다. 메모리는 청크마다 이 수만큼(대개 거친 LOD 라 작다).
         */
        static constexpr uint32 kChunkMeshCacheCount = 4;

        /** @brief 청크가 들고 있는 메시 한 벌입니다. 열쇠는 LOD 와 유효 이웃 LOD(`max( 이웃, 자기 )`)를 묶은 값입니다. */
        struct ChunkMeshCacheEntry
        {
            shared_ptr<Mesh> _mesh;
            uint32           _key{ 0 };
            uint32           _vertexCount{ 0 };
        };

        /** @brief 청크 하나입니다. 배치 하나와 현재 메시의 LOD, 이웃 LOD 를 담습니다. */
        struct Chunk
        {
            unique_ptr<MeshInstanceBatch> _batch;
            uint32                        _lod{ 0 };
            uint32                        _arrNeighborLOD[static_cast<uint32>( TerrainChunkSide::Count )]{};
            uint32                        _vertexCount{ 0 };
            bool                          _bMeshStale{ false };                   ///< 높이를 썼고 메시는 아직이다(`_listStaleChunk` 에 있다)
            ChunkMeshCacheEntry           _arrCachedMesh[kChunkMeshCacheCount]{}; ///< 최근에 쓴 것이 앞이다. 높이 · 구멍을 쓰면 비운다
        };

        /**
         * @brief 지형은 월드 자리만 쓴다 — 회전이나 배율이 걸려 있으면 경고합니다(편집 UI 가 그 제약을 알린다). 높이 · 충돌 · 레이어 질의 · 표면 질의가 모두 축 정렬을 가정한다.
         * @details 언리얼 랜드스케이프는 회전을 받지만 이 지형은 받지 않는다 — 조용히 무시하면 보이는 자리와 충돌이 어긋난 것처럼 보인다.
         */
        void validatePlacement( ValidationContext& context ) const;
        /** @brief 청크 배치 모두를 더티로 표시합니다. 활성 상태가 바뀌었을 때 호출합니다. */
        void markChunksDirty();
        /** @brief 청크 배치를 레지스트리에서 빼고 놓습니다. */
        void releaseChunks();
        /**
         * @brief 다시 읽되, 같은 높이장 경로면 저장하지 않은 높이 · 스플랫 편집을 `writeState` 로 들고 건너 되돌려 씁니다. 경로가 바뀌었으면 버립니다.
         * @details 트랜스폼 · 프로퍼티 변경이 부른다 — 지형을 옮기거나 플레이를 시작하는 것이 칠한 것을 버리지 않는다(언리얼 랜드스케이프와 같다).
         */
        [[nodiscard]] bool reloadTerrainKeepingEdits();
        /**
         * @brief 높이 · 구멍 쓰기 뒤의 공통 처리입니다. @p generationChunks 의 청크 세대를 올리고, @p meshChunks 의 바운드와 메시를 다시 세우며, @p sampleRect 자리의 내비 타일을 무효로 합니다.
         * @details 쓰기 하나가 부르는 한 길이라 높이와 구멍이 충돌 · 메시 · 내비 중 하나를 빠뜨리지 않는다.
         */
        void markChunksEdited( const TerrainSampleRect& generationChunks, const TerrainSampleRect& meshChunks, const TerrainSampleRect& sampleRect );
        /** @brief 합친 높이 @p listComposed 의 @p rect 를 높이장에 쓰고 청크를 낡힙니다(`writeHeights` · `setHeightLayer` 의 공통 길). */
        [[nodiscard]] bool writeComposedHeights( const vector<float32>& listComposed, const TerrainSampleRect& rect );
        /** @brief 원본 @p listBase 의 @p rect 에 레이어를 순서대로 덮은 높이를 `_listComposedHeight` 에 담아 돌려줍니다(사각형 밖은 원본 그대로). 개발 구성에만 정의된다. */
        const vector<float32>& composeHeights( const vector<float32>& listBase, const TerrainSampleRect& rect );
        /** @brief 레이어가 있으면 합친 높이(`composeHeights`), 없으면(배포는 늘) @p listBase 그대로입니다. 런타임이 합치기를 부르는 한 곳이다. */
        const vector<float32>& applyHeightLayers( const vector<float32>& listBase, const TerrainSampleRect& rect );
        /** @brief 높이장 전체를 원본 + 레이어로 다시 씁니다(청크를 만들기 전 — 다시 읽기 · 해상도 바꾸기). 레이어가 없으면 아무것도 하지 않습니다. */
        void composeAllBeforeChunks();
        /** @brief 샘플 사각형 @p sampleRect 를 덮는 내비 타일을 무효로 합니다(매니저가 없으면 아무것도 하지 않는다). */
        void invalidateNavigation( const TerrainSampleRect& sampleRect );
        /** @brief 지금 LOD 로 청크 배치를 모두 만들어 등록합니다. */
        void createChunks();
        /**
         * @brief 청크들의 메시를 각자의 현재 LOD 와 이웃 LOD 로 다시 만들어 배치에 적용합니다.
         * @details 정점 만들기(높이장 읽기만)는 워커가 청크마다 나눠 돌고, 메시 생성과 배치 교체는 이 스레드가 한다. LOD 고리를 넘는 프레임은
         *          청크 여럿이 한꺼번에 바뀌므로 최악 프레임이 청크 하나의 비용에 가까워진다. 이음매는 그 프레임 안에서 모두 맞춘다(나눠 미루지 않는다 — 틈이 보인다).
         */
        void rebuildChunkMeshes( const vector<uint32>& listChunkIndex );
        /** @brief 청크 (x, z) 의 이웃 LOD 를 `TerrainChunkSide` 순서로 채웁니다(가장자리는 자기 LOD 를 넣습니다). */
        void fillNeighborLODs( uint32 chunkX, uint32 chunkZ, const vector<uint32>& listLOD, uint32 ( &outArrLOD )[4] ) const;
        /** @brief 머티리얼을 만들고 인스턴스에 레이어와 텍스처 값을 싣습니다. 엔진 서비스가 없으면(CPU 테스트) 건너뜁니다. */
        void acquireMaterial();
        /** @brief 레이어 자동 규칙(`TerrainLayer::_rule`)을 레이어 순서로 높이장에 넘깁니다 — CPU 질의가 셰이더와 같은 규칙을 본다. */
        void applyLayerRules();
        /**
         * @brief 가중치 에셋(`.layerweights`)을 읽어 높이장에 주고, 엔진 서비스가 있으면 그 바이트로 자기 스플랫 텍스처를 만듭니다.
         * @return 경로가 비었거나 읽었으면 true 입니다. 정한 가중치를 읽지 못하면 오류를 남기고 false 입니다 — 레이어 0 으로 두지 않는다.
         */
        [[nodiscard]] bool loadSplatWeights();
        /** @brief 스플랫 텍셀 사각형 @p texelRect 의 가중치를 읽는 청크(쌍선형이 이웃 텍셀을 읽으므로 한 텍셀 바깥까지)에 지금 스플랫 세대를 적습니다. */
        void markSplatChunks( const TerrainSampleRect& texelRect );
        /** @brief 자기 스플랫 텍스처 둘(`_arrCPUSplatPath`)을 캐시에 돌려줍니다. 없으면 아무것도 하지 않습니다. */
        void releaseCPUSplat();
        /** @brief `serializeState` 의 높이 묶음입니다. 읽을 때 맞지 않으면 알리고 아카이브를 실패로 남겨 false 입니다(뒤 묶음을 읽지 않는다). */
        [[nodiscard]] bool serializeHeightEdits( StateIO& io );
        /** @brief `serializeState` 의 구멍 묶음입니다. 읽을 때 맞지 않으면 알리고 아카이브를 실패로 남겨 false 입니다. */
        [[nodiscard]] bool serializeHoleEdits( StateIO& io );
        /** @brief `serializeState` 의 스플랫 묶음입니다(마지막 묶음). 읽을 때 맞지 않으면 알리고 아카이브를 실패로 남깁니다. */
        void serializeSplatEdits( StateIO& io );

    private:
        PROPERTY( Category = "Terrain", DisplayName = "Heightfield", Tooltip = "Imported .heightfield asset" )
        AssetRef<HeightfieldAsset> _heightfieldPath;
        PROPERTY( Category = "Terrain", DisplayName = "Material", Tooltip = "Terrain material (terrain.hlsl). Empty uses the engine default terrain material" )
        AssetRef<Material> _materialPath; ///< 비면 엔진 기본 에셋 표의 `_terrainMaterial` 이다
        PROPERTY( Category = "Terrain", DisplayName = "Layer Weights", Tooltip = "Layer weights asset (.layerweights, layers 0..7); read by client and dedicated server" )
        AssetRef<LayerWeightsAsset> _layerWeightsPath;
        PROPERTY( Category = "Terrain", DisplayName = "Detail Map", Tooltip = "Tileable detail, one channel per layer" )
        AssetRef<Texture2D> _detailTexturePath;
        PROPERTY( Category = "Terrain", DisplayName = "Layers", Tooltip = "Up to eight layers, one per splat channel (two RGBA splat maps)" )
        vector<TerrainLayer> _listLayer;
        PROPERTY( Category = "Terrain", DisplayName = "Size", Units = m, Tooltip = "World extent along x and z (the terrain uses only its world position: rotation and scale are not applied)",
                  Validate = validatePlacement )
        float2 _size;
        PROPERTY( Category = "Terrain", DisplayName = "Height Min", Units = m )
        float32 _heightMin;
        PROPERTY( Category = "Terrain", DisplayName = "Height Max", Units = m )
        float32 _heightMax;
        PROPERTY( Category = "Terrain", DisplayName = "Detail Tiling", Min = 0.0, Tooltip = "Detail texture repeats per meter" )
        float32 _detailTiling;
        PROPERTY( Category = "Terrain", DisplayName = "Height Blend Depth", Min = 0.0, Max = 1.0,
                  Tooltip = "Layers with a higher detail channel show first at borders (0 = plain blend, small = sharp, large = soft)" )
        float32 _heightBlendDepth;
        PROPERTY( Category = "Terrain", DisplayName = "Puddle Scale", Min = 0.1, Units = m, Tooltip = "Size of the noise that decides where puddles form first" )
        float32 _puddleScale;
        PROPERTY( Category = "Terrain", DisplayName = "Sparkle Density", Min = 1.0, Tooltip = "Glint cells per metre (layer sparkle and weather snow)" )
        float32 _sparkleDensity;
        PROPERTY( Category = "Terrain", DisplayName = "Snow Sparkle", Min = 0.0, Max = 1.0, Tooltip = "Fraction of glint cells in weather snow" )
        float32 _snowSparkle;
        PROPERTY( Category = "LOD", DisplayName = "Chunk Cells", Min = 2, Tooltip = "Cells per chunk side (power of two dividing resolution - 1)" )
        uint32 _chunkCells;
        PROPERTY( Category = "LOD", DisplayName = "LOD Distance", Min = 0.0, Units = m, Tooltip = "Distance of the first LOD step; each next step doubles it" )
        float32 _lodDistance;
        PROPERTY( Category = "LOD", DisplayName = "Geomorph", Tooltip = "Blend vertices to the next coarser LOD height near the LOD switch distance so the switch does not pop (uses the geomorph terrain material - the terrain then leaves the depth prepass)" )
        uint8 _bGeomorph;
        PROPERTY( Category = "Rendering", DisplayName = "Render Flags", Tooltip = "Shadow, main pass and capture visibility, render layers and lighting channels of the terrain" )
        PrimitiveRenderFlags _renderFlags;

        SW_CODEC_STATE TerrainHeightfield _heightfield;           ///< 원본에 높이 레이어를 덮은 높이(그려진 땅 · 충돌 · 질의)
        SW_TRANSIENT vector<float32> _listBaseHeight;             ///< 레이어가 있는 동안의 원본 높이 사본(`getBaseHeights`). 레이어가 없으면 비어 있다
        SW_TRANSIENT vector<TerrainHeightLayer> _listHeightLayer; ///< 덮는 순서의 높이 레이어(`setHeightLayer`)
        SW_TRANSIENT vector<float32>    _listComposedHeight;      ///< 합치기 스크래치
        SW_TRANSIENT TerrainChunkLayout _layout;
        SW_TRANSIENT vector<Chunk> _listChunk;
        SW_TRANSIENT vector<uint32> _listWantedLOD;            ///< updateLODs 의 스크래치(청크마다 고른 LOD)
        SW_TRANSIENT vector<uint32> _listChunkGeneration;      ///< 청크마다 높이를 마지막으로 바꾼 세대(`getChunkGenerations`)
        SW_TRANSIENT vector<uint32> _listChunkSplatRevision;   ///< 청크마다 가중치를 마지막으로 바꾼 스플랫 세대(`findEditedArea`)
        SW_TRANSIENT vector<uint32>      _listStaleChunk;      ///< 메시를 다시 만들 청크(쓴 순서, `rebuildStaleChunkMeshes`)
        DevCounter                       _chunkMeshBuildCount; ///< CPU 로 새로 만든 청크 메시 수(`getChunkMeshBuildCount`)
        SW_TRANSIENT EnvironmentMaterial _material;
        SW_TRANSIENT string              _arrCPUSplatPath[SurfaceLayerWeights::kPlaneCount]; ///< 가중치로 만든 자기 스플랫 텍스처 둘(`getCPUSplatPath` - 평면 0 은 레이어 0..3, 1 은 4..7)
        PrimitiveRegistry*               _pPrimitiveRegistry;                                ///< 등록된 매니저의 레지스트리(구조 링크라 생포인터)
        SW_TRANSIENT uint32              _heightfieldGeneration;                             ///< `reloadTerrain` 과 `writeHeights` 마다 오른다(`getHeightfieldGeneration`)
        SW_CODEC_STATE uint32            _splatRevision;                                     ///< `writeLayerWeights` 마다 오른다(`getSplatRevision`)
        SW_TRANSIENT atomic<bool> _bOriginDirty;                                             ///< 오너가 움직여 지형 원점이 낡았다
        SW_CODEC_STATE bool       _bHeightsWritten;                                          ///< 마지막 `reloadTerrain` 뒤에 `writeHeights` · `replaceHeightfield` 가 성공했다(`writeState` 가 싣는다)
        SW_CODEC_STATE bool       _bHolesWritten;                                            ///< 마지막 `reloadTerrain` 뒤에 `writeHoles` · `replaceHeightfield` 가 성공했다(`writeState` 가 싣는다)
        SW_TRANSIENT bool         _bResolutionReplaced;                                      ///< 마지막 `reloadTerrain` 뒤에 `replaceHeightfield` 가 성공했다 — 이때만 다른 해상도의 상태를 복원한다
        SW_TRANSIENT string       _loadedHeightfieldPath;                                    ///< 마지막으로 읽은 높이장 경로 — 같은 경로를 다시 읽을 때만 편집을 넘긴다
    };
} // namespace sw
