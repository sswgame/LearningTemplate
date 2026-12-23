#include "pch.h"

#include "Engine/Audio/Scene/SceneAudioSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioSubsystem.h"
#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Component/AudioListenerComponent.h"
#include "Engine/Audio/Component/AudioReverbZoneComponent.h"
#include "Engine/Audio/Scene/PhysicsAudioOcclusionQuery.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct SceneAudioInternal
        {
            /** @brief 직교 카메라의 화면 가로세로비 가정입니다(창 크기를 모르는 자리 — 정확한 반폭은 리스너 컴포넌트로). */
            static constexpr float32 kAssumedAspect = 16.0f / 9.0f;
            /** @brief 속도의 한계(m/s)입니다 — 순간이동한 프레임이 도플러를 튀게 하지 않게. */
            static constexpr float32 kMaxSpeed = 100.0f;

            /** @brief 켜져 있고 삭제 대기가 아닌 컴포넌트인지입니다. */
            static bool isUsable( const Component* pComponent )
            {
                // 소유 오브젝트의 삭제 대기는 다시 보지 않는다. 그 오브젝트의 컴포넌트는 항상 삭제 대기다(`GameObject::isPendingDestroy`).
                const bool bUnusableComponent = pComponent == nullptr || pComponent->isPendingDestroy() || pComponent->isActiveInHierarchy() == false;
                return bUnusableComponent == false && pComponent->getOwner() != nullptr;
            }

            /** @brief 지난 자리와 지금 자리로 속도를 측정합니다(한계로 묶음). 첫 프레임은 0 입니다. */
            static float3 computeVelocity( const float3& position, const optional<float3>& lastPosition, float32 deltaSeconds )
            {
                if ( lastPosition.has_value() == false || deltaSeconds <= 1e-5f )
                    return float3{};
                float3        velocity = ( position - *lastPosition ) / deltaSeconds;
                const float32 speed    = velocity.getLength();
                if ( speed > kMaxSpeed )
                    velocity *= kMaxSpeed / speed;
                return velocity;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    // 에미터 계산은 `FlushEnd` 에서 넘겨 `DestroyPost` 본문(지연 파괴) 앞에서 마친다. 일은 에미터(Structure)와 월드 캐시(Transform)를 읽는다.
    SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB( SceneAudioSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ), DestroyPost, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform }, SceneDataKindSet{} ) )

    SceneAudioSubsystem::SceneAudioSubsystem( GameObjectManager& manager )
        : _listener{ "SceneAudioSubsystem.Listener", SW_DELEGATE_METHOD( RegistrationList<AudioListenerComponent>::ReleaseFunction, &SceneAudioSubsystem::releaseListener, this ) }
        , _emitter{}
        , _listEmitterSorted{}
        , _listEmitterSnapshot{}
        , _listEmitterMotion{}
        , _listZoneValue{}
        , _listZoneCurrent{}
        , _emitterStage{}
        , _pendingFrame{}
        , _manager{ manager }
        , _pAudioSubsystem{ findSubsystemFrom<AudioSubsystem>( manager.getSceneEngineSubsystems()._pEngineSubsystems ) }
        , _pEngineOverride{ nullptr }
        , _pOcclusionOverride{ nullptr }
        , _primaryListenerPosition{}
        , _lastCameraPosition{}
        , _mutex{}
        , _pEngineConfig{ findSubsystemFrom<EngineConfig>( manager.getSceneEngineSubsystems()._pEngineSubsystems ) }
        , _occlusionCursor{ 0 }
        , _activeListenerMask{ 0 }
        , _bUpdateEnabled{ SW_TRUE }
        , _bEmitterSortDirty{ SW_FALSE }
    {
    }

    SceneAudioSubsystem::~SceneAudioSubsystem()
    {
        releaseEngineState();
    }

    void SceneAudioSubsystem::releaseEngineState()
    {
        waitEmitterJob();
        AudioEngine* const pEngine = findAudioEngine();
        ScopedLock<mutex>  lock{ _mutex };
        _pendingFrame.reset();
        // 0 번(주 리스너)은 다음 씬의 첫 갱신이 덮는다 — 여기서 끄면 겹쳐 뜬 다음 씬의 소리가 한 블록 끊긴다.
        for ( uint32 listenerIndex = 1; pEngine != nullptr && listenerIndex < AudioEngine::kMaxListenerCount; ++listenerIndex )
        {
            if ( ( _activeListenerMask & ( 1u << listenerIndex ) ) != 0 )
                pEngine->setListener( listenerIndex, AudioListenerState{} );
        }
        for ( const ZoneValue& value : _listZoneValue )
        {
            if ( pEngine != nullptr )
                pEngine->setSnapshotIntensity( value._snapshot, 0.0f );
        }
        _activeListenerMask = 0;
        _listZoneValue.clear();
        _lastCameraPosition.reset();
    }

    void SceneAudioSubsystem::onSceneCleared()
    {
        releaseEngineState();
    }

    AudioEngine* SceneAudioSubsystem::findAudioEngine() const
    {
        if ( _pEngineOverride != nullptr )
            return _pEngineOverride;
        // 포인터는 생성할 때 받은 것이고, 오디오가 올라와 있는지는 부를 때마다 본다.
        if ( _pAudioSubsystem == nullptr || _pAudioSubsystem->isInitialized() == false )
            return nullptr;
        return &_pAudioSubsystem->getEngine();
    }

    Subscription SceneAudioSubsystem::registerListenerComponent( AudioListenerComponent* pListener )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        return _listener.addSubscribed( pListener, "Audio listener" );
    }

    Subscription SceneAudioSubsystem::addEmitter( AudioEmitterComponent* pEmitter )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        if ( validateUnnamedRegistration( pEmitter, "Audio emitter" ) == false )
            return {};
        if ( _emitter.insert( pEmitter ).second == false )
            return {}; // 이미 올라 있다 — 먼저 받은 구독이 쥔다
        _bEmitterSortDirty = SW_TRUE;
        return _emitterSubscriptions.issue( pEmitter );
    }

    void SceneAudioSubsystem::releaseListener( AudioListenerComponent* pListener )
    {
        ScopedLock<mutex> lock{ _mutex };
        (void)_listener.remove( pListener ); // 구독 하나가 등록 하나라 늘 있다
    }

    void SceneAudioSubsystem::releaseEmitter( AudioEmitterComponent* pEmitter )
    {
        bool bInPendingFrame = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _emitter.erase( pEmitter ) == 0 )
                return;
            _bEmitterSortDirty = SW_TRUE;
            bInPendingFrame    = _pendingFrame.has_value() && VectorUtil::contains( _listEmitterSnapshot, pEmitter );
        }
        // 워커가 읽고 `completeFrameJob` 이 다시 읽을 사본이다(즉시 파괴 · 씬 비우기). 사본의 에미터는 게임 스레드에서만 사라진다.
        if ( bInPendingFrame )
        {
            waitEmitterJob();
            ScopedLock<mutex> lock{ _mutex };
            for ( AudioEmitterComponent*& pSlot : _listEmitterSnapshot )
            {
                if ( pSlot == pEmitter )
                    pSlot = nullptr;
            }
        }
        AudioEngine* pEngine = findAudioEngine();
        if ( pEngine != nullptr )
            pEngine->removeEmitter( pEmitter->getEmitterID() );
    }

    void SceneAudioSubsystem::applyPreviewPolicy( const ScenePreviewPolicy& policy )
    {
        {
            ScopedLock<mutex> lock{ _mutex }; // 로더의 `addEmitter` 가 같은 바이트의 `_bEmitterSortDirty` 를 잠금 안에서 쓴다
            _bUpdateEnabled = policy._bAudio;
        }
        if ( _bUpdateEnabled == false )
            releaseEngineState();
    }

    void SceneAudioSubsystem::update( GameSeconds deltaTime )
    {
        if ( _bUpdateEnabled == false )
            return;
        const ScenePhysicsSubsystem& physics = _manager.getSubsystem<ScenePhysicsSubsystem>();
        update( deltaTime.count(), _manager.getFrameCamera(), physics.findScene3D(), physics.findScene2D() );
    }

    void SceneAudioSubsystem::update( float32 deltaSeconds, const CameraComponent* pCamera, const IPhysicsScene3D* pScene3D, const IPhysicsScene2D* pScene2D )
    {
        completeFrameJob(); // 아래가 사본을 비우고 다시 짓는다
        AudioEngine* pEngine = findAudioEngine();
        if ( pEngine == nullptr )
            return;
        // 워커는 월드 캐시를 읽기만 해야 한다(더티 노드를 읽으면 `ensureWorldCache` 가 계층을 합성해 쓴다). 같은 단계의 앞 서비스가 옮긴 것을 먼저 펼친다.
        if ( _manager.hasDirtySceneTransforms() )
            _manager.flushSceneTransforms();
        {
            ScopedLock<mutex> lock{ _mutex };
            const float3      previousListenerPosition = _primaryListenerPosition;
            updateListeners( *pEngine, deltaSeconds, pCamera );
            collectEmitters();
            _pendingFrame = PendingFrame{ pScene3D, pScene2D, deltaSeconds, previousListenerPosition != _primaryListenerPosition };
        }
        launchEmitterJob();
    }

    void SceneAudioSubsystem::completeFrameJob()
    {
        waitEmitterJob(); // 기다리는 동안 메인 스레드 태스크가 프레임을 버릴 수 있어, 있는지는 뒤에 본다
        if ( _pendingFrame.has_value() == false )
            return;
        const PendingFrame frame = *_pendingFrame;
        {
            ScopedLock<mutex> lock{ _mutex };
            _pendingFrame.reset();
        }
        AudioEngine* const pEngine = findAudioEngine();
        if ( pEngine == nullptr )
            return;
        // 엔진에 넣기(`setEmitter` — 엔진의 명령 줄)는 이 스레드가 사본(컴포넌트 id) 순서로 한다.
        for ( size_t index = 0; index < _listEmitterSnapshot.size(); ++index )
        {
            if ( _listEmitterSnapshot[index] != nullptr )
                pEngine->setEmitter( _listEmitterSnapshot[index]->getEmitterID(), _listEmitterMotion[index]._position, _listEmitterMotion[index]._velocity );
        }
        updateOcclusion( *pEngine, frame._pScene3D, frame._pScene2D );
        ScopedLock<mutex> lock{ _mutex };
        updateReverbZones( *pEngine );
    }

    void SceneAudioSubsystem::onWorldOriginShifted( const float3& delta )
    {
        completeFrameJob(); // 옛 좌표 결과를 넣은 뒤 엔진이 함께 옮긴다
        if ( AudioEngine* const pEngine = findAudioEngine() )
            pEngine->shiftWorldOrigin( delta );
        ScopedLock<mutex> lock{ _mutex };
        _primaryListenerPosition += delta;
        if ( _lastCameraPosition.has_value() )
            *_lastCameraPosition += delta;
    }

    float32 SceneAudioSubsystem::getZoneIntensity( const hashed_string& snapshot ) const
    {
        ScopedLock<mutex>      lock{ _mutex };
        const ZoneValue* const pValue = VectorUtil::findBy<&ZoneValue::_snapshot>( _listZoneValue, snapshot );
        return pValue != nullptr ? pValue->_intensity : 0.0f;
    }

    void SceneAudioSubsystem::updateListeners( AudioEngine& audioEngine, float32 deltaSeconds, const CameraComponent* pCamera )
    {
        // 리스너 — 리스너 컴포넌트가 있으면 그것들, 없으면 게임 카메라(직교면 2D 화면 팬).
        uint32 listenerMask = 0;
        bool   bHavePrimary = false;
        for ( AudioListenerComponent* pListener : _listener.getItems() )
        {
            if ( SceneAudioInternal::isUsable( pListener ) == false )
                continue;
            const uint32 listenerIndex = MathUtil::min( pListener->getListenerIndex(), AudioEngine::kMaxListenerCount - 1 );
            // 트랜스폼이 그대로면(월드 변경 번호) 자리 · 앞 · 위를 지난 상태에서 잇는다 — 자리가 같으니 속도는 0 이다. 모드 · 반폭은 세터가 바꾸므로 늘 넣는다.
            const uint32       version        = pListener->getWorldTransformVersion();
            const bool         bPoseUnchanged = pListener->_bHasLastState && version == pListener->_seenTransformVersion;
            AudioListenerState state          = pListener->makeListenerState( bPoseUnchanged );
            if ( bPoseUnchanged == false )
                state._velocity = SceneAudioInternal::computeVelocity( state._position, pListener->_bHasLastState ? optional<float3>{ pListener->_lastState._position } : nullopt, deltaSeconds );
            pListener->_lastState            = state;
            pListener->_seenTransformVersion = version;
            pListener->_bHasLastState        = true;
            audioEngine.setListener( listenerIndex, state );
            listenerMask |= 1u << listenerIndex;
            if ( listenerIndex == 0 || bHavePrimary == false )
                _primaryListenerPosition = state._position;
            bHavePrimary = true;
        }
        if ( listenerMask == 0 && pCamera != nullptr )
        {
            AudioListenerState state;
            state.setPose( pCamera->getWorldMatrix() );
            state._velocity = SceneAudioInternal::computeVelocity( state._position, _lastCameraPosition, deltaSeconds );
            if ( pCamera->isOrthographic() )
            {
                state._mode            = AudioSpatialMode::Screen2D;
                state._screenHalfWidth = pCamera->getOrthoHeight() * SceneAudioInternal::kAssumedAspect * 0.5f;
            }
            state._bActive           = SW_TRUE;
            _lastCameraPosition      = state._position;
            _primaryListenerPosition = state._position;
            audioEngine.setListener( 0, state );
            listenerMask = 1u;
        }
        // 지난 프레임에 켰는데 이번에 없는 칸은 끈다.
        for ( uint32 listenerIndex = 0; listenerIndex < AudioEngine::kMaxListenerCount; ++listenerIndex )
        {
            const uint32 bit = 1u << listenerIndex;
            if ( ( _activeListenerMask & bit ) != 0 && ( listenerMask & bit ) == 0 )
                audioEngine.setListener( listenerIndex, AudioListenerState{} );
        }
        _activeListenerMask = listenerMask;
    }

    void SceneAudioSubsystem::collectEmitters()
    {
        // 집합은 포인터 해시 순서로 돈다(실행마다 다르다). 컴포넌트 id 순으로 맞춰 엔진에 넣는 순서 · 가림 측정 순환이 실행마다 같게 한다.
        // 정렬은 등록이 바뀐 프레임에만 한다 — 프레임마다는 정렬된 목록에서 쓸 수 있는 것만 거른다(순서 유지).
        if ( _bEmitterSortDirty == SW_TRUE )
        {
            _listEmitterSorted.clear();
            for ( AudioEmitterComponent* pEmitter : _emitter )
            {
                _listEmitterSorted.push_back( pEmitter );
            }
            VectorUtil::sort( _listEmitterSorted, []( const AudioEmitterComponent* pLeft, const AudioEmitterComponent* pRight )
            {
                return pLeft->getComponentID() < pRight->getComponentID();
            } );
            _bEmitterSortDirty = SW_FALSE;
        }
        _listEmitterSnapshot.clear();
        for ( AudioEmitterComponent* pEmitter : _listEmitterSorted )
        {
            if ( SceneAudioInternal::isUsable( pEmitter ) )
                _listEmitterSnapshot.push_back( pEmitter );
        }
    }

    void SceneAudioSubsystem::launchEmitterJob()
    {
        const uint32 count = static_cast<uint32>( _listEmitterSnapshot.size() );
        _listEmitterMotion.resize( count );
        if ( count == 0 )
            return;
        if ( engine::isEveryEngineSubsystemBound() == false )
        {
            computeEmitterMotion( 0, count ); // 작업 풀이 없다(테스트 · 도구)
            return;
        }
        TaskSubsystem& taskManager = engine::getSubsystem<TaskSubsystem>();
        TaskHandle     task        = taskManager.emplaceParallelBlock( 0, count, SW_DELEGATE_METHOD( ParallelBlockDelegate, &SceneAudioSubsystem::computeEmitterMotion, this ) );
        taskManager.addToStage( _emitterStage, task, "SceneAudioSubsystem" );
        task.submit();
    }

    void SceneAudioSubsystem::computeEmitterMotion( uint32 start, uint32 end )
    {
        // 에미터 자리 · 속도. 자리는 에미터의 트랜스폼과(넓은 소리는) 리스너 자리를 따르므로, 둘 다 그대로면(월드 변경 번호 · 리스너 자리) 지난 자리를
        // 그대로 쓰고 속도는 0 이다. 엔진에는 그래도 넣는다 — 엔진이 지난 값을 들고 있는지에 기대지 않는다.
        // 에미터마다 독립이라 워커로 나눈다(언리얼 오디오 컴포넌트 갱신의 ParallelFor 자리). 스레드 안전: 리스너 자리 · 마칠 프레임(이 객체, 기다리기 전에는 바뀌지 않는다)과
        // 에미터의 월드 캐시를 읽고, 쓰는 것은 그 에미터 자신의 지난 상태 칸과 결과 칸 `_listEmitterMotion[index]` 뿐이다(사본에 같은 에미터는 한 번).
        const float32 deltaSeconds   = _pendingFrame->_deltaSeconds;
        const bool    bListenerMoved = _pendingFrame->_bListenerMoved;
        for ( uint32 index = start; index < end; ++index )
        {
            AudioEmitterComponent& emitter  = *_listEmitterSnapshot[index];
            EmitterMotion&         motion   = _listEmitterMotion[index];
            const uint32           version  = emitter.getWorldTransformVersion();
            const bool             bUnmoved = emitter._lastAudioPosition.has_value() && bListenerMoved == false && version == emitter._seenTransformVersion;
            motion._position                = bUnmoved ? *emitter._lastAudioPosition : emitter.computeAudioPosition( _primaryListenerPosition );
            motion._velocity                = bUnmoved ? float3{} : SceneAudioInternal::computeVelocity( motion._position, emitter._lastAudioPosition, deltaSeconds );
            emitter._lastAudioPosition      = motion._position;
            emitter._seenTransformVersion   = version;
        }
    }

    void SceneAudioSubsystem::waitEmitterJob()
    {
        if ( _emitterStage.isValid() == false )
            return;
        const TaskStageHandle stage = _emitterStage; // 기다리는 중에 다시 들어온 호출이 칸을 비워도 참조를 하나 든다
        engine::getSubsystem<TaskSubsystem>().waitStage( stage, "SceneAudioSubsystem" );
        _emitterStage = TaskStageHandle{};
    }

    void SceneAudioSubsystem::updateOcclusion( AudioEngine& audioEngine, const IPhysicsScene3D* pScene3D, const IPhysicsScene2D* pScene2D )
    {
        // 가림 — 프레임마다 몇 개씩 돌아가며 측정한다(엔진이 부드럽게 따라간다).
        PhysicsAudioOcclusionQuery  physicsQuery;
        const IAudioOcclusionQuery* pQuery = _pOcclusionOverride;
        if ( pQuery == nullptr && pScene3D != nullptr )
        {
            physicsQuery.setScene( pScene3D, MathUtil::kMaxUInt32 );
            pQuery = &physicsQuery;
        }
        else if ( pQuery == nullptr && pScene2D != nullptr )
        {
            physicsQuery.setScene( pScene2D, MathUtil::kMaxUInt32 );
            pQuery = &physicsQuery;
        }
        const uint32 emitterCount = static_cast<uint32>( _listEmitterSnapshot.size() );
        if ( pQuery != nullptr && emitterCount > 0 )
        {
            // 예산은 프레임마다 설정에서 읽어 다시 읽은 설정이 바로 닿게 한다. 설정 파일의 0 은 읽기가 거절하므로(`Min = 1`) 남는 빈 경우는 엔진 설정 없이 선 매니저뿐이다.
            if ( _pEngineConfig == nullptr )
            {
                SW_LOG_ERROR_ONCE_ID( "SceneAudioSubsystem.NoOcclusionBudget", "Scene audio: the scene has no EngineConfig (_audio._occlusionChecksPerFrame) - sound occlusion is not measured" );
                return;
            }
            const uint32 checkCount = MathUtil::min( emitterCount, _pEngineConfig->_audio._occlusionChecksPerFrame );
            for ( uint32 checkOffset = 0; checkOffset < checkCount; ++checkOffset )
            {
                const uint32           index    = ( _occlusionCursor + checkOffset ) % emitterCount;
                AudioEmitterComponent* pEmitter = _listEmitterSnapshot[index];
                if ( pEmitter == nullptr || pEmitter->usesOcclusion() == false )
                    continue;
                // 자리는 `computeEmitterMotion` 이 같은 순서로 채운 칸이다
                audioEngine.setEmitterPropagation( pEmitter->getEmitterID(), pQuery->computePropagation( _primaryListenerPosition, _listEmitterMotion[index]._position ) );
            }
            _occlusionCursor = ( _occlusionCursor + checkCount ) % emitterCount;
        }
    }

    void SceneAudioSubsystem::updateReverbZones( AudioEngine& audioEngine )
    {
        // 리버브 존 — 볼륨 규칙(`BlendVolumeComponent::blendAt`)으로 우선순위가 낮은 존부터 섞는다. 존 하나는 세기 목록을 "그 스냅샷 1, 나머지 0" 쪽으로 무게만큼 옮긴다.
        // 리스너처럼 프레임마다 넣는다(바뀐 것만 넣으면 겹쳐 뜬 앞 씬이 내려가며 0 으로 내린 값이 되살아나지 않는다). 이번에 거는 존이 없는 스냅샷은 0 으로 내린다.
        _listZoneCurrent.clear();
        vector<ZoneValue>& listCurrent = _listZoneCurrent;
        BlendVolumeComponent::blendAt( _manager.getComponentRegistry().getAll<AudioReverbZoneComponent>(), _primaryListenerPosition,
                                       [&listCurrent]( const AudioReverbZoneComponent& zone, float32 weight )
        {
            if ( zone.getSnapshot().empty() || zone.getOwner() == nullptr )
                return; // 스냅샷이 없는 존은 아무 칸도 덮지 않는다(후처리 볼륨의 켠 칸 없음과 같다)
            bool bFound = false;
            for ( ZoneValue& value : listCurrent )
            {
                const bool bTarget = value._snapshot == zone.getSnapshot();
                value._intensity   = MathUtil::lerp( value._intensity, bTarget ? 1.0f : 0.0f, weight );
                bFound             = bFound || bTarget;
            }
            if ( bFound == false )
                listCurrent.push_back( ZoneValue{ zone.getSnapshot(), weight } );
        } );
        for ( const ZoneValue& current : _listZoneCurrent )
        {
            audioEngine.setSnapshotIntensity( current._snapshot, current._intensity );
        }
        for ( const ZoneValue& previous : _listZoneValue )
        {
            if ( VectorUtil::containsBy<&ZoneValue::_snapshot>( _listZoneCurrent, previous._snapshot ) == false )
                audioEngine.setSnapshotIntensity( previous._snapshot, 0.0f );
        }
        _listZoneValue.swap( _listZoneCurrent );
    }
} // namespace sw
