/**
 * @file GPUSceneBuilder.h
 * @brief 게임 스레드가 씬의 프리미티브(MeshComponent, 인스턴스 배치 항목)를 모아 `GPUSceneSnapshot` 을 만듭니다.
 * @details 렌더 스레드 쪽(`GPUScene`)과는 스냅샷 타입으로만 만난다. 여기에는 GPU 핸들이 하나도 없고, 저쪽에는 씬이 없다.
 *          프레임 간에 유지되는 것은 재구축 여부를 판단하는 캐시(후보 집합, 카메라, 세대)와 머티리얼 원소 레지스트리
 *          (언리얼 GPUScene 의 영속 ID 에 해당, `GPUMaterialRegistry`)다. 스냅샷은 매 프레임 복사해 내보내고, 기준 데이터는 여기에 남는다.
 *          투명 정렬 규칙(`GPUTransparentSorter`), 입자 순서(`ParticleSorter`), 정적 그림자 세대(`StaticShadowTracker`), 머티리얼 레지스트리, 스킨 팔레트 옮기기(`GPUSkinPaletteCollector`)는
 *          값 멤버 클래스로 두고 직접 부른다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/Queue/SharedVectorPool.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Renderer/Scene/GPUBatchMembershipPatch.h"
#include "Engine/Rendering/Renderer/Scene/GPUInstanceRing.h"
#include "Engine/Rendering/Renderer/Scene/GPUMaterialRegistry.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/Renderer/Scene/GPUTransparentSorter.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct GPUSceneSnapshot;

    class AnimationSubsystem;
    class Component;

    enum class SkinningMethod : uint8;

    /**
     * @class GPUSkinPaletteCollector
     * @brief 스킨 팔레트를 스냅샷으로 옮기는 클래스입니다. 게임 스레드 전용입니다.
     */
    REFLECT( DevReflect )
    class SW_API GPUSkinPaletteCollector
    {
    public:
        REFLECT_BODY( DevReflect );

        /**
         * @brief 애니메이션 유닛의 포즈(모델 공간 본 행렬)를 스냅샷의 팔레트 항목으로 옮깁니다. 프리미티브 더티와 무관하게 매 프레임 실행합니다.
         * @details 팔레트는 포즈가 바뀔 때마다 바뀌므로 수집 건너뛰기(아무것도 바뀌지 않음) 판단보다 앞에서 따로 돈다. 배열은 아무도 쥐지 않은 것을 재사용해
         *          공유한다(`SharedVectorPool`). RT 가 지난 프레임 배열을 읽는 동안 덮어쓰지 않기 위해서다. 유닛도 지난 팔레트도 없으면 아무것도 하지 않는다.
         *          행 채우기는 워커에 넘기고 돌아온다 — 행 · 가중치를 읽거나 원본을 고치기 전에 `finishPublish` 를 부른다(`populateFromScene` 이 끝에서 부른다).
         */
        void collect( const AnimationSubsystem& animation, GPUSceneSnapshot& inoutSnapshot );

        /** @brief 넘긴 행 채우기를 기다리고, NaN 행을 알리고, 빌린 원본을 놓습니다. 넘긴 것이 없으면 아무것도 하지 않습니다. */
        void finishPublish();

        /** @brief 팔레트 하나의 원본입니다. 가리키는 배열은 `finishPublish` 까지 바뀌지 않아야 합니다. */
        struct PaletteSource
        {
            shared_ptr<Mesh>           _mesh{};
            const vector<float4x4>*    _pListModel{ nullptr }; ///< 본마다의 모델 공간 행렬 — 역 바인드는 컴퓨트가 곱한다(skin_palette.hlsl)
            const vector<float32>*     _pListMorphWeight{ nullptr };
            const Component*           _pOwner{ nullptr }; ///< 팔레트의 유닛(군중 묶음이면 nullptr) — NaN 을 알릴 때 이름만 읽는다
            AnimationSkinAllocationKey _skinSlot{};
            uint32                     _lodIndex{ 0 };
            SkinningMethod             _method{};
            uint8                      _bOptional{ SW_FALSE }; ///< 결과가 없어도 되는 칸(`GPUSkinPalette::_bOptional`). 군중 묶음은 늘 거짓이다
            size_t                     _nonFiniteRow{ 0 };     ///< 행 채우기가 적는 첫 NaN 행(없으면 행 수). 검사 구성에서만 쓴다
        };

    private:
        /**
         * @brief @p inoutListSource 를 차례대로 스냅샷의 팔레트 항목 · 행 · 모프 가중치로 싣습니다.
         * @details 자리(첫 행 · 첫 가중치)는 크기 누적합으로 먼저 정하고, 행 채우기만 워커에 넘긴다. 항목 차례와 바이트는 직렬로 이어 붙인 것과 같다.
         *          @p inoutListSource 는 가져가고 빈 목록을 돌려준다. 앞 채우기가 남았으면 먼저 `finishPublish` 한다.
         *          @p inoutSnapshot 의 팔레트 항목 · 행 · 가중치는 `finishPublish` 까지 살아 있어야 한다.
         */
        FUNCTION( TestCallable )
        void publish( vector<PaletteSource>& inoutListSource, GPUSceneSnapshot& inoutSnapshot );
        /** @brief `publish` 가 넘긴 계산입니다(워커). 원본 [@p begin, @p end) 의 행 · 가중치를 제 자리에 씁니다. */
        void fillPublishedRange( uint32 begin, uint32 end );

    private:
        /** @brief 이번 프레임에 모으는 원본 목록입니다(용량을 다시 씁니다). */
        vector<PaletteSource> _listSource;
        /** @brief 워커가 채우는 중인 원본 목록입니다. `finishPublish` 가 비웁니다. */
        vector<PaletteSource> _listFillSource;
        /** @brief 팔레트 행 배열입니다. 패킷이 다 놓은 배열을 다시 씁니다. */
        SharedVectorPool<float4> _paletteRowPool;
        /** @brief 모프 가중치 배열입니다. */
        SharedVectorPool<float32> _morphWeightPool;
        const GPUSkinPalette*     _pJobEntry{ nullptr };             ///< 채우는 중인 항목(스냅샷의 목록)
        float4*                   _pJobRow{ nullptr };               ///< 채우는 중인 행 배열
        float32*                  _pJobWeight{ nullptr };            ///< 채우는 중인 가중치 배열
        FrameJob                  _job{ "GPUSkinPaletteCollector" }; ///< 위 멤버를 읽고 쓴다 — 마지막에 선언해 먼저 소멸(대기)한다
    };

    struct PrimitiveInstanceEntry;
    struct PrimitiveRenderFlags;
    struct RenderViewRequest;

    class GameObjectManager;
    class GPUUploadQueue;
    class Material;
    class MaterialInstance;
    class Mesh;
    class PrimitiveRegistry;
    class Scene;
    class MeshComponent;
    class MeshInstanceBatch;

#if defined( SW_DO_CHECKS )
    /** @brief 주 화면이 그릴 인스턴스 하나입니다(디버그 통계 — `GPUSceneBuilder::collectMainViewDraws`). */
    struct SceneDrawRecord
    {
        uint64 _objectID{ 0 };      ///< 그리는 컴포넌트의 오브젝트(주인 없는 인스턴스 배치는 0)
        uint64 _batchKey{ 0 };      ///< 렌더러가 드로우 하나로 묶는 배치 키의 해시 — 같으면 한 드로우다
        uint64 _triangleCount{ 0 }; ///< 컬링 전 삼각형 수
    };
#endif

    /**
     * @class GPUSceneBuilder
     * @brief 씬에서 스냅샷을 만드는 클래스입니다. 게임 스레드 전용이며 GPU 를 알지 못합니다.
     */
    REFLECT( DevReflect )
    class SW_API GPUSceneBuilder
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 프리미티브가 이 수 이상이면 전체 수집의 채우기를 잡으로 나눕니다.
         * @details 채우기는 프리미티브당 약 12ns 라 8000개가 직렬로 100µs 다. 잡 디스패치 바닥(약 50µs)과 같은
         *          자릿수라 지금은 병렬이 86µs 로 비기는 수준이다. 프리미티브당 일이 늘면(LOD 선택, 스키닝 바운드)
         *          바로 이득이 나는 구조라 임계값만 두고 유지한다. 부분 수집은 이 값을 보지 않고 더티 칸 채우기를 잰 비용으로 나눈다(`collectDirtyCandidatesInPlace`).
         */
        static constexpr uint32 kParallelCollectPrimitiveCount = 4096;
        /**
         * @brief 월드 행렬만 바뀐 프리미티브가 이 수 이상이면 행렬 복사(`copyCandidateTransforms`)를 워커에 나눕니다.
         * @details 한 건이 행렬 하나 복사라 싸지만, 그 행렬은 방금 틱이 끝난 뒤 다른 코어들이 쓴 것이다. 한 스레드가 8000줄을 원격 캐시에서
         *          가져오면 그 지연이 쌓인다.
         */
        static constexpr uint32 kParallelTransformCopyCount = 2048;
        /**
         * @brief 패스 · 레이어 · 조명 채널 값 @p renderFlags 를 인스턴스 플래그(`GPUInstance::_instanceFlags`)로 바꿉니다. 채널 밖 비트는 오류를 한 번 남기고 버린다.
         * @details 메시 컴포넌트와 인스턴스 배치 항목이 모두 이 함수 하나로 플래그를 만든다. 종류마다 따로 옮기면 한쪽이 기본값으로 굳는다.
         */
        [[nodiscard]] static uint32 makeInstanceFlags( const PrimitiveRenderFlags& renderFlags );
#if defined( SW_DO_CHECKS )
        /**
         * @brief 씬 @p scene 의 프리미티브 가운데 주 화면이 그릴 것을 렌더 수집과 같은 규칙 · 배치 키로 모읍니다(비우고 채운다, 게임 스레드).
         * @details 임시 빌더를 써 렌더러의 빌더를 건드리지 않는다. GPU 컬링 · GPU LOD 선택 전이라 삼각형은 상한이고, 깊이 순서로 더 갈리는 투명 배치는 한 드로우로 센다.
         */
        static void collectMainViewDraws( Scene& scene, bool bMergeAcrossMaterials, vector<SceneDrawRecord>& outListDraw );
