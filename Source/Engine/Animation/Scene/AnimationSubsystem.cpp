#include "pch.h"

#include "Engine/Animation/Scene/AnimationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/Duration.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Animation/AnimationPlayer.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Foundation/EngineParallel.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    /**
     * @brief `-gv_animationLod=0` — 애니메이션 LOD(가시성 · 갱신 주기 · 본 LOD · 예산)를 끕니다. 비교 측정 · 진단용입니다.
     */
    SW_GLOBAL_VARIABLE( int32, gv_animationLod, 1, "Animation LOD: frustum visibility, update rate, bone LOD and budget (0 = every skeletalMesh every frame)" );

    /**
     * @brief `-gv_animationForceVertexAnimation=1` — 군중 공유를 켠 모든 유닛을 거리와 상관없이 VAT 로 그립니다.
     * @details 성능 설정이라 배포본에도 있다 — 약한 기기(모바일)가 군중 전체를 텍스처 애니메이션으로 돌린다. 언리얼 Animation Sharing 의 플랫폼별 스케일러빌리티 · 유니티 GPU 군중 설정과 같은 자리다.
     */
    SW_GLOBAL_VARIABLE( int32, gv_animationForceVertexAnimation, 0, "Draw every crowd-shared skeletalMesh with vertex animation regardless of distance (low-end scalability, verification)" );
    /**
     * @brief `-gv_animationLODGrade=2` — 모든 유닛의 LOD 등급을 이 값으로 두고 노드를 페이드 없이 바로 바꿉니다(그래프 · 리그 노드의 `max_lod`). -1 이면 판정한 등급입니다.
     * @details 품질 설정이라 배포본에도 있다 — 언리얼 `r.SkeletalMeshLODBias` · `r.ForceLOD`(스케일러빌리티 콘솔 변수)와 같은 자리다. 시나리오(riglod · animgraphlod)가 등급마다의 모양을 본다.
     */
    SW_GLOBAL_VARIABLE( int32, gv_animationLODGrade, -1, "Force every skeletalMesh's animation LOD grade (graph layers, blend branches and rig nodes compare it with max_lod; -1 = judged grade)" );

    namespace
    {
        struct AnimationSystemInternal
        {
            /** @brief 성분 안에서 한 유닛이 이어서 돌리는 포즈 단계의 수와 순서입니다(`AnimationPhase::Time` 은 따로 돈다). */
            static constexpr uint32         kPosePhaseCount = 4;
            static constexpr AnimationPhase kArrPosePhase[kPosePhaseCount]{ AnimationPhase::BasePose, AnimationPhase::Attachment, AnimationPhase::PostProcess, AnimationPhase::SkinPalette };

            /** @brief 일하는 유닛 구간에 시간 단계를 돌리는 잡입니다. 시간 단계는 자기 유닛만 읽으므로 유닛 사이 순서가 없다. 워커는 포인터만 받습니다. */
            struct TimeJob
            {
                SkeletalMeshComponent* const* _ppSkeletalMesh{ nullptr };

                void runRange( uint32 start, uint32 end ) const
                {
                    for ( uint32 index = start; index < end; ++index )
                    {
                        _ppSkeletalMesh[index]->runAnimationPhase( AnimationPhase::Time );
                    }
                }
            };

            /**
             * @brief 성분 구간에 포즈 단계 넷을 돌리는 잡입니다. 성분 하나가 항목 하나이고, 성분 안은 유닛 먼저입니다(위 유닛이 네 단계를 모두 마친 뒤 아래 유닛이 시작 —
             *        `AnimationDependencyEdge`). 서로 다른 성분은 의존이 없어 병렬로 돌아도 같은 유닛을 만지지 않는다. 워커는 포인터만 받습니다.
             * @details 단계별 시간은 청크마다 지역 배열에 모아 끝에 한 번 프로파일 카운터로 더한다(유닛마다 공유 칸을 두드리지 않는다). 재지 않으면 시계를 읽지 않는다.
             */
            struct PoseJob
            {
                const AnimationComponentPartition* _pComponent{ nullptr };
                const uint32*                      _pCounterSlot{ nullptr }; ///< `kArrPosePhase` 와 같은 순서의 프로파일 카운터 칸이다(`_bTiming` 일 때만 쓴다)
                bool                               _bTiming{ false };

                void runRange( uint32 start, uint32 end ) const
                {
                    int64 arrPhaseTime[kPosePhaseCount]{};
                    for ( uint32 componentIndex = start; componentIndex < end; ++componentIndex )
                    {
                        const uint32 skeletalMeshEnd = _pComponent->getComponentEnd( componentIndex );
                        for ( uint32 skeletalMeshSlot = _pComponent->getComponentStart( componentIndex ); skeletalMeshSlot < skeletalMeshEnd; ++skeletalMeshSlot )
                        {
                            SkeletalMeshComponent* pSkeletalMesh = _pComponent->getSkeletalMeshes()[skeletalMeshSlot];
                            for ( uint32 phaseIndex = 0; phaseIndex < kPosePhaseCount; ++phaseIndex )
                            {
                                if ( _bTiming )
                                {
                                    const MonotonicNanoseconds phaseStart = MonotonicClock::now();
                                    pSkeletalMesh->runAnimationPhase( kArrPosePhase[phaseIndex] );
                                    arrPhaseTime[phaseIndex] += ( MonotonicClock::now() - phaseStart ).toNanoseconds();
                                }
                                else
                                {
                                    pSkeletalMesh->runAnimationPhase( kArrPosePhase[phaseIndex] );
                                }
                            }
                        }
                    }
                    if ( _bTiming )
                    {
                        for ( uint32 phaseIndex = 0; phaseIndex < kPosePhaseCount; ++phaseIndex )
                        {
                            FrameProfilerSubsystem::addEngineCount( _pCounterSlot[phaseIndex], static_cast<uint64>( arrPhaseTime[phaseIndex] ) );
                        }
                    }
                }
            };

            /** @brief union-find 에서 @p skeletalMeshIndex 의 대표 유닛 번호를 찾습니다(경로를 반으로 줄이며 오른다). */
            static uint32 findComponentRoot( vector<uint32>& inoutListRoot, uint32 skeletalMeshIndex )
            {
                while ( inoutListRoot[skeletalMeshIndex] != skeletalMeshIndex )
                {
                    inoutListRoot[skeletalMeshIndex] = inoutListRoot[inoutListRoot[skeletalMeshIndex]];
                    skeletalMeshIndex                = inoutListRoot[skeletalMeshIndex];
                }
                return skeletalMeshIndex;
            }

            /** @brief 두 유닛의 성분을 합칩니다. 대표는 더 작은 번호이므로 성분의 대표는 늘 그 성분에서 등록 순서가 가장 앞선 유닛입니다. */
            static void uniteComponents( vector<uint32>& inoutListRoot, uint32 leftIndex, uint32 rightIndex )
            {
                const uint32 leftRoot  = findComponentRoot( inoutListRoot, leftIndex );
                const uint32 rightRoot = findComponentRoot( inoutListRoot, rightIndex );
                if ( leftRoot < rightRoot )
                    inoutListRoot[rightRoot] = leftRoot;
                else if ( rightRoot < leftRoot )
                    inoutListRoot[leftRoot] = rightRoot;
            }

            /** @brief 유닛을 키에서 짝짓는 열쇠(주인 오브젝트 id, 주인의 컴포넌트 목록 안 차례)입니다. 스냅숏 복원은 컴포넌트를 같은 차례로 다시 세운다. */
            static uint64 findComponentIndex( const SkeletalMeshComponent& skeletalMesh )
            {
                uint64 index = 0;
                for ( const Component* pComponent : skeletalMesh.getOwner()->getComponents() )
                {
                    if ( pComponent == &skeletalMesh )
                        return index;
                    ++index;
                }
                return index;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_SCENE_SUBSYSTEM( AnimationSubsystem, Animation, SceneFrameAccess::make( SceneDataKindSet{ SceneDataKind::AnimatorState, SceneDataKind::Transform }, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure } ),
                        SubsystemSimulationState::carried( 0 ) )

    bool AnimationSubsystem::writeSimulationState( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        ByteOrderCodec::appendUint64( outBytes, _frameIndex );
        ByteOrderCodec::appendUint64( outBytes, _updateFrame );
        ByteOrderCodec::appendUint32( outBytes, _nextUpdatePhase );
        // 같은 상태면 같은 바이트여야 키끼리 견줄 수 있어 등록 차례 대신 (주인 id, 컴포넌트 차례) 차례로 적는다.
        vector<SkeletalMeshComponent*> listSkeletalMesh = _skeletalMeshList.getItems();
        VectorUtil::sort( listSkeletalMesh, []( const SkeletalMeshComponent* pLhs, const SkeletalMeshComponent* pRhs )
        {
            const uint64 lhsID = pLhs->getOwner()->getObjectID();
            const uint64 rhsID = pRhs->getOwner()->getObjectID();
            return lhsID != rhsID ? lhsID < rhsID : AnimationSystemInternal::findComponentIndex( *pLhs ) < AnimationSystemInternal::findComponentIndex( *pRhs );
        } );
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( listSkeletalMesh.size() ) );
        for ( const SkeletalMeshComponent* pSkeletalMesh : listSkeletalMesh )
        {
            ByteOrderCodec::appendUint64( outBytes, pSkeletalMesh->getOwner()->getObjectID() );
            ByteOrderCodec::appendUint64( outBytes, AnimationSystemInternal::findComponentIndex( *pSkeletalMesh ) );
            ByteOrderCodec::appendUint32( outBytes, pSkeletalMesh->getUpdatePhase() );
        }
        return true;
    }

    bool AnimationSubsystem::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        constexpr size_t kUnitBytes = sizeof( uint64 ) * 2 + sizeof( uint32 );
        ByteReader       reader{ bytes.data(), bytes.size() };
        const uint64     frameIndex      = reader.readUint64();
        const uint64     updateFrame     = reader.readUint64();
        const uint32     nextUpdatePhase = reader.readUint32();
        const uint32     unitCount       = reader.readCount( kUnitBytes );
        // 지금 유닛을 (주인 id, 컴포넌트 차례)로 찾는다. 키의 주인 id 는 복원 표로 옮긴 뒤 짝짓는다.
        unordered_map<uint64, vector<SkeletalMeshComponent*>> mapOwnerUnit;
        for ( SkeletalMeshComponent* pSkeletalMesh : _skeletalMeshList.getItems() )
        {
            mapOwnerUnit[pSkeletalMesh->getOwner()->getObjectID()].push_back( pSkeletalMesh );
        }
        struct RestoredPhase
        {
            SkeletalMeshComponent* _pSkeletalMesh;
            uint32                 _phase;
        };
        vector<RestoredPhase> listPhase; // 다 읽고 맞춘 뒤에 입힌다(깨진 키가 반만 바꾸지 않게)
        listPhase.reserve( unitCount );
        for ( uint32 unitIndex = 0; unitIndex < unitCount && reader.hasOverflowed() == false; ++unitIndex )
        {
            const uint64 savedID        = reader.readUint64();
            const uint64 componentIndex = reader.readUint64();
            const uint32 phase          = reader.readUint32();
            const auto   mappedIt       = context._mapObjectID.find( savedID );
            if ( mappedIt == context._mapObjectID.end() )
                continue; // 스냅숏이 싣지 않는 오브젝트(일시 오브젝트)라 다시 서지 않았다
            SkeletalMeshComponent* pFound  = nullptr;
            const auto             ownerIt = mapOwnerUnit.find( mappedIt->second );
            if ( ownerIt != mapOwnerUnit.end() )
            {
                for ( SkeletalMeshComponent* pSkeletalMesh : ownerIt->second )
                {
                    if ( AnimationSystemInternal::findComponentIndex( *pSkeletalMesh ) == componentIndex )
                        pFound = pSkeletalMesh;
                }
            }
            if ( pFound == nullptr )
            {
                SW_LOG_ERROR_ID( "AnimationSubsystem.SimulationStateUnitMissing", "The replay key carries a skeletal mesh at component %# of object %# but the restored object has none there - the animation is not restored", componentIndex, mappedIt->second );
                return false;
            }
            listPhase.push_back( RestoredPhase{ pFound, phase } );
        }
        if ( reader.isFullyRead() == false )
        {
            SW_LOG_ERROR_ID( "AnimationSubsystem.SimulationStateUnread", "The animation state of the replay key could not be read - the animation is not restored" );
            return false;
        }
        _frameIndex      = frameIndex;
        _updateFrame     = updateFrame;
        _nextUpdatePhase = nextUpdatePhase;
        for ( const RestoredPhase& entry : listPhase )
        {
            entry._pSkeletalMesh->restoreUpdatePhase( entry._phase );
        }
        return true;
    }

    AnimationSubsystem::AnimationSubsystem( GameObjectManager& manager )
        : _skeletalMeshList{}
        , _uniqueSingletonRemoval{}
        , _componentAll{}
        , _componentActive{}
        , _lodClientList{}
        , _listLODView{}
        , _pendingLODView{}
        , _listScratchLODState{}
        , _listScratchBudgetItem{}
        , _listScratchEdge{}
        , _listScratchPendingCount{}
        , _listScratchDependentStart{}
        , _listScratchDependentCursor{}
        , _listScratchDependent{}
        , _listScratchOrder{}
        , _listScratchComponentRoot{}
        , _listScratchComponentOf{}
        , _listScratchComponentCursor{}
        , _groupSyncScratch{}
        , _lodSettings{}
        , _crowd{}
        , _listFrameObserver{}
        , _pManager{ &manager }
        , _lodViewPosition{}
        , _frameIndex{ 0 }
        , _updateFrame{ 0 }
        , _nextUpdatePhase{ 0 }
        , _deltaSeconds{ 0.0f }
        , _expectedEvaluationMicroseconds{ 0.0f }
        , _activeMeshCount{ 0 }
        , _poseEvaluatedMeshCount{ 0 }
        , _poseEvaluatedBoneCount{ 0 }
        , _arrCrowdModeCount{}
        , _bOrderDirty{ SW_FALSE }
        , _bLODViewsSet{ SW_FALSE }
        , _bLODSettingsReady{ SW_FALSE }
        , _bLODSettingsFailed{ SW_FALSE }
        , _bLODApplied{ SW_FALSE }
        , _bCrowdSettingsReady{ SW_FALSE }
        , _bCrowdSettingsFailed{ SW_FALSE }
        , _bHasLODViewPosition{ SW_FALSE }
        , _bHasPendingLODView{ SW_FALSE }
    {
        AnimationFrameObserverRegistry::createAll( _listFrameObserver );
    }

    void AnimationSubsystem::setLODViewPosition( const float3& position )
    {
        _lodViewPosition     = position;
        _bHasLODViewPosition = SW_TRUE;
    }

    bool AnimationSubsystem::findLODViewPosition( float3& outPosition ) const
    {
        if ( _bHasLODViewPosition == SW_FALSE )
            return false;
        outPosition = _lodViewPosition;
        return true;
    }

    void AnimationSubsystem::setCrowdSettings( const AnimationCrowdSettings& settings )
    {
        _crowd.setSettings( settings );
        _bCrowdSettingsReady = SW_TRUE;
    }

    void AnimationSubsystem::updateCrowd()
    {
        for ( uint32& count : _arrCrowdModeCount )
        {
            count = 0;
        }
        // 성분 순서(성분 안은 위 유닛이 먼저)로 돈다 — 리더를 따르는 부품은 리더가 먼저 묶음에 가입해 있어야 같은 묶음에 든다(`joinLeaderCrowdBucket`).
        const vector<SkeletalMeshComponent*>& listActive = _componentActive.getSkeletalMeshes();
        bool                                  bAnyShared = false;
        for ( const SkeletalMeshComponent* pSkeletalMesh : listActive )
        {
            bAnyShared = bAnyShared || pSkeletalMesh->isShareCrowdPose() || pSkeletalMesh->getCrowdMode() != AnimationCrowdMode::Own;
        }
        if ( bAnyShared == false && _crowd.getBuckets().empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Animation.crowd" );
        if ( _bCrowdSettingsReady == SW_FALSE )
        {
            // 군중 표는 엔진 필수 데이터다. 못 읽으면 단언하고 이 시스템은 군중을 묶지 않는다(코드 기본 표로 묶지 않는다).
            _bCrowdSettingsReady = SW_TRUE;
            AnimationCrowdSettings settings;
            _bCrowdSettingsFailed = settings.loadFromAsset( AssetID{ engine::getSubsystem<EngineDefaultAssets>()._animationCrowdSettings.get() } ) ? SW_FALSE : SW_TRUE;
            SW_LOG_ASSERT( _bCrowdSettingsFailed == SW_FALSE, "Animation crowd settings '%#' could not be loaded", engine::getSubsystem<EngineDefaultAssets>()._animationCrowdSettings.get() );
            if ( _bCrowdSettingsFailed == SW_FALSE )
                _crowd.setSettings( settings );
        }
        if ( _bCrowdSettingsFailed == SW_TRUE )
            return;
        // 묶음 · 사본 · VAT 를 정한다(게임 스레드 — 메시를 갈아 끼운다). 나눈 유닛은 이번 프레임 포즈 단계를 돌지 않는다.
        for ( SkeletalMeshComponent* pSkeletalMesh : listActive )
        {
            if ( pSkeletalMesh->isShareCrowdPose() || pSkeletalMesh->getCrowdMode() != AnimationCrowdMode::Own )
                pSkeletalMesh->updateCrowdMembership( _crowd );
            ++_arrCrowdModeCount[static_cast<uint32>( pSkeletalMesh->getCrowdMode() )];
        }
        _crowd.evaluateBuckets();
        SW_PROFILE_COUNT( "GT.Animation.crowdSharedMeshes", getCrowdModeCount( AnimationCrowdMode::Shared ) );
        SW_PROFILE_COUNT( "GT.Animation.crowdSoloMeshes", getCrowdModeCount( AnimationCrowdMode::Solo ) );
        SW_PROFILE_COUNT( "GT.Animation.crowdVertexAnimationMeshes", getCrowdModeCount( AnimationCrowdMode::VertexAnimation ) );
        SW_PROFILE_COUNT( "GT.Animation.crowdBucketCount", static_cast<uint32>( _crowd.getBuckets().size() ) );
        SW_PROFILE_COUNT( "GT.Animation.crowdEvaluatedBuckets", _crowd.getEvaluatedBucketCount() );
    }

    Subscription AnimationSubsystem::registerLODClient( IAnimationLODClient* pClient )
    {
        if ( pClient == nullptr || _lodClientList.add( pClient ) == false )
            return {}; // 이미 있으면 먼저 받은 구독이 쥔다
        return _lodClientSubscriptions.issue( pClient );
    }

    void AnimationSubsystem::releaseLODClient( IAnimationLODClient* pClient )
    {
        (void)_lodClientList.remove( pClient ); // 구독 하나가 등록 하나라 늘 있다
    }

    void AnimationSubsystem::setLODViews( const vector<LODView>& listView )
    {
        _listLODView  = listView;
        _bLODViewsSet = SW_TRUE;
        // 주 시점 위치도 함께 기록한다. 뷰를 넣는 쪽이 따로 넣지 않아도 같은 카메라를 본다.
        if ( listView.empty() == false )
            setLODViewPosition( listView.front()._position );
    }

    void AnimationSubsystem::clearLODViews()
    {
        _listLODView.clear();
        _bLODViewsSet = SW_FALSE;
    }

    void AnimationSubsystem::setPendingLODView( const LODView& view )
    {
        _pendingLODView     = view;
        _bHasPendingLODView = SW_TRUE;
    }

    void AnimationSubsystem::clearPendingLODView()
    {
        _bHasPendingLODView = SW_FALSE;
    }

    void AnimationSubsystem::setLODSettings( const AnimationLODSettings& settings )
    {
        _lodSettings       = settings;
        _bLODSettingsReady = SW_TRUE;
    }

    void AnimationSubsystem::updateLOD()
    {
        if ( _lodClientList.getCount() == 0 )
            return;
        SW_PROFILE_SCOPE( "GT.Animation.lod" );
        // 판정 단계는 훅 없이 읽기만 하므로 접힌 목록을 한 번 잡아 쓴다. 적용 훅(등록 · 해제를 부를 수 있음)은 아래에서 `forEach` 로 부른다.
        const vector<IAnimationLODClient*>& listLODClient = _lodClientList.getItems();
        const size_t                        clientCount   = listLODClient.size();
        // 뷰가 없거나(테스트 · 서버) 꺼져 있으면 판정하지 않는다 — 켜져 있다가 꺼진 첫 프레임에만 지난 판정을 되돌린다(가시성 훅을 직접 부르는 쪽을 덮지 않게).
        if ( gv_animationLod == 0 || _bLODViewsSet == SW_FALSE )
        {
            if ( _bLODApplied == SW_TRUE )
            {
                const AnimationLODState fullState{};
                // 적용 훅이 등록 · 해제를 불러도 안전하도록 `forEach` 로 돈다(해제된 클라이언트는 건너뛴다).
                _lodClientList.forEach( [&fullState]( uint32, IAnimationLODClient* pClient )
                { pClient->applyAnimationLOD( fullState ); } );
            }
            _bLODApplied                    = SW_FALSE;
            _expectedEvaluationMicroseconds = 0.0f;
            return;
        }
        // 뷰를 받았지만 이번 프레임에 잴 뷰가 없으면(카메라를 지운 프레임 · 씬을 바꾸는 사이) 지난 등급을 그대로 둔다 — 화면 크기를 모르는 것이지 먼 것이 아니다.
        // 메시 LOD · 텍스처 스트리밍과 같은 판정이다(`LODView::hasViewToMeasure`). 화면 크기 0 으로 판정하면 모든 유닛이 화면 밖 등급으로 갔다.
        if ( LODView::hasViewToMeasure( _listLODView.size(), _bHasPendingLODView == SW_TRUE ) == false )
            return;
        if ( _bLODSettingsReady == SW_FALSE )
        {
            // LOD 표는 엔진 필수 데이터다. 못 읽으면 단언하고 이 시스템은 LOD 를 판정하지 않는다(모든 유닛이 매 프레임 — 코드 기본 표로 판정하지 않는다).
            _bLODSettingsReady  = SW_TRUE;
            _bLODSettingsFailed = _lodSettings.loadFromAsset( AssetID{ engine::getSubsystem<EngineDefaultAssets>()._animationLODSettings.get() } ) ? SW_FALSE : SW_TRUE;
            SW_LOG_ASSERT( _bLODSettingsFailed == SW_FALSE, "Animation LOD settings '%#' could not be loaded", engine::getSubsystem<EngineDefaultAssets>()._animationLODSettings.get() );
        }
        if ( _bLODSettingsFailed == SW_TRUE )
            return;
        _bLODApplied = SW_TRUE;

        _listScratchLODState.resize( clientCount );
        _listScratchBudgetItem.clear();
        for ( size_t clientIndex = 0; clientIndex < clientCount; ++clientIndex )
        {
            const IAnimationLODClient* pClient = listLODClient[clientIndex];
            float3                     center{};
            float32                    radius     = 0.0f;
            float32                    screenSize = 1.0f;
            bool                       bVisible   = true;
            // 숨긴 유닛(1인칭에서 숨긴 몸)은 뷰에 들어도 화면 밖과 같다 — 그려지지 않는 포즈를 만들지 않는다.
            if ( pClient->isRendered() == false )
            {
                screenSize = 0.0f;
                bVisible   = false;
            }
            else if ( pClient->findAnimationLODBounds( center, radius ) )
            {
                screenSize = 0.0f;
                for ( const LODView& view : _listLODView )
                {
                    screenSize = MathUtil::max( screenSize, LODView::computeScreenSize( view, center, radius ) );
                }
                // 대기 뷰(곧 넘어갈 컷)에서 보일 유닛도 지금부터 그 크기로 판정한다 — 컷 첫 프레임에 낮은 LOD · 지난 포즈로 보이지 않게.
                if ( _bHasPendingLODView == SW_TRUE )
                    screenSize = MathUtil::max( screenSize, LODView::computeScreenSize( _pendingLODView, center, radius ) );
                bVisible = screenSize > 0.0f;
            }
            AnimationLODState&     state    = _listScratchLODState[clientIndex];
            const SkeletonBoneLOD* pBoneLOD = pClient->findBoneLOD();
            state                           = AnimationLODState::makeState( _lodSettings, screenSize, bVisible, pBoneLOD );
            // 메시가 LOD 를 가지면 본 LOD 는 그 메시 단계를 따른다(화면 크기 임계값의 정본이 메시 단계 하나 — 본은 안 보이는 단계에서 먼저 빠지지 않는다).
            // 단계 n(1 부터)은 마스크 n - 1 이다 — 메시 LOD n 이 단계 n 이다(예전 `min( n, 단계 수 - 1 )` 은 마지막 본 단계에 닿지 못했다).
            const optional<uint32> meshLODIndex  = pClient->findMeshLODIndex();
            const uint32           boneMaskCount = pClient->getBoneLODMaskCount();
            if ( state._bVisible == SW_TRUE && boneMaskCount > 0 && meshLODIndex.has_value() )
                state._boneLODLevel = static_cast<uint8>( MathUtil::min( *meshLODIndex, boneMaskCount ) );
            // 예산은 보이는 것만 센다 — 화면 밖은 포즈를 만들지 않거나(0), 판정 캐릭터(`AlwaysTickPoseAndRefreshBones`)라 예산에 밀리면 안 된다.
            if ( state._bVisible == SW_TRUE )
                _listScratchBudgetItem.push_back( AnimationBudgetItem{ state._significance, state._updateRateDivisor } );
        }

        // 단가는 표의 비용 모형이다 — 측정값을 넣으면 같은 입력이 기계 · 부하마다 다른 주기가 된다. 단가를 고칠 때는 프로파일러의
        // `GT.Animation.phasePose` 시간 ÷ `GT.Animation.poseSkeletalMeshes` 수와 견준다(런타임 칸으로 재지 않는다).
        _expectedEvaluationMicroseconds = AnimationLODState::allocateBudget( _listScratchBudgetItem.data(), static_cast<uint32>( _listScratchBudgetItem.size() ),
                                                                             _lodSettings._meshCostMicroseconds, _lodSettings._budgetMilliseconds,
                                                                             _lodSettings._maxUpdateRateDivisor );
        size_t budgetIndex              = 0;
        // 예산을 칸마다 풀어 두는 단계 — 훅이 없으니 목록이 그대로다. 예산 순번은 여기서만 센다(아래 순회가 해제된 칸을 건너뛰어도 어긋나지 않게).
        for ( size_t clientIndex = 0; clientIndex < clientCount; ++clientIndex )
        {
            AnimationLODState& state = _listScratchLODState[clientIndex];
            if ( gv_animationForceVertexAnimation != 0 )
                state._bVertexAnimation = SW_TRUE;
            if ( state._bVisible == SW_TRUE )
                state.applyBudgetDivisor( _listScratchBudgetItem[budgetIndex++]._updateRateDivisor );
            // 고정한 등급은 페이드 없이 바로 그 등급의 끝 상태다 — 시간을 멈춘(gv_timeScale=0) 검증이 같은 시각의 두 장을 견줄 수 있게.
            if ( gv_animationLODGrade >= 0 )
            {
                state._lodGrade        = static_cast<uint8>( MathUtil::min( gv_animationLODGrade, 255 ) );
                state._nodeFadeSeconds = Duration::zero();
            }
        }
        // 적용 단계 — 훅이 등록 · 해제를 불러도 안전하도록 `forEach` 로 돈다. 위치는 위 판정과 같고(접지 않는다), 해제된 칸은 건너뛴다.
        // 위 `listLODClient` 참조는 여기서 쓰지 않는다 — 훅이 더하면 저장소가 다시 잡힌다.
        _lodClientList.forEach( [this]( uint32 clientIndex, IAnimationLODClient* pClient )
        { pClient->applyAnimationLOD( _listScratchLODState[clientIndex] ); } );
    }

    void AnimationSubsystem::registerMesh( SkeletalMeshComponent* pSkeletalMesh )
    {
        if ( pSkeletalMesh == nullptr || _skeletalMeshList.add( pSkeletalMesh ) == false )
            return;
        _bOrderDirty = SW_TRUE;
    }

    void AnimationSubsystem::unregisterMesh( SkeletalMeshComponent* pSkeletalMesh )
    {
        if ( pSkeletalMesh == nullptr || _skeletalMeshList.remove( pSkeletalMesh ) == false )
            return;
        // 성분이 맞고(더럽지 않고 고리가 없음) 이 유닛이 의존을 가지지도 받지도 않으면 유닛 하나짜리 성분이다 — 다른 유닛의 성분은 그대로이므로 그 성분을 빼는 것으로 끝난다
        // (전체 재구성과 같은 결과다: 성분은 가장 앞선 등록 순서 순이다). 평가가 시작될 때 모아서 한 번에 뺀다.
        const bool bIsolated = _bOrderDirty == SW_FALSE && _componentAll.hasCycle() == false && pSkeletalMesh->hasAnimationDependents() == false && pSkeletalMesh->getAnimationDependencies().empty();
        if ( bIsolated )
        {
            _uniqueSingletonRemoval.insert( pSkeletalMesh );
            return;
        }
        _bOrderDirty = SW_TRUE;
        _uniqueSingletonRemoval.clear();
        // 지은 성분에 남은 죽은 포인터를 다음 평가 전에 쓰지 않게 바로 비운다.
        _componentAll.clear();
    }

    void AnimationSubsystem::flushSingletonRemoval()
    {
        if ( _uniqueSingletonRemoval.empty() )
            return;
        // 성분을 다시 지을 예정이면(더럽거나 아직 안 지음) 지을 때 해제된 유닛이 빠진다.
        if ( _bOrderDirty == SW_FALSE && _componentAll.getSkeletalMeshCount() > 0 )
            _componentAll.removeSingletons( _uniqueSingletonRemoval );
        _uniqueSingletonRemoval.clear();
    }

    void AnimationSubsystem::rebuildComponents()
    {
        _bOrderDirty = SW_FALSE;
        _uniqueSingletonRemoval.clear();
        _componentAll.clear();
        const vector<SkeletalMeshComponent*>& listSkeletalMesh  = _skeletalMeshList.getItems();
        const uint32                          skeletalMeshCount = static_cast<uint32>( listSkeletalMesh.size() );
        if ( skeletalMeshCount == 0 )
            return;

        // 단계 사이로 넘기는 값은 `_listScratch*` 멤버다. 모든 유닛이 자기 위 유닛보다 뒤에 오는 순서(`_listScratchOrder`)를 만든 뒤 성분으로 묶는다.
        collectDependencyEdges( listSkeletalMesh );
        sortMeshesTopologically( skeletalMeshCount );
        if ( _listScratchOrder.size() != skeletalMeshCount )
            appendCyclicMeshes( listSkeletalMesh );
        const uint32 componentCount = groupMeshesIntoComponents( skeletalMeshCount );
        placeMeshesInComponents( listSkeletalMesh, componentCount );
    }

    void AnimationSubsystem::collectDependencyEdges( const vector<SkeletalMeshComponent*>& listSkeletalMesh )
    {
        const uint32 skeletalMeshCount = static_cast<uint32>( listSkeletalMesh.size() );
        // 간선(위 유닛 → 아래 유닛)을 모아 위 유닛별 구간(CSR)으로 정렬한다 — 유닛마다 벡터를 할당하지 않고, 임시 버퍼는 멤버로 재사용한다.
        // 위 유닛의 번호는 `_skeletalMeshList` 의 위치 색인으로 O(1) 에 찾는다.
        _listScratchEdge.clear();
        _listScratchOrder.clear();
        _listScratchPendingCount.assign( skeletalMeshCount, 0 );
        _listScratchDependentStart.assign( skeletalMeshCount + 1, 0 );
        for ( SkeletalMeshComponent* pSkeletalMesh : listSkeletalMesh )
        {
            pSkeletalMesh->setHasAnimationDependents( false );
        }
        for ( size_t skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            for ( const TComponentHandle<SkeletalMeshComponent> handle : listSkeletalMesh[skeletalMeshIndex]->getAnimationDependencies() )
            {
                const SkeletalMeshComponent* pUpstream     = ( _pManager != nullptr ) ? _pManager->resolveComponent( handle ) : nullptr;
                const optional<uint32>       foundUpstream = _skeletalMeshList.findIndex( pUpstream );
                if ( foundUpstream.has_value() == false )
                    continue; // 사라졌거나 다른 씬의 유닛 — 순서를 강제하지 않는다
                const uint32 upstreamIndex = *foundUpstream;
                _listScratchEdge.push_back( AnimationDependencyEdge{ upstreamIndex, static_cast<uint32>( skeletalMeshIndex ) } );
                ++_listScratchPendingCount[skeletalMeshIndex];
                ++_listScratchDependentStart[upstreamIndex + 1];
                // 다른 유닛이 이 유닛의 포즈를 읽는다(리더 · 부착) — VAT 로 넘기면 CPU 포즈가 멈춰 따르는 쪽이 굳는다.
                listSkeletalMesh[upstreamIndex]->setHasAnimationDependents( true );
            }
        }
        for ( size_t skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            _listScratchDependentStart[skeletalMeshIndex + 1] += _listScratchDependentStart[skeletalMeshIndex];
        }
        // 위 유닛별 구간 안의 순서는 간선을 모은 순서(아래 유닛 번호 순, 같은 유닛 안은 의존 등록 순)이다 — 옛 벡터 방식과 같다.
        _listScratchDependent.resize( _listScratchEdge.size() );
        _listScratchDependentCursor.assign( _listScratchDependentStart.begin(), _listScratchDependentStart.end() - 1 );
        for ( const AnimationDependencyEdge& edge : _listScratchEdge )
        {
            _listScratchDependent[_listScratchDependentCursor[edge._upstream]++] = edge._dependent;
        }
    }

    void AnimationSubsystem::sortMeshesTopologically( uint32 skeletalMeshCount )
    {
        // 순서 배열이 큐를 겸한다: 위 유닛이 없는 유닛을 등록 순서로 넣고, 앞에서부터 꺼내며 아래 유닛의 남은 위 유닛 수를 줄여 0 이 되면 뒤에 붙인다.
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            if ( _listScratchPendingCount[skeletalMeshIndex] == 0 )
                _listScratchOrder.push_back( skeletalMeshIndex );
        }
        for ( size_t queueIndex = 0; queueIndex < _listScratchOrder.size(); ++queueIndex )
        {
            const uint32 skeletalMeshIndex = _listScratchOrder[queueIndex];
            for ( uint32 dependentSlot = _listScratchDependentStart[skeletalMeshIndex]; dependentSlot < _listScratchDependentStart[skeletalMeshIndex + 1]; ++dependentSlot )
            {
                const uint32 dependentIndex = _listScratchDependent[dependentSlot];
                if ( --_listScratchPendingCount[dependentIndex] == 0 )
                    _listScratchOrder.push_back( dependentIndex );
            }
        }
    }

    void AnimationSubsystem::appendCyclicMeshes( const vector<SkeletalMeshComponent*>& listSkeletalMesh )
    {
        // 고리 — 데이터 오류다. 알리고, 고리의 유닛과 그 아래 유닛(위 유닛이 놓이지 않은 유닛)은 등록 순서로 순서 배열의 뒤에 붙인다.
        // 성분 안은 직렬로 돌므로 고리의 유닛이 서로의 포즈를 읽고 써도 데이터 레이스가 아니다(순서만 강제하지 않는다).
        const uint32 skeletalMeshCount = static_cast<uint32>( listSkeletalMesh.size() );
        _componentAll._bCycle          = SW_TRUE;
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            if ( _listScratchPendingCount[skeletalMeshIndex] > 0 )
            {
                _listScratchOrder.push_back( skeletalMeshIndex );
                const GameObject* pOwner = listSkeletalMesh[skeletalMeshIndex]->getOwner();
                SW_LOG_ERROR_ID( "AnimationSubsystem.AnimationDependencyCycleIncludes", "Animation dependency cycle includes skeletalMesh on '%#'", pOwner != nullptr ? pOwner->getName().c_str() : "(no owner)" );
            }
        }
    }

    uint32 AnimationSubsystem::groupMeshesIntoComponents( uint32 skeletalMeshCount )
    {
        // 간선으로 이어진 유닛을 한 성분으로 묶는다(union-find). 대표는 성분에서 가장 작은 번호이므로 성분 번호는 "등록 순서가 가장 앞선 유닛" 순으로 매겨진다.
        _listScratchComponentRoot.resize( skeletalMeshCount );
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            _listScratchComponentRoot[skeletalMeshIndex] = skeletalMeshIndex;
        }
        for ( const AnimationDependencyEdge& edge : _listScratchEdge )
        {
            AnimationSystemInternal::uniteComponents( _listScratchComponentRoot, edge._upstream, edge._dependent );
        }
        _listScratchComponentOf.resize( skeletalMeshCount );
        uint32 componentCount = 0;
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            const uint32 root = AnimationSystemInternal::findComponentRoot( _listScratchComponentRoot, skeletalMeshIndex );
            // 대표는 성분에서 가장 작은 번호라 자기 번호보다 앞서므로 성분 번호는 이미 정해져 있다.
            _listScratchComponentOf[skeletalMeshIndex] = ( root == skeletalMeshIndex ) ? componentCount++ : _listScratchComponentOf[root];
        }
        return componentCount;
    }

    void AnimationSubsystem::placeMeshesInComponents( const vector<SkeletalMeshComponent*>& listSkeletalMesh, uint32 componentCount )
    {
        const uint32 skeletalMeshCount = static_cast<uint32>( listSkeletalMesh.size() );
        // 성분별 구간(CSR)을 센다.
        vector<uint32>& listStart = _componentAll._listStart;
        listStart.assign( componentCount + 1, 0 );
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            ++listStart[_listScratchComponentOf[skeletalMeshIndex] + 1];
        }
        for ( uint32 componentIndex = 0; componentIndex < componentCount; ++componentIndex )
        {
            listStart[componentIndex + 1] += listStart[componentIndex];
        }

        // 위상 순서로 훑으며 성분 구간에 차례로 놓는다 — 구간 안은 위 유닛이 먼저이고 고리의 남은 유닛은 등록 순서로 뒤에 온다.
        _listScratchComponentCursor.assign( listStart.begin(), listStart.end() - 1 );
        _componentAll._listSkeletalMesh.resize( skeletalMeshCount );
