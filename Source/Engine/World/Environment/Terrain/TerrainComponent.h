/**
 * @file TerrainComponent.h
 * @brief 높이장 지형입니다. 청크 LOD 메시, 스플랫 레이어 머티리얼, 구멍, CPU 높이와 노멀 질의를 제공합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Graphics/Material/CachedMaterialInstance.h"
#include "Engine/Rendering/Graphics/View/PrimitiveRenderFlags.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Environment/Terrain/TerrainLayerRule.h"
#include "Engine/World/Environment/Terrain/TerrainMeshBuilder.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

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
        PROPERTY( Tooltip = "Tint; alpha is unused" )
        SRGBColor _color{};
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

    /**
     * @brief 지형 원본 높이 위에 덮는 비파괴 덮개입니다. 지형은 덮개가 있는 동안 원본 사본을 들고, 원본 쓰기(`writeHeights`)마다 덮개를 거친 높이를 그린다.
     * @details 구현은 개발 전용 레이어 스택(DevTools `TerrainHeightLayerStack`, 언리얼 Landscape Edit Layers 자리) 하나다. Engine 은 그 형식을 모르므로
     *          (의존은 DevTools → Engine 한 방향) 합치기만 가상으로 부른다. 배포에는 덮개를 넣는 코드가 없어 지형은 원본 한 벌만 든다.
     *          @p pType 는 구현의 정적 주소다. 덮개를 꺼내 쓰는 쪽이 자기 형식인지 `getType` 로 본 뒤에 내려 쓴다.
     */
    class SW_API TerrainHeightOverlay
    {
    public:
        virtual ~TerrainHeightOverlay() = default;
        /** @brief 원본 @p listBase(N × N, N = @p resolution)의 @p rect 에 덮개를 덮은 높이를 돌려줍니다. 사각형 밖은 원본 그대로입니다. */
        virtual const vector<float32>& compose( const vector<float32>& listBase, uint32 resolution, const TerrainSampleRect& rect ) = 0;
        /** @brief 구현 형식의 표지(생성자에 넘긴 정적 주소)입니다. */
        const void* getType() const { return _pType; }

    protected:
        explicit TerrainHeightOverlay( const void* pType )
            : _pType{ pType }
        {
        }

    private:
        const void* _pType;
    };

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
     *          지형마다 둘(평면마다 하나) 만든다(`_arrCPUSplatPath`). `computeLayerWeightsAt` 이 셰이더와 같은 값을 주므로 배치 규칙의 레이어 필터와 밀도 맵에 쓸 수 있다.
     *          레이어 색, 디테일, 3 축 투영은 `_listLayer` 가 머티리얼 인스턴스에 싣는다.
     *
     *          스레드: 질의(`tryGetHeightAt` 등)는 읽기만 하므로 병렬 틱과 배치 계산이 동시에 호출해도 된다. 다시 읽기(`reloadTerrain`)는 틱 밖에서만 호출한다.
     */
    REFLECT( Category = "Environment", DisplayName = "Terrain", Tooltip = "Heightfield terrain with LOD chunks and splat-painted layers", Meta = "Icon=Heightfield, IconColor=Environment" )
    class SW_API TerrainComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TerrainComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit TerrainComponent( GameObject& owner );
        ~TerrainComponent() override;

        void onPostLoad() override;
        void onPropertyChanged( PropertyName propertyName ) override;
        /** @brief 셀 나누기가 묻는 이 컴포넌트가 덮는 월드 상자입니다 — 피벗 셀이 아니라 덮는 자리가 로딩 반경에 들면 올라 있다. */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;
        void onTick( TickContext& context ) override;
        /** @brief 오너가 움직였다고 표시만 합니다(여러 스레드에서 불린다). 다음 틱이 틱 뒤로 다시 읽기를 미룹니다. */
        void onWorldTransformUpdated() override;
        /** @brief 높이장과 청크를 그 자리에서 옮깁니다 — 높이장 에셋을 다시 읽지 않는다. */
        void onWorldOriginShifted( const float3& delta ) override;

        /**
         * @brief 카메라 위치 @p viewPosition 으로 청크 LOD 를 고르고, 바뀐 청크의 메시를 바꿉니다. 틱이 부르고 테스트가 직접 부릅니다.
         * @details 청크마다 최근 메시 몇 벌(`kChunkMeshCacheCount`)을 (LOD, 유효 이웃 LOD) 열쇠로 들고 있어, 돌아온 LOD 는 CPU 로 다시 만들지 않고 꺼내 쓴다(감사 RN-7 —
         *          고리 근처 왕복 · 카메라 컷 되돌림이 공짜다). 높이 · 구멍을 쓴 청크는 들고 있던 메시를 버린다.
         * @param bKeepHysteresis 뷰 컷이면 false — 지난 시점의 단계를 여유의 기준으로 보지 않고 거리 그대로 고릅니다.
         * @return 메시를 바꾼 청크 수입니다(들고 있던 메시를 꺼낸 것 포함). 새로 만든 수는 `_chunkMeshBuildCount` 가 센다.
         */
        uint32 updateLODs( const float3& viewPosition, bool bKeepHysteresis = true );
        /**
         * @brief `updateLODs` 와 같은 LOD 를 고르되, 새로 지을 메시가 있으면 백그라운드 워커에 넘기고 돌아옵니다. 틱 밖(게임 스레드)에서만 부릅니다.
         * @details 다 지은 것을 본 다음 틱이 바뀐 청크를 한꺼번에 갈아 끼운다. 그때까지 앞 메시를 그리므로 이음매는 늘 맞는다(언리얼 랜드스케이프가 거친 LOD 를 그리며 고운 것을
         *          스트리밍하는 것과 같다). 앞서 넘긴 것이 끝나지 않았으면 이번 시점은 건너뛴다. 결정적 실행과 작업 풀이 없는 호스트는 `updateLODs` 그대로다.
         */
        void requestLODs( const float3& viewPosition, bool bKeepHysteresis = true );
        /**
         * @brief 청크를 만든 뒤 아직 LOD 를 고르지 않았으면 씬의 시점으로 고릅니다. 시점이 없으면 모두 LOD 0 입니다. 이미 골랐으면(백그라운드로 넘긴 것 포함) 아무것도 하지 않습니다.
         * @details 패킷 수집이 프레임마다 부른다(틱 밖). 씬 로드는 청크 메시를 짓지 않으므로 여기나 틱이 고른 첫 LOD 를 백그라운드로 짓고, 다 지은 프레임에 여기서 배치를 등록해 화면에 낸다.
         *          결정적 실행과 작업 풀이 없는 호스트는 그 자리에서 지어 이 프레임에 나온다.
         */
        void chooseInitialLODs();
        /** @brief 로드한 지형의 첫 청크 메시를 아직 짓는 중이라 화면에 없으면 true 입니다(캡처가 기다린다). */
        [[nodiscard]] bool isAwaitingFirstMeshes() const { return _listChunk.empty() == false && _bChunksRegistered == SW_FALSE; }

        /** @brief 월드 (x, z) 의 지형 높이를 구합니다. 지형 밖이거나 구멍이면 false 를 반환합니다. */
        [[nodiscard]] bool tryGetHeightAt( float32 worldX, float32 worldZ, float32& outHeight ) const { return _heightfield.tryGetHeightAt( worldX, worldZ, outHeight ); }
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
         * @details 브러시 · 상태 · 저장은 이 값을 고친다(`writeHeights` 의 입력은 원본이다). 그려진 땅 · 충돌 · 질의는 덮개(`TerrainHeightOverlay`)를 거친 높이장을 읽는다.
         *          원본 사본은 덮개가 있는 동안만 둔다(개발 구성). 덮개가 없으면 높이장이 곧 원본이라 배포 지형은 높이를 두 벌 들지 않는다.
         */
        const vector<float32>& getBaseHeights() const { return _heightOverlay == nullptr ? _heightfield.getHeightSamples() : _listBaseHeight; }
        /** @brief 높이 덮개입니다. 없으면 nullptr 입니다. */
        TerrainHeightOverlay* findHeightOverlay() const { return _heightOverlay.get(); }
        /**
         * @brief 높이 덮개를 넣거나(nullptr 이면 뺀다) 바꿉니다. 높이장은 다시 쓰지 않는다. 바뀐 자리는 부른 쪽이 `composeHeights` 로 다시 그린다.
         * @details 덮개가 처음 들어올 때 지금 높이장을 원본 사본으로 두고, 빠질 때 사본을 버린다. 빼기 전에 덮였던 자리를 원본으로 다시 그려 둬야 한다. 틱 밖에서만 부른다.
         */
        void setHeightOverlay( unique_ptr<TerrainHeightOverlay> pOverlay );
        /**
         * @brief 원본의 @p rect 를 덮개에 거쳐 높이장에 다시 씁니다. 청크가 있으면 그 청크만 낡히고, 등록 전(청크 없음)이면 높이장만 고친다.
         * @return 높이장이 없거나 사각형이 범위 밖이면 false 이고 아무것도 바꾸지 않습니다. 틱 밖에서만 부른다.
         */
        [[nodiscard]] bool composeHeights( const TerrainSampleRect& rect );
        /**
         * @brief 레이어 가중치 전부(`getHeightfield().readSplatWeights` 로 읽어 고친 사본)에서 @p rect(스플랫 텍셀 좌표)를 CPU 스플랫에 반영하고 `getSplatRevision` 을 올립니다.
         * @details 텍스처는 읽을 때 지형마다 하나 만든 CPU 텍스처(`_arrCPUSplatPath`, `TextureCache::createCPUTexture`)라 같은 에셋을 쓰는 다른 지형은 칠해지지 않고,
         *          디바이스를 다시 만들어도 칠한 값이 남는다(언리얼 랜드스케이프 가중치 맵처럼 지형마다 자기 텍스처를 둔다). @p rect 만 한 번에 맡긴다
         *          (`TextureCache::requestRegionUpdate` — 렌더 스레드가 다음 프레임 기록 전에 올린다). 디스크 에셋은 `saveSplat` 전까지 그대로이고
         *          `reloadTerrain` 은 디스크 값으로 돌아간다. 틱 밖에서만 부른다.
         */
        [[nodiscard]] bool writeLayerWeights( const vector<SurfaceLayerWeights>& listWeight, const TerrainSampleRect& rect );
        /**
         * @brief 구멍 마스크 전부(`getHeightfield().readHoleCells` 로 읽어 고친 사본)에서 @p cellRect(셀 좌표)를 반영합니다.
         * @details 구멍은 렌더 메시(`TerrainMeshBuilder`) · 충돌(`TerrainColliderComponent`) · 내비(베이크 기하) · 높이 질의가 모두 같은 마스크로 건너뛴다.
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
        [[nodiscard]] bool tryGetEditedArea( uint32 sinceGeneration, uint32 sinceSplatRevision, float2& outMin, float2& outMax ) const;

        /**
         * @brief 상태 스냅샷 계약(`ComponentStateCodec`) — 마지막 `reloadTerrain` 뒤에 쓴 높이 · 구멍 · 스플랫을 씁니다(`writeState`). 쓴 것이 없으면 버전과 빈 표시만 씁니다.
         * @details 모듈 리로드와 백엔드 교체는 씬을 속성으로 복원하고 `onPostLoad` 가 디스크 에셋을 다시 읽으므로, 저장하지 않은 편집은 여기로만 넘어간다.
         *          상태가 아니라 저장하지 않은 편집 버퍼라 사본에 읽지 않는다(`StateReadMode::InPlace`) — 읽기는 다시 읽은 지형에 편집 API(`writeHeights` ·
         *          `replaceHeightfield` · `writeHoles` · `writeLayerWeights`)로 되돌려 쓰고, 맞지 않는 묶음은 알리고 거기서 멈춘다(앞 묶음은 쓴 채, 나머지는 디스크 값).
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );
        /** @brief 마지막 `reloadTerrain` 뒤에 높이나 스플랫을 썼으면 true 입니다(`writeState` 가 싣는 것이 있다). 저장해도 다시 읽기 전까지는 true 로 남는다. */
        bool hasWrittenEdits() const { return _bHeightsWritten || _bHolesWritten || _splatRevision > 0; }

        /** @brief 청크 배치입니다. */
        const TerrainChunkLayout& getChunkLayout() const { return _layout; }

        /**
         * @brief @p manager 의 지형 가운데 월드 (x, z) 를 덮는 첫 지형입니다. 없으면 nullptr 입니다.
         * @details 포인터는 이 호출 안에서만 씁니다(빌린 것). 병렬 틱 안에서 불러도 됩니다(읽기만 합니다).
         */
        static TerrainComponent* findTerrainAt( const GameObjectManager& manager, float32 worldX, float32 worldZ );
        /**
         * @brief @p manager 의 지형들의 (컴포넌트 id, 높이장 세대, 스플랫 세대)를 접은 값입니다. 지형이 생기거나 사라지거나 편집되면 바뀝니다.
         * @details 주소가 아니라 id 로 접는다. 지운 지형의 자리에 새 지형이 같은 주소로 서고 세대가 같으면(둘 다 0) 주소로는 바뀜을 놓친다.
         */
        static uint64 computeSceneEditSignature( const GameObjectManager& manager );

        const string& getHeightfieldPath() const { return _heightfieldPath.path(); }
        const string& getLayerWeightsPath() const { return _layerWeightsPath.path(); }
        void          setHeightfieldPath( string_view path ) { _heightfieldPath = path; }
        void          setLayerWeightsPath( string_view path ) { _layerWeightsPath = path; }
        void          setMaterialPath( string_view path ) { _materialPath = path; }
        void          setSize( const float2& size ) { _size = size; }
        void          setLODDistance( float32 lodDistance ) { _lodDistance = lodDistance; }
        /** @brief 레이어들입니다(스플랫 채널 순서). */
        const vector<TerrainLayer>& getLayers() const { return _listLayer; }

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 소유 오브젝트를 켜고 끄면 청크 배치를 더티로 표시합니다. 빌더가 다시 확인합니다. */
        void onOwnerActiveInHierarchyChanged() override;

    public:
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

        /** @brief 청크 하나입니다. 배치 하나와 현재 메시의 LOD, 이웃 LOD 를 담습니다(테스트가 청크 목록을 `readReference` 로 읽으려고 이름을 쓴다). */
        struct Chunk
        {
            unique_ptr<MeshInstanceBatch> _batch;
            uint32                        _lod{ 0 };
            uint32                        _arrNeighborLOD[static_cast<uint32>( TerrainChunkSide::Count )]{};
            uint32                        _vertexCount{ 0 };
            bool                          _bMeshStale{ false };                   ///< 높이를 썼고 메시는 아직이다(`_listStaleChunk` 에 있다)
            ChunkMeshCacheEntry           _arrCachedMesh[kChunkMeshCacheCount]{}; ///< 최근에 쓴 것이 앞이다. 높이 · 구멍을 쓰면 비운다
        };

    private:
        struct AssetRead; ///< 등록 때 워커에 넘긴 높이장 · 가중치 파일 읽기(TerrainComponent.cpp)
        struct LODBuild;  ///< 프레임을 넘겨 짓는 청크 메시(TerrainComponent.cpp)
        struct ChunkMeshRequest;
        struct ChunkMeshBuild;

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
        /** @brief 합친 높이 @p listComposed 의 @p rect 를 높이장에 쓰고 청크를 낡힙니다(`writeHeights` · `composeHeights` 의 공통 길). */
        [[nodiscard]] bool writeComposedHeights( const vector<float32>& listComposed, const TerrainSampleRect& rect );
        /** @brief 덮개가 있으면 덮은 높이, 없으면(배포는 늘) @p listBase 그대로입니다. 덮개를 부르는 한 곳이다. */
        const vector<float32>& applyHeightOverlay( const vector<float32>& listBase, const TerrainSampleRect& rect );
        const vector<float32>& applyHeightOverlay( vector<float32>&& listBase, const TerrainSampleRect& rect ) = delete; ///< 임시 값을 받으면 돌려준 참조가 끊긴다
        /** @brief 원본 사본을 @p listBase 로 다시 두고 높이장 전체를 덮개로 다시 씁니다(청크를 만들기 전 — 다시 읽기 · 해상도 바꾸기). 덮개가 없으면 아무것도 하지 않습니다. */
        void composeAllBeforeChunks( const vector<float32>& listBase );
        /** @brief 샘플 사각형 @p sampleRect 를 덮는 내비 타일을 무효로 합니다(매니저가 없으면 아무것도 하지 않는다). */
        void invalidateNavigation( const TerrainSampleRect& sampleRect );
        /**
         * @brief 청크 배치를 만듭니다. 그릴 LOD 는 `chooseInitialLODs` · `updateLODs` 가 고릅니다.
         * @param bDeferMeshes true 면(씬 로드) 메시를 짓지 않고 첫 LOD 고르기가 백그라운드로 짓게 둡니다. 화면에 있던 지형을 가는 쪽(프로퍼티 · 해상도 편집)은 false 다 —
         *        빈 화면이 끼지 않게 가장 거친 LOD 를 그 자리에서 지어 등록한다. 결정적 실행도 그렇다.
         */
        void createChunks( bool bDeferMeshes );
        /** @brief 메시를 다 지은 청크 배치를 레지스트리에 넣습니다. 아직이거나 이미 넣었으면 아무것도 하지 않습니다. 구조 변경이라 틱 밖에서만 부릅니다. */
        void registerBuiltChunks();
        /** @brief 씬의 시점으로 `chooseWantedLODs` 를 부릅니다. 시점이 없는 씬은 처음 한 번만 모두 LOD 0 으로 고릅니다. 고를 것이 없으면 false 입니다. */
        [[nodiscard]] bool chooseSceneViewLODs();
        /** @brief 시점 @p viewPosition 에서 청크마다 그릴 LOD 를 골라 `_listWantedLOD` 에 적습니다. 청크는 바꾸지 않습니다. */
        FUNCTION( TestCallable )
        void chooseWantedLODs( const float3& viewPosition, bool bKeepHysteresis );
        /** @brief `_listWantedLOD` 를 청크에 적용하고 LOD 나 유효 이웃 LOD 가 바뀐 청크의 메시를 바꿉니다. 바꾼 청크 수를 돌려줍니다. */
        uint32 applyWantedLODs();
        /** @brief `_listWantedLOD` 를 적용하려면 새로 지어야 하는(들고 있지 않은) 청크 메시를 @p outListRequest 에 모읍니다. */
        void collectWantedBuilds( vector<ChunkMeshRequest>& outListRequest ) const;
        /** @brief `_listWantedLOD` 의 새 메시를 워커에 넘깁니다. 지을 것이 없으면 바로 적용합니다. 틱 밖에서만 부릅니다. */
        FUNCTION( TestCallable )
        void launchLODBuild();
        /**
         * @brief 넘긴 메시가 다 됐으면 청크의 메시 캐시에 넣고 `_listWantedLOD` 를 적용합니다. 넘긴 뒤 높이나 자리가 바뀌었으면 버립니다.
         * @return 아직 짓는 중이면 false 입니다(기다리지 않는다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool tryFinishLODBuild();
        /**
         * @brief 청크들의 메시를 각자의 현재 LOD 와 이웃 LOD 로 다시 만들어 배치에 적용합니다.
         * @details 메시 만들기(높이장 읽기만)는 워커가 청크마다 나눠 돌고, 배치 교체는 이 스레드가 한다. LOD 고리를 넘는 프레임은
         *          청크 여럿이 한꺼번에 바뀌므로 최악 프레임이 청크 하나의 비용에 가까워진다. 이음매는 그 프레임 안에서 모두 맞춘다(나눠 미루지 않는다 — 틈이 보인다).
         */
        void rebuildChunkMeshes( const vector<uint32>& listChunkIndex );
        /** @brief 지오모프가 섞는 LOD 거리입니다. 지오모프를 끈 지형은 0 이고, 메시 정점은 탄젠트를 담습니다. */
        float32 getGeomorphLODDistance() const { return _bGeomorph == SW_TRUE ? _lodDistance : 0.0f; }
        /** @brief 청크가 들고 있는 메시 가운데 열쇠 @p key 의 칸입니다. 없거나 높이가 낡았으면 `kChunkMeshCacheCount` 입니다. */
        static uint32 findCachedMesh( const Chunk& chunk, uint32 key );
        /** @brief 새로 지은 메시를 가장 오래 쓰지 않은 칸을 버리고 맨 앞에 넣습니다. */
        void storeChunkMesh( Chunk& chunk, uint32 key, const ChunkMeshBuild& build );
        /** @brief 들고 있는 @p slot 칸의 메시를 맨 앞으로 옮기고 배치에 겁니다. */
        static void showCachedMesh( Chunk& chunk, uint32 slot );
        /** @brief 청크 (x, z) 의 이웃 LOD 를 `TerrainChunkSide` 순서로 채웁니다(가장자리는 자기 LOD 를 넣습니다). */
        void fillNeighborLODs( uint32 chunkX, uint32 chunkZ, const vector<uint32>& listLOD, uint32 ( &outArrLOD )[4] ) const;
        /** @brief 머티리얼을 만들고 인스턴스에 레이어와 텍스처 값을 싣습니다. 엔진 서비스가 없으면(CPU 테스트) 건너뜁니다. */
        void createMaterial();
        /** @brief 지금 인스턴스에 레이어 · 지형 값 · 텍스처를 싣습니다. 인스턴스가 없으면 아무것도 하지 않습니다. */
        void writeMaterialParameters();
        /** @brief 레이어 자동 규칙(`TerrainLayer::_rule`)을 레이어 순서로 높이장에 넘깁니다 — CPU 질의가 셰이더와 같은 규칙을 본다. */
        void applyLayerRules();
        /**
         * @brief 읽은 가중치 에셋(`.layerweights`)의 원본 해시를 적고, 엔진 서비스가 있으면 평면 바이트 @p inoutListSplatPlane 을 옮겨 자기 스플랫 텍스처를 만듭니다. CPU 가중치는 높이장이 이미 들고 있다(`AssetRead::read`). @p pData 가 nullptr 이면 읽지 못한 것이다.
         * @return 경로가 비었거나 읽었으면 true 입니다. 정한 가중치를 읽지 못하면 오류를 남기고 false 입니다 — 레이어 0 으로 두지 않는다.
         */
        [[nodiscard]] bool applySplatWeights( const LayerWeightsAsset* pData, vector<vector<uint8>>& inoutListSplatPlane );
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
        /**
         * @brief 높이 쓰기로 낡은 청크 메시를 앞에서부터 최대 @p maxCount 개 다시 만듭니다. 틱이 프레임마다 부르고(쓰기도 한 번 부른다) 테스트가 직접 부릅니다.
         * @return 다시 만든 청크 수입니다. 남은 것은 `getStaleChunkCount` 입니다.
         */
        uint32 rebuildStaleChunkMeshes( uint32 maxCount );
        /** @brief 낡은 청크 메시를 엔진 설정(`EngineConfig::_terrain`)의 프레임 한도만큼 다시 만듭니다. 설정 없는 씬이면 오류를 남기고 그대로 둡니다. */
        void rebuildStaleChunkMeshes();
        /** @brief 청크 (x, z) 의 지금 LOD 입니다. 범위 밖이면 0 입니다. */
        FUNCTION( TestCallable )
        uint32 getChunkLOD( uint32 chunkX, uint32 chunkZ ) const;
        /**
         * @brief 높이장과 스플랫을 다시 읽고 청크를 다시 만듭니다. 등록 전이면 데이터만 읽습니다.
         * @details 디스크 값으로 돌아간다 — 저장하지 않은 높이 · 스플랫 편집은 버린다. 트랜스폼 · 프로퍼티가 바뀌어 다시 읽을 때는 편집을 넘기는
         *          `reloadTerrainKeepingEdits` 를 쓴다.
         * @return 높이장과(정했으면) 레이어 가중치를 읽었으면 true 를 반환합니다(경로가 비었거나 읽지 못하면 false 이며, 그리지 않습니다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool reloadTerrain();

    private:
        PROPERTY( Category = "Terrain", DisplayName = "Heightfield", Tooltip = "Imported .heightfield asset" )
        AssetRef<HeightfieldAsset> _heightfieldPath;
        PROPERTY( Required, Category = "Terrain", DisplayName = "Material", Tooltip = "Terrain material (terrain.hlsl; terrain_geomorph.material when Geomorph is on)" )
        AssetRef<Material> _materialPath;
        PROPERTY( Category = "Terrain", DisplayName = "Layer Weights", Tooltip = "Layer weights asset (.layerweights, layers 0..7); read by client and dedicated server" )
        AssetRef<LayerWeightsAsset> _layerWeightsPath;
        PROPERTY( Category = "Terrain", DisplayName = "Detail Map", Tooltip = "Tileable detail, one channel per layer" )
        AssetRef<Texture2D> _detailTexturePath;
        PROPERTY( Category = "Terrain", DisplayName = "Layers", Tooltip = "Up to eight layers, one per splat channel (two RGBA splat maps)" )
        vector<TerrainLayer> _listLayer{};
        PROPERTY( Category = "Terrain", DisplayName = "Size", Units = m, Tooltip = "World extent along x and z (the terrain uses only its world position: rotation and scale are not applied)", Meta = "Shape=None" )
        float2 _size{ 256.0f, 256.0f };
        PROPERTY( Category = "Terrain", DisplayName = "Height Min", Units = m )
        float32 _heightMin{ 0.0f };
        PROPERTY( Category = "Terrain", DisplayName = "Height Max", Units = m )
        float32 _heightMax{ 32.0f };
        PROPERTY( Category = "Terrain", DisplayName = "Detail Tiling", Min = 0.0, Tooltip = "Detail texture repeats per meter" )
        float32 _detailTiling{ 0.25f };
        PROPERTY( Category = "Terrain", DisplayName = "Height Blend Depth", Min = 0.0, Max = 1.0,
                  Tooltip = "Layers with a higher detail channel show first at borders (0 = plain blend, small = sharp, large = soft)" )
        float32 _heightBlendDepth{ 0.0f };
        PROPERTY( Category = "Terrain", DisplayName = "Puddle Scale", Min = 0.1, Units = m, Tooltip = "Size of the noise that decides where puddles form first" )
        float32 _puddleScale{ 6.0f };
        PROPERTY( Category = "Terrain", DisplayName = "Sparkle Density", Min = 1.0, Tooltip = "Glint cells per metre (layer sparkle and weather snow)" )
        float32 _sparkleDensity{ 40.0f };
        PROPERTY( Category = "Terrain", DisplayName = "Snow Sparkle", Min = 0.0, Max = 1.0, Tooltip = "Fraction of glint cells in weather snow" )
        float32 _snowSparkle{ 0.04f };
        PROPERTY( Category = "LOD", DisplayName = "Chunk Cells", Min = 2, Tooltip = "Cells per chunk side (power of two dividing resolution - 1)" )
        uint32 _chunkCells{ 32 };
        PROPERTY( Category = "LOD", DisplayName = "LOD Distance", Min = 0.0, Units = m, Tooltip = "Distance of the first LOD step; each next step doubles it" )
        float32 _lodDistance{ 40.0f };
        PROPERTY( Category = "LOD", DisplayName = "Geomorph", Tooltip = "Blend vertices to the next coarser LOD height near the LOD switch distance so the switch does not pop (set Material to terrain_geomorph.material - the terrain then leaves the depth prepass)" )
        uint8 _bGeomorph{ SW_FALSE };
        PROPERTY( Category = "Rendering", DisplayName = "Render Flags", Tooltip = "Shadow, main pass and capture visibility, render layers and lighting channels of the terrain" )
        PrimitiveRenderFlags _renderFlags;

        PROPERTY( NoSave )
        uint32 _heightfieldGeneration; ///< `reloadTerrain` 과 `writeHeights` 마다 오른다(`getHeightfieldGeneration`)
        PROPERTY( CustomSave )
        TerrainHeightfield _heightfield; ///< 원본에 덮개를 덮은 높이(그려진 땅 · 충돌 · 질의)
        PROPERTY( NoSave )
        vector<float32> _listBaseHeight; ///< 덮개가 있는 동안의 원본 높이 사본(`getBaseHeights`). 덮개가 없으면 비어 있다
        PROPERTY( NoSave )
        unique_ptr<TerrainHeightOverlay> _heightOverlay; ///< 높이 덮개(`setHeightOverlay`, 개발 구성만 넣는다)
        PROPERTY( NoSave )
        TerrainChunkLayout _layout;
        PROPERTY( NoSave )
        vector<Chunk> _listChunk;
        PROPERTY( NoSave )
        vector<uint32> _listWantedLOD; ///< 청크마다 고른 LOD. 백그라운드로 짓는 동안에는 그 결과가 쓸 값이다. 청크를 놓으면 비운다
        PROPERTY( NoSave )
        unique_ptr<LODBuild> _pLODBuild; ///< 프레임을 넘겨 짓는 청크 메시. 처음 넘길 때 만든다
        PROPERTY( NoSave )
        unique_ptr<AssetRead> _pAssetRead; ///< 등록과 `onPostLoad` 사이에 워커가 읽는 파일. `reloadTerrain` 이 가져간다
        PROPERTY( NoSave )
        vector<uint32> _listChunkGeneration; ///< 청크마다 높이를 마지막으로 바꾼 세대(`getChunkGenerations`)
        PROPERTY( NoSave )
        vector<uint32> _listChunkSplatRevision; ///< 청크마다 가중치를 마지막으로 바꾼 스플랫 세대(`tryGetEditedArea`)
        PROPERTY( NoSave )
        vector<uint32> _listStaleChunk; ///< 메시를 다시 만들 청크(쓴 순서, `rebuildStaleChunkMeshes`)
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _chunkMeshBuildCount; ///< CPU 로 새로 만든 청크 메시 수(테스트가 읽는다)
        PROPERTY( NoSave )
        CachedMaterialInstance _material;
        PROPERTY( NoSave )
        string             _arrCPUSplatPath[SurfaceLayerWeights::kPlaneCount]; ///< 가중치로 만든 자기 스플랫 텍스처 둘(평면 0 은 레이어 0..3, 1 은 4..7)
        PrimitiveRegistry* _pPrimitiveRegistry;                                ///< 등록된 매니저의 레지스트리(구조 링크라 생포인터)
        PROPERTY( CustomSave )
        uint32 _splatRevision; ///< `writeLayerWeights` 마다 오른다(`getSplatRevision`)
        PROPERTY( NoSave )
        atomic<bool> _bOriginDirty; ///< 오너가 움직여 지형 원점이 낡았다
        PROPERTY( CustomSave )
        uint8 _bHeightsWritten : 1; ///< 마지막 `reloadTerrain` 뒤에 `writeHeights` · `replaceHeightfield` 가 성공했다(`writeState` 가 싣는다)
        PROPERTY( CustomSave )
        uint8 _bHolesWritten : 1; ///< 마지막 `reloadTerrain` 뒤에 `writeHoles` · `replaceHeightfield` 가 성공했다(`writeState` 가 싣는다)
        PROPERTY( NoSave )
        uint8 _bResolutionReplaced : 1; ///< 마지막 `reloadTerrain` 뒤에 `replaceHeightfield` 가 성공했다 — 이때만 다른 해상도의 상태를 복원한다
        PROPERTY( NoSave )
        uint8 _bLODPending : 1; ///< 시점으로 고른 LOD 를 아직 한 번도 걸지 않았다(`chooseInitialLODs`). 짓는 중에도 서 있어 결과를 버리면 다시 고른다
        PROPERTY( NoSave )
        uint8 _bChunksBuilt : 1; ///< 모든 청크 배치에 그릴 메시가 걸렸다
        PROPERTY( NoSave )
        uint8 _bChunksRegistered : 1; ///< 청크 배치가 레지스트리에 있다(`registerBuiltChunks`)
        PROPERTY( NoSave )
        string _loadedHeightfieldPath; ///< 마지막으로 읽은 높이장 경로 — 같은 경로를 다시 읽을 때만 편집을 넘긴다
        /**
         * @brief 지금 높이 · 구멍이 나온 높이장 파일의 내용 해시입니다(`HeightfieldAsset::_sourceHash`). 읽은 것이 없으면 0 입니다.
         * @details 저장하지 않은 편집은 제가 나온 파일의 해시를 상태에 함께 싣는다. 다시 읽은 뒤 편집을 되돌려 쓰면 디스크가 그 사이 바뀌었어도 값은 옛 파일에서 나온 것이다.
         */
        PROPERTY( CustomSave )
        uint64 _heightfieldSourceHash;
        PROPERTY( CustomSave )
        uint64 _layerWeightsSourceHash; ///< 지금 스플랫이 나온 가중치 파일의 내용 해시(`LayerWeightsAsset::_sourceHash`)
        PROPERTY( NoSave )
        SlotHandle _spatialEntry; ///< 위치 질의 색인 항목(`findTerrainAt`, 등록 ~ 해제)
    };
} // namespace sw