#endif
        GPUSceneBuilder() noexcept = default;
        ~GPUSceneBuilder()         = default;

        GPUSceneBuilder( GPUSceneBuilder&& )            = delete; ///< 워커가 멤버를 빌려 계산한다(`_skinPaletteCollector`) — 옮기지 않는다
        GPUSceneBuilder& operator=( GPUSceneBuilder&& ) = delete;

        GPUSceneBuilder( const GPUSceneBuilder& )            = delete;
        GPUSceneBuilder& operator=( const GPUSceneBuilder& ) = delete;

        /** @brief 스냅샷, 캐시, 머티리얼 레지스트리를 비웁니다. 스냅샷이 가진 소유권도 여기서 해제됩니다. */
        void clear();
        /**
         * @brief 프리미티브(MeshComponent, 인스턴스 배치 항목)를 모아 CPU 스냅샷을 만듭니다(게임 스레드).
         * @details 내용과 카메라가 이전과 같으면 재구축을 건너뛴다. 카메라만 바뀌면
         *          투명 재정렬과 배치 재구성만 한다. 입자 그리기(`populateParticleBatches`)는 건너뛰기와 무관하게 매번 다시 모은다.
         * @note 인스턴스 채우기(`GT.GPUScene.build.fill`)는 이 스레드에서 한다. 워커로 나눠 봤지만 모든 크기에서 졌다.
         *       원소당 일이 필드 몇 개 복사라서 디스패치와 대기 비용이 일 자체보다 훨씬 크다
         *       (400개 358µs → 1µs, 20,000개 219µs → 99µs). 다시 나누자고 제안하기 전에 이 측정값을 확인한다.
         *       수집과 전체 제자리 갱신은 임계값을 넘으면 병렬로 돈다(`kParallelCollectPrimitiveCount`, `refreshInstancesInPlace`).
         *       부분 수집 · 더티 갱신 · 나누기 키와 정렬 · 강조 훑기도 병렬이고, 직렬로 남은 것은 순서가 결과를 정하는 반영과 배치 방출이다.
         *       스킨 팔레트 행 채우기는 워커가 이 함수의 나머지 일과 겹쳐 돌고, 돌아오기 전에 합류한다.
         */
        void populateFromScene( Scene* pScene, const float3& cameraPosition );
        /**
         * @brief 투명 정렬의 깊이를 측정할 축입니다. 영벡터(기본)면 카메라까지의 거리를 쓰고, 아니면 카메라에서 그 축 방향으로 측정한 깊이를 씁니다.
         * @details 직교 2D 카메라에서 거리로 측정하면 같은 Z 의 두 스프라이트가 카메라의 XY 위치에 따라 앞뒤가 바뀐다. `Engine` 가
         *          `Render2DSettings::computeTransparentSortAxis` 로 값을 정해 넘긴다(유니티 Transparency Sort Mode). 값이 바뀌면 다음 빌드가 다시 정렬한다.
         */
        void setTransparentSortAxis( const float3& axis );
        /**
         * @brief 추가 뷰마다 투명 꼬리를 그 뷰의 시점으로 다시 정렬해 스냅샷에 싣습니다. `populateFromScene` 뒤, 내보내기 전에 부릅니다.
         * @details 씬이 그대로인 프레임에도 부른다. 뷰 카메라만 움직여도 순서가 바뀌기 때문이다. 그리지 않는 뷰(`_bRender` 0)는 건너뛴다.
         *          정렬 키는 주 뷰와 같은 규칙(`GPUTransparentSorter::makeTransparentSortKey`, `isDrawnBefore`)을 쓴다. 입자 그리기도 그 뷰의 시점으로 정렬해
         *          그 뷰의 배치 순서 안에 자리를 준다(`GPUViewTransparentOrder::_listParticleSlot`). 메시 투명이 없으면 입자 자리만 싣는다.
         */
        void computeViewTransparentOrders( const vector<RenderViewRequest>& listView );
        /**
         * @brief 스냅샷(GT 에서 RT 로 넘어가는 모든 데이터)을 outSnapshot 으로 복사합니다. GPU 쪽 데이터는 타입상 담을 수 없습니다.
         * @details GT 가 프레임마다 RenderFramePacket 에 담을 때 쓴다. 부른 뒤 dirty 플래그는 소비된 것으로 보고
         *          0 으로 되돌린다(GPUScene::upload 가 재업로드를 생략하는 것과 짝을 이루는 GT 쪽 소비 시점).
         */
        void exportCPUSnapshot( GPUSceneSnapshot& outSnapshot );
        /**
         * @brief 이번 빌드가 그릴 메시 중 아직 업로드되지 않은 것을 업로드 큐에 올립니다(게임 스레드).
         * @details 렌더 스레드가 처음 그릴 때 만들 것을 그리기 전에 만들어 두려는 것이다. 큐가 미리
         *          만들어 두면 RT 의 `Mesh::initRHI` 호출은 핸들을 읽는 일이 되고, 큐가 처리하지 못한 것은 RT 가
         *          그 자리에서 만든다. 앞당기는 장치일 뿐 유일한 경로가 아니다.
         */
        void requestGPUUploads( GPUUploadQueue& queue ) const;
        /**
         * @brief 불투명 배치를 머티리얼이 아니라 셰이더 퍼뮤테이션(셰이더 경로 + 정적 define)으로 묶을지 정합니다(언리얼 GPUScene 방식).
         * @details 머티리얼 파라미터는 인스턴스의 materialIndex 로 버퍼에서 읽는다. 그래서 텍스처를 인덱스로 고를 수 있는 백엔드
         *          (DX12, Vulkan 의 네이티브 bindless)에서는 같은 메시와 같은 퍼뮤테이션이면 머티리얼이 달라도 드로우 하나로 그린다.
         *          DX11 과 GL 은 머티리얼 텍스처를 t16..t31 슬롯에 바인딩해야 해서 배치가 머티리얼 단위로 남는다. FrameRenderer 와 Engine 가
         *          디바이스 caps(supportsNativeBindlessSampling)로 값을 정한다. 값이 바뀌면 다음 populateFromScene 이 다시 묶는다.
         */
        void setMergeBatchesAcrossMaterials( bool bMerge );
        /**
         * @brief GPU 인스턴스 LOD(컬링 컴퓨트가 인스턴스마다 LOD 단계를 고른다)를 쓸 수 있는지 정합니다. 렌더가 디바이스 능력(`RHICapabilities::_bGPUCulling`)으로 정한다.
         * @details 능력이 없는 백엔드(DX11)는 꺼 두고 CPU 단계 선택(`MeshLODSubsystem`)이 그대로 맡는다 — 선언된 능력 분기이지 폴백이 아니다(배치 구성이 달라진다).
         *          켜도 이번 프레임에 그룹으로 그리는 것은 `MeshLODSubsystem::needsCPUSelection` 이 아닐 때의 정적 불투명 메시뿐이다. 값이 바뀌면 다음 빌드가 다시 나눈다.
         */
        void setGPUInstanceLODEnabled( bool bEnabled );
        /**
         * @brief LOD 단계 전환의 크로스페이드 시간(초)을 정합니다. 0 이하면 크로스페이드 없이 바로 바꾼다.
         * @details 켜면 LOD 그룹 후보가 디더 변형으로 그려져(`DrawCandidate::_bLODDither`) 배치를 다시 나눈다. 값은 스냅샷이 RT 로 실어 나른다(`GPUSceneSnapshot::_lodCrossfade`).
         */
        void setGPUInstanceLODCrossfadeSeconds( Duration fadeTime );
        /** @brief 불투명 배치를 셰이더 퍼뮤테이션 단위로 묶고 있으면 true 입니다(`setMergeBatchesAcrossMaterials`). */
        bool shouldMergeBatchesAcrossMaterials() const { return _bMergeAcrossMaterials == SW_TRUE; }

        /**
         * @brief 렌더 프리미티브 번호(`PrimitiveComponent::getPrimitiveIndex`)가 지금 스냅샷에서 차지한 불투명 인스턴스 칸을 돌려줍니다. 없으면 비어 있습니다.
         * @details 화면 마커 투영 컴퓨트가 GPUScene 인스턴스 변환을 읽는 대응입니다(`CanvasMarkerRecord::_instanceSlot`). 이번 프레임 수집(`populateFromScene`) 뒤 · 다음 수집 전에만 쓴다.
         *          후보 번호가 곧 인스턴스 칸이고, 발행본의 그 칸이 불투명 배치를 가리키는지 본다(`isInOpaqueBatch`).
         *          투명 꼬리는 프레임마다 다시 정렬되어 칸이 흔들리므로 풀지 않는다(그 마커는 월드 점을 쓴다).
         */
        optional<uint32> findOpaqueInstanceSlot( uint32 primitiveIndex ) const;

    private:
        struct MeshCollectInput;
        struct MeshCollectResult;

    public: // 값 구조체(`DrawCandidate` · `SortKey`)는 공개다 — 테스트가 후보 표 · 나누기 함수의 인자 형식 이름을 쓴다
        /// 그릴 후보 하나(트랜스폼, 바운드, 메시, 머티리얼, 인스턴스, 블렌드)입니다. populateFromScene 이 배열을 재사용해 프레임당 힙 할당을 줄입니다.
        struct DrawCandidate
        {
            float4x4 _world{};
            float3   _boundsCenter{};
            float32  _boundsRadius{ 1.0f };      ///< 월드 반지름(메시 반지름 × 월드의 최대 축 스케일). 컬링이 읽는다.
            float32  _localBoundsRadius{ 1.0f }; ///< 메시 공간 반지름. 트랜스폼만 바뀐 프레임에는 이 값으로 월드 반지름을 다시 만든다.
            float3   _localBoundsCenter{};       ///< 메시 공간 구 중심(메시 상자 중심). 트랜스폼만 바뀐 프레임에는 이 점으로 월드 중심을 다시 만든다.
            /**
             * @brief 그리는 메시 구간(`MeshSection`)의 첫 인덱스와 인덱스 수입니다. 수가 0 이면 메시 전체입니다. 배치 키입니다 — 같은 메시의 다른 구간은
             *        머티리얼이 같아도 다른 배치(다른 인덱스 범위)다(`MeshComponent::tryGetDrawSection`).
             */
            uint32                       _sectionFirstIndex{ 0 };
            uint32                       _sectionIndexCount{ 0 };
            shared_ptr<Mesh>             _mesh;
            shared_ptr<Material>         _material;
            shared_ptr<MaterialInstance> _instance;
            // 4 바이트 필드는 공유 포인터 앞뒤에서 각각 8 바이트로 짝이 맞게 둔다 — 홀수면 포인터 · 64 비트 필드 앞에 구멍이 생긴다(아래 static_assert).
            uint32 _blendMode{ 0 };
            /// @brief GPU 회전 애니메이션 시드입니다(0이면 없음). MeshComponent 가 주고 GPUInstance::_spinSeed 로 전달됩니다.
            uint32 _spinSeed{ 0 };
            /**
             * @brief 투명 큐의 정렬 키입니다(`Render2DSettings::makeSortKey`: 정렬 레이어와 레이어 안 순서, 0이면 기본). 내용이며 배치 키가 아닙니다.
             * @details 투명 정렬(`sortTransparent`)의 첫 번째 키다. 바뀌면 그 프레임의 정렬이 순서를 바꾸고 투명 꼬리를 다시 방출한다.
             */
            uint32 _sortKey{ 0 };
            /// @brief 강조(`GPUInstanceHighlight::pack`)입니다. MeshComponent 가 주고 GPUInstance::_highlight 로 전달됩니다(배치 키가 아니라 내용).
            uint32 _highlight{ 0 };
            /// @brief 스킨 칸(`MeshComponent::getSkinSlot`)입니다. GPUInstance::_skinSlot 으로 전달됩니다(배치 키가 아니라 내용 — 같은 메시의 캐릭터들이 한 배치다).
            uint32 _skinSlot{ constant::InvalidIndex::kUint32 };
            /**
             * @brief 등장 비율(0 ~ 1)입니다. MeshComponent 가 주고 `GPUInstance::_appearance` 로 전달됩니다(내용). 1 보다 작으면 디더 변형이라 퍼뮤테이션 해시가 달라진다.
             * @details 배치 키에는 따로 넣지 않는다 — 디더인지는 퍼뮤테이션 해시에 들어 있다(`usesFadeDither`, `assignPermutationHash`).
             */
            float32 _appearance{ 1.0f };
            /**
             * @brief 스프라이트 프레임과 색입니다(GPUInstance::_sprite 로 전달됩니다). 내용이며 배치 키가 아닙니다.
             * @details `operator==` 에는 포함되고 `hasSameBatchKey` 에는 포함되지 않는다. 프레임만 넘긴 스프라이트는 배치를 다시 나누지 않고
             *          제자리 갱신(더티 구간 하나)으로 끝난다. 키에 넣으면 프레임마다 정렬과 나누기를 다시 하게 된다.
             */
            GPUSpriteInstanceData _sprite{};
            /** @brief 인스턴스 사용자 값입니다(GPUInstance::setCustomData 로 전달됩니다). 스프라이트 칸과 같이 내용이며 배치 키가 아닙니다. */
            InstanceCustomData _customData{};
            /**
             * @brief (셰이더 경로 + define) 해시입니다. 어느 PSO 로 그릴지를 정하는 값입니다.
             * @details 배치 키에 들어가야 한다. 머티리얼과 인스턴스 포인터가 그대로여도 인스턴스의
             *          키워드, 멀티컴파일, 품질을 바꾸면 이 값이 바뀌고, 그러면 다른 셰이더로 그려야 한다.
             *          이 값이 키에 없으면 `hasSameBatchKey` 가 "그대로" 라고 답해 배치가 다시 나뉘지 않고,
             *          바뀐 퍼뮤테이션이 화면에 반영되지 않는다(런타임에 정적 스위치를 바꾸는 경로가 조용히 죽는다). 수집에서 한 번 구해 두면 나누기와 정렬도 다시 구하지 않는다.
             */
            uint64 _permutationHash{ 0 };
            /**
             * @brief 이 후보를 GPU 인스턴스 LOD 그룹(`GPUMeshBatch::_lodLevelCount`)으로 그리면 그 메시의 내용 토큰(`Mesh::getContentID`), 아니면 빈 토큰입니다. 배치 키입니다.
             * @details 그룹이면 구간은 LOD 0(메시 전체)이고 단계는 컬링이 고른다. 메시가 제자리에서 다시 읽혀 단계가 바뀌면(`Mesh::setLODs`) 내용 토큰이 달라 배치를 다시 나눈다(후보가 토큰을 들어 주소 재사용이 없다).
             *          메시만 바뀐 교체(`hasSameBatchKeyExceptMesh`)는 그룹을 받지 않는다 — 단계 배치가 메시의 정점 구간을 굳히기 때문이다.
             */
            IdentityToken _lodContentID{};
            /// @brief 움직임 기록 열쇠입니다(`MeshComponent::getMotionHistoryKey`, 인스턴스 배치 항목은 0). GPUInstance::_motionKey 로 전달됩니다(배치 키가 아니라 내용).
            uint64 _motionKey{ 0 };
            /**
             * @brief 월드 행렬식이 음수(거울 변환)인지 나타냅니다. 배치 키이며 `GPUMeshBatch::_bReverseCulling` 으로 전달됩니다.
             * @details 월드 행렬에서 나오는 값이라 트랜스폼만 바뀐 프레임에도 다시 구한다(`copyCandidateTransforms`). 부호가 바뀌면 배치를 다시 나눈다.
             */
            uint8 _bReverseCulling{ SW_FALSE };
            /** @brief 정적 메시(`MeshComponent::isStatic`)의 후보인지 나타냅니다. 배치 키이며 `GPUMeshBatch::_bStaticShadowCaster` 로 전달됩니다(그림자 캐시가 배치를 가른다). */
            uint8 _bStaticShadowCaster{ SW_FALSE };
            /**
             * @brief LOD 그룹 후보를 디더 변형으로 그리는지입니다(`usesFadeDither`) — 크로스페이드가 켜져 있으면 그룹의 모든 인스턴스가 그 변형이다(전환 중에만 픽셀을 버리고 평소에는 하나도 버리지 않는다).
             * @details 퍼뮤테이션 해시가 달라지므로 배치 키에 이미 들어 있다.
             */
            uint8 _bLODDither{ SW_FALSE };
            /// @brief 정점 애니메이션 시간 오프셋(초)입니다. MeshComponent 가 주고 GPUInstance::_vertexAnimationPhase 로 전달됩니다(배치 키가 아니라 내용).
            /// 컬 반전(1바이트) 뒤의 정렬 빈 공간에 둔다. 앞에 두면 구멍이 생긴다(아래 static_assert).
            float32 _vertexAnimationPhase{ 0.0f };
            /// @brief 패스 · 레이어 · 조명 채널 플래그입니다(`GPUInstance::makeFlags`, PrimitiveRenderFlags 의 그림자 · 메인 패스 · 캡처 · 렌더 레이어 · 조명 채널). GPUInstance::_instanceFlags 로 전달됩니다(배치 키가 아니라 내용).
            uint32 _instanceFlags{ GPUInstance::kDefaultFlags };
            /// @brief 카메라 가림(`MeshComponent::getCameraFade` 를 담은 값)입니다. MeshComponent 가 주고 GPUInstance::_cameraFade 로 전달됩니다(내용). 0 이 아니면 디더 변형이다. 끝의 정렬 빈 자리에 둔다.
            uint32 _cameraFade{ 0 };

            /** @brief 디더 변형으로 그리는지 반환합니다 — 등장 중(1 미만) · LOD 크로스페이드 · 카메라 가림이고 디더 변형이 있는 분류(`RenderState::supportsFadeDither`)일 때입니다. */
            bool usesFadeDither() const
            {
                return ( _appearance < 1.0f || _bLODDither != SW_FALSE || _cameraFade != 0u ) && RenderState::supportsFadeDither( static_cast<BlendMode>( _blendMode ) );
            }

            /**
             * @brief 재구축이 필요한지 판단하기 위한 필드 단위 비교입니다.
             * @details 지문(후보마다 100여 바이트를 FNV 로 섞은 64비트)을 쓰지 않는다. 지문에는 두 가지 문제가 있다.
             *          (1) 바이트마다 곱셈이 들어가 비교 자체가 수집 비용에 맞먹는다.
             *          (2) 해시가 충돌하면 바뀐 씬을 "그대로" 로 보고 화면이 멈추는데, 재현이 사실상 불가능한 버그가 된다.
             *          어차피 같은 바이트를 다 읽어야 한다면 지문을 만들지 말고
             *          그냥 비교하는 것이 더 싸고 정확하다. 다르면 즉시 빠져나올 수도 있다.
             * @note 부동소수는 float3 와 float4x4 의 `operator==` (isNearlyEqual, 엡실론 비교)가 아니라
             *       비트 단위로 비교한다. 엡실론 비교는 매 프레임 엡실론 미만으로 움직이는 물체를
             *       영원히 "안 바뀜" 으로 보고 화면에 오차를 누적시킨다. 반대로 비트 비교가 틀리는
             *       경우(-0.0 과 0.0 을 다르게 봄)는 불필요한 재구축일 뿐이라 안전하다.
             *       비교 대상 블록은 모두 float 이 연속이라 패딩이 끼지 않는다.
             */
            bool operator==( const DrawCandidate& other ) const
            {
                return _mesh == other._mesh && _material == other._material && _instance == other._instance &&
                       _sectionFirstIndex == other._sectionFirstIndex && _sectionIndexCount == other._sectionIndexCount &&
                       _blendMode == other._blendMode && _spinSeed == other._spinSeed && _sprite == other._sprite && _customData == other._customData && _highlight == other._highlight && _skinSlot == other._skinSlot &&
                       _motionKey == other._motionKey && _instanceFlags == other._instanceFlags && _cameraFade == other._cameraFade &&
                       Memory::compare( &_vertexAnimationPhase, &other._vertexAnimationPhase, sizeof( _vertexAnimationPhase ) ) == 0 &&
                       Memory::compare( &_appearance, &other._appearance, sizeof( _appearance ) ) == 0 &&
                       _permutationHash == other._permutationHash && _lodContentID == other._lodContentID && _bLODDither == other._bLODDither && _sortKey == other._sortKey &&
                       _bReverseCulling == other._bReverseCulling && _bStaticShadowCaster == other._bStaticShadowCaster &&
                       Memory::compare( &_world, &other._world, sizeof( _world ) ) == 0 &&
                       Memory::compare( &_boundsCenter, &other._boundsCenter, sizeof( _boundsCenter ) ) == 0 &&
                       Memory::compare( &_boundsRadius, &other._boundsRadius, sizeof( _boundsRadius ) ) == 0;
            }
            /** @brief operator== 의 부정입니다. */
            bool operator!=( const DrawCandidate& other ) const { return ( *this == other ) == false; }
            /** @brief 깊이 순 투명 꼬리에 서는 후보면 true 입니다. */
            bool isTransparent() const { return static_cast<BlendMode>( _blendMode ) == BlendMode::Transparent; }

            /**
             * @brief 배치가 묶이는 기준(메시, 머티리얼, 인스턴스, 블렌드, 퍼뮤테이션 해시, 컬 반전)이 같은지 확인합니다. 트랜스폼은 보지 않습니다.
             * @details 불투명 배치는 이 여섯 가지로만 나뉘고 정렬된다. 컬 반전은 월드 행렬식의 부호뿐이라 이동, 회전, 양수 스케일로는 바뀌지 않는다. 물체가 움직이기만 했다면
             *          배치 구성은 한 글자도 바뀌지 않으므로 다시 나누고 다시 정렬할 이유가 없다.
             *          움직이는 씬에서 남는 유일한 O(N log N) 이 그 정렬이다.
             */
            bool hasSameBatchKey( const DrawCandidate& other ) const { return _mesh == other._mesh && hasSameBatchKeyExceptMesh( other ); }
            /**
             * @brief 메시 말고 배치 키(머티리얼, 인스턴스, 블렌드, 퍼뮤테이션 해시, 컬 반전)가 같은지 확인합니다.
             * @details 메시만 바뀐 후보(지형 청크의 LOD 교체 — 청크마다 새 메시)는 인스턴스 하나짜리 배치면 배치를 다시 나누지 않고 그 배치의 메시만
             *          바꾼다(`swapSingleInstanceBatchMeshes`). PSO · 머티리얼 버퍼를 정하는 값은 모두 여기 있고 메시는 정점 구간만 정한다.
             */
            bool hasSameBatchKeyExceptMesh( const DrawCandidate& other ) const
            {
                return _material == other._material && _instance == other._instance && _sectionFirstIndex == other._sectionFirstIndex &&
                       _sectionIndexCount == other._sectionIndexCount && _blendMode == other._blendMode && _permutationHash == other._permutationHash &&
                       _lodContentID == other._lodContentID && _bReverseCulling == other._bReverseCulling && _bStaticShadowCaster == other._bStaticShadowCaster;
            }
        };
        /// @brief 후보는 프리미티브마다 하나라 패딩이 곧 메모리 대역폭입니다. 필드 크기의 합을 정렬 단위로 올린 값을 넘으면(필드 사이에 구멍이 생기면) 빌드를 멈춥니다.
        static_assert( sizeof( DrawCandidate ) <= ( sizeof( float4x4 ) + sizeof( float3 ) * 2 + sizeof( float32 ) * 2 + sizeof( uint32 ) * 9 +
                                                    sizeof( shared_ptr<Mesh> ) * 3 + sizeof( GPUSpriteInstanceData ) + sizeof( InstanceCustomData ) + sizeof( uint64 ) * 2 + sizeof( IdentityToken ) +
                                                    sizeof( uint8 ) * 3 + sizeof( float32 ) * 2 + alignof( DrawCandidate ) - 1 ) /
                                                      alignof( DrawCandidate ) * alignof( DrawCandidate ),
                       "DrawCandidate has padding between fields (or a field was added without adding its size here)" );

        /**
         * @brief 전체 수집이 프리미티브 슬롯마다 남기는 표시(비트)입니다.
         * @details 워커가 자기 슬롯을 채우면서 지난 후보와의 비교까지 한 번에 끝낸다. 직렬 패스로
         *          해시 기록과 배치 키 비교를 하려고 같은 슬롯들을 다시 지나가지 않는다.
         *          해시는 (머티리얼, 인스턴스, 퍼뮤테이션 세대)의 함수라 셋이 같으면 지난 값이 그대로 맞다.
         *          Release 에서 큐브 8000개가 모두 이동하는 300프레임을 2회 측정한 결과, 빌드 p50 이 786/851 → 720/720µs, 배치 키 비교가
         *          65~81 → 0 이 되었고 수집은 늘지 않았다(245/262 → 229/245). raw 채우기는 여기 넣지 않는다(`collectAllCandidates` 본문 주석).
         */
        ENUM( Flags )
        enum class CollectFlag : uint8
        {
            None            = 0,
            Included        = 1u << 0, ///< 후보에 실린다.
            NeedsHashRecord = 1u << 1, ///< 해시를 직렬 구간에서 기록해야 한다(머티리얼, 인스턴스, 세대 중 하나가 달라졌다).
            KeySame         = 1u << 2, ///< 지난 후보와 배치 키가 같다.
            ContentSame     = 1u << 3, ///< 지난 후보와 내용이 전부 같다.
            MaterialPending = 1u << 4, ///< 머티리얼이 아직 초기화되지 않아 실리지 않았거나 씬 기본 머티리얼로 실렸다(다음 빌드에 그 칸만 다시 본다).
        };
        /** @brief 프리미티브 하나를 후보로 채운 결과입니다. */
        ENUM()
        enum class CandidateFillResult : uint8
        {
            Included,        ///< 후보에 실린다
            Excluded,        ///< 그리지 않는다(안 보임 · 비활성 · 메시 없음 · 머티리얼 없음)
            MaterialPending, ///< 머티리얼이 아직 초기화되지 않아 이번에는 싣지 않는다 — 그 칸을 다음 빌드에 다시 본다
            StandIn,         ///< 머티리얼을 읽는 중이라 씬 기본 머티리얼로 싣는다 — 그 칸을 다음 빌드에 다시 본다
        };
        /** @brief 후보에 실리는 결과면 true 입니다. */
        [[nodiscard]] static constexpr bool isDrawn( CandidateFillResult fill ) { return fill == CandidateFillResult::Included || fill == CandidateFillResult::StandIn; }
        /** @brief 머티리얼이 준비됐는지 다음 빌드가 다시 볼 결과면 true 입니다. */
        [[nodiscard]] static constexpr bool isAwaitingMaterial( CandidateFillResult fill ) { return fill == CandidateFillResult::MaterialPending || fill == CandidateFillResult::StandIn; }

        /** @brief 후보 배열에 실리지 않은 프리미티브의 표시입니다. */
        static constexpr uint32 kInvalidCandidateIndex = constant::InvalidIndex::kUint32;

        struct SortKey
        {
            Mesh*             _pMesh{ nullptr };
            uint32            _sectionFirstIndex{ 0 }; ///< 같은 메시의 다른 구간은 다른 배치다(DrawCandidate::_sectionFirstIndex)
            uint32            _sectionIndexCount{ 0 };
            Material*         _pMaterial{ nullptr };
            MaterialInstance* _pInstance{ nullptr };
            uint64            _lodContentKey{ 0 }; ///< LOD 그룹이면 메시 내용 토큰의 숫자 키(`DrawCandidate::_lodContentID` 가 들고 있다). 같은 메시가 제자리에서 다시 읽히면 옛 단계 구간의 배치에 섞이지 않는다
            /**
             * @brief (셰이더 경로 + define) 해시입니다. 배치가 쓸 PSO 를 정합니다.
             * @details 대표 머티리얼 포인터로는 대신할 수 없다. 합치기가 켜지면 대표는 "이 퍼뮤테이션을
             *          처음 가져온 머티리얼" 인데, 퍼뮤테이션이 인스턴스에서 오면 부모가 같아 대표도
             *          같아진다. 서로 다른 셰이더로 그려야 할 것들이 한 배치로 합쳐진다. 해시를 키에 직접
             *          넣어야 갈라진다(그렇지 않으면 런타임에 인스턴스의 정적 스위치를 바꾸는 경로가 조용히 죽는다).
             */
            uint64 _permutationHash{ 0 };
            /** @brief 컬 모드를 뒤집어 그리는지(거울 변환) 나타냅니다. 퍼뮤테이션과 함께 PSO 를 정하므로 키입니다. */
            uint8 _bReverseCulling{ SW_FALSE };
            /** @brief 정적 메시의 배치인지 나타냅니다. 그림자 캐시가 정적과 움직이는 배치를 가르므로 키입니다. */
            uint8 _bStaticShadowCaster{ SW_FALSE };
            /** @brief 불투명 그리기 띠입니다(`Material::getOpaqueDrawOrder`). 차례보다 앞선 첫 키이고, 차례와 같이 머티리얼마다 하나라 비교에는 넣지 않는다. */
            OpaqueDrawOrder _drawBand{ OpaqueDrawOrder::Ordinary };
            /** @brief 그리기 순서입니다. 불투명 정렬의 첫 키이고(스텐실 마스크는 받는 쪽보다 먼저 그려야 한다), 값이 같은 퍼뮤테이션 안에서 하나라 비교에는 넣지 않는다. */
            int32 _renderQueue{ 0 };
            /** @brief 머티리얼의 에셋 id 해시입니다(`Material::getAssetIDHash`). 머티리얼 포인터에서 나온 값이라 비교 · 해시에는 넣지 않는다. */
            uint64 _materialOrder{ 0 };
            /** @brief 메시의 에셋 id 해시입니다(`Mesh::getSourceAssetHash`). 메시 포인터에서 나온 값이라 비교 · 해시에는 넣지 않는다. */
            uint64 _meshOrder{ 0 };
            /** @brief 키의 메시를 바꾸고 메시 순서(`_meshOrder`)를 함께 맞춥니다. 메시 바꾸기가 키를 고치는 길은 이것뿐입니다. */
            void setMesh( Mesh* pMesh );
            /** @brief 메시(구간 · LOD 내용), 머티리얼, 인스턴스, 퍼뮤테이션, 컬 반전이 같은지 비교합니다. */
            bool operator==( const SortKey& other ) const
            {
                return _pMesh == other._pMesh && _lodContentKey == other._lodContentKey && _sectionFirstIndex == other._sectionFirstIndex && _sectionIndexCount == other._sectionIndexCount &&
                       _pMaterial == other._pMaterial && _pInstance == other._pInstance && _permutationHash == other._permutationHash &&
                       _bReverseCulling == other._bReverseCulling && _bStaticShadowCaster == other._bStaticShadowCaster;
            }
            /** @brief `operator==` 와 같은 필드의 해시입니다(차례 · 띠는 비교에 없어 해시에도 없다). 배치 키 표(`OpaqueBatchKeyIndex`)의 맵이 쓴다. */
            uint64 computeHash() const
            {
                const uint64 sectionKey = ( static_cast<uint64>( _sectionFirstIndex ) << 32 ) | _sectionIndexCount;
                const uint64 flagKey    = ( static_cast<uint64>( _bReverseCulling ) << 8 ) | _bStaticShadowCaster;
                return Hash::compute<HashAlgorithm::Local>( _pMesh, _lodContentKey, sectionKey, _pMaterial, _pInstance, _permutationHash, flagKey );
            }
            /**
             * @brief 실행과 무관한 값(띠 → 차례 → 퍼뮤테이션 → 컬 반전 → 정적 그림자 → 머티리얼 에셋 → 메시 에셋 → 구간)으로 @p other 와 견줍니다. 앞이면 음수, 뒤면 양수입니다.
             * @details 0 이면 값으로는 가를 수 없다 — 같은 키이거나, 에셋 해시가 같은 다른 머티리얼 · 메시(절차 생성은 0), 인스턴스만 다른 키다. 그 차례는 순위(그 주소를 처음 쓴 칸)가
             *          정하고(`SortEntry::isDrawnBefore`), 순위는 구성원이 드나들면 바뀌므로 구성원 고치기는 그 주소를 건드리면 배치를 다시 줄 세운다(`_uniqueRankTieAddress`).
             *          언리얼 FMeshDrawCommand 정렬 키의 상태 순서 · 유니티 SRP Batcher 의 셰이더 → 머티리얼 순서와 같은 자리이고, 주소 대신 에셋 id 를 써 실행마다 같다.
             */
            int32 compareDrawOrder( const SortKey& other ) const
            {
                if ( _drawBand != other._drawBand )
                    return _drawBand < other._drawBand ? -1 : 1;
                if ( _renderQueue != other._renderQueue )
                    return _renderQueue < other._renderQueue ? -1 : 1;
                if ( _permutationHash != other._permutationHash )
                    return _permutationHash < other._permutationHash ? -1 : 1;
                if ( _bReverseCulling != other._bReverseCulling )
                    return _bReverseCulling < other._bReverseCulling ? -1 : 1;
                if ( _bStaticShadowCaster != other._bStaticShadowCaster )
                    return _bStaticShadowCaster < other._bStaticShadowCaster ? -1 : 1;
                if ( _materialOrder != other._materialOrder )
                    return _materialOrder < other._materialOrder ? -1 : 1;
                if ( _pMaterial != other._pMaterial )
                    return 0;
                if ( _meshOrder != other._meshOrder )
                    return _meshOrder < other._meshOrder ? -1 : 1;
                if ( _pMesh != other._pMesh )
                    return 0;
                if ( _sectionFirstIndex != other._sectionFirstIndex )
                    return _sectionFirstIndex < other._sectionFirstIndex ? -1 : 1;
                if ( _sectionIndexCount != other._sectionIndexCount )
                    return _sectionIndexCount < other._sectionIndexCount ? -1 : 1;
                return 0;
            }
        };

    private:
        /**
         * @class OpaqueBatchKeyIndex
         * @brief 불투명 배치 번호 → 나누기 키와, 키 → 배치 번호 맵을 한 몸으로 둡니다(언리얼 FMeshDrawCommand 캐시의 상태 버킷 · 유니티 GPU Resident Drawer 의 배치 키 해시).
         * @details 구성원 고치기는 들어오는 후보마다 키로 배치를 찾는다 — 예전에는 배치를 하나씩 훑어 드나듦 × 배치 수였다. 표와 맵을 고치는 길은 아래 함수뿐이라 둘이 어긋날 수 없다.
         *          LOD 단계 배치는 메시가 널인 빈 키라 맵에 넣지 않는다(어떤 후보와도 같지 않다). 같은 키의 배치가 둘이면(메시 바꾸기 뒤) 맵은 먼저 든 것을 가리킨다 — 어느 쪽에 넣어도 맞다.
         */
        class OpaqueBatchKeyIndex
        {
        public:
            void clear()
            {
                _listKey.clear();
                _mapKeyToBatch.clear();
            }
            /** @brief 다음 번호의 배치 키를 붙입니다. 빈 키(LOD 단계 배치)는 맵에 넣지 않습니다. */
            void append( const SortKey& key )
            {
                if ( key._pMesh != nullptr )
                    _mapKeyToBatch.emplace( key, static_cast<uint32>( _listKey.size() ) );
                _listKey.push_back( key );
            }
            /** @brief 키 @p key 의 배치 번호입니다. 없으면 `constant::InvalidIndex::kUint32` 입니다. */
            uint32 find( const SortKey& key ) const
            {
                const auto it = _mapKeyToBatch.find( key );
                return it != _mapKeyToBatch.end() ? it->second : constant::InvalidIndex::kUint32;
            }
            /** @brief 배치 @p batchIndex 의 키 메시를 바꿉니다(`swapSingleInstanceBatchMeshes`). 맵도 새 키로 옮깁니다. */
            void replaceMesh( uint32 batchIndex, Mesh* pMesh )
            {
                SortKey&   key = _listKey[batchIndex];
                const auto it  = _mapKeyToBatch.find( key );
                if ( it != _mapKeyToBatch.end() && it->second == batchIndex )
                    _mapKeyToBatch.erase( it );
                key.setMesh( pMesh );
                if ( pMesh != nullptr )
                    _mapKeyToBatch.emplace( key, batchIndex );
            }
            /** @brief 머리 배치의 키를 붙이고, 뒤따른 LOD 단계 배치 몫의 빈 키로 길이를 @p batchCount(지금까지 붙인 배치 수)에 맞춥니다. */
            void appendHead( const SortKey& key, size_t batchCount )
            {
                append( key );
                while ( _listKey.size() < batchCount )
                {
                    append( SortKey{} );
                }
            }
            size_t         size() const { return _listKey.size(); }
            const SortKey& operator[]( size_t index ) const { return _listKey[index]; }

        private:
            vector<SortKey>                _listKey;
            unordered_map<SortKey, uint32> _mapKeyToBatch;
        };

        /**
         * @brief 불투명 정렬 항목입니다. 키의 값(`SortKey::compareDrawOrder`)으로 줄 세우고, 값이 같은 다른 머티리얼 · 메시 · 인스턴스는 그 주소를 처음 쓴 후보 칸 번호(순위)로 가른다.
         * @details 포인터 값으로 줄 세우면 힙 주소가 프로세스마다 달라 그리기 순서가 실행마다 바뀐다. 그러면 맞닿은 면(같은 깊이)에서 어느 물체가 이기는지가 달라져
         *          같은 장면이 프로세스마다 다른 화소를 낸다. 순위는 구성원에 따라 바뀌므로 에셋 id 해시가 먼저다(구성원 고치기가 배치 차례를 그대로 둘 수 있다).
         */
        struct SortEntry
        {
            SortKey _key;
            uint32  _sourceIndex{ 0 };
            uint32  _materialRank{ 0 };
            uint32  _meshRank{ 0 };
            uint32  _instanceRank{ 0 };

            /**
             * @brief 불투명 나누기 정렬 순서입니다. 띠 → 차례 → 퍼뮤테이션 → 컬 반전 → 정적 그림자 → 머티리얼 에셋 → 머티리얼 순위 → 메시 에셋 → 메시 순위 → 구간 → 인스턴스 순위 → 칸 번호. 전순서다.
             * @details 키의 포인터 값은 보지 않는다. `compareDrawOrder` 가 0 을 내는 자리마다 앞 순위부터 다르다(다른 머티리얼이면 머티리얼 순위, 같은 머티리얼의 다른 메시면 메시 순위).
             *          같은 키는 여전히 이웃해 멀티 드로우 묶음 길이는 그대로다. 정렬 루프가 원소마다 부르므로 헤더에 둔다(인라인).
             */
            static bool isDrawnBefore( const SortEntry& entryA, const SortEntry& entryB )
            {
                const int32 drawOrder = entryA._key.compareDrawOrder( entryB._key );
                if ( drawOrder != 0 )
                    return drawOrder < 0;
                if ( entryA._materialRank != entryB._materialRank )
                    return entryA._materialRank < entryB._materialRank;
                if ( entryA._meshRank != entryB._meshRank )
                    return entryA._meshRank < entryB._meshRank;
                if ( entryA._instanceRank != entryB._instanceRank )
                    return entryA._instanceRank < entryB._instanceRank;
                return entryA._sourceIndex < entryB._sourceIndex;
            }
        };
        /**
         * @struct InstanceRefreshChunk
         * @brief 전체 제자리 갱신을 청크로 나눠 돌릴 때 청크 하나의 결과입니다.
         * @details 청크는 인스턴스 슬롯의 연속 구간이라 더티 구간(run)도 청크 안에서 만들고, 끝난 뒤
         *          경계가 맞닿는 구간만 이어 붙인다. 회전 인스턴스 수도 청크마다 세어 합친다.
         */
        struct InstanceRefreshChunk
        {
            uint32                _start{ 0 };
            uint32                _end{ 0 };
            uint32                _spinCount{ 0 };
            uint32                _runCount{ 0 };
            uint8                 _bFailed{ SW_FALSE };
            uint8                 _bTooManyRun{ SW_FALSE };
            uint8                 _bHighlightChanged{ SW_FALSE }; ///< 강조 값이 바뀐 칸이 있었다(배치 강조 비트를 다시 센다)
            GPUInstanceDirtyRange _arrRun[GPUInstanceDirtyRange::kMaxRunCount];
        };
        /** @struct DirtyRefreshResult @brief 부분 제자리 갱신에서 더티 항목 하나가 낸 결과입니다. 워커가 제 칸에 쓰고 게임 스레드가 목록 순서로 접습니다(`refreshDirtyInstances`). */
        struct DirtyRefreshResult
        {
            uint8 _bFailed{ SW_FALSE };           ///< 표와 발행본이 어긋났다(다시 나눈다)
            uint8 _bChanged{ SW_FALSE };          ///< 인스턴스 값이 발행본과 다르다(올릴 칸)
            uint8 _bHighlightChanged{ SW_FALSE }; ///< 강조 값이 바뀌었다(배치 강조 비트를 다시 센다)
            uint8 _bSpinAdded{ SW_FALSE };        ///< 회전 시드가 생겼다
            uint8 _bSpinRemoved{ SW_FALSE };      ///< 회전 시드가 없어졌다
        };
        // 투명 꼬리를 자르는 위치(불투명 인스턴스 수 · 원소 항목 수)는 따로 들지 않는다. 경계는 스냅샷의 불투명 배치 수 하나이고
        // 나머지는 그 배치에서 끌어낸다(`GPUSceneSnapshot::getOpaqueInstanceCount`, `BatchElementTable::truncateToBatches`).

    public: // 테스트가 표를 직접 만든다
        /**
         * @class BatchElementTable
         * @brief 배치마다 그 배치의 인스턴스가 쓰는 머티리얼 원소 인덱스(중복 없음)입니다. 배치 하나에 구간 하나이며 스냅샷의 배치 목록과 나란하다.
         * @details 회수 시계 스탬프는 원소에 찍는 것이라 인스턴스 8000개가 아니라 (배치, 원소) 쌍만 돌면 된다.
         *          합치기가 꺼져 있으면 배치당 원소 하나이고, 켜져 있어도 배치당 머티리얼 종류 수만큼이다.
         *          항목과 구간을 함께 고치는 길은 아래 함수뿐이다. 자르는 위치는 배치 수로만 받고 항목 수는 구간에서 끌어내므로
         *          두 목록이 어긋날 수 없다(전에는 불투명 항목 수를 따로 기록해 두고 그 값으로 잘랐다).
         */
        class BatchElementTable
        {
        public:
            /** @brief 원소 인덱스 목록입니다. 배치의 구간(`getBatchRanges`)으로 자릅니다. */
            const vector<uint32>& getElementIndices() const { return _listElementIndex; }
            /** @brief 배치마다 `getElementIndices` 의 구간입니다. 배치 번호와 같은 번호입니다. */
            const vector<GPUInstanceDirtyRange>& getBatchRanges() const { return _listBatchRange; }

            /** @brief 모두 지웁니다. */
            void clear()
            {
                _listElementIndex.clear();
                _listBatchRange.clear();
            }
            /** @brief 다음 배치의 빈 구간을 엽니다. 이후 `appendElement` 는 이 배치에 들어갑니다. */
            void beginBatch()
            {
                ++_batchSerial;
                _listBatchRange.push_back( GPUInstanceDirtyRange{ static_cast<uint32>( _listElementIndex.size() ), 0 } );
            }
            /** @brief 지금 배치에 원소를 붙입니다. 이 배치에 이미 있으면 넣지 않습니다. 배치 안은 칸 순이라 합치기가 켜지면 원소가 번갈아 옵니다. */
            void appendElement( uint32 elementIndex )
            {
                SW_ASSERT( _listBatchRange.empty() == false );
                if ( elementIndex >= _listSeenBatchSerial.size() )
                    _listSeenBatchSerial.resize( elementIndex + 1, 0u );
                if ( _listSeenBatchSerial[elementIndex] == _batchSerial )
                    return;
                _listSeenBatchSerial[elementIndex] = _batchSerial;
                _listElementIndex.push_back( elementIndex );
                ++_listBatchRange.back()._count;
            }
            /** @brief @p other 의 배치 @p batchIndex 구간을 다음 배치로 그대로 붙입니다. */
            void appendBatchFrom( const BatchElementTable& other, uint32 batchIndex )
            {
                SW_ASSERT( batchIndex < other._listBatchRange.size() );
                const GPUInstanceDirtyRange source = other._listBatchRange[batchIndex];
                beginBatch();
                for ( uint32 entry = source._start; entry < source._start + source._count; ++entry )
                {
                    _listElementIndex.push_back( other._listElementIndex[entry] );
                }
                _listBatchRange.back()._count = source._count;
            }
            /** @brief 앞쪽 `batchCount` 개 배치만 남깁니다(투명 꼬리를 다시 붙이기 전). 항목은 남은 마지막 구간의 끝에서 자릅니다. 용량은 남습니다. */
            void truncateToBatches( uint32 batchCount )
            {
                SW_ASSERT( batchCount <= _listBatchRange.size() );
                const uint32 entryCount = ( batchCount == 0 ) ? 0u : _listBatchRange[batchCount - 1]._start + _listBatchRange[batchCount - 1]._count;
                _listElementIndex.resize( entryCount );
                _listBatchRange.resize( batchCount );
            }

        private:
            vector<uint32>                _listElementIndex;
            vector<GPUInstanceDirtyRange> _listBatchRange;
            vector<uint64>                _listSeenBatchSerial; ///< 원소 번호마다 마지막으로 넣은 배치의 일련 번호
            uint64                        _batchSerial{ 0 };    ///< `beginBatch` 마다 는다. 지우거나 잘라도 되돌리지 않는다
        };

        /**
         * @class ParticleSorter
         * @brief 입자 그리기(방출기)와 방출기 안 입자의 순서를 스냅샷의 입자 한 벌(`GPUSceneSnapshot::Particles`)에 만듭니다.
         * @details GPU 정렬 일 · GPU 순서 칸은 주 시점 구간이 앞, 추가 뷰 구간이 뒤다. 주 구간의 길이를 여기가 들고, 추가 뷰를 다시 만들 때 그 뒤를 잘라 쌓이지 않게 한다(`truncateToMain`).
         *          목록만 비우고 길이를 남기면 다음 자르기가 지운 칸을 되살리므로 비우는 함수는 둘을 함께 비우는 `clear` 하나다.
         */
        class SW_API ParticleSorter
        {
        public:
            /** @brief 입자 한 벌과 주 구간 길이 · 나이 순서를 함께 비웁니다. 씬이 입자를 싣기 전에 부릅니다. */
            void clear( GPUSceneSnapshot::Particles& outParticles );
            /**
             * @brief 실린 입자 그리기를 주 시점에서 먼 것부터 다시 놓고, 주 투명 배치 사이의 자리와 방출기 안 입자의 순서를 정합니다. 여기까지가 주 구간입니다.
             * @param listBatchHeadKey 주 투명 배치마다 첫 인스턴스의 키(`fillMainBatchHeadKeys`)입니다. 비었으면 입자끼리만 줄 섭니다.
             */
            void sortMain( GPUSceneSnapshot::Particles& inoutParticles, vector_reference<const GPUTransparentSortKey> listBatchHeadKey, const float3& eye, const float3& axis, uint32 defaultSortKey );
            /** @brief 앞서 붙인 추가 뷰 구간을 버리고 주 구간만 남깁니다(나이 순서 구간은 주 구간 안이라 남는다). */
            void truncateToMain( GPUSceneSnapshot::Particles& inoutParticles ) const;
            /**
             * @brief 입자 그리기마다 @p eye · @p axis 의 키를 채워 그리는 순서로 돌려줍니다. 키의 후보 번호 칸은 `_listBatch` 의 번호입니다. 다음 정렬까지만 삽니다.
             * @details 메시 투명 후보와 같은 규칙이고 깊이는 방출기 위치로 잰다(방출기 하나 = 후보 하나). 방출기에는 정렬 레이어가 없어 @p defaultSortKey 하나를 쓴다.
             */
            vector_reference<const GPUTransparentSortKey> sortBatches( const GPUSceneSnapshot::Particles& particles, const float3& eye, const float3& axis, uint32 defaultSortKey );
            /**
             * @brief 뷰 하나(@p eye · @p axis)의 입자 자리마다 정렬하는 방출기(`VFXSortMode`)에 GPU 순서 버퍼의 구간을 잡고 정렬 일(`VFXGPUParticleSortJob`)을 싣습니다 — 렌더 스레드의 컴퓨트가 정렬한다.
             * @details `ViewDepth` 는 이 뷰의 구간을 새로 잡고, 나이 순서는 방출기마다 한 번 잡은 구간을 뷰들이 함께 쓴다(`_listAgeOrder`).
             */
            void assignOrders( GPUSceneSnapshot::Particles& inoutParticles, vector<GPUTransparentParticleSlot>& inoutListSlot, const float3& eye, const float3& axis );

        private:
            vector<GPUTransparentSortKey> _listKey;                ///< 입자 그리기의 정렬 키(주 시점 · 추가 뷰가 차례로 다시 쓴다)
            vector<GPUParticleBatch>      _listSortedBatch;        ///< 입자 그리기를 정렬 순서로 옮겨 담는 작업 배열(`Particles::_listBatch` 와 맞바꾼다)
            vector<VFXParticleOrder>      _listAgeOrder;           ///< 방출기(정렬 뒤 번호)마다 나이 순서 구간. 뷰와 무관해 한 번만 만든다
            uint32                        _mainGPUSortCount{ 0 };  ///< 주 구간까지의 GPU 정렬 일 수
            uint32                        _mainGPUOrderCount{ 0 }; ///< 주 구간까지의 GPU 순서 칸 수
        };

        /**
         * @class StaticShadowTracker
         * @brief 정적 그림자 세대(`GPUSceneSnapshot::_staticShadowGeneration`)를 올릴 때를 정합니다. 그림자 캐시가 이 값이 바뀌면 캐시 층을 다시 그린다.
         */
        class SW_API StaticShadowTracker
        {
        public:
            /**
             * @brief 더티 칸(@p listDirtySlot 렌더 상태 · @p listTransformDirtySlot 월드 행렬)에 정적 메시가 있거나 있었으면 세대를 올립니다. `consumeDirty` 바로 뒤에 부른다.
             * @details 등록 · 해제 · 정적 바꾸기는 그 칸을 더티로 올리므로 더티 칸만 본다. 칸 영역이 늘거나 레지스트리가 바뀐 때(배치 세대)만 모든 칸을 견준다.
             */
            void updatePrimitives( const PrimitiveRegistry& primitives, const vector<uint32>& listDirtySlot, const vector<uint32>& listTransformDirtySlot, GPUSceneSnapshot& inoutSnapshot );
            /**
             * @brief 지난 빌드 뒤 텍스처가 도착했고(`TextureCache::getLoadedCount`) 그림자의 모양을 텍스처가 정하는 머티리얼이 있으면 세대를 올립니다.
             * @details 도착 전에 그린 캐시 층은 자리 텍스처의 알파로 오려졌다. 도착은 SRV 번호를 바꾸지 않아 프리미티브 더티가 없다 — 정지한 씬에서는 영영 그대로였다.
             */
            void updateTextures( GPUSceneSnapshot& inoutSnapshot );

        private:
            vector<const MeshComponent*> _listStaticPrimitive;     ///< 메시 칸마다 지난번에 본 정적 메시(정적이 아니거나 빈 칸은 nullptr). 견주기만 하고 따라가지 않는다
            uint64                       _layoutGeneration{ 0 };   ///< `_listStaticPrimitive` 를 맞춘 칸 배치 세대
            uint64                       _textureLoadedCount{ 0 }; ///< 마지막으로 본 텍스처 도착 수
        };

    private:
        /** @brief `populateFromScene` 의 메시 쪽입니다(프리미티브 수집 · 나누기 · 투명 정렬). 바뀐 것이 없거나 후보가 없으면 일찍 끝난다. */
        void populateMeshesFromScene( Scene* pScene, const float3& cameraPosition );
        /** @brief 레지스트리 칸 @p slot 의 후보가 실렸는지 반환합니다(후보 번호 = 칸 번호, 실리지 않은 칸은 구멍). */
        bool isCandidateIncluded( uint32 slot ) const { return slot < _listPrimitiveToCandidate.size() && _listPrimitiveToCandidate[slot] != kInvalidCandidateIndex; }
        /** @brief 키 @p key 의 머티리얼 · 메시 · 인스턴스 중 지난 나누기에서 순위가 차례를 가른 주소가 있으면 true 입니다(`_uniqueRankTieAddress`). */
        FUNCTION( TestCallable )
        bool isRankTieKey( const SortKey& key ) const
        {
            return _uniqueRankTieAddress.empty() == false && ( isRankTieAddress( key._pMaterial ) || isRankTieAddress( key._pMesh ) || isRankTieAddress( key._pInstance ) );
        }
        /** @brief 주소 @p pAddress(머티리얼 · 메시 · 인스턴스)가 지난 나누기에서 순위로 차례를 갈랐으면 true 입니다(`_uniqueRankTieAddress`). */
        bool isRankTieAddress( const void* pAddress ) const { return ContainerUtil::contains( _uniqueRankTieAddress, pAddress ); }
        /** @brief 더티 칸만 제자리에서 다시 채웁니다(더하기 · 지우기 · 실릴지 바뀜도 그 칸만 고친다). 칸이 번호 공간 밖이면 되돌리고 `_bPartialDone == false` 입니다. */
        [[nodiscard]] MeshCollectResult collectDirtyCandidatesInPlace( const MeshCollectInput& input );
        /** @brief 모든 슬롯을 다시 채우고(임계값을 넘으면 병렬) 지난 프레임과 칸마다 비교한 뒤 칸 표를 새로 씁니다(후보 번호 = 칸 번호). */
        [[nodiscard]] MeshCollectResult collectAllCandidates( const MeshCollectInput& input );
        /** @brief 전체 수집이 남긴 칸 표시로 칸 표를 새로 쓰고(옮기지 않는다 — 실리지 않은 칸은 구멍), 지난 프레임과 같은지를 하나로 줄입니다(직렬 구간). */
        [[nodiscard]] MeshCollectResult compactCollectedCandidates( const MeshCollectInput& input, uint32 primitiveCount, bool bPreviousAligned );
        /** @brief 레지스트리 칸 @p slot 에 들어온 차례입니다(메시 칸은 `PrimitiveRegistry::getPrimitiveSerials`, 인스턴스 항목은 `PrimitiveInstanceEntry::_serial`). */
        static uint32 readSlotSerial( const MeshCollectInput& input, uint32 slot );
        /** @brief 후보의 raw 페이로드를 채우고(@p bOnlyDirtySlots 면 더티 슬롯만), @p bSkipPartition 이 아니면 분할 테이블을 다시 짓습니다. */
        FUNCTION( TestCallable )
        void fillPayloadsAndPartition( bool bOnlyDirtySlots, bool bSkipPartition );
        /**
         * @brief 투명을 정렬하고 배치를 제자리 갱신하거나(키 그대로) 구성원만 고치거나(@p bTryMembershipPatch) 다시 지은 뒤 쓰지 않는 머티리얼 원소를 놓습니다.
         * @details 다시 지을 때 분할 테이블이 낡았으면(구성원 고치기 뒤) 먼저 다시 짓는다.
         */
        FUNCTION( TestCallable )
        void rebuildBatches( const float3& cameraPosition, bool bBatchKeysSame, bool bPartialCollect, bool bTryMembershipPatch );
        /**
         * @brief 부분 수집에서 후보가 배치에 드나들기만 했으면 다시 나누지 않고 그 배치의 구성원만 고칩니다(언리얼 FScene 의 프리미티브 더하기 · 빼기, 유니티 GPU Resident Drawer 의 배치 인스턴스 목록).
         * @details 투명 칸은 꼬리(이미 `updateTransparentMembers` 가 고친 차례)만 다시 방출한다. 불투명 배치는 투명이 드나들어도 그대로다.
         *          들어온 칸 · 빠진 칸만 인스턴스 배열에 쓰고 바뀐 칸 구간으로 싣는다. 키가 바뀐 칸은 옛 배치에서 빠지고 새 배치에 들어온다.
         *          처음 보는 키의 새 배치가 생기거나, 배치가 비거나, 순위로 갈린 주소를 쓰는 칸이 드나들면 배치만 다시 줄 세운다(`reorderOpaqueBatches`) — 인스턴스는 정렬하지 않는다.
         *          그 밖에는 배치 순서 · 번호가 그대로라 다른 칸의 내용(배치 번호)이 바뀌지 않는다. 표가 어긋났으면 false 이고 부르는 쪽이 처음부터 다시 나눈다.
         *          배치 사이에 여유 칸이 없어 드나든 배치 뒤의 차례가 밀린다 — 차례 목록(uint32)을 O(N) 다시 쓰고 GPU 에는 바뀐 구간만 올린다.
         *          차례 복사가 측정에 드러나면 배치마다 여유 칸(유니티 GRD 의 배치 용량)을 둔다.
         */
        [[nodiscard]] bool patchBatchMembership();
        /** @brief 드나든 칸(`_listMembershipLeave` · `_listMembershipEnter`)만큼 투명 인덱스를 고칩니다. 들어온 칸은 끝에 붙고 뒤따르는 `sortTransparent` 가 제자리에 놓습니다. */
        void updateTransparentMembers();
        /**
         * @brief 구성원을 고친 불투명 배치를 처음부터 나눈 차례로 다시 줄 세웁니다. 빈 배치를 버리고 새 배치를 제자리에 끼우고 LOD 단계 배치를 다시 붙입니다.
         * @details 배치마다 키 하나와 첫 칸만 본다. 순위는 그 주소를 처음 쓴 칸이고 배치 안은 칸 순이라, 배치의 첫 칸만으로 `rebuildPartitionTables` 와 같은 순위 · 같은 차례가 나온다.
         *          번호가 바뀐 배치는 `_listScratchRenumberedBatch` 에 남긴다 — 구성원 칸은 제자리 갱신 뒤에 `writeRenumberedBatchMembers` 가 고친다. 투명 꼬리는 버린다(부르는 쪽이 다시 붙인다).
         */
        void reorderOpaqueBatches();
        /** @brief 번호가 바뀐 배치(`_listScratchRenumberedBatch`)의 구성원 칸에 새 배치 번호를 쓰고 바뀐 칸으로 싣습니다. 제자리 갱신이 발행본의 옛 번호를 베끼므로 그 뒤에 부른다. */
        void writeRenumberedBatchMembers( bool& inoutbTooManyRuns );
        /** @brief 이웃한 두 키가 값으로 갈리지 않으면 순위가 가른 주소 둘을 `_uniqueRankTieAddress` 에 더합니다. 같은 값의 다른 주소는 정렬 뒤 이웃하므로 이웃만 보면 모두 잡힌다. */
        void appendRankTieAddress( const SortKey& keyA, const SortKey& keyB );
        /** @brief 불투명 후보의 나누기 키입니다(`rebuildPartitionTables` · `patchBatchMembership` 이 같은 규칙을 쓴다). 합치기 대표 맵을 채울 수 있어 게임 스레드 전용이다. */
        SortKey makeOpaqueSortKey( const DrawCandidate& candidate );
        /** @brief 후보 하나만 읽어 구한 나누기 키입니다. 키의 머티리얼은 아직 후보의 것이다(대표는 `applyBatchKeyMaterial`). 후보마다 독립이라 워커에서 부른다. */
        static SortKey makeCandidateSortKey( const DrawCandidate& candidate, bool bMergeAcrossMaterials );
        /** @brief 합치기가 켜져 있으면 키의 머티리얼을 그 퍼뮤테이션의 대표로 바꿉니다(`batchKeyMaterial`). 대표는 처음 만난 머티리얼이라 칸 순서로, 게임 스레드에서만 부른다. */
        void applyBatchKeyMaterial( SortKey& inoutKey );
        /** @brief 수집한 인스턴스를 배치로 묶습니다. */
        void populateBatches();
        /**
         * @brief 정렬된 투명 후보를 배치로 방출합니다(populateBatches 의 뒷부분). 불투명 배치 뒤에 이어 붙입니다.
         * @details 전체 재구축과 투명 꼬리만 다시 만드는 경로(`rebuildTransparentTail`)가 이 함수를 함께 쓴다.
         */
        void emitTransparentBatches();
        /**
         * @brief 투명 정렬 순서만 바뀐 프레임에 불투명 접두부는 그대로 두고 투명 꼬리만 다시 방출합니다.
         * @details 투명 인스턴스는 불투명 인스턴스 뒤에 연속으로 놓인다(`GPUSceneSnapshot::getOpaqueInstanceCount`). 접두부는 제자리 갱신이 맡고,
         *          여기서는 꼬리를 잘라 내고 새 순서로 다시 붙인다. 투명 순서만 바뀐 프레임(투명 물체가 흔들리는 씬에서는 거의
         *          매 프레임)에 불투명까지 통째로 다시 만들지 않으려는 것이다.
         * @note 접두부 갱신과 같은 병렬 구간에서 돈다(`refreshInstancesInPlace` 의 블록 0). 워커에서 실행될 수도 있다.
         *       쓰기 슬롯의 [0, 불투명 인스턴스 수) 는 워커들이 포인터로 쓰는 중이라 건드리지 않는다. 자르고 뒤에 붙일 뿐이고,
         *       붙일 공간은 호출하는 쪽이 미리 확보해 둔다(재할당이 없다). 접두부 청크가 읽는 것(발행본, raw, 원천 인덱스의 접두부)도
         *       쓰지 않는다. 여기에 접두부를 건드리는 코드를 추가하면 레이스가 생긴다.
         */
        void rebuildTransparentTail();
        /**
         * @brief 배치 키에 쓸 머티리얼입니다. 합치기가 켜져 있으면 같은 퍼뮤테이션의 대표 머티리얼을, 아니면 그 머티리얼 자신을 반환합니다.
         * @details 대표는 재구축할 때마다 처음 만난 머티리얼이다(_mapShaderRepresentative). 재구축 여부는 후보 자체를 비교해 판단하므로 대표가 바뀌어도 상관없다.
         *          불투명 나누기만 이 함수를 부른다. 투명 방출은 해시가 같다는 것까지 확인한 뒤라 맵 없이 같은 답을 낸다(`emitTransparentBatches`).
         *          대표는 퍼뮤테이션 단위다. 같은 .hlsl 이라도 정적 스위치가 다르면 다른 셰이더이므로 합칠 수 없다.
         */
        Material* batchKeyMaterial( Material* pMaterial, uint64 permutationHash );
        /**
         * @brief 투명 인덱스를 카메라 거리순(먼 것에서 가까운 것 순서)으로 정렬합니다.
         * @details 후보에서 키를 채우는 것만 여기서 하고, 정렬은 `GPUTransparentSorter::sortKeys` 가 한다. 지난 프레임의 순서에서
         *          삽입 정렬로 시작하고, 이동 횟수가 원소당 `GPUTransparentSorter::kTransparentInsertionMovesPerElement` 를 넘으면
         *          std::sort 로 넘어간다. 순서는 전순서이므로 어느 쪽이든 결과가 같다.
         */
        void sortTransparent( const float3& cameraPosition );
        /** @brief 불투명 인덱스 테이블과 투명 인덱스 테이블을 후보에서 다시 만듭니다. */
        FUNCTION( TestCallable )
        void rebuildPartitionTables();
        /**
         * @brief 씬 서브시스템이 낸 입자(`ISceneParticleSink`, VFX 는 `SceneVFXProviderSubsystem`)로 방출기마다 그리기 하나(`GPUParticleBatch`)를 채우고 주 시점에서 먼 것부터 놓습니다.
         * @details 정렬 규칙은 메시 투명 후보와 같다(`GPUTransparentSorter::makeTransparentSortKey` · `isDrawnBefore`, 깊이는 방출기 위치). 입자가 없는 방출기는 싣지 않는다.
         *          메시 투명 배치(발행된 꼬리)와 비교해 입자마다 주 투명 순서 안의 자리도 정한다(`ParticleSorter::sortMain`). GPU 메시 방출기는 배치 항목마다 이번에 발행된 인스턴스 칸을 찾아 싣는다. 메시 쪽이 끝난 뒤 부른다.
         */
        void populateParticleBatches( const GameObjectManager& objects, const float3& cameraPosition );
        /**
         * @brief 주 투명 배치마다 첫 인스턴스(주 순서에서 가장 먼저 그리는 것)의 키를 채웁니다. 발행된 인스턴스와 꼬리 순서(`_listBuiltTransparentIndex`)를 읽습니다.
         * @details 꼬리 안에서 찾지 못하는 배치는 `GPUTransparentSorter::kNoBatchHeadLayer` 키를 받는다(모든 입자가 그 앞에 선다).
         */
        void fillMainBatchHeadKeys( const float3& cameraPosition, vector<GPUTransparentSortKey>& outListKey ) const;
        /** @brief 투명 꼬리 원소 @p tailIndex(꼬리 시작 기준)의 정렬 레이어 키입니다. 기본 키 표시는 @p defaultSortKey 로 풉니다. */
        uint32 resolveTailSortLayer( uint32 tailIndex, uint32 defaultSortKey ) const;
        /** @brief 투명 꼬리 원소 @p tailIndex 의 그리기 순서(띠 · 차례)를 @p inoutKey 에 씁니다. */
        void writeTailDrawOrder( uint32 tailIndex, GPUTransparentSortKey& inoutKey ) const;
        /**
         * @brief 투명 꼬리 원소 @p tailIndex(꼬리 시작 @p tailBase 기준)의 정렬 키를 시점 @p eye · 축 @p axis 로 만듭니다(바운드 중심 → 레이어 → 깊이 → 띠 · 차례).
         * @details 주 뷰의 머리 키와 추가 뷰의 꼬리 키가 같은 규칙을 쓴다. 후보 번호 칸에는 @p orderIndex 를 넣는다. @p listInstance 는 발행본(칸 순)이다.
         */
        GPUTransparentSortKey makeTailSortKey( uint32 tailBase, uint32 tailIndex, const vector<GPUInstance>& listInstance, const float3& eye, const float3& axis, uint32 defaultSortKey,
                                               uint32 orderIndex ) const;
        /** @brief 후보 머티리얼의 반투명 그리기 순서(띠 · 차례)를 @p inoutKey 에 씁니다(머티리얼이 없으면 보통 띠 · 차례 0). */
        static void writeCandidateDrawOrder( const DrawCandidate& candidate, GPUTransparentSortKey& inoutKey );
        /** @brief 후보 머티리얼의 그리기 순서입니다(머티리얼이 없으면 0). 후보에 칸을 두지 않는다 — 퍼뮤테이션 해시에 섞여 있어 바뀌면 후보가 달라진다. */
        [[nodiscard]] static int32 getCandidateRenderQueue( const DrawCandidate& candidate );
        /**
         * @brief 배치를 다시 나누지 않고 인스턴스 값만 제자리에서 갱신합니다.
         * @details 배치 키가 그대로일 때 쓴다. 그러면 불투명 접두부의 배치와 각 원소의
         *          `_meshBatchIndex`, `_materialIndex` 가 그대로이므로 바뀐 것은 트랜스폼, 바운드, 회전 시드뿐이다.
         *          투명 정렬 순서가 바뀌었으면 투명 꼬리만 다시 만든다(`rebuildTransparentTail`).
         * @return 갱신했으면 true 입니다. 조건이 맞지 않아 전체 재구축이 필요하면 false 입니다.
         */
        bool refreshInstancesInPlace( bool bPartialCollect );
        /** @brief 바뀐 칸이 후보 수의 4분의 1 이상이면 true 입니다. 그때는 바뀐 칸만 고치는 것보다 모든 칸을 새로 쓰는 것(`refreshAllInstancesParallel`)이 싸다. */
        bool shouldRefreshAllInstances() const { return _listDirtyPrimitive.size() * 4 >= _listScratchCandidate.size(); }
        /**
         * @brief 전체 제자리 갱신입니다. 접두부를 청크로 나눠 병렬로 고치고(@p bRebuildTail 이면 블록 0 이 투명 꼬리) 청크의 더티 구간을 잇습니다. 청크가 실패하면 false 입니다.
         * @param publishedOpaqueBatchCount 발행본의 불투명 배치 수입니다. 꼬리를 다시 만들 때 배치 번호가 이 이상인 칸은 꼬리 재방출이 쓴다.
         * @param pSkipFlag                 구성원 고치기가 이미 쓴 칸의 표시입니다(칸 순). 표시된 칸은 건드리지 않습니다.
         */
        [[nodiscard]] bool refreshAllInstancesParallel( const vector<GPUInstance>& listPublishedInstance, size_t slotCount, bool bRebuildTail, uint32 publishedOpaqueBatchCount,
                                                        bool& inoutbTooManyRuns, const GPUBatchMemberFlag* pSkipFlag = nullptr );
        /** @brief 다시 방출한 투명 칸 중 발행본과 다른 칸을 더티 구간에 더합니다(구간 상한을 넘으면 @p inoutbTooManyRuns). */
        void appendTransparentTailRun( const vector<GPUInstance>& listPublishedInstance, bool& inoutbTooManyRuns );
        /**
         * @brief 부분 제자리 갱신입니다. 더티 프리미티브가 가리키는 인스턴스만 고치고 회전 인스턴스 수를 증감합니다. 매핑이 어긋나면 false 입니다.
         * @details 칸 쓰기는 항목마다 독립이라 비용이 크면 워커에 나뉜다. 회전 수 · 더티 구간은 목록 순서로 접으므로 직렬과 결과가 같다. 더티 목록에 같은 칸이 두 번 있으면 안 된다.
         */
        [[nodiscard]] bool refreshDirtyInstances( const vector<GPUInstance>& listPublishedInstance, size_t slotCount, bool& inoutbTooManyRuns, const GPUBatchMemberFlag* pSkipFlag = nullptr );
        /** @brief 마지막 발행본에서 칸 @p candidateIndex 가 불투명 배치에 실렸으면 true 입니다. */
        bool isInOpaqueBatch( uint32 candidateIndex ) const;
        /** @brief 칸 목록 @p listSlot 을 목록 순서로 바뀐 칸 구간에 더합니다(직전 구간에 이어지면 늘리고, 구간 상한을 넘으면 @p inoutbTooManyRuns). */
        void appendDirtySlots( span<const uint32> listSlot, bool& inoutbTooManyRuns );
        /**
         * @brief 부분 수집에서 메시만 바뀐 불투명 후보(`_listMeshSwapCandidate`)의 배치를 다시 나누지 않고 그 배치의 메시만 바꿉니다.
         * @details 후보마다 그 배치가 인스턴스 하나뿐이어야 한다(지형 청크는 청크마다 인스턴스 배치 하나다). 같은 메시를 여럿이 쓰는 배치는
         *          새 메시로 갈라야 하므로 나누기가 맡는다. 불투명 인스턴스 슬롯은 정렬된 나누기 항목의 슬롯과 같다(`populateBatches` 가 항목 순서로 방출한다) —
         *          그 슬롯의 나누기 키 메시도 함께 바꿔 다음 전체 방출(`populateBatches`)이 낡은 메시 포인터로 묶지 않게 한다.
         *          새 메시의 에셋 해시로 차례가 바뀌면 다시 나누기로 넘긴다(`canSwapMeshInPlace`). 그대로 두면 그리기 차례가 처음부터 나눈 차례와 갈린다.
         *          렌더 스레드는 배치의 메시에서 정점 풀 구간 · 모프 · VAT 를 매 프레임 다시 구하므로 GT 는 메시와 정점 수만 바꾼다.
         * @return 모든 후보를 바꿨으면 true 입니다. 하나라도 조건이 맞지 않으면 아무것도 바꾸지 않고 false 이며, 부르는 쪽이 배치를 다시 나눈다.
         */
        [[nodiscard]] bool swapSingleInstanceBatchMeshes();
        /**
         * @brief 정렬 항목 @p entryIndex 의 메시를 후보의 지금 메시로 바꿔도 처음부터 나눈 차례가 지금 차례와 같으면 true 입니다(이웃 항목도 후보의 지금 메시로 본다).
         * @details 메시만 바뀌므로 머티리얼이 다른 이웃과의 차례는 그대로다. 같은 머티리얼 이웃과는 값(`SortKey::compareDrawOrder`)으로 엄격히 갈려야 한다.
         *          옛 메시 · 새 메시가 순위로 갈린 주소(`_uniqueRankTieAddress`)면 순위가 바뀔 수 있어 false 다.
         */
        FUNCTION( TestCallable )
        bool canSwapMeshInPlace( uint32 entryIndex ) const;
        /** @brief 재구축 판단 캐시를 무효로 만듭니다. */
        void invalidateBuildCache();

        /**
         * @brief 프리미티브 하나를 후보로 채웁니다. 그릴 수 없으면(안 보임, 비활성, 메시 없음) `Excluded`, 머티리얼이 초기화 전이면 `StandIn` 이나 `MaterialPending` 입니다.
         * @details 전체 수집과 부분 수집이 이 함수를 함께 쓴다. 채우는 규칙이 두 곳으로 갈리면
         *          부분 갱신만 낡은 필드를 남기는데, 그 화면은 대부분의 프레임에서 멀쩡해 보인다.
         */
        CandidateFillResult fillCandidateFromPrimitive( MeshComponent* pMeshComp, Scene* pScene, DrawCandidate& candidate );
        /** @brief 인스턴스 배치의 항목 하나를 후보로 채웁니다. 메시 컴포넌트 버전과 규칙이 같고, 소유권은 배치에 있습니다. */
        CandidateFillResult fillCandidateFromInstanceEntry( const PrimitiveInstanceEntry& entry, Scene* pScene, DrawCandidate& candidate );
        /**
         * @brief 후보의 머티리얼과 블렌드 모드를 정합니다. 메시 컴포넌트 버전과 인스턴스 배치 버전이 같은 규칙을 씁니다.
         * @details 머티리얼이 없으면 인스턴스의 부모 머티리얼을, 그것도 없으면 씬 기본 머티리얼을 쓴다(언리얼의 기본 머티리얼).
         *          인스턴스의 원소 바이트와 퍼뮤테이션은 부모의 레이아웃을 따르므로, 배치의 머티리얼, 그룹, 텍스처, stride 도 부모의
         *          것이어야 한다(씬 기본이 먼저면 인스턴스만 붙은 메시가 두 머티리얼이 섞인 배치가 된다).
         *          블렌드 모드는 머티리얼의 속성이다. 언리얼도 블렌드 모드가 머티리얼 에셋에 있고, 그 값이 셰이더
         *          퍼뮤테이션(불투명, 반투명)을 가른다. 메시가 값을 뒤집을 수 있게 두면 불투명으로 컴파일된 머티리얼을 블렌딩으로
         *          그리는 어긋난 상태가 만들어진다. 그래서 메시 컴포넌트에는 블렌드 칸이 없고, 머티리얼(자기 · 인스턴스 부모 · 씬 기본)이 없는 후보는 싣지 않는다.
         * @param bAllowStandIn 읽는 중(`AsyncLoadState::Pending`)인 머티리얼을 씬 기본 머티리얼로 대신 그려도 되면 true 입니다.
         * @return 후보의 머티리얼이 초기화되지 않았으면(`AsyncLoadState` 가 `Ready` 가 아님) `StandIn`(대신 실음)이나 `MaterialPending`(싣지 않음)입니다. 워커에서 불립니다.
         */
        [[nodiscard]] CandidateFillResult fillCandidateMaterial( DrawCandidate& candidate, Material* pMaterial, Scene* pScene, bool bAllowStandIn );
        /** @brief 후보를 GPU 인스턴스 LOD 그룹으로 그릴 수 있으면 그 단계 구간을 LOD 0 으로 되돌리고 `_lodContentID` 를 기록합니다(아니면 빈 토큰). 블렌드가 정해진 뒤에 부른다. */
        void applyGPULODGroup( DrawCandidate& candidate ) const;
        /** @brief 후보의 퍼뮤테이션 해시를 기록합니다. 게임 스레드 전용입니다(머티리얼의 지연 캐시를 건드립니다). */
        static void assignPermutationHash( DrawCandidate& candidate );
        /**
         * @brief 퍼뮤테이션 변경 기록(`MaterialCache::getPermutationLog`)의 세대 (@p sinceGeneration, @p untilGeneration] 에 바뀐 머티리얼 · 인스턴스를 쓰는 칸을 `_listPermutationDirtySlot` 에 모읍니다.
         * @return 기록이 넘쳤거나 주인을 모르는 변경이 끼었으면 false — 부르는 쪽은 예전처럼 모든 칸을 다시 모은다.
         */
        [[nodiscard]] bool collectPermutationDirtySlots( uint64 sinceGeneration, uint64 untilGeneration );
        /** @brief 후보에서 GPU 인스턴스 페이로드(월드, 바운드, 블렌드, 시드, 스프라이트 프레임과 색)를 채웁니다. 배치와 머티리얼 인덱스는 건드리지 않습니다. */
        FUNCTION( TestCallable )
        static void fillPayload( const DrawCandidate& candidate, GPUInstance& outInstance );
        /** @brief 페이로드에서 월드 행렬이 정하는 칸(월드 · 바운드)만 채웁니다. 트랜스폼만 바뀐 칸은 이것만 바뀝니다(`copyCandidateTransforms`). */
        static void fillPayloadTransform( const DrawCandidate& candidate, GPUInstance& outInstance );
        /**
         * @brief 월드 행렬만 바뀐 프리미티브(`_listTransformDirtyPrimitive`)의 후보와 raw 에 트랜스폼 저장소의 행렬과 바운드 중심을 옮깁니다.
         * @details 컴포넌트, 메시, 머티리얼은 읽지 않는다. 부분 수집 안에서만 부르고, 후보 슬롯은 지난 프레임 것 그대로다
         *          (후보에 실리지 않았던 것은 부르기 전에 렌더 상태 목록으로 넘긴다). 행렬식의 부호(컬 반전)도 다시 구한다.
         * @return 컬 반전이 바뀐 후보가 있으면 true 입니다. 배치 키가 바뀐 것이므로 호출하는 쪽이 배치를 다시 나눕니다.
         */
        FUNCTION( TestCallable )
        [[nodiscard]] bool copyCandidateTransforms( const PrimitiveRegistry& primitives );
        /**
         * @brief 월드 행렬만 바뀐 항목 가운데 지난 프레임 후보에 없는 것(메시가 아직 없었거나 인스턴스 항목)을 렌더 상태 목록으로 넘깁니다.
         * @details 그런 항목은 다시 모아야 후보에 실릴지 알 수 있다. 남은 것만 `copyCandidateTransforms` 가 행렬을 옮긴다. 부분 수집 안에서만 부른다.
         */
        void moveTransformSlotsWithoutCandidate( uint32 meshCount );
        /**
         * @brief 후보 [begin,end) 를 배치 하나로 방출하고 인스턴스를 작업 배열에 붙입니다(populateBatches 안에서 부릅니다).
         * @details 불투명과 투명이 같은 함수를 쓴다. 따로 두면 한쪽에 넣은 수정(역매핑, 회전 수, 머티리얼 원소)이
         *          다른 쪽에 반영되지 않는다. 다른 점은 블렌드 모드 하나이고 인자로 받는다.
         */
        void emitBatch( const uint32* pSourceIndex, uint32 begin, uint32 end, BlendMode blendMode );
        /**
         * @brief 머리 후보 @p headCandidate 로 배치의 머리 값(메시 · 구간 · 블렌드 · 컬 반전 · LOD 단계 수 · 머티리얼 그룹 · 퍼뮤테이션)을 채웁니다. 인스턴스 · 가시 구간과 머리 원소는 부르는 쪽이 정한다.
         * @details 전체 방출(`emitBatch`)과 구성원 고치기의 새 배치(`patchBatchMembership`)가 같은 규칙을 쓴다 — 한쪽에만 필드를 더하면 다른 쪽 배치가 그 값을 잃는다.
         *          그룹은 셰이더 경로와 원소 stride 가 정하고 둘 다 퍼뮤테이션에 든다 — 합치기로 묶인 배치도 구성원 아무나의 머티리얼이 같은 그룹이다.
         */
        GPUMeshBatch makeBatchHead( const DrawCandidate& headCandidate, BlendMode blendMode );
        /**
         * @brief 배치 @p head 를 스냅샷 끝에 붙이고, LOD 그룹이면 낮은 단계 배치를 바로 뒤에 붙입니다(`emitBatch` · `reorderOpaqueBatches`). 머리의 원소 구간을 닫은 뒤에 부른다.
         * @details 단계 배치는 머리와 같은 머티리얼 · 메시이고 정점 구간만 단계의 것이다. 인스턴스 구간은 비고(`_instanceCount` 0, 시작은 머리 구간의 끝) 가시 구간은
         *          그룹의 인스턴스 수만큼이다 — 컬링이 단계를 고른 인스턴스를 그 구간에 쓴다. 원소 표에는 빈 구간을 넣어 배치 번호와 나란히 둔다.
         */
        void appendBatchGroup( GPUMeshBatch&& head );

        /**
         * @brief 청크 하나의 칸 구간을 갱신합니다(워커에서 돌며 포인터만 만집니다).
         * @details 이전 값은 `pPrevious`(마지막 발행본)에서 읽고 결과는 `pInstances`(이번 쓰기 슬롯)에 쓴다. 두 배열은 다른 메모리다(`GPUInstanceRing`).
         *          칸 순이라 원소 번호가 후보 번호다(raw 도 같은 번호). 배치 번호가 @p skipBatchFrom 이상인 칸(투명 배치 — 불투명 배치 수부터)은 건드리지 않는다
         *          (꼬리 재방출이 같은 병렬 구간에서 쓴다). 건너뛸 것이 없으면 `kHoleBatchIndex` 다. @p pSkipFlag 로 표시된 칸(구성원 고치기가 쓴 칸)도 건드리지 않는다. 지난 발행의 배치 번호를 그대로 옮긴다 —
         *          배치 번호가 바뀐 배치의 구성원은 구성원 고치기가 뒤에 다시 쓴다(`writeRenumberedBatchMembers`).
         */
        static void refreshInstanceChunk( GPUInstance* pInstances, const GPUInstance* pPrevious, const GPUInstance* pRaw, uint32 rawCount, uint32 skipBatchFrom,
                                          const GPUBatchMemberFlag* pSkipFlag, InstanceRefreshChunk& chunk );

        /** @brief 이번 프레임의 쓰기 슬롯을 반환합니다(`GPUInstanceRing::allocateWriteSlot`). */
        vector<GPUInstance>& allocateInstanceWriteSlot() { return _instanceRing.allocateWriteSlot(); }
        /** @brief 쓰기 슬롯을 발행합니다. 이번 빌드의 더티 구간을 이력으로 남깁니다. */
        FUNCTION( TestCallable )
        void publishInstances();
        /** @brief 부분 갱신 전에 쓰기 슬롯을 마지막 발행본에 맞춥니다(`GPUInstanceRing::syncWriteFromPublished`). */
        void syncWriteSlotFromPublished() { _instanceRing.syncWriteFromPublished(); }

        /**
         * @brief 불투명 배치마다 그 인스턴스의 강조 방식 비트를 셉니다(`GPUMeshBatch::_highlightStyleMask`). LOD 단계 배치는 머리의 값을 받는다(컬링이 그 단계로 그룹의 인스턴스를 그린다).
         * @details 강조한 칸을 워커들이 나눠 찾고, 그 칸의 배치 번호(`GPUInstance::_meshBatchIndex`)에 비트를 더한다. 인스턴스가 하나의 배치에 몰려 있어도 나뉜다.
         * @param listInstance 칸 순 인스턴스입니다. 배치 번호가 불투명 배치 수 이상인 칸(구멍 · 투명)은 세지 않는다.
         * @param outListMask  배치마다의 비트입니다(길이 = 배치 수).
         * @return 모든 배치 비트의 합(`GPUSceneSnapshot::_highlightStyleMask`)입니다.
         */
        FUNCTION( TestCallable )
        static uint8 computeBatchHighlightMasks( vector_reference<const GPUMeshBatch> listOpaqueBatch, const vector<GPUInstance>& listInstance, vector<uint8>& outListMask );

    private:
        /** @brief 기준 스냅샷입니다. 매 프레임 `exportCPUSnapshot` 이 복사해 내보냅니다. 퍼뮤테이션 테이블과 머티리얼 그룹은 여기서 계속 자랍니다. */
        GPUSceneSnapshot _snapshot;
        /** @brief 머티리얼 그룹, 원소의 영속 인덱스, 퍼뮤테이션 표입니다. RT 가 읽는 부분은 `_snapshot` 에 쓰고 찾는 맵과 회수 시계는 자기가 가집니다. */
        GPUMaterialRegistry _materialRegistry;
        /** @brief 투명 정렬 규칙, 정렬 축, 정렬 작업 배열입니다. */
        GPUTransparentSorter _transparentSorter;
        /** @brief 입자 그리기와 방출기 안 입자의 순서입니다. */
        ParticleSorter _particleSorter;
        /** @brief 정적 그림자 세대를 올립니다. */
        StaticShadowTracker _staticShadowTracker;
        /** @brief 스킨 팔레트를 `_snapshot` 으로 옮깁니다(`populateFromScene` 이 매 프레임 부릅니다). */
        GPUSkinPaletteCollector _skinPaletteCollector;
        /**
         * @brief 마지막 수집 때 본 퍼뮤테이션 세대입니다(`MaterialPermutation::getPermutationGeneration`).
         * @details 정지한 씬에서 머티리얼의 정적 스위치나 키워드를 바꾸면 프리미티브는 하나도 더러워지지
         *          않는다. 이 값이 다르면 "아무도 안 움직였다" 는 건너뛰기를 하지 않는다.
         */
        uint64 _lastPermutationGeneration{ 0 };
        /** @brief 이번 빌드에 퍼뮤테이션이 바뀐 머티리얼 · 인스턴스를 쓰는 칸입니다(`collectPermutationDirtySlots`). 더티 칸에 더한 뒤 비운다. */
        vector<uint32> _listPermutationDirtySlot;
        /** @brief 변경 기록에서 꺼낸 주인의 작업 배열입니다(정렬 · 중복 없음). */
        vector<const void*> _listChangedOwnerScratch;
        /**
         * @brief 재구축 중 퍼뮤테이션 해시에서 대표 머티리얼을 찾는 맵입니다(배치 키 합치기용).
         * @details 셰이더 경로를 키로 쓰면 forward_lit.hlsl 을 쓰는 유리 머티리얼과 불투명 머티리얼이 한 대표로 합쳐져
         *          같은 배치가 된다. 배치는 PSO 하나로 그리므로 한쪽 퍼뮤테이션이 통째로 사라진다.
         */
        unordered_map<uint64, Material*> _mapShaderRepresentative;
        /** @brief 재구축 중 머티리얼 · 메시 · 인스턴스 주소를 처음 쓴 후보 칸 번호입니다(`SortEntry` 의 순위). */
        unordered_map<const void*, uint32> _mapScratchFirstSlot;
        /**
         * @brief 지난 나누기에서 순위가 차례를 가른 머티리얼 · 메시 · 인스턴스 주소입니다(에셋 해시가 같은 다른 주소 — `SortKey::compareDrawOrder` 가 0).
         * @details 순위는 그 주소를 처음 쓴 칸이라 구성원이 드나들면 바뀐다. 구성원 고치기는 이 주소를 쓰는 칸이 드나들 때 배치를 다시 줄 세운다.
         *          찾기만 하고 돌지 않는다(주소 순회가 차례에 닿지 않는다).
         */
        unordered_set<const void*> _uniqueRankTieAddress;
        /**
         * @brief 후보 인덱스에서 마지막 방출이 그 후보에 준 머티리얼 원소 인덱스를 찾는 배열입니다.
         * @details 원소 인덱스는 (머티리얼, 인스턴스) 쌍에 영속적이라 배치 키가 그대로인 프레임에는 다시 묻지 않아도 된다.
         *          투명 꼬리를 다시 만들 때 인스턴스 2000개가 해시 테이블을 다시 조회하던 것(깊이순이라 원소가 번갈아 와서
         *          직전 조회 캐시도 맞지 않는다)을 배열 읽기 하나로 바꾼다. 전체 재구축이 채우고, 꼬리 재방출이 읽는다.
         */
        vector<uint32> _listCandidateMaterialElement;
        /**
         * @brief 이번 프레임에 "바뀌었다" 고 표시된 프리미티브의 레지스트리 인덱스입니다.
         * @details 레지스트리에서 받을 때는 렌더 상태가 바뀐 것만 들어 있고(다시 모은다), raw 채우기가 끝나면 `_listTransformDirtyPrimitive` 를
         *          뒤에 이어 붙인다. 제자리 갱신은 둘을 구분하지 않는다.
         */
        PROPERTY( NoSave )
        vector<uint32> _listDirtyPrimitive;
        /**
         * @brief 이번 프레임에 월드 행렬만 바뀐 프리미티브의 레지스트리 인덱스입니다(`PrimitiveRegistry::markTransformDirty`).
         * @details 이 프리미티브들은 후보를 다시 채우지 않고 트랜스폼 저장소의 행렬만 옮긴다(`copyCandidateTransforms`). 부분 수집의 임계값(더티가
         *          번호 공간의 4분의 1 미만)에도 이들은 세지 않는다. 큐브 8000개가 모두 움직이는 프레임도 부분 수집이다.
         */
        PROPERTY( NoSave )
        vector<uint32> _listTransformDirtyPrimitive;
        /** @brief 이번 부분 수집에서 메시만 바뀐 불투명 후보의 인덱스입니다(`swapSingleInstanceBatchMeshes`). 수집마다 비웁니다. */
        vector<uint32> _listMeshSwapCandidate;
        /** @brief 이번 부분 수집에서 배치에 들어가는 · 빠지는 후보입니다(키가 바뀐 후보는 둘 다). 수집마다 비웁니다(`patchBatchMembership`). */
        PROPERTY( NoSave )
        vector<uint32> _listMembershipEnter;
        PROPERTY( NoSave )
        vector<uint32> _listMembershipLeave;
        /** @brief 배치마다의 나누기 키와 키 → 배치 맵입니다(불투명 배치 번호와 나란하다 — LOD 단계 배치는 메시가 널인 키). 전체 방출이 채우고 구성원 고치기가 배치를 찾고 새 배치를 붙이고 다시 줄 세운다. */
        OpaqueBatchKeyIndex _opaqueBatchKey;
        /** @brief 구성원 고치기가 이번에 끝에 붙일 새 불투명 배치의 머리 후보입니다(키를 처음 본 후보). */
        vector<uint32> _listScratchFreshBatchHead;
        /** @brief `_listScratchFreshBatchHead` 와 나란한 새 배치의 나누기 키입니다(머리 후보에서 한 번 구한다 — 들어오는 후보마다 · 배치를 붙일 때 다시 구하지 않는다). */
        vector<SortKey> _listScratchFreshBatchKey;
        /** @brief 구성원 고치기의 이번 변경(빠지는 칸 · 들어가는 칸)입니다. */
        GPUBatchMembershipPatch _membershipPatch;
        /** @brief 구성원 고치기의 작업 배열입니다(배치마다 새 수 · 바뀐 칸). */
        vector<uint32> _listScratchBatchCount;
        vector<uint32> _listScratchDirtySlot;
        vector<uint8>  _listScratchElementStale; ///< 배치마다 원소 구성이 바뀔 수 있으면 SW_TRUE(원소 표를 다시 쓸 배치)
        /** @brief 배치 다시 줄 세우기(`reorderOpaqueBatches`)의 작업 배열입니다. */
        vector<SortEntry>             _listScratchBatchEntry;      ///< 옛 배치 번호마다의 정렬 항목(칸 = 배치의 첫 칸, 구성원 없는 배치는 비어 있다)
        vector<uint32>                _listScratchBatchOrder;      ///< 새 차례의 머리 배치마다 옛 배치 번호
        vector<GPUMeshBatch>          _listScratchMovedBatch;      ///< `_listScratchBatchOrder` 와 나란한 배치(메시 소유를 붙들지 않게 쓴 뒤 비운다)
        vector<uint32>                _listScratchOrderSlot;       ///< 새 차례 → 칸 목록(`GPUInstanceOrder::replace` 와 맞바꾼다)
        vector<GPUInstanceDirtyRange> _listScratchOrderChanged;    ///< 자리가 밀린 배치의 차례 구간
        vector<uint32>                _listScratchRenumberedBatch; ///< 번호가 바뀐 배치의 새 번호
        /**
         * @brief 레지스트리 칸에서 후보 번호를 찾는 배열입니다. 실린 칸은 자기 칸 번호, 실리지 않은 칸은 `kInvalidCandidateIndex` 입니다.
         * @details 후보 배열은 칸 번호로 줄 세운다(구멍 있음). 레지스트리 칸이 고정(프리리스트)이라 하나를 더하거나 지워도 다른 후보의 번호가 그대로이고,
         *          부분 수집이 그 칸 하나만 고친다(언리얼 `FScene` 의 영속 프리미티브 칸, 유니티 GPU Resident Drawer 의 인스턴스 칸). 전체 수집은 처음과 배치 세대
         *          변경(영역 늘리기) · 퍼뮤테이션 세대 · 캐시 무효화(장치 잃음 · 합치기 토글) 때만 한다.
         */
        PROPERTY( NoSave )
        vector<uint32> _listPrimitiveToCandidate;
        /// @brief 전체 수집이 칸 위치에 남긴 `CollectFlag` 입니다. 칸 표를 새로 쓸 때 읽습니다.
        vector<CollectFlag> _listCollectFlag;
        /**
         * @brief 칸마다 마지막으로 본 차례입니다(`readSlotSerial`). 실린 칸만 맞춘다. raw 페이로드의 `GPUInstance::_slotSerial` 이 이 값이다.
         * @details 같은 칸을 다른 물체가 받으면(지우고 같은 프레임에 다시 등록) 후보 내용이 같아도 차례가 달라 내용이 바뀐 것으로 본다 — 칸 번호에 묶인 GPU 상태(LOD 전환)가 다시 시작한다.
         */
        vector<uint32> _listSlotSerial;
        /** @brief 마지막 수집이 만든 후보 배열의 길이(= 칸 수, 구멍 포함)입니다. 부분 수집이 이 길이를 이어받습니다. */
        size_t _lastCandidateCount{ 0 };
        /** @brief 후보 배열에서 실린 칸 수입니다. 전체 수집이 세고 부분 수집이 들고 남에 따라 더하고 뺀다. 0 이면 스냅샷을 비운다. */
        size_t _includedCount{ 0 };
        /**
         * @brief 이번 수집에서 초기화가 안 된(`AsyncLoadState` 가 `Ready` 가 아닌) 머티리얼 때문에 싣지 않았거나 씬 기본 머티리얼로 실은 칸입니다(부분 수집이 바로, 전체 수집은 압축이 적는다).
         * @details 다음 빌드가 `_listMaterialRetrySlot` 으로 넘겨 그 칸만 더티로 다시 본다 — 머티리얼 초기화는 씬에 신호를 남기지 않는다.
         */
        vector<uint32> _listMaterialPendingSlot;
        /** @brief 지난 빌드의 머티리얼 대기 칸입니다(이번 빌드가 더티에 더한다). */
        vector<uint32> _listMaterialRetrySlot;
        /** @brief 부분 수집이 더티 칸마다 새로 채운 후보와 그 결과입니다(더티 목록과 나란하다). 늘기만 하고, 소유권은 쓴 빌드 안에서 게임 스레드가 놓습니다. */
        vector<DrawCandidate>       _listCandidateProbe;
        vector<CandidateFillResult> _listProbeFill;

        PROPERTY( NoSave )
        vector<DrawCandidate> _listScratchCandidate;
        /** @brief 마지막으로 반영한 후보 집합입니다. 다음 프레임의 변경 판단 기준이며 scratch 버퍼를 재활용하는 곳이기도 합니다. */
        vector<DrawCandidate> _listBuiltCandidate;
        /** @brief 후보마다의 페이로드입니다(칸 순, 배치 · 원소 번호는 비어 있다). 빌드 사이에 남아, 부분 수집은 바뀐 칸만 다시 씁니다. */
        PROPERTY( NoSave )
        vector<GPUInstance> _listScratchRaw;

        vector<SortEntry> _listScratchOpaqueEntry;
        vector<SortEntry> _listScratchMergeEntry; ///< 정렬의 합치기가 번갈아 쓰는 작업 배열(`TaskSubsystem::parallelSort`)
        /// @brief 정렬된 불투명 항목의 후보 인덱스만 뽑은 배열입니다. `emitBatch` 가 투명 쪽과 같은 형태로 받습니다.
        PROPERTY( NoSave )
        vector<uint32> _listScratchOpaqueIndex;
        vector<uint32> _listScratchTransparentIndex;
        /** @brief GPU 메시 방출기의 인스턴스 칸 배열입니다. 패킷이 다 놓은 배열을 다시 씁니다. */
        SharedVectorPool<uint32> _vfxInstanceSlotPool;
        /** @brief 발행하는 차례 → 칸 목록(`GPUSceneSnapshot::_pListInstanceSlot`)입니다. 패킷이 다 놓은 배열을 다시 씁니다. */
        SharedVectorPool<uint32> _instanceOrderPool;
        /// @brief 주 투명 배치마다 첫 인스턴스의 키입니다(`fillMainBatchHeadKeys` — 입자 자리 정하기).
        vector<GPUTransparentSortKey> _listScratchBatchHeadKey;
        vector<InstanceRefreshChunk>  _listRefreshChunk;
        vector<DirtyRefreshResult>    _listRefreshResult; ///< 더티 목록과 나란한 결과 칸(`refreshDirtyInstances`)

        /**
         * @brief 인스턴스 배열 링입니다. 되복사 없는 발행과 낡은 슬롯 따라잡기는 `GPUInstanceRing` 이 맡습니다.
         * @details 빌더는 주로 세 함수를 쓴다. `allocateInstanceWriteSlot()`(이번 프레임 쓰기 슬롯), `syncWriteSlotFromPublished()`(부분 갱신 전),
         *          `publishInstances()`(스냅샷에 포인터 넘기기)다. 이전 값은 `getPublished()` 로 읽는다. 규칙과 이유는 그 타입의 주석에 있다.
         */
        GPUInstanceRing _instanceRing;

        /**
         * @brief 그리는 차례(배치 순) → 후보 번호(= 칸 순 인스턴스 배열의 원소 번호)입니다(populateBatches 가 채운다). 발행하면 차례 → 칸 목록으로 실린다.
         * @details 배치 구성이 그대로면 이 매핑도 그대로다. 그러면 배치를 다시 나눌 필요 없이 인스턴스
         *          값만 제자리에서 갱신하면 된다. 언리얼 GPUScene 이 프리미티브가 움직였을 때
         *          자료구조를 다시 만들지 않고 그 원소만 갱신하는 것과 같은 방식이다.
         */
        GPUInstanceOrder _instanceOrder;
        /// @brief 마지막 방출이 쓴 투명 정렬 순서입니다. 이 순서가 바뀌면 투명 꼬리를 다시 방출합니다(`rebuildTransparentTail`).
        vector<uint32>    _listBuiltTransparentIndex;
        BatchElementTable _batchElementTable;
        BatchElementTable _scratchElementTable; ///< 구성원 고치기가 바뀌지 않은 배치의 지난 구간을 베끼는 원본

        /** @brief 마지막으로 반영한 레지스트리 칸 배치 세대입니다(`PrimitiveRegistry::getLayoutGeneration`). 달라졌으면 칸 번호가 밀려 전체를 다시 모은다. */
        uint64 _lastPrimitiveLayoutGeneration{ 0 };
        float3 _lastCameraPosition{};
        /** @brief 마지막 빌드가 쓴 깊이 축입니다(`GPUTransparentSorter::getAxis`). 다르면 정렬을 다시 합니다. */
        float3 _lastTransparentSortAxis{};
        uint8  _bMergeAcrossMaterials{ SW_FALSE };
        /// @brief GPU 인스턴스 LOD 를 쓸 수 있는 백엔드인지입니다(`setGPUInstanceLODEnabled`).
        uint8 _bGPUInstanceLODEnabled{ SW_FALSE };
        /// @brief 이번 수집에서 후보를 LOD 그룹으로 만드는지입니다(능력 + 이 씬이 CPU 선택을 요구하지 않음). 수집 워커가 읽고 게임 스레드가 수집 전에 한 번 정한다.
        uint8 _bGPULODActive{ SW_FALSE };
        /// @brief 꼬리를 재방출하는 중이면 true 입니다. `emitBatch` 가 원소를 테이블에서 다시 조회하지 않고 `_listCandidateMaterialElement` 를 읽습니다.
        uint8 _bReuseMaterialElement{ SW_FALSE };
        /// @brief 이번 부분 수집의 배치 변화가 구성원 드나듦뿐이면 1 입니다(트랜스폼으로 컬 반전이 바뀌면 0). `patchBatchMembership` 을 해 볼지 가른다.
        uint8 _bMembershipOnly{ SW_FALSE };
        /// @brief 분할 테이블(`_listScratchOpaqueEntry` · `_listScratchOpaqueIndex`)이 배치와 어긋났으면 1 입니다(구성원 고치기 뒤). 다시 나누기 · 메시 바꾸기 앞에 본다.
        uint8 _bPartitionStale{ SW_FALSE };
        /// @brief 배치마다의 강조 비트(`GPUMeshBatch::_highlightStyleMask`)를 다음 발행이 다시 세야 하면 1 입니다. 강조 값이 바뀐 칸 · 다시 나누기 · 강조 있는 칸이 드나든 구성원 고치기가 세운다.
        PROPERTY( NoSave )
        uint8 _bBatchHighlightStale{ SW_TRUE };
        /// @brief 배치 강조 비트의 스크래치입니다(`computeBatchHighlightMasks`).
        vector<uint8> _listScratchHighlightMask;
    };
} // namespace sw
