/**
 * @file TextureStreamingSubsystem.cpp
 * @brief 텍스처 밉 요청 우선순위입니다 — 화면에서 큰 메시가 쓰는 텍스처의 위쪽 밉을 먼저 올리게 `TextureCache` 에 화면 크기를 알립니다. 씬 서브시스템(`ISceneSubsystem`)라 매니저마다 하나 있고,
 *        `SceneFrameStep::FlushEnd` 단계(그리기 전)에서 돕니다.
 * @details 텍스처 밉 스트리밍(`TextureCache::updateStreaming`)은 아래쪽 밉으로 먼저 보이고 위쪽 밉을 프레임에 둘씩 바꿔 끼운다. 순서가 읽힌 차례뿐이면 멀리 있는 작은 물체의 텍스처가 가까운 큰 물체보다
 *          먼저 선명해질 수 있다(언리얼 텍스처 스트리머는 보이는 것의 wanted mip 부터 올린다). 여기서는 메시마다 `MeshLODSubsystem` 이 쓰는 같은 화면 크기(경계 구의 화면 높이 비율, 주 시점 ·
 *          추가 뷰 · 대기 뷰 중 가장 큰 것)를 구해 그 머티리얼의 텍스처마다 가장 큰 값을 `TextureCache::recordStreamingDemand` 로 알린다. 대기 뷰(컷 프리롤)가 있으면 곧 볼 것도 같이 앞선다.
 *          화면 크기 앞에 메시 자리의 스트리밍 우선순위(`SceneStreamingSubsystem::Grid::computePriorityAt` — 셀 로드 차례와 같은 값)를 둔다: 급한 스트리밍 소스가 덮는 자리의 텍스처를
 *          먼저 올리고, 소스 반경 밖(HLOD 대리가 그리는 먼 영역)은 `Lowest` 로 뒤에 선다. 스트리밍하지 않는 씬은 모두 `Normal` 이라 화면 크기 차례 그대로다.
 *          싸게 만든다: 모든 메시 칸을 `TextureStreamingDemand::kRoundFrames` 프레임에 나눠 한 바퀴를 돈다(`TextureStreamingRound`, 언리얼 텍스처 스트리머의 단계 분할). 알리는 요구는 지난 바퀴의
 *          값에 이번에 잰 더 큰 값을 합친 것이고 프레임마다 다시 알린다 — 내리기(R6-6)가 알림이 없는 프레임을 안 보인 것으로 세기 때문이다. 결정적 실행은 나누지 않고 상한까지 잰다.
 *          UV 밀도(텍셀 대 화면 픽셀)는 모르므로 화면 크기만 쓴다 — 같은 머티리얼의 텍스처는 같은 우선도를 받는다.
 *          워커 일은 넘길 때 `MeshLODSubsystem` 의 칸 사본과 트랜스폼 저장소에서 구한 제 몫만 읽고(`SnapshotFrameJob`) Low 줄에서 돈다. 끝난 뒤 처음 오는 `FlushEnd` 앞에서 알리고, 그때까지는 지난 요구를 다시 알린다. 입력이 머티리얼의 소유를 함께 들어,
 *          그사이 컴포넌트가 사라지거나 머티리얼을 바꿔도 잰 머티리얼의 요구를 그대로 알린다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/Texture/TextureStreamingPolicy.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/Component/SceneTransformStorageSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

namespace sw
{
    /** @class TextureStreamingSubsystem @brief 씬 하나의 텍스처 밉 요청 우선순위 알림입니다. 파일 머리말 참고. */
    class TextureStreamingSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 텍스처 스트리밍은 그리기 전용이다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "TextureStreamingSubsystem", MemoryTag::Texture );

        explicit TextureStreamingSubsystem( GameObjectManager& manager );
        ~TextureStreamingSubsystem() override                                    = default;
        TextureStreamingSubsystem( const TextureStreamingSubsystem& )            = delete;
        TextureStreamingSubsystem& operator=( const TextureStreamingSubsystem& ) = delete;

        /** @brief 메시 칸 사본을 읽으므로 `MeshLODSubsystem` 뒤에 갱신합니다. */
        span<const utf8* const> getSubsystemDependencies() const override;
        /** @brief 프레임 단계 `FlushEnd` 에서 메시 칸 한 몫의 화면 크기 재기를 워커에 넘깁니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 넘긴 일을 기다리고 바퀴에 적어 끝난 바퀴의 요구를 `TextureCache` 에 알립니다(일이 끝난 뒤의 `FlushEnd` 본문 앞). */
        void completeFrameJob() override;
        /** @brief 씬을 비우면 넘긴 일을 기다리고 진행 중인 바퀴와 지난 요구를 버립니다. */
        void      onSceneCleared() override;
        FrameJob* findFrameJob() override { return _job.getFrameJob(); }

    private:
        /** @brief 넘기는 몫의 칸 하나입니다. */
        struct MeasureSlot
        {
            float3                     _center{};
            float32                    _radius{ 0.0f };
            float32                    _uvDensity{ 0.0f };
            shared_ptr<const Material> _material{}; ///< 빈 칸 · 머티리얼 없는 칸은 nullptr
            TextureStreamingDemand     _demand{};   ///< 우선순위만 게임 스레드가 채운다(화면 크기는 일이 잰다)
        };
        /** @brief 넘기는 일의 입력입니다. */
        struct MeasureInput
        {
            vector<MeasureSlot> _listSlot; ///< 이번 몫의 칸(재사용)
            LODViewSet          _views;    ///< `MeshLODSubsystem` 의 뷰
        };
        /** @brief 넘긴 일의 출력입니다. */
        struct MeasureOutput
        {
            unordered_map<const Material*, TextureStreamingDemand> _mapMaterialDemand; ///< 머티리얼별 합친 요구(재사용). 키의 머티리얼은 입력이 살려 둔다
        };

        /** @brief 넘긴 일의 본문입니다(워커). */
        static void runMeasureJob( const MeasureInput& input, MeasureOutput& outOutput );
        /** @brief 바퀴의 요구를 `TextureCache` 에 알립니다. 넘긴 일이 있으면 에셋 매니저도 있다(`update`). */
        void publishDemand();

    private:
        GameObjectManager&                            _manager;
        TextureStreamingRound                         _round;               ///< 메시 칸(`PrimitiveRegistry::getAll` 은 칸을 옮기지 않는다)을 도는 바퀴
        vector<string_view>                           _listCacheKeyScratch; ///< 텍스처 캐시 열쇠 뷰(재사용)
        SnapshotFrameJob<MeasureInput, MeasureOutput> _job;                 ///< 넘긴 재기 일
        uint32                                        _viewCutSerial;       ///< 마지막으로 본 뷰 컷(`MeshLODSubsystem::getViewCutSerial`)
    };

    // 재기는 `FlushEnd` 에 워커에 넘겨 끝난 뒤의 `FlushEnd` 본문 앞에서 알린다. 일은 사본만 읽어 씬 접근 선언이 비어 있다.
    SW_SCENE_SUBSYSTEM( TextureStreamingSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ), SceneFrameStep::FlushEnd, SceneFrameAccess{} )

    TextureStreamingSubsystem::TextureStreamingSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _round{}
        , _listCacheKeyScratch{}
        , _job{ "TextureStreamingSubsystem", &TextureStreamingSubsystem::runMeasureJob }
        , _viewCutSerial{ 0 }
    {
    }

    span<const utf8* const> TextureStreamingSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { MeshLODSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void TextureStreamingSubsystem::onSceneCleared()
    {
        _job.reset();
        _round.clear();
    }

    void TextureStreamingSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        if ( _job.getFrameJob()->isRunningInBackground() )
        {
            publishDemand(); // 알림이 없는 프레임은 밉 내리기가 안 보인 것으로 센다
            return;
        }
        completeFrameJob(); // 앞 몫을 알리지 않고 다시 넘기지 않는다(프레임 단계에서는 이미 알렸다)
        const AssetManager* const pAssets   = _manager.getSceneEngineSubsystems()._pAssetManager;
        const MeshLODSubsystem&   lodSystem = _manager.getSubsystem<MeshLODSubsystem>();
        // 기다리는 올리기가 없어도 알린다 — 내리기(R6-6)가 오래 안 보인 텍스처와 화면에서 작은 텍스처를 이 알림으로 가린다.
        // 뷰가 없으면(넣기 전 · 카메라 없는 프레임) 화면 크기를 모른다 — 0 으로 적으면 밉을 내린다
        if ( pAssets == nullptr || lodSystem.hasViews() == false )
        {
            _job.reset(); // 넘기지 않는 동안 머티리얼을 붙들지 않는다
            return;
        }
        if ( _viewCutSerial != lodSystem.getViewCutSerial() )
        {
            _viewCutSerial = lodSystem.getViewCutSerial();
            _round.restart(); // 컷 뒤 첫 몫이 모든 칸을 잰다 — 나눠 재면 새 시점의 밉이 몇 프레임에 걸쳐 온다
        }
        const auto fillInput = [this, &lodSystem]( MeasureInput& inoutInput, MeasureOutput& /*inoutOutput*/ )
        {
            const vector<MeshLODSubsystem::MeshSlotCopy>& listCopy         = lodSystem.getSlotCopies();
            const PrimitiveRegistry&                      registry         = _manager.getPrimitiveRegistry();
            const vector<MeshComponent*>&                 listPrimitive    = registry.getAll();
            const vector<uint32>&                         listTransform    = registry.getTransformSlots();
            const SceneTransformStorageSubsystem&         storage          = engine::EngineScopeUtil::getSubsystem<SceneTransformStorageSubsystem>();
            const SceneStreamingSubsystem::Grid&          streaming        = _manager.getSubsystem<SceneStreamingSubsystem>().getHostGrid();
            const bool                                    bFinishEachFrame = DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();
            const TextureStreamingRound::Slice            slice            = _round.beginSlice( static_cast<uint32>( listCopy.size() ), bFinishEachFrame );
            inoutInput._views                                              = lodSystem.getViews();
            inoutInput._listSlot.resize( slice._count );
            for ( uint32 sliceIndex = 0; sliceIndex < slice._count; ++sliceIndex )
            {
                const uint32                          slot       = slice._begin + sliceIndex;
                const MeshLODSubsystem::MeshSlotCopy& copy       = listCopy[slot];
                const MeshComponent* const            pComponent = listPrimitive[slot];
                Material* const                       pMaterial  = pComponent != nullptr ? pComponent->getMaterial() : nullptr;
                MeasureSlot&                          outSlot    = inoutInput._listSlot[sliceIndex];
                outSlot                                          = MeasureSlot{};
                if ( pMaterial == nullptr )
                    continue;
                const uint32                        transformSlot = listTransform[slot]; // 컴포넌트가 있는 칸이라 유효하다
                const uint32                        pageIndex     = transformSlot & SceneTransformPage::kSlotMask;
                const SceneTransformPage&           page          = *storage.findPage( transformSlot );
                const MeshLODSubsystem::WorldBounds bounds        = MeshLODSubsystem::WorldBounds::make( copy._localCenter, copy._localRadius, page.getWorldMatrix( transformSlot ) );
                outSlot._center                                   = bounds._center;
                outSlot._radius                                   = bounds._radius;
                outSlot._uvDensity                                = copy._uvDensity;
                outSlot._material                                 = pMaterial->shared_from_this();
                // 셀 로드 차례와 같은 값(그 자리 셀을 덮는 원점 중 가장 급한 것). 원점은 `DestroyPost` 에서 바뀌므로 게임 스레드가 지금 잰다.
                outSlot._demand._priority = streaming.computePriorityAt( page._arrWorldPositionLWC[pageIndex].toFloat3() );
            }
            return true;
        };
        // Low 줄이라 프레임 안의 합류(GPU 씬 수집 등)가 이 일을 집어 끝까지 돌지 않는다. 결정적 실행은 다음 프레임에 꼭 알린다.
        _job.launchBackgroundIfAvailable( fillInput );
    }

    void TextureStreamingSubsystem::runMeasureJob( const MeasureInput& input, MeasureOutput& outOutput )
    {
        SW_PROFILE_SCOPE( "Job.TextureStreaming.recordScreenSize" );
        // 워커 하나가 끝까지 잰다(언리얼 텍스처 스트리머의 비동기 작업과 같다). 한 몫은 `TextureStreamingRound` 가 묶어 짧고 기다리는 곳이 없다. 다시 나누면 Low 줄의 몫 사이에
        // High 줄의 일(물리 · 렌더 기록)이 끼어들어, 합류하는 워커가 그 일이 끝날 때까지 잡힌다.
        outOutput._mapMaterialDemand.clear();
        for ( const MeasureSlot& slot : input._listSlot )
        {
            const Material* const pMaterial = slot._material.get();
            if ( pMaterial == nullptr )
                continue;
            // 화면 크기 × UV 밀도 / 반지름 — 화면에서 UV 한 단위가 덮는 픽셀의 대리값이다(배율은 밀도 · 반지름에 같이 들어 지워진다). 같은 화면 크기라도
            // UV 를 촘촘히 펼친 메시가 위쪽 밉을 먼저 받는다(언리얼 텍스처 스트리밍의 UV density). UV 가 없는 메시는 0 이라 알리지 않는다.
            TextureStreamingDemand demand = slot._demand;
            demand._screenSize            = input._views.computeScreenSize( slot._center, slot._radius ) * slot._uvDensity;
            if ( demand._screenSize <= 0.0f )
                continue;
            const auto [it, bInserted] = outOutput._mapMaterialDemand.emplace( pMaterial, demand );
            if ( bInserted == false )
                it->second.merge( demand );
        }
    }

    void TextureStreamingSubsystem::completeFrameJob()
    {
        const MeasureOutput* const pOutput = _job.finish();
        if ( pOutput == nullptr )
            return;
        SW_PROFILE_SCOPE( "GT.TextureStreaming.publish" );
        // 글 만들기 · 경로 정규화 · 잠금은 머티리얼마다 한 번이다.
        for ( const auto& [pMaterial, demand] : pOutput->_mapMaterialDemand )
        {
            _listCacheKeyScratch.clear();
            pMaterial->collectTextureCacheKeys( _listCacheKeyScratch );
            for ( const string_view cacheKey : _listCacheKeyScratch )
            {
                _round.record( cacheKey, demand );
            }
        }
        _round.endSlice();
        publishDemand();
    }

    void TextureStreamingSubsystem::publishDemand()
    {
        _manager.getSceneEngineSubsystems()._pAssetManager->getAssetCache<TextureCache>().recordStreamingDemand( _round._mapPublished );
    }
} // namespace sw
