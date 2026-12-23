/**
 * @file TextureStreamingSubsystem.cpp
 * @brief 텍스처 밉 요청 우선순위입니다 — 화면에서 큰 메시가 쓰는 텍스처의 위쪽 밉을 먼저 올리게 `TextureCache` 에 화면 크기를 알립니다. 씬 서브시스템(`ISceneSubsystem`)라 매니저마다 하나 있고,
 *        `SceneFrameStep::FlushEnd` 단계(그리기 전)에서 돕니다.
 * @details 텍스처 밉 스트리밍(`TextureCache::updateStreaming`)은 아래쪽 밉으로 먼저 보이고 위쪽 밉을 프레임에 둘씩 바꿔 끼운다. 순서가 읽힌 차례뿐이면 멀리 있는 작은 물체의 텍스처가 가까운 큰 물체보다
 *          먼저 선명해질 수 있다(언리얼 텍스처 스트리머는 보이는 것의 wanted mip 부터 올린다). 여기서는 메시 컴포넌트마다 `MeshLODSubsystem` 이 쓰는 같은 화면 크기(경계 구의 화면 높이 비율, 주 시점 ·
 *          추가 뷰 · 대기 뷰 중 가장 큰 것)를 구해 그 머티리얼의 텍스처마다 가장 큰 값을 `TextureCache::recordStreamingDemand` 로 알린다. 대기 뷰(컷 프리롤)가 있으면 곧 볼 것도 같이 앞선다.
 *          화면 크기 앞에 메시 자리의 스트리밍 우선순위(`SceneStreamingSubsystem::computePriorityAt` — 셀 로드 차례와 같은 값)를 둔다: 급한 스트리밍 소스가 덮는 자리의 텍스처를
 *          먼저 올리고, 소스 반경 밖(HLOD 대리가 그리는 먼 영역)은 `Lowest` 로 뒤에 선다. 스트리밍하지 않는 씬은 모두 `Normal` 이라 화면 크기 차례 그대로다.
 *          싸게 만든다: 모든 프리미티브를 `TextureStreamingDemand::kRoundFrames` 프레임에 나눠 한 바퀴를 돈다(`TextureStreamingRound`, 언리얼 텍스처 스트리머의 단계 분할). 알리는 요구는 지난 바퀴의
 *          값에 이번에 잰 더 큰 값을 합친 것이고 프레임마다 다시 알린다 — 내리기(R6-6)가 알림이 없는 프레임을 안 보인 것으로 세기 때문이다. 결정적 실행은 나누지 않고 상한까지 잰다.
 *          UV 밀도(텍셀 대 화면 픽셀)는 모르므로 화면 크기만 쓴다 — 같은 머티리얼의 텍스처는 같은 우선도를 받는다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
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
        ~TextureStreamingSubsystem() override;
        TextureStreamingSubsystem( const TextureStreamingSubsystem& )            = delete;
        TextureStreamingSubsystem& operator=( const TextureStreamingSubsystem& ) = delete;

        /** @brief 프레임 단계 `FlushEnd` 에서 프리미티브 한 몫의 화면 크기 재기를 워커에 넘깁니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 넘긴 일을 기다리고 바퀴에 적어 끝난 바퀴의 요구를 `TextureCache` 에 알립니다(`DestroyPost` 본문 앞). */
        void completeFrameJob() override;
        /** @brief 씬을 비우면 넘긴 일을 기다리고 진행 중인 바퀴와 지난 요구를 버립니다. */
        void onSceneCleared() override;

    private:
        /** @brief 넘긴 일입니다(워커). 씬은 읽기만 하고 `_listMeshDemand` · `_mapMaterialDemand` 에만 씁니다. */
        void runMeasureJob();
        /** @brief 넘긴 일을 기다립니다. 알릴 결과가 있으면 true 입니다(넘김 하나에 한 번). */
        [[nodiscard]] bool waitMeasureJob();

    private:
        GameObjectManager&                                     _manager;
        unordered_map<const Material*, TextureStreamingDemand> _mapMaterialDemand;   ///< 이번 프레임 몫의 머티리얼별 합친 요구(재사용). 같은 머티리얼을 쓰는 메시가 경로 글을 되풀이하지 않는다
        TextureStreamingRound                                  _round;               ///< 프리미티브 칸(`PrimitiveRegistry::getAll` 은 칸을 옮기지 않는다)을 도는 바퀴. 머티리얼 포인터는 프레임을 넘겨 쥐지 않는다
        vector<TextureStreamingDemand>                         _listMeshDemand;      ///< 이번 프레임 몫의 프리미티브 순서 요구(재사용). 워커는 자기 칸에만 쓴다
        vector<string_view>                                    _listCacheKeyScratch; ///< 텍스처 캐시 열쇠 뷰(재사용)
        TaskStageHandle                                        _jobStage;            ///< 넘긴 재기 일
        TextureCache*                                          _pJobTextures;        ///< 요구를 알릴 캐시(넘길 때 잡는다)
        uint32                                                 _jobBegin;            ///< 넘긴 몫의 첫 프리미티브 칸
        uint8                                                  _bJobLaunched;        ///< 넘기고 아직 알리지 않았다
        uint8                                                  _bJobOnWorkers;       ///< 그 일이 워커에 있다(아니면 `update` 가 그 자리에서 돌렸다)
    };

    // 재기는 `FlushEnd` 에 워커에 넘겨 `DestroyPost` 본문 앞에서 알린다 — 같은 구간의 메시 LOD 일과 겹친다. 그 구간의 서비스는 씬을 고치지 않는다.
    SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB( TextureStreamingSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ), DestroyPost, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ) )

    TextureStreamingSubsystem::TextureStreamingSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _mapMaterialDemand{}
        , _round{}
        , _listMeshDemand{}
        , _listCacheKeyScratch{}
        , _jobStage{}
        , _pJobTextures{ nullptr }
        , _jobBegin{ 0 }
        , _bJobLaunched{ SW_FALSE }
        , _bJobOnWorkers{ SW_FALSE }
    {
    }

    TextureStreamingSubsystem::~TextureStreamingSubsystem()
    {
        (void)waitMeasureJob();
    }

    void TextureStreamingSubsystem::onSceneCleared()
    {
        (void)waitMeasureJob();
        _round.clear();
    }

    void TextureStreamingSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        completeFrameJob(); // 앞 몫을 알리지 않고 다시 넘기지 않는다(프레임 단계에서는 이미 알렸다)
        AssetManager* pAssets = _manager.getSceneEngineSubsystems()._pAssetManager;
        if ( pAssets == nullptr )
            return;
        // 기다리는 올리기가 없어도 알린다 — 내리기(R6-6)가 오래 안 보인 텍스처와 화면에서 작은 텍스처를 이 알림으로 가린다.
        if ( _manager.getSubsystem<MeshLODSubsystem>().hasViews() == false )
            return; // 뷰가 없으면(넣기 전 · 카메라 없는 프레임) 화면 크기를 모른다 — 0 으로 적으면 밉을 내린다
        // 월드 캐시는 읽기만 해야 한다 — 남은 더티는 일을 넘기기 전에 게임 스레드가 펼친다(`MeshLODSubsystem::update` 와 같은 규칙).
        if ( _manager.hasDirtySceneTransforms() )
            _manager.flushSceneTransforms();
        const uint32                       count = static_cast<uint32>( _manager.getPrimitiveRegistry().getAll().size() );
        const TextureStreamingRound::Slice slice = _round.beginSlice( count, engine::getRunPolicy().shouldFinishAssetJobsEachFrame() );
        _listMeshDemand.resize( slice._count );
        _jobBegin     = slice._begin;
        _pJobTextures = &pAssets->getAssetCache<TextureCache>();
        _bJobLaunched = SW_TRUE;
        if ( engine::isEveryEngineSubsystemBound() == false )
        {
            runMeasureJob(); // 워커가 없으면(테스트 · 도구) 지금 잰다 — 알리는 것은 그래도 `completeFrameJob` 이다
            return;
        }
        TaskSubsystem& taskManager = engine::getSubsystem<TaskSubsystem>();
        TaskHandle     task        = taskManager.emplaceTask( "TextureStreamingSubsystem", SW_DELEGATE_METHOD( TaskDelegate, &TextureStreamingSubsystem::runMeasureJob, this ) );
        taskManager.addToStage( _jobStage, task, "TextureStreamingSubsystem" );
        task.submit();
        _bJobOnWorkers = SW_TRUE;
    }

    void TextureStreamingSubsystem::runMeasureJob()
    {
        SW_PROFILE_SCOPE( "Job.TextureStreaming.recordScreenSize" );
        // 일이 도는 동안(`FlushEnd` ~ `DestroyPost` 앞) 뷰 · 원점(`SceneStreamingSubsystem` 갱신은 `DestroyPost`) · 씬은 바뀌지 않는다.
        // 메시 LOD 의 결과(단계 번호)는 읽지 않는다 — 그쪽 `completeFrameJob` 이 적용하는 동안에도 이 일이 돌 수 있다.
        const MeshLODSubsystem&        lodSystem     = _manager.getSubsystem<MeshLODSubsystem>();
        const SceneStreamingSubsystem& streaming     = _manager.getSubsystem<SceneStreamingSubsystem>();
        const vector<MeshComponent*>&  listPrimitive = _manager.getPrimitiveRegistry().getAll();
        const uint32                   begin         = _jobBegin;
        // 화면 크기 재기는 메시마다 독립이라 워커로 나눈다 — 본문은 뷰와 메시의 월드 캐시를 읽고 자기 칸에만 쓴다.
        engine::parallelFor( span<TextureStreamingDemand>( _listMeshDemand ), ParallelSchedule::byCost(), [&lodSystem, &streaming, &listPrimitive, begin]( uint32 sliceIndex, TextureStreamingDemand& outDemand )
        {
            const uint32 index = begin + sliceIndex;
            // 화면 크기 × UV 밀도 / 반지름 — 화면에서 UV 한 단위가 덮는 픽셀의 대리값이다(배율은 밀도 · 반지름에 같이 들어 지워진다). 같은 화면 크기라도
            // UV 를 촘촘히 펼친 메시가 위쪽 밉을 먼저 받는다(언리얼 텍스처 스트리밍의 UV density). UV 가 없는 메시는 0 이라 알리지 않는다.
            // 빈 칸(지운 프리미티브 — 레지스트리는 칸을 옮기지 않고 비워 둔다)은 0 이라 알리지 않는다.
            if ( listPrimitive[index] == nullptr )
            {
                outDemand = TextureStreamingDemand{};
                return;
            }
            const MeshComponent& mesh    = *listPrimitive[index];
            const Mesh* const    pMesh   = mesh.getMesh().get();
            const float32        density = pMesh != nullptr ? pMesh->getUVDensity() / MathUtil::max( pMesh->getBoundingRadius(), MathUtil::kEpsilon ) : 0.0f;
            outDemand._screenSize        = lodSystem.computeScreenSize( mesh ) * density;
            outDemand._priority          = streaming.computePriorityAt( mesh.getWorldPosition() ); // 셀 로드 차례와 같은 값(그 자리 셀을 덮는 원점 중 가장 급한 것)
        } );
        // 메시 패스는 머티리얼별 최댓값만 구한다. 글 만들기 · 경로 정규화 · 잠금은 머티리얼마다 한 번이다.
        // 머티리얼별 최댓값 모으기는 일 하나가 목록 순서로 한다(맵은 공유 쓰기다). 최댓값 규칙이라 결과는 나누는 방법과 무관하다.
        _mapMaterialDemand.clear();
        for ( uint32 sliceIndex = 0; sliceIndex < static_cast<uint32>( _listMeshDemand.size() ); ++sliceIndex )
        {
            if ( _listMeshDemand[sliceIndex]._screenSize <= 0.0f ) // 빈 칸도 여기서 빠진다
                continue;
            const Material* pMaterial = listPrimitive[begin + sliceIndex]->getMaterial();
            if ( pMaterial == nullptr )
                continue;
            const auto [it, bInserted] = _mapMaterialDemand.emplace( pMaterial, _listMeshDemand[sliceIndex] );
            if ( bInserted == false )
                it->second.merge( _listMeshDemand[sliceIndex] );
        }
    }

    bool TextureStreamingSubsystem::waitMeasureJob()
    {
        if ( _bJobLaunched == SW_FALSE )
            return false;
        if ( _bJobOnWorkers == SW_TRUE )
            engine::getSubsystem<TaskSubsystem>().waitStage( _jobStage, "TextureStreamingSubsystem" );
        _bJobOnWorkers = SW_FALSE;
        _bJobLaunched  = SW_FALSE;
        return true;
    }

    void TextureStreamingSubsystem::completeFrameJob()
    {
        if ( waitMeasureJob() == false )
            return;
        SW_PROFILE_SCOPE( "GT.TextureStreaming.publish" );
        // 글 만들기 · 경로 정규화 · 잠금은 머티리얼마다 한 번이다.
        for ( const auto& [pMaterial, demand] : _mapMaterialDemand )
        {
            _listCacheKeyScratch.clear();
            pMaterial->collectTextureCacheKeys( _listCacheKeyScratch );
            for ( const string_view cacheKey : _listCacheKeyScratch )
            {
                _round.record( cacheKey, demand );
            }
        }
        _round.endSlice();
        _pJobTextures->recordStreamingDemand( _round._mapPublished );
    }
} // namespace sw
