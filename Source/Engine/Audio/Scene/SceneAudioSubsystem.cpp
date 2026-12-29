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
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct SceneAudioSubsystemInternal
        {
            static constexpr float32 kMinVelocityDeltaTime = 1e-5f;

            /** @brief 직교 카메라의 화면 가로세로비 가정입니다(창 크기를 모르는 자리 — 정확한 반폭은 리스너 컴포넌트로). */
            static constexpr float32 kAssumedAspect = 16.0f / 9.0f;
            /** @brief 속도의 한계(m/s)입니다 — 순간이동한 프레임이 도플러를 튀게 하지 않게. */
            static constexpr float32 kMaxSpeed = 100.0f;

            /** @brief 켜져 있고 삭제 대기가 아닌 컴포넌트인지입니다. */
            static bool isUsable( const Component* pComponent )
            {
                // 소유 오브젝트의 삭제 대기는 다시 보지 않는다. 그 오브젝트의 컴포넌트는 항상 삭제 대기다(`GameObject::isPendingDestroy`).
                const bool bUnusableComponent = pComponent == nullptr || pComponent->isPendingDestroy() || pComponent->isActiveInHierarchy() == false;
                return bUnusableComponent == false;
            }

            /** @brief 지난 자리와 지금 자리로 속도를 측정합니다(한계로 묶음). 첫 프레임은 0 입니다. */
            static float3 computeVelocity( const float3& position, const optional<float3>& lastPosition, float32 deltaSeconds )
            {
                if ( lastPosition.has_value() == false || deltaSeconds <= kMinVelocityDeltaTime )
                    return float3{};
                float3        velocity = ( position - *lastPosition ) / deltaSeconds;
                const float32 speed    = velocity.getLength();
                if ( speed > kMaxSpeed )
                    velocity *= kMaxSpeed / speed;
                return velocity;
            }
        };
    } // namespace

    // 에미터 자리는 그 프레임 안에서 구해 넣는다. 일이 에미터마다 트랜스폼 읽기뿐이라 사본을 떠 다음 프레임에 합류하면 사본 비용이 계산 비용과 같다.
    SW_SCENE_SUBSYSTEM( SceneAudioSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ) )

    SceneAudioSubsystem::SceneAudioSubsystem( GameObjectManager& manager )
        : _listener{ "SceneAudioSubsystem.Listener", SW_DELEGATE_METHOD( RegistrationList<AudioListenerComponent>::ReleaseFunction, &SceneAudioSubsystem::releaseListener, this ) }
        , _emitter{}
        , _listEmitterSorted{}
        , _listEmitterSnapshot{}
        , _listEmitterMotion{}
        , _listZoneValue{}
        , _listZoneCurrent{}
        , _listFollowedOneShot{}
        , _manager{ manager }
        , _pAudioSubsystem{ ISubsystemLocator::findSubsystemFrom<AudioSubsystem>( manager.getSceneEngineSubsystems()._pEngineSubsystems ) }
        , _pEngineOverride{ nullptr }
        , _pOcclusionOverride{ nullptr }
        , _primaryListenerPosition{}
        , _listCameraPosition{}
        , _mutex{}
        , _pEngineConfig{ ISubsystemLocator::findSubsystemFrom<EngineConfig>( manager.getSceneEngineSubsystems()._pEngineSubsystems ) }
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
        AudioEngine* const pEngine = findAudioEngine();
        ScopedLock<mutex>  lock{ _mutex };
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
        // 남은 한 번 소리는 배속 1 로 마저 낸다.
        for ( const FollowedOneShot& sound : _listFollowedOneShot )
        {
            if ( pEngine == nullptr )
                break;
            pEngine->setEmitter( sound._emitterID, sound._position, float3{}, 1.0f );
            pEngine->removeEmitter( sound._emitterID );
        }
        _listFollowedOneShot.clear();
        _activeListenerMask = 0;
        _listZoneValue.clear();
        _listCameraPosition.clear();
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
        return _listener.subscribe( pListener, "Audio listener" );
    }

    Subscription SceneAudioSubsystem::addEmitter( AudioEmitterComponent* pEmitter )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        if ( RegistrationUtil::validateUnnamed( pEmitter, "Audio emitter" ) == false )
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
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _emitter.erase( pEmitter ) == 0 )
                return;
            _bEmitterSortDirty = SW_TRUE;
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
        update( deltaTime.count(), _manager.findFrameCamera(), physics.findScene3D(), physics.findScene2D() );
    }

    void SceneAudioSubsystem::update( float32 deltaSeconds, const CameraComponent* pCamera, const IPhysicsScene3D* pScene3D, const IPhysicsScene2D* pScene2D )
    {
        AudioEngine* pEngine = findAudioEngine();
        if ( pEngine == nullptr )
            return;
        // 워커는 월드 캐시를 읽기만 해야 한다(더티 노드를 읽으면 `ensureWorldCache` 가 계층을 합성해 쓴다). `FlushEnd` 가 펼친 뒤다.
        SW_ASSERT( _manager.hasDirtySceneTransforms() == false );
        bool bListenerMoved = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            const float3      previousListenerPosition = _primaryListenerPosition;
            updateListeners( *pEngine, deltaSeconds, pCamera );
            collectEmitters();
            bListenerMoved = previousListenerPosition != _primaryListenerPosition;
        }
        _listEmitterMotion.resize( _listEmitterSnapshot.size() );
        EngineThreadAccess::parallelFor( span<EmitterMotion>( _listEmitterMotion ), ParallelSchedule::byCost(), [this, deltaSeconds, bListenerMoved]( uint32 index, EmitterMotion& outMotion )
        { computeEmitterMotion( *_listEmitterSnapshot[index], deltaSeconds, bListenerMoved, outMotion ); } );
        // 엔진에 넣기(`setEmitter` — 엔진의 명령 줄)는 이 스레드가 사본(컴포넌트 id) 순서로 한다.
        for ( size_t index = 0; index < _listEmitterSnapshot.size(); ++index )
        {
            const GameObject& owner = _listEmitterSnapshot[index]->getOwner();
            const float32     rate  = static_cast<const GameObjectManager&>( _manager ).getTimeClocks().computeScale( owner.getTimeClock() );
            pEngine->setEmitter( _listEmitterSnapshot[index]->getEmitterID(), _listEmitterMotion[index]._position, _listEmitterMotion[index]._velocity, rate );
        }
        updateOcclusion( *pEngine, pScene3D, pScene2D );
        ScopedLock<mutex> lock{ _mutex };
        updateFollowedOneShots( *pEngine );
        updateReverbZones( *pEngine );
    }

    void SceneAudioSubsystem::followObjectClock( SoundPlayingID playingID, AudioEmitterID emitterID, const float3& position, const GameObject& source )
    {
        ScopedLock<mutex> lock{ _mutex };
        _listFollowedOneShot.push_back( FollowedOneShot{ playingID, emitterID, position, source.getHandle() } );
    }

    void SceneAudioSubsystem::updateFollowedOneShots( AudioEngine& audioEngine )
    {
        VectorUtil::removeIf( _listFollowedOneShot, [this, &audioEngine]( const FollowedOneShot& sound )
        {
            const GameObject* const pSource   = _manager.resolveGameObject( sound._source );
            const bool              bFinished = audioEngine.isPlaying( sound._playingID ) == false;
            const float32           rate      = pSource != nullptr ? static_cast<const GameObjectManager&>( _manager ).getTimeClocks().computeScale( pSource->getTimeClock() ) : 1.0f;
            audioEngine.setEmitter( sound._emitterID, sound._position, float3{}, rate );
            const bool bDrop = bFinished || pSource == nullptr;
            if ( bDrop )
                audioEngine.removeEmitter( sound._emitterID );
            return bDrop;
        } );
    }

    void SceneAudioSubsystem::onWorldOriginShifted( const float3& delta )
    {
        if ( AudioEngine* const pEngine = findAudioEngine() )
            pEngine->shiftWorldOrigin( delta );
        ScopedLock<mutex> lock{ _mutex };
        _primaryListenerPosition += delta;
        for ( FollowedOneShot& sound : _listFollowedOneShot )
        {
            sound._position += delta;
        }
        for ( optional<float3>& position : _listCameraPosition )
        {
            if ( position.has_value() )
                *position += delta;
        }
    }

    uint32 SceneAudioSubsystem::getActiveListenerCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        uint32            count = 0;
        for ( uint32 listenerIndex = 0; listenerIndex < AudioEngine::kMaxListenerCount; ++listenerIndex )
        {
            count += ( _activeListenerMask >> listenerIndex ) & 1u;
        }
        return count;
    }

    float32 SceneAudioSubsystem::getZoneIntensity( const hashed_string& snapshot ) const
    {
        ScopedLock<mutex>      lock{ _mutex };
        const ZoneValue* const pValue = VectorUtil::findBy<&ZoneValue::_snapshot>( _listZoneValue, snapshot );
        return pValue != nullptr ? pValue->_intensity : 0.0f;
    }

    void SceneAudioSubsystem::updateListeners( AudioEngine& audioEngine, float32 deltaSeconds, const CameraComponent* pCamera )
    {
        // 리스너 — 리스너 컴포넌트가 있으면 그것들, 없으면 화면 뷰마다의 카메라(분할 화면의 칸마다 하나).
        uint32 listenerMask = 0;
        bool   bHavePrimary = false;
        for ( AudioListenerComponent* pListener : _listener.getItems() )
        {
            if ( SceneAudioSubsystemInternal::isUsable( pListener ) == false )
                continue;
            const uint32 listenerIndex = MathUtil::min( pListener->getListenerIndex(), AudioEngine::kMaxListenerCount - 1 );
            // 트랜스폼이 그대로면(월드 변경 번호) 자리 · 앞 · 위를 지난 상태에서 잇는다 — 자리가 같으니 속도는 0 이다. 모드 · 반폭은 세터가 바꾸므로 늘 넣는다.
            const uint32       version        = pListener->getWorldTransformVersion();
            const bool         bPoseUnchanged = pListener->_bHasLastState && version == pListener->_seenTransformVersion;
            AudioListenerState state          = pListener->makeListenerState( bPoseUnchanged );
            if ( bPoseUnchanged == false )
                state._velocity = SceneAudioSubsystemInternal::computeVelocity( state._position, pListener->_bHasLastState ? optional<float3>{ pListener->_lastState._position } : nullopt, deltaSeconds );
            pListener->_lastState            = state;
            pListener->_seenTransformVersion = version;
            pListener->_bHasLastState        = true;
            audioEngine.setListener( listenerIndex, state );
            listenerMask |= 1u << listenerIndex;
            if ( listenerIndex == 0 || bHavePrimary == false )
                _primaryListenerPosition = state._position;
            bHavePrimary = true;
        }
        if ( listenerMask == 0 )
        {
            // 씬의 뷰 목록이 없으면(화면을 모으지 않는 테스트 · 서버) 받은 카메라 하나를 쓴다. 곧 볼 카메라(프리롤)는 목록에 없다.
            const uint32 viewCount   = _manager.getFrameViewCount();
            const uint32 cameraCount = MathUtil::min( MathUtil::max( viewCount, 1u ), AudioEngine::kMaxListenerCount );
            _listCameraPosition.resize( cameraCount );
            for ( uint32 cameraIndex = 0; cameraIndex < cameraCount; ++cameraIndex )
            {
                const CameraComponent* const pView = viewCount == 0 ? pCamera : _manager.getFrameView( cameraIndex );
                if ( pView == nullptr )
                    continue;
                AudioListenerState state;
                state.setPose( pView->getWorldMatrix() );
                state._velocity = SceneAudioSubsystemInternal::computeVelocity( state._position, _listCameraPosition[cameraIndex], deltaSeconds );
                if ( pView->isOrthographic() )
                {
                    state._mode            = AudioSpatialMode::Screen2D;
                    state._screenHalfWidth = pView->getOrthoHeight() * SceneAudioSubsystemInternal::kAssumedAspect * 0.5f;
                }
                state._bActive                   = SW_TRUE;
                _listCameraPosition[cameraIndex] = state._position;
                if ( bHavePrimary == false )
                    _primaryListenerPosition = state._position;
                bHavePrimary = true;
                audioEngine.setListener( cameraIndex, state );
                listenerMask |= 1u << cameraIndex;
            }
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
            if ( SceneAudioSubsystemInternal::isUsable( pEmitter ) )
                _listEmitterSnapshot.push_back( pEmitter );
        }
    }

    void SceneAudioSubsystem::computeEmitterMotion( AudioEmitterComponent& emitter, float32 deltaSeconds, bool bListenerMoved, EmitterMotion& outMotion ) const
    {
        // 에미터 자리 · 속도. 자리는 에미터의 트랜스폼과(넓은 소리는) 리스너 자리를 따르므로, 둘 다 그대로면(월드 변경 번호 · 리스너 자리) 지난 자리를
        // 그대로 쓰고 속도는 0 이다. 엔진에는 그래도 넣는다 — 엔진이 지난 값을 들고 있는지에 기대지 않는다.
        // 에미터마다 독립이라 워커로 나눈다(언리얼 오디오 컴포넌트 갱신의 ParallelFor 자리). 스레드 안전: 리스너 자리와 에미터의 월드 캐시를 읽고,
        // 쓰는 것은 그 에미터 자신의 지난 상태 칸과 결과 칸 뿐이다(사본에 같은 에미터는 한 번).
        const uint32 version          = emitter.getWorldTransformVersion();
        const bool   bUnmoved         = emitter._lastAudioPosition.has_value() && bListenerMoved == false && version == emitter._seenTransformVersion;
        outMotion._position           = bUnmoved ? *emitter._lastAudioPosition : emitter.computeAudioPosition( _primaryListenerPosition );
        outMotion._velocity           = bUnmoved ? float3{} : SceneAudioSubsystemInternal::computeVelocity( outMotion._position, emitter._lastAudioPosition, deltaSeconds );
        emitter._lastAudioPosition    = outMotion._position;
        emitter._seenTransformVersion = version;
    }

    void SceneAudioSubsystem::updateOcclusion( AudioEngine& audioEngine, const IPhysicsScene3D* pScene3D, const IPhysicsScene2D* pScene2D )
    {
        // 가림 — 프레임마다 몇 개씩 돌아가며 측정한다(엔진이 부드럽게 따라간다).
        PhysicsAudioOcclusionQuery  physicsQuery;
        const IAudioOcclusionQuery* pQuery           = _pOcclusionOverride;
        const bool                  bHasPhysicsScene = pScene3D != nullptr || pScene2D != nullptr;
        if ( pQuery == nullptr && bHasPhysicsScene )
        {
            // 어느 몸이 소리를 막는지는 트레이스 채널 `Sound` 의 프로필 응답이 정한다(언리얼 오디오 가림의 트레이스 채널). 채널이 없으면 오류를 남기고 재지 않는다
            static const hashed_string         s_soundChannel( "Sound" );
            const optional<PhysicsQueryFilter> filter = _manager.getSubsystem<ScenePhysicsSubsystem>().makeTraceFilter( s_soundChannel );
            if ( filter.has_value() )
            {
                if ( pScene3D != nullptr )
                    physicsQuery.setScene( pScene3D, filter->_layerMask );
                else
                    physicsQuery.setScene( pScene2D, filter->_layerMask );
                pQuery = &physicsQuery;
            }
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
                if ( pEmitter->usesOcclusion() == false )
                    continue;
                // 자리는 `computeEmitterMotion` 이 같은 순서로 채운 칸이다
                const float3&                            emitter = _listEmitterMotion[index]._position;
                const optional<SceneLinkComponent::Path> path    = SceneLinkComponent::findShortestPath( _manager, _primaryListenerPosition, emitter );
                pEmitter->setHeardThroughLink( path.has_value() );
                if ( path.has_value() == false )
                {
                    audioEngine.setEmitterPropagation( pEmitter->getEmitterID(), pQuery->computePropagation( _primaryListenerPosition, emitter ) );
                    continue;
                }
                // shortcut: 가림을 재는 에미터(`usesOcclusion`)만 문 쪽으로 돌린다. 가림 없는 소리도 문 너머로 들려야 하면 감쇠 갱신으로 올린다
                // 링크 너머의 소리는 문 쪽에서 길 길이만큼 떨어져 온다. 문 양쪽을 따로 재어 더 막힌 쪽을 쓴다
                AudioPropagation propagation  = pQuery->computePropagation( _primaryListenerPosition, path->_entryPoint );
                propagation._occlusion        = MathUtil::max( propagation._occlusion, pQuery->computePropagation( path->_exitPoint, emitter )._occlusion );
                propagation._apparentPosition = path->_apparentPosition;
                propagation._bRedirected      = true;
                audioEngine.setEmitterPropagation( pEmitter->getEmitterID(), propagation );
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
            if ( zone.getSnapshot().empty() )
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
