#include "pch.h"

#include "Engine/Rendering/Visual/MeshLODSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshImpostorComponent.h"
#include "Engine/Rendering/Visual/Component/MeshSectionComponent.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include <algorithm>

namespace sw
{
    struct MeshLODSubsystem::ImpostorDraw
    {
        IdentityToken                _meshID{};
        float4                       _tint{};
        MaterialCache::Handle        _materialHandle{};
        shared_ptr<Mesh>             _card{};
        shared_ptr<MaterialInstance> _instance{}; ///< 빌린 머티리얼보다 먼저 놓는다(선언이 뒤라 먼저 소멸)
    };

    namespace
    {
        struct MeshLODSubsystemInternal
        {
            /** @brief 화면 크기 · 허용 오차가 쓰는 경계 구(월드)와 월드 최대 축 스케일입니다. */
            static void computeMeshBounds( const MeshComponent& component, float3& outCenter, float32& outRadius, float32& outWorldScale )
            {
                outRadius = 0.0f;
                (void)component.tryGetWorldBounds( outCenter, outRadius ); // 메시 컴포넌트는 늘 경계를 낸다
                // 크기는 메시 경계로 잰다. 컴포넌트 경계는 컬링 여유(스킨드 1.5 배 · VAT)를 품어 그대로 쓰면 단계가 늘 한 칸 곱다(언리얼 LOD 화면 크기도 메시 경계다).
                outWorldScale     = component.getWorldMatrix().getMaximumAxisLength();
                const Mesh* pMesh = component.getRawMesh();
                if ( pMesh != nullptr && pMesh->getVertexCount() > 0 )
                    outRadius = pMesh->getBoundingRadius() * outWorldScale;
            }

            /** @brief 단계 @p lodIndex 를 스키닝할 때 변형 풀이 쓰는 정점 수입니다(`GPUSkinInstanceTable::rebuild` 와 같은 셈 — 단계 수를 넘으면 가장 거친 단계). */
            static uint64 getLevelVertexCount( const MeshLODSubsystem::Table& levels, uint32 lodIndex )
            {
                return levels._listVertexCount[MathUtil::min( static_cast<size_t>( lodIndex ), levels._listVertexCount.size() - 1 )];
            }

            /** @brief 이 사본이 변형 풀 예산에 드는 스킨 칸이면 true 입니다. */
            static bool usesSkinBudget( const MeshLODSubsystem::MeshSlotCopy& copy )
            {
                return copy._skinSlot != constant::InvalidIndex::kUint32 && copy._bSkinned == SW_TRUE;
            }
        };
    } // namespace