#if defined( SW_DO_CHECKS )
        vector<uint32> listSlotOfMesh( skeletalMeshCount ); // 유닛 번호 → 놓인 칸 번호(아래 단언에서만 쓴다)
#endif
        for ( const uint32 skeletalMeshIndex : _listScratchOrder )
        {
            const uint32 slot = _listScratchComponentCursor[_listScratchComponentOf[skeletalMeshIndex]]++;

            _componentAll._listSkeletalMesh[slot] = listSkeletalMesh[skeletalMeshIndex];
#if defined( SW_DO_CHECKS )
            listSlotOfMesh[skeletalMeshIndex] = slot;
#endif
        }
        _componentAll.updateMaxComponentSize();
#if defined( SW_DO_CHECKS )
        // 간선의 뜻("위 유닛이 먼저")이 성분 안 순서에 지켜졌는지 본다. 고리가 있으면 그 유닛들은 순서를 강제하지 않는다.
        if ( _componentAll.hasCycle() == false )
        {
            for ( const AnimationDependencyEdge& edge : _listScratchEdge )
            {
                SW_ASSERT( listSlotOfMesh[edge._upstream] < listSlotOfMesh[edge._dependent] );
            }
        }
#endif
    }

    void AnimationSubsystem::collectActiveMeshes( float32 deltaSeconds )
    {
        // 성분 순서(성분 안은 위 유닛이 먼저)로 유닛마다 이번 프레임을 시작한다. 일하는 유닛만 일하는 성분 구간에 담고, 일하는 유닛이 없는 성분은 빠진다.
        _componentActive.clear();
        const uint32 componentCount = _componentAll.getComponentCount();
        for ( uint32 componentIndex = 0; componentIndex < componentCount; ++componentIndex )
        {
            const uint32 activeStart = static_cast<uint32>( _componentActive._listSkeletalMesh.size() );
            for ( uint32 slot = _componentAll.getComponentStart( componentIndex ); slot < _componentAll.getComponentEnd( componentIndex ); ++slot )
            {
                SkeletalMeshComponent* pSkeletalMesh = _componentAll._listSkeletalMesh[slot];
                if ( pSkeletalMesh->beginAnimationFrame( deltaSeconds, _frameIndex ) )
                    _componentActive._listSkeletalMesh.push_back( pSkeletalMesh );
            }
            if ( _componentActive._listSkeletalMesh.size() > activeStart )
                _componentActive._listStart.push_back( activeStart );
        }
        if ( _componentActive._listStart.empty() == false )
            _componentActive._listStart.push_back( static_cast<uint32>( _componentActive._listSkeletalMesh.size() ) );
        _componentActive.updateMaxComponentSize();
        _activeMeshCount        = _componentActive.getSkeletalMeshCount();
        _poseEvaluatedMeshCount = 0;
        _poseEvaluatedBoneCount = 0;
    }

    void AnimationSubsystem::runPosePhases()
    {
        // 포즈 단계의 벽시계 시간을 측정한다 — 보기 전용이다. 예산 배분은 표의 단가를 쓴다(언리얼 예산 배분기는 측정값으로 나누지만 그러면 배분이 결정적이지 않다).
        uint32 poseMeshCount = 0;
        uint32 poseBoneCount = 0;
        for ( const SkeletalMeshComponent* pSkeletalMesh : _componentActive.getSkeletalMeshes() )
        {
            poseMeshCount += pSkeletalMesh->isPoseNeededThisFrame() ? 1u : 0u;
            poseBoneCount += pSkeletalMesh->isPoseNeededThisFrame() ? pSkeletalMesh->getEvaluatedBoneCount() : 0u;
        }
        {
            // 벽시계 구간은 포즈 단계 넷을 합친 하나다 — 단계는 유닛 안에서 이어서 돌아 전체 대기가 단계마다 없다. 단계별 몫은 워커가 단계마다 누적한 CPU 시간(나노초)의 프레임 합이며
            // 비용 곡선이 샘플 · 블렌드(BasePose) · 부착 · 리그 노드(PostProcess) · 팔레트(SkinPalette)를 따로 읽는다(스레드를 더한 값이라 벽시계보다 클 수 있다).
            SW_PROFILE_SCOPE( "GT.Animation.phasePose" );
            static const uint32 s_arrCounterSlot[AnimationSystemInternal::kPosePhaseCount]{
                FrameProfilerSubsystem::registerEngineCounter( "GT.Animation.phaseBasePoseCPUNanos" ),
                FrameProfilerSubsystem::registerEngineCounter( "GT.Animation.phaseAttachmentCPUNanos" ),
                FrameProfilerSubsystem::registerEngineCounter( "GT.Animation.phasePostProcessCPUNanos" ),
                FrameProfilerSubsystem::registerEngineCounter( "GT.Animation.phaseSkinPaletteCPUNanos" ),
            };
            AnimationSystemInternal::PoseJob job{};
            job._pComponent   = &_componentActive;
            job._pCounterSlot = s_arrCounterSlot;
            job._bTiming      = engine::getSubsystem<FrameProfilerSubsystem>().isEnabled();
            // 성분 하나가 항목 하나다 — 항목마다 비용이 다르지만(성분 크기) 앞 항목을 직접 돌아 잰 값으로 나눌지 정한다. 독립 유닛만 있으면 크기 1 의 성분 N 개라 예전과 같은 모양이다.
            engine::parallelFor( _componentActive.getComponentCount(), ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationSystemInternal::PoseJob::runRange, &job ) );
        }
        _poseEvaluatedMeshCount = poseMeshCount;
        _poseEvaluatedBoneCount = poseBoneCount;
        SW_PROFILE_COUNT( "GT.Animation.activeSkeletalMeshes", _activeMeshCount );
        SW_PROFILE_COUNT( "GT.Animation.poseSkeletalMeshes", poseMeshCount );
        SW_PROFILE_COUNT( "GT.Animation.poseBones", poseBoneCount );
        // 성분 수는 병렬로 나눌 수 있는 항목 수이고, 가장 큰 성분은 직렬로 도는 임계 경로의 길이(유닛 수)다.
        SW_PROFILE_COUNT( "GT.Animation.componentCount", _componentActive.getComponentCount() );
        SW_PROFILE_COUNT( "GT.Animation.maxComponentSize", _componentActive.getMaxComponentSize() );
    }

    void AnimationSubsystem::endEvaluationFrame( float32 deltaSeconds )
    {
        _crowd.endFrame();
        for ( const unique_ptr<IAnimationFrameObserver>& pObserver : _listFrameObserver )
        {
            pObserver->onEvaluated( *this, deltaSeconds );
        }
    }

    IAnimationFrameObserver* AnimationSubsystem::findFrameObserver( string_view name ) const
    {
        for ( const unique_ptr<IAnimationFrameObserver>& pObserver : _listFrameObserver )
        {
            if ( name == pObserver->getObserverName() )
                return pObserver.get();
        }
        return nullptr;
    }

    bool AnimationSubsystem::isEvaluationReplaced() const
    {
        for ( const unique_ptr<IAnimationFrameObserver>& pObserver : _listFrameObserver )
        {
            if ( pObserver->isReplacingEvaluation() )
                return true;
        }
        return false;
    }

    void AnimationSubsystem::evaluate( float32 deltaSeconds )
    {
        SW_PROFILE_SCOPE( "GT.Animation.evaluate" );
        flushSingletonRemoval();
        // 관찰자(개발 도구 — 되감기)가 이번 프레임을 대신했으면 평가하지 않는다. 관찰자마다 한 번씩 묻는다(앞의 것이 대신해도 뒤의 것이 자기 프레임 일을 한다).
        bool bReplaced = false;
        for ( const unique_ptr<IAnimationFrameObserver>& pObserver : _listFrameObserver )
        {
            bReplaced = pObserver->replaceEvaluation( *this ) || bReplaced;
        }
        if ( bReplaced )
            return;
        updateLOD();
        if ( _bOrderDirty == SW_TRUE || ( _componentAll.getSkeletalMeshCount() == 0 && _skeletalMeshList.getCount() > 0 ) )
            rebuildComponents();
        ++_frameIndex;
        if ( deltaSeconds > 0.0f )
            ++_updateFrame;
        _deltaSeconds = deltaSeconds;
        _crowd.beginFrame( deltaSeconds );

        collectActiveMeshes( deltaSeconds );
        const vector<SkeletalMeshComponent*>& listActive = _componentActive.getSkeletalMeshes();
        if ( listActive.empty() )
        {
            endEvaluationFrame( deltaSeconds );
            return;
        }

        // 시간 단계는 자기 유닛만 읽으므로 성분과 상관없이 일하는 유닛 위로 한 번에 돌린다(유닛 하나가 수 us 라 고정 개수로는 나눌 값이 갈린다 — 캐릭터 20 개는 직렬이,
        // 100 개 이상은 병렬이 이긴다 — 측정한 비용으로 고른다).
        {
            SW_PROFILE_SCOPE( "GT.Animation.phaseTime" );
            AnimationSystemInternal::TimeJob job{};
            job._ppSkeletalMesh = listActive.data();
            engine::parallelFor( static_cast<uint32>( listActive.size() ), ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationSystemInternal::TimeJob::runRange, &job ) );
        }
        synchronizeGroups();
        updateCrowd();
        runPosePhases();

        {
            // 알림 처리(게임 코드)가 다른 메시를 지워도 이 목록의 날 포인터가 파괴 단계까지 살아 있게 콜백 동결을 쥔다.
            const StructuralFreezeScope freeze = _pManager->freezeComponentDestroy();
            for ( SkeletalMeshComponent* pSkeletalMesh : listActive )
            {
                if ( pSkeletalMesh->isPendingDestroy() == false )
                    pSkeletalMesh->finishAnimationFrame();
            }
        }
        endEvaluationFrame( deltaSeconds );
    }

    void AnimationSubsystem::synchronizeGroups()
    {
        vector<AnimationPlayer*>& listPlayer = _groupSyncScratch._listPlayer;
        vector<float32>&          listWeight = _groupSyncScratch._listWeight;
        vector<hashed_string>&    listGroup  = _groupSyncScratch._listGroup;
        listPlayer.clear();
        listWeight.clear();
        listGroup.clear();
        // 순서: 성분 순서(성분 안은 위 유닛이 먼저). 의존이 없는 장면에서는 등록 순서와 같다. 같은 그룹에서 가중치가 같은 플레이어는 이 순서의 앞이 리더가 된다.
        for ( SkeletalMeshComponent* pSkeletalMesh : _componentActive.getSkeletalMeshes() )
        {
            pSkeletalMesh->collectSyncPlayers( listPlayer, listWeight, listGroup );
        }
        if ( listPlayer.size() < 2 )
            return;

        // 그룹 이름 → 그룹 번호(처음 나온 순서)를 해시로 잡고, 번호별로 안정 정렬(계수 정렬)해 그룹마다 연속 구간으로 모은다 — 플레이어 P 개 · 그룹 G 개에 O(P) (옛 방식은 O(P·G)).
        // 그룹 안 순서는 등록 순서 그대로이고 그룹은 처음 나온 순서로 처리한다(옛 방식과 같다).
        const size_t                          playerCount       = listPlayer.size();
        unordered_map<hashed_string, uint32>& mapGroupIndex     = _groupSyncScratch._mapGroupIndex;
        vector<uint32>&                       listGroupOfPlayer = _groupSyncScratch._listGroupOfPlayer;
        vector<uint32>&                       listGroupStart    = _groupSyncScratch._listGroupStart; // 그룹마다 시작 위치(누적 전에는 개수를 센다)
        mapGroupIndex.clear();
        listGroupOfPlayer.resize( playerCount );
        listGroupStart.assign( 1, 0 );
        for ( size_t playerIndex = 0; playerIndex < playerCount; ++playerIndex )
        {
            const auto   inserted   = mapGroupIndex.emplace( listGroup[playerIndex], static_cast<uint32>( listGroupStart.size() - 1 ) );
            const uint32 groupIndex = inserted.first->second;
            if ( inserted.second )
                listGroupStart.push_back( 0 );
            listGroupOfPlayer[playerIndex] = groupIndex;
            ++listGroupStart[groupIndex + 1];
        }
        const size_t groupCount = listGroupStart.size() - 1;
        for ( size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            listGroupStart[groupIndex + 1] += listGroupStart[groupIndex];
        }
        vector<AnimationPlayer*>& listSortedPlayer = _groupSyncScratch._listSortedPlayer;
        vector<float32>&          listSortedWeight = _groupSyncScratch._listSortedWeight;
        vector<uint32>&           listCursor       = _groupSyncScratch._listCursor;
        listSortedPlayer.resize( playerCount );
        listSortedWeight.resize( playerCount );
        listCursor.assign( listGroupStart.begin(), listGroupStart.end() - 1 );
        for ( size_t playerIndex = 0; playerIndex < playerCount; ++playerIndex )
        {
            const uint32 slot      = listCursor[listGroupOfPlayer[playerIndex]]++;
            listSortedPlayer[slot] = listPlayer[playerIndex];
            listSortedWeight[slot] = listWeight[playerIndex];
        }
        for ( size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            const uint32 start = listGroupStart[groupIndex];
            const uint32 count = listGroupStart[groupIndex + 1] - start;
            if ( count > 1 )
                (void)AnimationSyncGroup::synchronize( listSortedPlayer.data() + start, listSortedWeight.data() + start, count );
        }
    }
} // namespace sw
