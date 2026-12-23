/**
 * @file TextureStreamingSubsystem.cpp
 * @brief 텍스처 밉 요청 우선순위입니다 — 화면에서 큰 메시가 쓰는 텍스처의 위쪽 밉을 먼저 올리게 `TextureCache` 에 화면 크기를 알립니다. 씬 서브시스템(`ISceneSubsystem`)라 매니저마다 하나 있고,
 *        `SceneFrameStep::FlushEnd` 단계(그리기 전)에서 돕니다.
 * @details 텍스처 밉 스트리밍(`TextureCache::updateStreaming`)은 아래쪽 밉으로 먼저 보이고 위쪽 밉을 프레임에 둘씩 바꿔 끼운다. 순서가 읽힌 차례뿐이면 멀리 있는 작은 물체의 텍스처가 가까운 큰 물체보다
 *          먼저 선명해질 수 있다(언리얼 텍스처 스트리머는 보이는 것의 wanted mip 부터 올린다). 여기서는 메시마다 `MeshLODSubsystem` 이 쓰는 같은 화면 크기(경계 구의 화면 높이 비율, 주 시점 ·
 *          추가 뷰 · 대기 뷰 중 가장 큰 것)를 구해 그 머티리얼의 텍스처마다 가장 큰 값을 `TextureCache::recordStreamingDemand` 로 알린다. 대기 뷰(컷 프리롤)가 있으면 곧 볼 것도 같이 앞선다.
 *          화면 크기 앞에 메시 자리의 스트리밍 우선순위(`SceneStreamingSubsystem::computePriorityAt` — 셀 로드 차례와 같은 값)를 둔다: 급한 스트리밍 소스가 덮는 자리의 텍스처를
 *          먼저 올리고, 소스 반경 밖(HLOD 대리가 그리는 먼 영역)은 `Lowest` 로 뒤에 선다. 스트리밍하지 않는 씬은 모두 `Normal` 이라 화면 크기 차례 그대로다.
 *          싸게 만든다: 모든 메시 칸을 `TextureStreamingDemand::kRoundFrames` 프레임에 나눠 한 바퀴를 돈다(`TextureStreamingRound`, 언리얼 텍스처 스트리머의 단계 분할). 알리는 요구는 지난 바퀴의
 *          값에 이번에 잰 더 큰 값을 합친 것이고 프레임마다 다시 알린다 — 내리기(R6-6)가 알림이 없는 프레임을 안 보인 것으로 세기 때문이다. 결정적 실행은 나누지 않고 상한까지 잰다.
 *          UV 밀도(텍셀 대 화면 픽셀)는 모르므로 화면 크기만 쓴다 — 같은 머티리얼의 텍스처는 같은 우선도를 받는다.
 *          워커 일은 넘길 때 `MeshLODSubsystem` 의 칸 사본에서 베낀 제 몫만 읽고 다음 프레임의 `FlushEnd` 앞에서 알린다. 머티리얼 포인터는 열쇠로만 쓰고 알릴 때 그 칸의 컴포넌트가 아직 쥔 것을 확인한다.
 *          그사이 대표 칸이 사라진 머티리얼은 그 몫의 요구가 빠지고 다음 바퀴에 다시 잰다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/FrameJob.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Scene/SceneStreamingSubsystem.h"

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
        SW_SUBSYSTEM_NAME( "TextureStreamingSubsystem" );

        explicit TextureStreamingSubsystem( GameObjectManager& manager );
        ~TextureStreamingSubsystem() override                                    = default;
        TextureStreamingSubsystem( const TextureStreamingSubsystem& )            = delete;
        TextureStreamingSubsystem& operator=( const TextureStreamingSubsystem& ) = delete;

        /** @brief 메시 칸 사본을 읽으므로 `MeshLODSubsystem` 뒤에 갱신합니다. */
        span<const utf8* const> getSubsystemDependencies() const override;
        /** @brief 프레임 단계 `FlushEnd` 에서 메시 칸 한 몫의 화면 크기 재기를 워커에 넘깁니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 넘긴 일을 기다리고 바퀴에 적어 끝난 바퀴의 요구를 `TextureCache` 에 알립니다(다음 프레임의 `FlushEnd` 본문 앞). */
        void completeFrameJob() override;
        /** @brief 씬을 비우면 넘긴 일을 기다리고 진행 중인 바퀴와 지난 요구를 버립니다. */
        void      onSceneCleared() override;
        FrameJob* findFrameJob() override { return &_job; }

    private:
        /** @brief 넘기는 몫의 칸 하나입니다. */
        struct MeasureInput
        {
            float3          _center{};
            float32         _radius{ 0.0f };
            float32         _uvDensity{ 0.0f };
            const Material* _pMaterial{ nullptr }; ///< 열쇠로만 쓴다(워커는 따라가지 않는다)
            uint32          _serial{ 0 };
        };
        /** @brief 머티리얼 하나의 합친 요구와, 알릴 때 머티리얼이 살아 있는지 확인할 대표 칸입니다. */
        struct MaterialDemand
        {
            TextureStreamingDemand _demand{};
            uint32                 _slot{ 0 };
            uint32                 _serial{ 0 };
        };

        /** @brief 넘긴 일입니다(워커). `_listInput` · `_jobViews` 만 읽고 `_listMeshDemand` · `_mapMaterialDemand` 에만 씁니다. */
        void runMeasureJob();

    private:
        GameObjectManager&                             _manager;
        unordered_map<const Material*, MaterialDemand> _mapMaterialDemand;   ///< 이번 몫의 머티리얼별 합친 요구(재사용). 같은 머티리얼을 쓰는 메시가 경로 글을 되풀이하지 않는다
        TextureStreamingRound                          _round;               ///< 메시 칸(`PrimitiveRegistry::getAll` 은 칸을 옮기지 않는다)을 도는 바퀴
        vector<MeasureInput>                           _listInput;           ///< 이번 몫의 칸 사본(재사용)
        vector<TextureStreamingDemand>                 _listMeshDemand;      ///< 이번 몫의 칸 순서 요구(재사용). 우선순위는 게임 스레드가, 화면 크기는 워커가 자기 칸에 쓴다
        vector<string_view>                            _listCacheKeyScratch; ///< 텍스처 캐시 열쇠 뷰(재사용)
        LODViewSet                                     _jobViews;            ///< 넘긴 일이 보는 뷰(`MeshLODSubsystem` 의 뷰를 넘길 때 베낀다)
        TextureCache*                                  _pJobTextures;        ///< 요구를 알릴 캐시(넘길 때 잡는다)
        uint32                                         _jobBegin;            ///< 넘긴 몫의 첫 메시 칸
        FrameJob                                       _job;                 ///< 넘긴 재기 일. 일이 읽는 위 멤버보다 먼저 소멸하게 마지막에 둔다
    };

    // 재기는 `FlushEnd` 에 워커에 넘겨 다음 프레임의 `FlushEnd` 본문 앞에서 알린다. 일은 사본만 읽어 씬 접근 선언이 비어 있다.
    SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB( TextureStreamingSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ), FlushEnd, SceneFrameAccess{} )

    TextureStreamingSubsystem::TextureStreamingSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _mapMaterialDemand{}
        , _round{}
        , _listInput{}
        , _listMeshDemand{}
        , _listCacheKeyScratch{}
        , _jobViews{}
        , _pJobTextures{ nullptr }
        , _jobBegin{ 0 }
        , _job{ "TextureStreamingSubsystem" }
    {
    }

    span<const utf8* const> TextureStreamingSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { MeshLODSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void TextureStreamingSubsystem::onSceneCleared()
    {
        (void)_job.finish();
        _round.clear();
    }

    void TextureStreamingSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        completeFrameJob(); // 앞 몫을 알리지 않고 다시 넘기지 않는다(프레임 단계에서는 이미 알렸다)
        AssetManager* pAssets = _manager.getSceneEngineSubsystems()._pAssetManager;
        if ( pAssets == nullptr )
            return;
        // 기다리는 올리기가 없어도 알린다 — 내리기(R6-6)가 오래 안 보인 텍스처와 화면에서 작은 텍스처를 이 알림으로 가린다.
        const MeshLODSubsystem& lodSystem = _manager.getSubsystem<MeshLODSubsystem>();
        if ( lodSystem.hasViews() == false )
            return; // 뷰가 없으면(넣기 전 · 카메라 없는 프레임) 화면 크기를 모른다 — 0 으로 적으면 밉을 내린다
        _jobViews                                               = lodSystem.getViews();
        const vector<MeshLODSubsystem::MeshSlotCopy>& listCopy  = lodSystem.getSlotCopies();
        const SceneStreamingSubsystem&                streaming = _manager.getSubsystem<SceneStreamingSubsystem>();
        const TextureStreamingRound::Slice            slice     = _round.beginSlice( static_cast<uint32>( listCopy.size() ), engine::getRunPolicy().shouldFinishAssetJobsEachFrame() );
        _listInput.resize( slice._count );
        _listMeshDemand.resize( slice._count );
        for ( uint32 sliceIndex = 0; sliceIndex < slice._count; ++sliceIndex )
        {
            const MeshLODSubsystem::MeshSlotCopy& copy = listCopy[slice._begin + sliceIndex];
            // 빈 칸은 밀도 0 이라 알리지 않는다.
            _listInput[sliceIndex]      = MeasureInput{ copy._center, copy._radius, copy._uvDensity, copy._pMaterial, copy._serial };
            _listMeshDemand[sliceIndex] = TextureStreamingDemand{};
            // 셀 로드 차례와 같은 값(그 자리 셀을 덮는 원점 중 가장 급한 것). 원점은 `DestroyPost` 에서 바뀌므로 게임 스레드가 지금 잰다.
            if ( copy._pMesh != nullptr )
                _listMeshDemand[sliceIndex]._priority = streaming.computePriorityAt( copy._position );
        }
        _jobBegin     = slice._begin;
        _pJobTextures = &pAssets->getAssetCache<TextureCache>();
        _job.launch( SW_DELEGATE_METHOD( TaskDelegate, &TextureStreamingSubsystem::runMeasureJob, this ) );
    }

    void TextureStreamingSubsystem::runMeasureJob()
    {
        SW_PROFILE_SCOPE( "Job.TextureStreaming.recordScreenSize" );
        // 화면 크기 재기는 메시마다 독립이라 워커로 나눈다 — 본문은 베낀 뷰와 제 입력을 읽고 자기 칸에만 쓴다.
        engine::parallelFor( span<TextureStreamingDemand>( _listMeshDemand ), ParallelSchedule::byCost(), [this]( uint32 sliceIndex, TextureStreamingDemand& outDemand )
        {
            const MeasureInput& input = _listInput[sliceIndex];
            // 화면 크기 × UV 밀도 / 반지름 — 화면에서 UV 한 단위가 덮는 픽셀의 대리값이다(배율은 밀도 · 반지름에 같이 들어 지워진다). 같은 화면 크기라도
            // UV 를 촘촘히 펼친 메시가 위쪽 밉을 먼저 받는다(언리얼 텍스처 스트리밍의 UV density). UV 가 없는 메시는 0 이라 알리지 않는다.
            outDemand._screenSize = _jobViews.computeScreenSize( input._center, input._radius ) * input._uvDensity;
        } );
        // 머티리얼별 최댓값 모으기는 일 하나가 목록 순서로 한다(맵은 공유 쓰기다). 최댓값 규칙이라 결과는 나누는 방법과 무관하다.
        _mapMaterialDemand.clear();
        for ( uint32 sliceIndex = 0; sliceIndex < static_cast<uint32>( _listMeshDemand.size() ); ++sliceIndex )
        {
            const MeasureInput& input = _listInput[sliceIndex];
            if ( _listMeshDemand[sliceIndex]._screenSize <= 0.0f || input._pMaterial == nullptr ) // 빈 칸도 여기서 빠진다
                continue;
            const auto [it, bInserted] = _mapMaterialDemand.emplace( input._pMaterial, MaterialDemand{ _listMeshDemand[sliceIndex], _jobBegin + sliceIndex, input._serial } );
            if ( bInserted == false )
                it->second._demand.merge( _listMeshDemand[sliceIndex] );
        }
    }

    void TextureStreamingSubsystem::completeFrameJob()
    {
        if ( _job.finish() == false )
            return;
        SW_PROFILE_SCOPE( "GT.TextureStreaming.publish" );
        const PrimitiveRegistry& registry = _manager.getPrimitiveRegistry();
        // 글 만들기 · 경로 정규화 · 잠금은 머티리얼마다 한 번이다.
        for ( const auto& [pMaterial, materialDemand] : _mapMaterialDemand )
        {
            // 일이 도는 사이 대표 컴포넌트가 사라졌거나 머티리얼을 바꿨으면 그 포인터는 놓였을 수 있다. 읽지 않는다.
            const MeshComponent* const pComponent     = registry.getAll()[materialDemand._slot];
            const bool                 bSameSlotOwner = pComponent != nullptr && registry.getPrimitiveSerials()[materialDemand._slot] == materialDemand._serial;
            if ( bSameSlotOwner == false || pComponent->getMaterial() != pMaterial )
                continue;
            _listCacheKeyScratch.clear();
            pMaterial->collectTextureCacheKeys( _listCacheKeyScratch );
            for ( const string_view cacheKey : _listCacheKeyScratch )
            {
                _round.record( cacheKey, materialDemand._demand );
            }
        }
        _round.endSlice();
        _pJobTextures->recordStreamingDemand( _round._mapPublished );
    }
} // namespace sw
