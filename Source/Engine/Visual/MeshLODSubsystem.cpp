#include "pch.h"

#include "Engine/Visual/MeshLODSubsystem.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Foundation/EngineParallel.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Visual/Component/MeshComponent.h"
#include "Engine/Visual/Component/MeshSectionComponent.h"
#include "Engine/Visual/MeshLODSettings.h"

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
                outWorldScale     = component.getWorldMatrix().getMaximumAxisScale();
                const Mesh* pMesh = component.getRawMesh();
                if ( pMesh != nullptr && pMesh->getVertexCount() > 0 )
                    outRadius = pMesh->getBoundingRadius() * outWorldScale;
            }
        };
    } // namespace

    SW_SCENE_SUBSYSTEM( MeshLODSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ) )

    MeshLODSubsystem::MeshLODSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _listView{}
        , _listPrimitive{}
        , _listPickedLOD{}
        , _pendingView{}
        , _forcedLOD{ kPickByScreenError }
        , _bHasPendingView{ SW_FALSE }
        , _bGPUSelectionActive{ SW_FALSE }
    {
    }

    void MeshLODSubsystem::setViews( const vector<LODView>& listView )
    {
        _listView = listView;
    }

    void MeshLODSubsystem::setPendingView( const LODView& view )
    {
        _pendingView     = view;
        _bHasPendingView = SW_TRUE;
    }

    void MeshLODSubsystem::clearPendingView()
    {
        _bHasPendingView = SW_FALSE;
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
        return _forcedLOD >= 0 || _bHasPendingView == SW_TRUE || hasViews() == false;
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
        const float32 errorNDC = MeshLODSettings::getDefault().computeErrorNDC();
        float32       allowed  = MathUtil::kMaxFloat;
        for ( const LODView& view : _listView )
        {
            allowed = MathUtil::min( allowed, LODView::computeAllowedError( view, center, radius, errorNDC ) );
        }
        if ( _bHasPendingView == SW_TRUE )
            allowed = MathUtil::min( allowed, LODView::computeAllowedError( _pendingView, center, radius, errorNDC ) );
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
        float32 screenSize = 0.0f;
        for ( const LODView& view : _listView )
        {
            screenSize = MathUtil::max( screenSize, LODView::computeScreenSize( view, center, radius ) );
        }
        if ( _bHasPendingView == SW_TRUE )
            screenSize = MathUtil::max( screenSize, LODView::computeScreenSize( _pendingView, center, radius ) );
        return screenSize;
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
        if ( pMesh->getLODs().empty() )
            text.append( "single" );
        else if ( castTo<MeshSectionComponent>( &component ) != nullptr )
            text.append( "section" );
        else if ( _bGPUSelectionActive == SW_TRUE && needsCPUSelection() == false && isGPUSelectable( *pMesh, component.getSkinSlot() ) )
            text.appendFormat( "gpu (strict pick %#)", pMesh->selectLOD( allowedError ) );
        else if ( _forcedLOD >= 0 )
            text.appendFormat( "forced %#", _forcedLOD );
        else if ( hasViews() == false )
            text.append( "no-views" );
        else
            text.appendFormat( "cpu (strict pick %#, refine hysteresis %#)", pMesh->selectLOD( allowedError ), MeshLODSettings::getDefault()._refineHysteresis );
        return string( text.view() );
    }

    void MeshLODSubsystem::update( float32 deltaTime )
    {
        (void)deltaTime;
        SW_PROFILE_SCOPE( "GT.MeshLOD.select" );
        // GPU 컬링이 인스턴스마다 단계를 고르는 프레임은 그것이 고르는 컴포넌트의 단계를 건드리지 않는다(고정 단계 · 대기 뷰가 생기면 빌더가 다음 빌드에 CPU 로 돌려 놓는다).
        const bool                                bGPUPicks    = _bGPUSelectionActive == SW_TRUE && needsCPUSelection() == false;
        const unordered_set<PrimitiveComponent*>& setPrimitive = _manager.getPrimitiveRegistry().getLODPrimitives();
        _listPrimitive.assign( setPrimitive.begin(), setPrimitive.end() );
        const vector<PrimitiveComponent*>& listPrimitive = _listPrimitive;
        const int32                        forcedLOD     = _forcedLOD;
        const uint32                       count         = static_cast<uint32>( listPrimitive.size() );
        // 고르기(화면 크기 · 판정)는 컴포넌트마다 독립이라 워커로 나누고, 적용(`setLODIndex`)은 이 스레드가 목록 순서로 한다(언리얼 ParallelFor + 게임 스레드 반영).
        // 스레드 안전: 본문은 뷰 · 고정 단계(이 객체, 병렬 동안 바뀌지 않는다) · 컴포넌트의 메시 · 월드 캐시를 읽고 자기 칸 `_listPickedLOD[index]` 에만 쓴다.
        // 적용을 본문에 두지 않는 까닭은 `setLODIndex` 가 오너의 구간 컴포넌트 단계를 함께 쓰기 때문이다. 구간을 쓰는 것은 구간이 따르는 주 메시 하나라 적용 차례는 결과에 닿지 않는다.
        // 월드 캐시는 읽기만 해야 한다(더티 노드를 읽으면 `ensureWorldCache` 가 계층을 합성해 쓴다) — 남은 더티가 있으면 먼저 펼친다(`runFrameStepFrameSystems` 와 같은 규칙).
        if ( _manager.hasDirtySceneTransforms() )
            _manager.flushSceneTransforms();
        _listPickedLOD.resize( count );
        engine::runParallelIntoByCost<uint32>( _listPickedLOD, [this, &listPrimitive, forcedLOD, bGPUPicks]( uint32 index, uint32& outPicked )
        { outPicked = pickLOD( static_cast<const MeshComponent&>( *listPrimitive[index] ), forcedLOD, bGPUPicks ); } );
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( _listPickedLOD[index] != kKeepLOD )
                static_cast<MeshComponent&>( *listPrimitive[index] ).setLODIndex( _listPickedLOD[index] );
        }
    }

    uint32 MeshLODSubsystem::pickLOD( const MeshComponent& component, int32 forcedLOD, bool bGPUPicks ) const
    {
        // 레지스트리에 들어오는 것은 메시 계열뿐이다(`PrimitiveComponent.h` 의 불변식). LOD 목록에는 메시가 단계 여럿일 때만 든다(`MeshComponent::onMeshAssigned`).
        const Mesh* pMesh = component.getRawMesh();
        // 구간 컴포넌트는 따르는 주 메시의 단계를 받는다(`MeshComponent::setLODIndex`) — 따로 고르면 경계에서 단계가 갈린다.
        if ( pMesh == nullptr || castTo<MeshSectionComponent>( &component ) != nullptr )
            return kKeepLOD;
        if ( bGPUPicks && isGPUSelectable( *pMesh, component.getSkinSlot() ) )
            return kKeepLOD;
        if ( forcedLOD >= 0 )
            return static_cast<uint32>( forcedLOD );
        // 뷰가 없으면(렌더 없는 실행 · 카메라 없는 프레임) 값이 없어 지난 단계를 둔다 — 무한 허용으로 고르면 모두 가장 거친 단계로 간다.
        const optional<float32> allowedError = computeAllowedError( component );
        if ( allowedError.has_value() == false )
            return kKeepLOD;
        return selectNextLOD( *pMesh, *allowedError, component.getLODIndex() );
    }
} // namespace sw
