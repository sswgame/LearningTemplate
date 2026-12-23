#include "pch.h"

#include "Engine/Rendering/Visual/MeshLODSubsystem.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct MeshLODSubsystemInternal
        {
            /** @brief 화면 크기 · 허용 오차가 쓰는 경계 구(월드)와 월드 최대 축 스케일입니다. */
            static void computeMeshBounds( const MeshComponent& component, float3& outCenter, float32& outRadius, float32& outWorldScale )
            {
                outRadius = 0.0f;
                (void)component.getWorldBounds( outCenter, outRadius ); // 메시 컴포넌트는 늘 경계를 낸다
                // 크기는 메시 경계로 잰다. 컴포넌트 경계는 컬링 여유(스킨드 1.5 배 · VAT)를 품어 그대로 쓰면 단계가 늘 한 칸 곱다(언리얼 LOD 화면 크기도 메시 경계다).
                outWorldScale     = component.getWorldMatrix().getMaximumAxisLength();
                const Mesh* pMesh = component.getRawMesh();
                if ( pMesh != nullptr && pMesh->getVertexCount() > 0 )
                    outRadius = pMesh->getBoundingRadius() * outWorldScale;
            }

            /** @brief 단계 @p lodIndex 를 스키닝할 때 변형 풀이 쓰는 정점 수입니다(`GPUMeshMorphPool::rebuildSkinInstanceRows` 와 같은 셈 — 단계 수를 넘으면 가장 거친 단계). */
            static uint64 getLevelVertexCount( const Mesh& mesh, uint32 lodIndex )
            {
                const vector<MeshLOD>& listLOD = mesh.getLODs();
                if ( lodIndex == 0 || listLOD.empty() )
                    return mesh.getVertexCount();
                return listLOD[MathUtil::min( static_cast<size_t>( lodIndex ), listLOD.size() ) - 1]._vertexCount;
            }
        };
    } // namespace

    // 고르기는 `FlushEnd` 에 워커에 넘겨 `DestroyPost` 본문 앞에서 적용한다 — 같은 구간의 텍스처 스트리밍 일과 겹친다. 그 구간의 서비스는 씬을 고치지 않는다.
    SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB( MeshLODSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ), DestroyPost, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ) )

    MeshLODSubsystem::MeshLODSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _views{}
        , _listPickedLOD{}
        , _listSkinCandidate{}
        , _listSkinCandidatePick{}
        , _jobStage{}
        , _forcedLOD{ kPickByScreenError }
        , _jobForcedLOD{ kPickByScreenError }
        , _bGPUSelectionActive{ SW_FALSE }
        , _bJobGPUPicks{ SW_FALSE }
        , _bJobLaunched{ SW_FALSE }
        , _bJobOnWorkers{ SW_FALSE }
    {
    }

    MeshLODSubsystem::~MeshLODSubsystem()
    {
        (void)waitPickJob();
    }

    void MeshLODSubsystem::setViews( const vector<LODView>& listView )
    {
        _views._listView = listView;
    }

    void MeshLODSubsystem::setPendingView( const LODView& view )
    {
        _views._pendingView = view;
    }

    void MeshLODSubsystem::clearPendingView()
    {
        _views._pendingView.reset();
    }

    uint32 MeshLODSubsystem::selectNextLOD( const Mesh& mesh, float32 allowedError, uint32 currentLOD )
    {
        const uint32 strictLOD = mesh.selectLOD( allowedError );
        if ( strictLOD >= currentLOD )
            return strictLOD;
        // 고운 쪽으로는 허용 오차가 여유만큼 더 줄어야 간다. 허용을 그만큼 늘려 다시 고른다.
        const uint32 relaxedLOD = mesh.selectLOD( allowedError * ( 1.0f + MeshLODSettings::getDefault()._refineHysteresis ) );
        return MathUtil::min( relaxedLOD, currentLOD );
    }

    bool MeshLODSubsystem::isGPUSelectable( const Mesh& mesh, uint32 skinSlot )
    {
        return skinSlot == constant::invalid_index::kUint32 && mesh.getSections().empty();
    }

    bool MeshLODSubsystem::needsCPUSelection() const
    {
        return _forcedLOD >= 0 || hasPendingView() || hasViews() == false;
    }

    optional<float32> MeshLODSubsystem::computeAllowedError( const MeshComponent& component ) const
    {
        if ( hasViews() == false )
            return nullopt;
        float3  center{};
        float32 radius     = 0.0f;
        float32 worldScale = 1.0f;
        MeshLODSubsystemInternal::computeMeshBounds( component, center, radius, worldScale );
        // 가장 엄한 뷰(허용이 가장 작은 뷰)가 단계를 정한다. 단계 오차는 메시 공간이라 월드 허용을 최대 축 스케일로 나눈다(GPU 컬링과 같다).
        const float32 allowed = _views.computeAllowedError( center, radius, MeshLODSettings::getDefault().computeErrorNDC() );
        if ( allowed == MathUtil::kMaxFloat || worldScale <= 0.0f )
            return allowed;
        return allowed / worldScale;
    }

    float32 MeshLODSubsystem::computeScreenSize( const MeshComponent& component ) const
    {
        float3  center{};
        float32 radius     = 0.0f;
        float32 worldScale = 1.0f;
        MeshLODSubsystemInternal::computeMeshBounds( component, center, radius, worldScale );
        return _views.computeScreenSize( center, radius );
    }

    string MeshLODSubsystem::explainLOD( const MeshComponent& component ) const
    {
        const Mesh* pMesh = component.getRawMesh();
        if ( pMesh == nullptr )
            return "no mesh";
        // 뷰가 없으면 판정하지 않는다(아래 "no-views") — 수는 예전처럼 무한으로 적는다.
        const optional<float32>                  allowed      = computeAllowedError( component );
        const float32                            allowedError = allowed.has_value() ? *allowed : MathUtil::kMaxFloat;
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "LOD %#/%# screen %# allowed error %# errors [", component.getLODIndex(), pMesh->getLODCount(), computeScreenSize( component ), allowedError );
        for ( size_t lodIndex = 0; lodIndex < pMesh->getLODs().size(); ++lodIndex )
        {
            if ( lodIndex != 0 )
                text.append( ' ' );
            text.appendFormat( "%#", pMesh->getLODs()[lodIndex]._error );
        }
        text.append( "] by " );
        // `update` 와 같은 순서로 누가 단계를 정하는지 가른다.
        const bool bGPUSelects = _bGPUSelectionActive == SW_TRUE && needsCPUSelection() == false && isGPUSelectable( *pMesh, component.getSkinSlot() );
        if ( pMesh->getLODs().empty() )
            text.append( "single" );
        else if ( castTo<MeshSectionComponent>( &component ) != nullptr )
            text.append( "section" );
        else if ( bGPUSelects )
            text.appendFormat( "gpu (strict pick %#)", pMesh->selectLOD( allowedError ) );
        else if ( _forcedLOD >= 0 )
            text.appendFormat( "forced %#", _forcedLOD );
        else if ( hasViews() == false )
            text.append( "no-views" );
        else
            text.appendFormat( "cpu (strict pick %#, refine hysteresis %#)", pMesh->selectLOD( allowedError ), MeshLODSettings::getDefault()._refineHysteresis );
        return text.toString();
    }

    void MeshLODSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        completeFrameJob(); // 앞 일을 적용하지 않고 다시 넘기지 않는다(프레임 단계에서는 이미 적용했다)
        // GPU 컬링이 인스턴스마다 단계를 고르는 프레임은 그것이 고르는 컴포넌트의 단계를 건드리지 않는다(고정 단계 · 대기 뷰가 생기면 빌더가 다음 빌드에 CPU 로 돌려 놓는다).
        _bJobGPUPicks = _bGPUSelectionActive == SW_TRUE && needsCPUSelection() == false ? SW_TRUE : SW_FALSE;
        _jobForcedLOD = _forcedLOD;
        // 월드 캐시는 읽기만 해야 한다(더티 노드를 읽으면 `ensureWorldCache` 가 계층을 합성해 쓴다) — 남은 더티는 일을 넘기기 전에 게임 스레드가 펼친다.
        if ( _manager.hasDirtySceneTransforms() )
            _manager.flushSceneTransforms();
        _listPickedLOD.resize( _manager.getPrimitiveRegistry().getLODPrimitives().size() );
        _bJobLaunched = SW_TRUE;
        if ( engine::isEveryEngineSubsystemBound() == false )
        {
            runPickJob(); // 워커가 없으면(테스트 · 도구) 지금 고른다 — 적용은 그래도 `completeFrameJob` 이다
            return;
        }
        TaskSubsystem& taskManager = engine::getSubsystem<TaskSubsystem>();
        TaskHandle     task        = taskManager.emplaceTask( "MeshLODSubsystem", SW_DELEGATE_METHOD( TaskDelegate, &MeshLODSubsystem::runPickJob, this ) );
        taskManager.addToStage( _jobStage, task, "MeshLODSubsystem" );
        task.submit();
        _bJobOnWorkers = SW_TRUE;
    }

    void MeshLODSubsystem::runPickJob()
    {
        SW_PROFILE_SCOPE( "Job.MeshLOD.select" );
        // 고르기(화면 크기 · 판정)는 컴포넌트마다 독립이라 워커로 나눈다. 일이 도는 동안(`FlushEnd` ~ `DestroyPost` 앞) 씬을 고치는 서비스가 없다(등록의 접근 선언).
        // 스레드 안전: 본문은 뷰 · 옮겨 둔 고정 단계 · 컴포넌트의 메시 · 월드 캐시를 읽고 자기 칸 `_listPickedLOD[index]` 에만 쓴다. 레지스트리의 목록은 고르기 · 적용이 바꾸지 않는다.
        const vector<MeshComponent*>& listPrimitive = _manager.getPrimitiveRegistry().getLODPrimitives();
        const int32                   forcedLOD     = _jobForcedLOD;
        const bool                    bGPUPicks     = _bJobGPUPicks == SW_TRUE;
        engine::parallelFor( span<LODPick>( _listPickedLOD ), ParallelSchedule::byCost(), [this, &listPrimitive, forcedLOD, bGPUPicks]( uint32 index, LODPick& outPicked )
        { outPicked = pickLOD( *listPrimitive[index], forcedLOD, bGPUPicks ); } );
        // 고정 단계는 비교용이라 예산으로 바꾸지 않는다(넘치면 풀이 빼고 오류를 남긴다).
        if ( forcedLOD < 0 )
            fitPickedSkinLODs();
    }

    bool MeshLODSubsystem::waitPickJob()
    {
        if ( _bJobLaunched == SW_FALSE )
            return false;
        if ( _bJobOnWorkers == SW_TRUE )
            engine::getSubsystem<TaskSubsystem>().waitStage( _jobStage, "MeshLODSubsystem" );
        _bJobOnWorkers = SW_FALSE;
        _bJobLaunched  = SW_FALSE;
        return true;
    }

    void MeshLODSubsystem::completeFrameJob()
    {
        if ( waitPickJob() == false )
            return;
        SW_PROFILE_SCOPE( "GT.MeshLOD.apply" );
        // 적용을 일에 두지 않는 까닭은 `setLODIndex` 가 오너의 구간 컴포넌트 단계를 함께 쓰기 때문이다. 구간을 쓰는 것은 구간이 따르는 주 메시 하나라 적용 차례는 결과에 닿지 않는다.
        // 텍스처 스트리밍 일이 아직 돌 수 있으나 그 일은 단계 번호를 읽지 않는다.
        const vector<MeshComponent*>& listPrimitive = _manager.getPrimitiveRegistry().getLODPrimitives();
        SW_ASSERT( listPrimitive.size() == _listPickedLOD.size() );
        for ( uint32 index = 0; index < static_cast<uint32>( _listPickedLOD.size() ); ++index )
        {
            if ( _listPickedLOD[index]._lodIndex != kKeepLOD )
                listPrimitive[index]->setLODIndex( _listPickedLOD[index]._lodIndex );
        }
    }

    void MeshLODSubsystem::fitPickedSkinLODs()
    {
        // 스킨 칸 하나는 변형 풀에서 고른 단계의 정점만큼 결과 자리를 쓰고, 풀이 차면 그 캐릭터는 그려지지 않는다(`GPUMeshMorphPool::rebuildSkinInstanceRows`).
        // 그리는 단계와 스키닝하는 단계가 같아야 하므로 렌더 스레드가 아니라 단계를 고르는 일(`runPickJob`)에서 맞춘다.
        // shortcut: 예산은 이 씬의 LOD 목록에 든 스킨 칸만 센다. 모프 구간 · 단계 하나짜리 스킨 메시 · 다른 씬의 칸은 빼지 않아 그것들이 크면 풀이 여전히 넘칠 수 있다. 그런 장면이 생기면 렌더가 그 프레임에 쓴 후보 밖 정점 수를 받아 예산에서 뺀다.
        _listSkinCandidate.clear();
        _listSkinCandidatePick.clear();
        const vector<MeshComponent*>& listPrimitive = _manager.getPrimitiveRegistry().getLODPrimitives();
        for ( uint32 index = 0; index < static_cast<uint32>( _listPickedLOD.size() ); ++index )
        {
            const LODPick& pick = _listPickedLOD[index];
            if ( pick._lodIndex == kKeepLOD )
                continue;
            const MeshComponent& component = *listPrimitive[index];
            const Mesh*          pMesh     = component.getRawMesh();
            const bool           bSkinned  = pMesh != nullptr && pMesh->hasSkin();
            if ( component.getSkinSlot() == constant::invalid_index::kUint32 || bSkinned == false )
                continue;
            _listSkinCandidate.push_back( SkinBudgetCandidate{ pMesh, pick._allowedError, component.getLODIndex(), pick._lodIndex, component.getPrimitiveIndex() } );
            _listSkinCandidatePick.push_back( index );
        }
        if ( _listSkinCandidate.empty() )
            return;
        (void)fitSkinDeformBudget( _listSkinCandidate, engine::getSubsystem<EngineConfig>()._render._meshDeformPoolMaxVertices );
        for ( size_t candidateIndex = 0; candidateIndex < _listSkinCandidate.size(); ++candidateIndex )
        {
            _listPickedLOD[_listSkinCandidatePick[candidateIndex]]._lodIndex = _listSkinCandidate[candidateIndex]._lodIndex;
        }
    }

    uint64 MeshLODSubsystem::fitSkinDeformBudget( vector<SkinBudgetCandidate>& inoutListCandidate, uint64 budgetVertices )
    {
        using Internal = MeshLODSubsystemInternal;
        uint64 total   = 0;
        for ( const SkinBudgetCandidate& candidate : inoutListCandidate )
        {
            total += Internal::getLevelVertexCount( *candidate._pMesh, candidate._lodIndex );
        }
        if ( total <= budgetVertices )
            return total;

        // 여유 없이 고른 단계에서 출발해 "다음 단계 오차 / 허용"(그 단계로 내렸을 때 허용을 몇 배 키워야 하는가)이 작은 것부터 한 단계씩 내린다.
        // 메시마다 단계 오차는 거칠수록 작아지지 않으므로(`Mesh::setLODs`) 배율도 그렇다. 사건을 배율로 한 번 안정 정렬하면 후보마다 단계 차례가 지켜진다.
        struct Step
        {
            float32 _scale;
            uint32  _candidate;
        };
        const uint32   candidateCount = static_cast<uint32>( inoutListCandidate.size() );
        vector<uint32> listLevel( candidateCount );
        vector<Step>   listStep;
        uint64         strictTotal = 0;
        for ( uint32 candidateIndex = 0; candidateIndex < candidateCount; ++candidateIndex )
        {
            const SkinBudgetCandidate& candidate = inoutListCandidate[candidateIndex];
            const vector<MeshLOD>&     listLOD   = candidate._pMesh->getLODs();
            const uint32               level     = candidate._pMesh->selectLOD( candidate._allowedError );
            listLevel[candidateIndex]            = level;
            strictTotal += Internal::getLevelVertexCount( *candidate._pMesh, level );
            for ( uint32 next = level; next < static_cast<uint32>( listLOD.size() ); ++next ) // listLOD[next] 가 단계 next + 1 이다
            {
                const float32 scale = candidate._allowedError > 0.0f ? listLOD[next]._error / candidate._allowedError : MathUtil::kMaxFloat; // 허용 0(눈이 경계 안)은 맨 나중
                listStep.push_back( Step{ scale, candidateIndex } );
            }
        }
        // 배율이 같으면 프리미티브 번호로 가른다(후보 목록 순서는 실행마다 다르다). 한 후보의 사건끼리는 안정 정렬이 단계 차례를 지킨다.
        std::stable_sort( listStep.begin(), listStep.end(), [&inoutListCandidate]( const Step& lhs, const Step& rhs )
        {
            if ( lhs._scale != rhs._scale )
                return lhs._scale < rhs._scale;
            return inoutListCandidate[lhs._candidate]._primitiveIndex < inoutListCandidate[rhs._candidate]._primitiveIndex;
        } );
        float32 scale = 1.0f;
        for ( const Step& step : listStep )
        {
            if ( strictTotal <= budgetVertices )
                break;
            const SkinBudgetCandidate& candidate = inoutListCandidate[step._candidate];
            const uint32               level     = listLevel[step._candidate];
            strictTotal                          = strictTotal - Internal::getLevelVertexCount( *candidate._pMesh, level ) + Internal::getLevelVertexCount( *candidate._pMesh, level + 1 ); // 거친 단계가 정점이 더 많아도 넘치지 않게 빼고 더한다
            listLevel[step._candidate]           = level + 1;
            scale                                = MathUtil::max( scale, step._scale );
        }

        // 배율을 곱한 허용으로 다시 고른다(고운 쪽 여유가 그대로 걸려 예산 경계에서 프레임마다 오가지 않는다). 위에서 내린 단계보다 곱게는 가지 않는다(곱셈 반올림으로 경계 하나를 덜 넘을 수 있다).
        total = 0;
        for ( uint32 candidateIndex = 0; candidateIndex < candidateCount; ++candidateIndex )
        {
            SkinBudgetCandidate& candidate = inoutListCandidate[candidateIndex];
            const bool           bOverflow = candidate._allowedError > MathUtil::kMaxFloat / scale;
            const float32        scaled    = bOverflow ? MathUtil::kMaxFloat : candidate._allowedError * scale;
            candidate._lodIndex            = MathUtil::max( listLevel[candidateIndex], selectNextLOD( *candidate._pMesh, scaled, candidate._currentLOD ) );
            total += Internal::getLevelVertexCount( *candidate._pMesh, candidate._lodIndex );
        }
        return total;
    }

    MeshLODSubsystem::LODPick MeshLODSubsystem::pickLOD( const MeshComponent& component, int32 forcedLOD, bool bGPUPicks ) const
    {
        // LOD 목록에는 메시가 단계 여럿일 때만 든다(`MeshComponent::onMeshAssigned`).
        const Mesh* pMesh = component.getRawMesh();
        // 구간 컴포넌트는 따르는 주 메시의 단계를 받는다(`MeshComponent::setLODIndex`) — 따로 고르면 경계에서 단계가 갈린다.
        if ( pMesh == nullptr || castTo<MeshSectionComponent>( &component ) != nullptr )
            return LODPick{};
        if ( bGPUPicks && isGPUSelectable( *pMesh, component.getSkinSlot() ) )
            return LODPick{};
        if ( forcedLOD >= 0 )
            return LODPick{ static_cast<uint32>( forcedLOD ), 0.0f };
        // 뷰가 없으면(렌더 없는 실행 · 카메라 없는 프레임) 값이 없어 지난 단계를 둔다 — 무한 허용으로 고르면 모두 가장 거친 단계로 간다.
        const optional<float32> allowedError = computeAllowedError( component );
        if ( allowedError.has_value() == false )
            return LODPick{};
        return LODPick{ selectNextLOD( *pMesh, *allowedError, component.getLODIndex() ), *allowedError };
    }
} // namespace sw