    // 고르기는 `FlushEnd` 에 워커에 넘겨 다음 프레임의 `FlushEnd` 본문 앞에서 적용한다. 일은 사본만 읽어 씬 접근 선언이 비어 있다.
    SW_SCENE_SUBSYSTEM( MeshLODSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ), SceneFrameStep::FlushEnd, SceneFrameAccess{} )

    void MeshLODSubsystem::Table::assign( const Mesh& mesh )
    {
        _listError.clear();
        _listVertexCount.clear();
        _listVertexCount.push_back( mesh.getVertexCount() );
        for ( const MeshLOD& lod : mesh.getLODs() )
        {
            _listError.push_back( lod._error );
            _listVertexCount.push_back( lod._vertexCount );
        }
    }

    uint32 MeshLODSubsystem::Table::selectLOD( float32 allowedError ) const
    {
        return static_cast<uint32>( std::upper_bound( _listError.begin(), _listError.end(), allowedError ) - _listError.begin() );
    }

    MeshLODSubsystem::MeshLODSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _views{}
        , _listChangedSlot{}
        , _listChangedFresh{}
        , _listFreshSlot{}
        , _copyGeneration{ 0 }
        , _copyReloadEpoch{ 0 }
        , _skinnedSlotCount{ 0 }
        , _viewCutSerial{ 0 }
        , _forcedLOD{ kPickByScreenError }
        , _bGPUSelectionActive{ SW_FALSE }
        , _bViewCutRequested{ SW_FALSE }
        , _job{ "MeshLODSubsystem", &MeshLODSubsystem::runSelectJob }
        , _listImpostorDraw{}
    {
    }

    MeshLODSubsystem::~MeshLODSubsystem() = default;

    void MeshLODSubsystem::updateImpostorLOD( float32 refineHysteresis )
    {
        for ( MeshImpostorComponent* const pImpostor : _manager.getComponentRegistry().getAll<MeshImpostorComponent>() )
        {
            MeshComponent* const pComponent = pImpostor->getOwner().getComponent<MeshComponent>();
            if ( pComponent == nullptr )
                continue;
            const Mesh* const         pMesh        = pComponent->getRawMesh();
            const bool                bHasImpostor = pImpostor->isActiveInHierarchy() && pMesh != nullptr && pMesh->hasImpostor();
            const bool                bWholeStatic = pComponent->getSkinSlot() == constant::InvalidIndex::kUint32 && pComponent->getSectionName().empty();
            const bool                bShow        = bHasImpostor && bWholeStatic &&
                                                     MeshImpostor::selectByScreenSize( pImpostor->isShowingImpostor(), computeScreenSize( *pComponent ), pImpostor->getScreenSize(), refineHysteresis );
            const ImpostorDraw* const pDraw        = bShow ? getOrCreateImpostorDraw( *pComponent, *pMesh, pImpostor->getTint() ) : nullptr;
            if ( pDraw != nullptr )
                pComponent->setDrawProxy( MeshComponent::DrawProxy{ pDraw->_card, pDraw->_materialHandle.get(), pDraw->_instance } );
            else
                pComponent->setDrawProxy( MeshComponent::DrawProxy{} );
            pImpostor->setShowingImpostor( pDraw != nullptr );
        }
    }

    const MeshLODSubsystem::ImpostorDraw* MeshLODSubsystem::getOrCreateImpostorDraw( const MeshComponent& component, const Mesh& mesh, const float4& tint )
    {
        for ( const unique_ptr<ImpostorDraw>& pDraw : _listImpostorDraw )
        {
            if ( pDraw->_meshID == mesh.getContentID() && Memory::compare( &pDraw->_tint, &tint, sizeof( float4 ) ) == 0 )
                return pDraw.get();
        }
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return nullptr;
        unique_ptr<ImpostorDraw> pCreated = sw::make_unique<ImpostorDraw>();
        pCreated->_meshID                 = mesh.getContentID();
        pCreated->_tint                   = tint;
        pCreated->_materialHandle         = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().acquire( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._impostorMaterial.get(), MaterialCache::AcquireMode::Draw );
        pCreated->_card                   = mesh.getImpostor().createCard();
        if ( pCreated->_materialHandle.get() == nullptr || pCreated->_card == nullptr )
            return nullptr;
        pCreated->_instance = MaterialInstance::create( pCreated->_materialHandle.get() );
        mesh.getImpostor().applyMaterialParameters( *pCreated->_instance, component.getMeshID(), tint );
        _listImpostorDraw.push_back( std::move( pCreated ) );
        return _listImpostorDraw.back().get();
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

    void MeshLODSubsystem::selectForViewCut()
    {
        _bViewCutRequested = SW_TRUE;
        ++_viewCutSerial;
        update( GameSeconds{} ); // 모든 칸이 새 칸처럼 게임 스레드에서 바로 고르고 적용된다
    }

    uint32 MeshLODSubsystem::selectNextLOD( const Table& levels, float32 allowedError, uint32 currentLOD, float32 refineHysteresis )
    {
        const uint32 strictLOD = levels.selectLOD( allowedError );
        if ( strictLOD >= currentLOD )
            return strictLOD;
        // 고운 쪽으로는 허용 오차가 여유만큼 더 줄어야 간다. 허용을 그만큼 늘려 다시 고른다.
        const uint32 relaxedLOD = levels.selectLOD( allowedError * ( 1.0f + refineHysteresis ) );
        return MathUtil::min( relaxedLOD, currentLOD );
    }

    bool MeshLODSubsystem::isGPUSelectable( const Mesh& mesh, uint32 skinSlot )
    {
        return isGPUSelectable( skinSlot, mesh.getSections().empty() == false );
    }

    bool MeshLODSubsystem::isGPUSelectable( uint32 skinSlot, bool bHasSections )
    {
        return skinSlot == constant::InvalidIndex::kUint32 && bHasSections == false;
    }

    bool MeshLODSubsystem::needsCPUSelection() const
    {
        return _forcedLOD >= 0 || hasPendingView() || hasViews() == false;
    }

    optional<float32> MeshLODSubsystem::computeAllowedError( const MeshComponent& component ) const
    {
        float3  center{};
        float32 radius     = 0.0f;
        float32 worldScale = 1.0f;
        MeshLODSubsystemInternal::computeMeshBounds( component, center, radius, worldScale );
        return computeViewAllowedError( _views, center, radius, worldScale, MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() ).computeErrorNDC() );
    }

    optional<float32> MeshLODSubsystem::computeViewAllowedError( const LODViewSet& views, const float3& center, float32 radius, float32 worldScale, float32 errorNDC )
    {
        if ( views.hasViewToMeasure() == false )
            return nullopt;
        // 가장 엄한 뷰(허용이 가장 작은 뷰)가 단계를 정한다. 단계 오차는 메시 공간이라 월드 허용을 최대 축 스케일로 나눈다(GPU 컬링과 같다).
        const float32 allowed = views.computeAllowedError( center, radius, errorNDC );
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
        const Table                              levels{ *pMesh };
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "LOD %#/%# screen %# allowed error %# errors [", component.getLODIndex(), pMesh->getLODCount(), computeScreenSize( component ), allowedError );
        for ( size_t lodIndex = 0; lodIndex < levels._listError.size(); ++lodIndex )
        {
            if ( lodIndex != 0 )
                text.append( ' ' );
            text.appendFormat( "%#", levels._listError[lodIndex] );
        }
        text.append( "] by " );
        // `update` 와 같은 순서로 누가 단계를 정하는지 가른다.
        const bool bGPUSelects = _bGPUSelectionActive == SW_TRUE && needsCPUSelection() == false && isGPUSelectable( *pMesh, component.getSkinSlot() );
        if ( levels._listError.empty() )
            text.append( "single" );
        else if ( TypeCastUtil::castTo<MeshSectionComponent>( &component ) != nullptr )
            text.append( "section" );
        else if ( bGPUSelects )
            text.appendFormat( "gpu (strict pick %#)", levels.selectLOD( allowedError ) );
        else if ( _forcedLOD >= 0 )
            text.appendFormat( "forced %#", _forcedLOD );
        else if ( hasViews() == false )
            text.append( "no-views" );
        else
            text.appendFormat( "cpu (strict pick %#, refine hysteresis %#)", levels.selectLOD( allowedError ), MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._refineHysteresis );
        return text.toString();
    }

    void MeshLODSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        completeFrameJob(); // 앞 결과를 적용하지 않고 다시 넘기지 않는다(프레임 단계에서는 이미 적용했다)
        // 고정 단계도 뷰도 없으면 고를 것이 없다 — 지난 단계가 남고 사본은 버린다(텍스처 스트리밍도 뷰가 있어야 읽는다).
        if ( _forcedLOD < 0 && hasViews() == false )
        {
            releaseSlotCopies();
            return;
        }
        // 사본이 읽는 월드 캐시는 펼친 뒤여야 한다(`FlushEnd` 본문이 펼친다).
        SW_ASSERT( _manager.hasDirtySceneTransforms() == false );
        const MeshLODSettings& settings = MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() ); // 워커 본문은 서비스를 찾지 않고 입력에 실린 값을 읽는다
        updateImpostorLOD( settings._refineHysteresis );
        // GPU 컬링이 인스턴스마다 단계를 고르는 프레임은 그것이 고르는 컴포넌트의 단계를 건드리지 않는다(고정 단계 · 대기 뷰가 생기면 빌더가 다음 빌드에 CPU 로 돌려 놓는다).
        const uint8 bGPUPicks = _bGPUSelectionActive == SW_TRUE && needsCPUSelection() == false ? SW_TRUE : SW_FALSE;
        _job.launch( [this, bGPUPicks, &settings]( PickInput& inoutInput, PickOutput& inoutOutput )
        {
            // GPU 가 고르던 것을 CPU 가 넘겨받거나(빌더가 이번 빌드부터 컴포넌트 단계를 그린다) 고정 단계가 바뀌면 컴포넌트 단계가 묵었다. 모든 칸을 이 프레임에 고른다.
            const bool bPickAll          = ( inoutInput._bGPUPicks == SW_TRUE && bGPUPicks == SW_FALSE ) || inoutInput._forcedLOD != _forcedLOD || _bViewCutRequested == SW_TRUE;
            inoutInput._bViewCut         = _bViewCutRequested;
            _bViewCutRequested           = SW_FALSE;
            inoutInput._bGPUPicks        = bGPUPicks;
            inoutInput._forcedLOD        = _forcedLOD;
            inoutInput._views            = _views;
            inoutInput._errorNDC         = settings.computeErrorNDC();
            inoutInput._refineHysteresis = settings._refineHysteresis;
            refreshSlotCopies( inoutInput._listSlot );
            const uint32 slotCount = static_cast<uint32>( inoutInput._listSlot.size() );
            inoutOutput._listPicked.resize( slotCount );
            if ( bPickAll )
            {
                _listFreshSlot.resize( slotCount );
                for ( uint32 slot = 0; slot < slotCount; ++slot )
                {
                    _listFreshSlot[slot] = slot;
                }
            }
            if ( _manager.getPrimitiveRegistry().getLODPrimitives().empty() )
                return false;
            inoutInput._skinBudget = _skinnedSlotCount > 0 ? engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._meshDeformPoolMaxVertices : 0;
            selectFreshSlots( inoutInput, inoutOutput );
            return true;
        } );
    }

    void MeshLODSubsystem::refreshSlotCopies( vector<MeshSlotCopy>& inoutListSlot )
    {
        SW_PROFILE_SCOPE( "GT.MeshLOD.refreshCopy" );
        PrimitiveRegistry&            registry      = _manager.getPrimitiveRegistry();
        const vector<MeshComponent*>& listPrimitive = registry.getAll();
        const uint32                  slotCount     = static_cast<uint32>( listPrimitive.size() );
        const AssetManager* const     pAssets       = _manager.getSceneEngineSubsystems()._pAssetManager;
        const uint32                  reloadEpoch   = pAssets != nullptr ? pAssets->getCacheRegistry().getReloadEpoch() : 0u;
        // 제자리 다시 읽기(메시 핫 리로드)는 칸을 더티로 만들지 않아 전부 다시 베낀다. 세대 0 은 어느 레지스트리의 것도 아니라 역시 전부다.
        const bool bIncremental = registry.collectMeshChanges( _copyGeneration, _listChangedSlot ) && reloadEpoch == _copyReloadEpoch;
        if ( bIncremental )
        {
            registry.appendPendingMeshSlots( _listChangedSlot );
            VectorUtil::sortUnique( _listChangedSlot );
        }
        else
        {
            _listChangedSlot.resize( slotCount );
            for ( uint32 slot = 0; slot < slotCount; ++slot )
            {
                _listChangedSlot[slot] = slot;
            }
        }
        _copyReloadEpoch = reloadEpoch;
        _copyGeneration  = registry.getMeshChangeGeneration();
        inoutListSlot.resize( slotCount ); // 칸 영역은 줄지 않는다

        const uint32 changedCount = static_cast<uint32>( _listChangedSlot.size() );
        _listChangedFresh.resize( changedCount );
        uint32 oldSkinned = 0;
        for ( const uint32 slot : _listChangedSlot )
        {
            oldSkinned += MeshLODSubsystemInternal::usesSkinBudget( inoutListSlot[slot] ) ? 1u : 0u;
        }
        // 바뀐 칸만 베낀다. 스레드 안전: 본문은 컴포넌트 · 메시 · 펼친 월드 캐시를 읽고 자기 칸의 사본과 깃발에만 쓴다(칸 번호는 겹치지 않는다).
        EngineThreadAccess::parallelFor( changedCount, ParallelSchedule::byCost(), [this, &registry, &listPrimitive, &inoutListSlot]( uint32 start, uint32 end )
        {
            for ( uint32 changedIndex = start; changedIndex < end; ++changedIndex )
            {
                const uint32               slot       = _listChangedSlot[changedIndex];
                MeshSlotCopy&              copy       = inoutListSlot[slot];
                const MeshComponent* const pComponent = listPrimitive[slot];
                const Mesh* const          pMesh      = pComponent != nullptr ? pComponent->getRawMesh() : nullptr;
                if ( pMesh == nullptr )
                {
                    copy                            = MeshSlotCopy{};
                    _listChangedFresh[changedIndex] = SW_FALSE;
                    continue;
                }
                const uint32 serial             = registry.getPrimitiveSerials()[slot];
                const uint16 teleportSerial     = pComponent->getTeleportSerial();
                const bool   bMeshChanged       = copy._meshID != pMesh->getContentID();
                const bool   bFresh             = bMeshChanged || copy._serial != serial || copy._teleportSerial != teleportSerial;
                _listChangedFresh[changedIndex] = bFresh ? SW_TRUE : SW_FALSE;
                MeshLODSubsystemInternal::computeMeshBounds( *pComponent, copy._center, copy._radius, copy._worldScale );
                copy._levels.assign( *pMesh );
                // 다를 때만 넣는다 — 같은 메시를 쓰는 칸들이 워커에서 토큰 참조 수를 다투지 않는다.
                if ( bMeshChanged )
                    copy._meshID = pMesh->getContentID();
                copy._position          = pComponent->getWorldPosition();
                copy._uvDensity         = pMesh->getUVDensity() / MathUtil::max( pMesh->getBoundingRadius(), MathUtil::kEpsilon );
                copy._serial            = serial;
                copy._skinSlot          = pComponent->getSkinSlot();
                copy._teleportSerial    = teleportSerial;
                copy._lodIndex          = static_cast<uint8>( pComponent->getLODIndex() );
                copy._bSectionComponent = TypeCastUtil::castTo<MeshSectionComponent>( pComponent ) != nullptr ? SW_TRUE : SW_FALSE;
                copy._bHasSections      = pMesh->getSections().empty() ? SW_FALSE : SW_TRUE;
                copy._bSkinned          = pMesh->hasSkin() ? SW_TRUE : SW_FALSE;
            }
        } );
        _listFreshSlot.clear();
        uint32 newSkinned = 0;
        for ( uint32 changedIndex = 0; changedIndex < changedCount; ++changedIndex )
        {
            const uint32 slot = _listChangedSlot[changedIndex];
            newSkinned += MeshLODSubsystemInternal::usesSkinBudget( inoutListSlot[slot] ) ? 1u : 0u;
            if ( _listChangedFresh[changedIndex] == SW_TRUE )
                _listFreshSlot.push_back( slot );
        }
        _skinnedSlotCount = _skinnedSlotCount + newSkinned - oldSkinned;
    }

    void MeshLODSubsystem::releaseSlotCopies()
    {
        _job.reset();
        _copyGeneration   = 0;
        _skinnedSlotCount = 0;
    }

    void MeshLODSubsystem::selectFreshSlots( PickInput& inoutInput, PickOutput& inoutOutput )
    {
        if ( _listFreshSlot.empty() )
            return;
        // 새로 생긴 · 순간이동한 칸(과 `update` 가 모두 고르라 한 프레임)은 한 프레임 늦추지 않는다(지난 자리의 거친 단계로 그리지 않게). 씬을 연 첫 프레임은 모든 칸을 여기서 고른다.
        EngineThreadAccess::parallelFor( static_cast<uint32>( _listFreshSlot.size() ), ParallelSchedule::byCost(), [this, &inoutInput, &inoutOutput]( uint32 start, uint32 end )
        {
            for ( uint32 freshIndex = start; freshIndex < end; ++freshIndex )
            {
                const uint32 slot             = _listFreshSlot[freshIndex];
                inoutOutput._listPicked[slot] = computeLOD( inoutInput, inoutInput._listSlot[slot] );
            }
        } );
        bool bFreshSkinned = false;
        for ( const uint32 slot : _listFreshSlot )
        {
            bFreshSkinned = bFreshSkinned || MeshLODSubsystemInternal::usesSkinBudget( inoutInput._listSlot[slot] );
        }
        const auto applyToCopy = [this, &inoutInput, &inoutOutput]( uint32 slot )
        {
            MeshSlotCopy&         copy    = inoutInput._listSlot[slot];
            const optional<uint8> applied = applySelection( slot, copy, inoutOutput._listPicked[slot] );
            if ( applied.has_value() )
                copy._lodIndex = *applied; // 이어 넘기는 일의 "지금 단계"
        };
        // 새 스킨 칸은 변형 풀 예산을 함께 다시 맞춘다 — 넘치면 그 캐릭터가 그 프레임에 그려지지 않는다. 다른 스킨 칸은 지난 일의 판정이 예산의 입력이다.
        if ( bFreshSkinned && inoutInput._forcedLOD < 0 )
        {
            fitSelectedSkinLODs( inoutInput, inoutOutput );
            for ( const uint32 slot : inoutOutput._listSkinCandidatePick )
            {
                applyToCopy( slot );
            }
        }
        for ( const uint32 slot : _listFreshSlot )
        {
            applyToCopy( slot );
        }
    }

    void MeshLODSubsystem::runSelectJob( const PickInput& input, PickOutput& outOutput )
    {
        SW_PROFILE_SCOPE( "Job.MeshLOD.select" );
        // 고르기(화면 크기 · 판정)는 칸마다 독립이라 워커로 나눈다.
        // 스레드 안전: 본문은 일의 입력을 읽고 자기 칸 `_listPicked[index]` 에만 쓴다.
        EngineThreadAccess::parallelFor( span<LODSelection>( outOutput._listPicked ), ParallelSchedule::byCost(), [&input]( uint32 index, LODSelection& outPicked )
        { outPicked = computeLOD( input, input._listSlot[index] ); } );
        // 고정 단계는 비교용이라 예산으로 바꾸지 않는다(넘치면 풀이 빼고 오류를 남긴다).
        if ( input._forcedLOD < 0 )
            fitSelectedSkinLODs( input, outOutput );
    }

    void MeshLODSubsystem::completeFrameJob()
    {
        const PickOutput* const pOutput = _job.finish();
        if ( pOutput == nullptr )
            return;
        SW_PROFILE_SCOPE( "GT.MeshLOD.apply" );
        // 적용을 일에 두지 않는 까닭은 `setLODIndex` 가 오너의 구간 컴포넌트 단계를 함께 쓰기 때문이다. 구간을 쓰는 것은 구간이 따르는 주 메시 하나라 적용 차례는 결과에 닿지 않는다.
        // 사본의 지금 단계는 여기서 고치지 않는다 — 단계를 바꾼 칸은 더티라 다음 `update` 가 다시 베낀다.
        const vector<MeshSlotCopy>& listSlot = _job.getInput()._listSlot;
        for ( uint32 slot = 0; slot < static_cast<uint32>( pOutput->_listPicked.size() ); ++slot )
        {
            (void)applySelection( slot, listSlot[slot], pOutput->_listPicked[slot] );
        }
    }

    bool MeshLODSubsystem::LODSelection::isOutOfView() const
    {
        return _allowedError == MathUtil::kMaxFloat;
    }

    optional<uint8> MeshLODSubsystem::applySelection( uint32 slot, const MeshSlotCopy& copy, const LODSelection& pick )
    {
        if ( pick._lodIndex == kKeepLOD )
            return nullopt;
        const PrimitiveRegistry& registry   = _manager.getPrimitiveRegistry();
        MeshComponent* const     pComponent = registry.getAll()[slot]; // 칸 영역은 줄지 않는다
        if ( pComponent == nullptr || registry.getPrimitiveSerials()[slot] != copy._serial )
            return nullopt;
        const Mesh* const pMesh     = pComponent->getRawMesh();
        const bool        bSameMesh = pMesh != nullptr && pMesh->getContentID() == copy._meshID;
        if ( bSameMesh == false || pComponent->getTeleportSerial() != copy._teleportSerial )
            return nullopt;
        // 예산 후보에서 뺀 칸(`fitSelectedSkinLODs`)과 같은 판정을 변형 풀까지 건넨다 — 풀이 모자라면 이 칸이 화면 안 칸에 자리를 내준다.
        pComponent->setSkinResultOptional( pick.isOutOfView() );
        pComponent->setLODIndex( pick._lodIndex );
        return static_cast<uint8>( pComponent->getLODIndex() );
    }

    void MeshLODSubsystem::onSceneCleared()
    {
        releaseSlotCopies();
    }

    void MeshLODSubsystem::fitSelectedSkinLODs( const PickInput& input, PickOutput& inoutOutput )
    {
        // 스킨 칸 하나는 변형 풀에서 고른 단계의 정점만큼 결과 자리를 쓰고, 풀이 차면 그 캐릭터는 그려지지 않는다(`GPUSkinInstanceTable::rebuild`).
        // 그리는 단계와 스키닝하는 단계가 같아야 하므로 렌더 스레드가 아니라 단계를 고르는 자리에서 맞춘다.
        // shortcut: 예산은 이 씬의 LOD 목록에 든 스킨 칸만 센다. 모프 구간 · 단계 하나짜리 스킨 메시 · 다른 씬의 칸은 빼지 않아 그것들이 크면 풀이 여전히 넘칠 수 있다. 그런 장면이 생기면 렌더가 그 프레임에 쓴 후보 밖 정점 수를 받아 예산에서 뺀다.
        vector<SkinBudgetCandidate>& listCandidate = inoutOutput._listSkinCandidate;
        vector<uint32>&              listPickSlot  = inoutOutput._listSkinCandidatePick;
        listCandidate.clear();
        listPickSlot.clear();
        for ( uint32 slot = 0; slot < static_cast<uint32>( inoutOutput._listPicked.size() ); ++slot )
        {
            const LODSelection& pick          = inoutOutput._listPicked[slot];
            const MeshSlotCopy& copy          = input._listSlot[slot];
            const bool          bNothingToFit = pick._lodIndex == kKeepLOD || copy._levels._listError.empty();
            if ( bNothingToFit || MeshLODSubsystemInternal::usesSkinBudget( copy ) == false )
                continue;
            // 어느 뷰에도 없는 칸은 이미 가장 거친 단계이고 풀이 모자라면 자리를 받지 않는다(`MeshComponent::setSkinResultOptional`) — 화면 밖 인원이 화면 안 캐릭터의 단계를 깎지 않는다.
            if ( pick.isOutOfView() )
                continue;
            listCandidate.push_back( SkinBudgetCandidate{ &copy._levels, pick._allowedError, input.getHistoryLOD( copy ), pick._lodIndex, slot } );
            listPickSlot.push_back( slot );
        }
        if ( listCandidate.empty() )
            return;
        (void)fitSkinDeformBudget( listCandidate, input._skinBudget, input._refineHysteresis );
        for ( size_t candidateIndex = 0; candidateIndex < listCandidate.size(); ++candidateIndex )
        {
            inoutOutput._listPicked[listPickSlot[candidateIndex]]._lodIndex = listCandidate[candidateIndex]._lodIndex;
        }
    }

    uint64 MeshLODSubsystem::fitSkinDeformBudget( vector<SkinBudgetCandidate>& inoutListCandidate, uint64 budgetVertices, float32 refineHysteresis )
    {
        using Internal = MeshLODSubsystemInternal;
        uint64 total   = 0;
        for ( const SkinBudgetCandidate& candidate : inoutListCandidate )
        {
            total += Internal::getLevelVertexCount( *candidate._pLevels, candidate._lodIndex );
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
            const vector<float32>&     listError = candidate._pLevels->_listError;
            const uint32               level     = candidate._pLevels->selectLOD( candidate._allowedError );
            listLevel[candidateIndex]            = level;
            strictTotal += Internal::getLevelVertexCount( *candidate._pLevels, level );
            for ( uint32 next = level; next < static_cast<uint32>( listError.size() ); ++next ) // listError[next] 가 단계 next + 1 이다
            {
                const float32 scale = candidate._allowedError > 0.0f ? listError[next] / candidate._allowedError : MathUtil::kMaxFloat; // 허용 0(눈이 경계 안)은 맨 나중
                listStep.push_back( Step{ scale, candidateIndex } );
            }
        }
        // 배율이 같으면 프리미티브 번호로 가른다(후보 목록 순서는 실행마다 다르다). 한 후보의 사건끼리는 안정 정렬이 단계 차례를 지킨다.
        VectorUtil::sort<SortStability::Stable>( listStep, [&inoutListCandidate]( const Step& lhs, const Step& rhs )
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
            strictTotal                          = strictTotal - Internal::getLevelVertexCount( *candidate._pLevels, level ) + Internal::getLevelVertexCount( *candidate._pLevels, level + 1 ); // 거친 단계가 정점이 더 많아도 넘치지 않게 빼고 더한다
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
            candidate._lodIndex            = MathUtil::max( listLevel[candidateIndex], selectNextLOD( *candidate._pLevels, scaled, candidate._currentLOD, refineHysteresis ) );
            total += Internal::getLevelVertexCount( *candidate._pLevels, candidate._lodIndex );
        }
        return total;
    }

    MeshLODSubsystem::LODSelection MeshLODSubsystem::computeLOD( const PickInput& input, const MeshSlotCopy& copy )
    {
        // 단계가 하나인 메시 · 빈 칸은 고를 것이 없다. 구간 컴포넌트는 따르는 주 메시의 단계를 받는다(`MeshComponent::setLODIndex`) — 따로 고르면 경계에서 단계가 갈린다.
        if ( copy._levels._listError.empty() || copy._bSectionComponent == SW_TRUE )
            return LODSelection{};
        if ( input._bGPUPicks == SW_TRUE && isGPUSelectable( copy._skinSlot, copy._bHasSections == SW_TRUE ) )
            return LODSelection{};
        if ( input._forcedLOD >= 0 )
            return LODSelection{ static_cast<uint32>( input._forcedLOD ), 0.0f };
        // 뷰가 없으면(렌더 없는 실행 · 카메라 없는 프레임) 값이 없어 지난 단계를 둔다 — 무한 허용으로 고르면 모두 가장 거친 단계로 간다.
        const optional<float32> allowedError = computeViewAllowedError( input._views, copy._center, copy._radius, copy._worldScale, input._errorNDC );
        if ( allowedError.has_value() == false )
            return LODSelection{};
        return LODSelection{ selectNextLOD( copy._levels, *allowedError, input.getHistoryLOD( copy ), input._refineHysteresis ), *allowedError };
    }
} // namespace sw
