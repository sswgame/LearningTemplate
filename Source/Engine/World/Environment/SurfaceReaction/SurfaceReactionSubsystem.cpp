#include "pch.h"

#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Rendering/VFX/VFXEffectPoolSubsystem.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/World/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct SurfaceReactionSubsystemInternal
        {
            /** @brief 셰이프가 재질 이름을 적지 않았으면(빈 표면) @p unnamedSurface 입니다(`SurfaceSample::resolveMaterialName` 과 같은 규칙). */
            static hashed_string resolveSurfaceName( const hashed_string& surface, const hashed_string& unnamedSurface ) { return surface.empty() ? unnamedSurface : surface; }

            /** @brief @p vector 에서 법선 @p normal(단위) 성분을 뺀 접선 성분의 크기입니다. */
            static float32 computeTangentSpeed( const float3& vector, const float3& normal )
            {
                const float3 tangent = vector - normal * vector.dot( normal );
                return tangent.getLength();
            }

            template <typename TEvent>
            static PhysicsBodyPairKey makePair( const TEvent& event )
            {
                return PhysicsBodyPairKey::make( event._bodyA, event._bodyB );
            }
        };
    } // namespace

    RigidBodyReactionResolver::RigidBodyReactionResolver( const RigidBodyReactionSettings& config )
        : _config{ config }
        , _mapLastImpact{}
        , _mapLoop{}
    {
    }

    template <typename TEvent>
    void RigidBodyReactionResolver::resolveEvents( span<const TEvent> listEvent, const SurfaceTypeCatalog& table, const hashed_string& unnamedSurface, float64 now,
                                                   vector<SurfaceReactionRequest>& outListRequest )
    {
        using Internal = SurfaceReactionSubsystemInternal;
        removeExpiredImpacts( now );
        for ( const TEvent& event : listEvent )
        {
            if ( event.isOverlap() == false )
            {
                resolveOne( Internal::makePair( event ), event._phase, Internal::resolveSurfaceName( event._surfaceA, unnamedSurface ), Internal::resolveSurfaceName( event._surfaceB, unnamedSurface ),
                            float3::fromPlanar( event._point ), float3::fromPlanar( event._normal ), float3::fromPlanar( event._relativeVelocity ),
                            float3::fromPlanar( event._relativeLinearVelocity ), event._impulse, table, now, outListRequest );
            }
        }
    }

    void RigidBodyReactionResolver::resolve( span<const PhysicsContactEvent3D> listEvent, const SurfaceTypeCatalog& table, const hashed_string& unnamedSurface, float64 now,
                                             vector<SurfaceReactionRequest>& outListRequest )
    {
        resolveEvents( listEvent, table, unnamedSurface, now, outListRequest );
    }

    void RigidBodyReactionResolver::resolve( span<const PhysicsContactEvent2D> listEvent, const SurfaceTypeCatalog& table, const hashed_string& unnamedSurface, float64 now,
                                             vector<SurfaceReactionRequest>& outListRequest )
    {
        resolveEvents( listEvent, table, unnamedSurface, now, outListRequest );
    }

    void RigidBodyReactionResolver::removeExpiredImpacts( float64 now )
    {
        // 사건 차례에 맡기지 않는다. 튀는 공처럼 억제 시간 안에 떨어진 짝은 End 를 지나도 남고, 다시 닿지 않으면 그대로 쌓인다.
        const float64 interval = _config._repeatInterval.toSeconds();
        ContainerUtil::removeIf( _mapLastImpact, [now, interval]( const auto& entry )
        { return now - entry.second >= interval; } );
    }

    void RigidBodyReactionResolver::releaseAll( vector<SurfaceReactionRequest>& outListRequest )
    {
        for ( const auto& [pair, pReaction] : _mapLoop )
        {
            SurfaceReactionRequest request;
            request._pReaction = pReaction;
            request._pair      = pair;
            request._action    = SurfaceReactionAction::LoopStop;
            outListRequest.push_back( request );
        }
        _mapLoop.clear();
        _mapLastImpact.clear();
    }

    const SurfaceReactionDef* RigidBodyReactionResolver::findReaction( const SurfaceTypeCatalog& table, const hashed_string& surfaceA, const hashed_string& surfaceB, SurfaceEvent event,
                                                                       bool& outbSideB )
    {
        static const TagContainer kNoTags{}; // 강체에는 부른 쪽 태그가 없다 — 태그 조건 줄은 맞지 않는다
        outbSideB                        = false;
        const SurfaceTypeDef*     pTypeA = surfaceA.empty() ? nullptr : table.findType( surfaceA );
        const SurfaceReactionDef* pRow   = pTypeA != nullptr ? pTypeA->findReaction( event, false, kNoTags, SurfaceContact{} ) : nullptr;
        if ( pRow != nullptr )
            return pRow;
        const SurfaceTypeDef* pTypeB = surfaceB.empty() ? nullptr : table.findType( surfaceB );
        pRow                         = pTypeB != nullptr ? pTypeB->findReaction( event, false, kNoTags, SurfaceContact{} ) : nullptr;
        outbSideB                    = pRow != nullptr;
        return pRow;
    }

    void RigidBodyReactionResolver::resolveOne( const PhysicsBodyPairKey& pair, PhysicsContactPhase phase, const hashed_string& surfaceA, const hashed_string& surfaceB,
                                                const float3& point, const float3& normal, const float3& relativeVelocity, const float3& relativeLinearVelocity, float32 impulse,
                                                const SurfaceTypeCatalog& table, float64 now, vector<SurfaceReactionRequest>& outListRequest )
    {
        using Internal = SurfaceReactionSubsystemInternal;
        // 법선은 A → B 다 — A 표면의 밖은 +법선, B 표면의 밖은 −법선이다.
        const float3 unitNormal  = normal.getLengthSquared() > MathUtil::kEpsilon ? float3{ normal }.normalized() : float3{ 0.0f, 1.0f, 0.0f };
        const auto   makeRequest = [&]( const SurfaceReactionDef* pReaction, bool bSideB, float32 speed, SurfaceReactionAction action )
        {
            SurfaceReactionRequest request;
            request._pReaction = pReaction;
            request._point     = point;
            request._normal    = bSideB ? -unitNormal : unitNormal;
            request._speed     = speed;
            request._pair      = pair;
            request._action    = action;
            outListRequest.push_back( request );
        };
        const auto loopFound = _mapLoop.find( pair );
        switch ( phase )
        {
            case PhysicsContactPhase::Begin:
            {
                if ( impulse < _config._impactMinImpulse )
                    break;
                const auto lastFound = _mapLastImpact.find( pair );
                if ( lastFound != _mapLastImpact.end() && now - lastFound->second < _config._repeatInterval.toSeconds() )
                    break; // 같은 짝이 튀며 다시 닿았다 — 억제 시간 안의 충돌은 내지 않는다
                bool                            bSideB    = false;
                const SurfaceReactionDef* const pReaction = findReaction( table, surfaceA, surfaceB, SurfaceEvent::Impact, bSideB );
                if ( pReaction == nullptr )
                    break;
                _mapLastImpact[pair] = now;
                makeRequest( pReaction, bSideB, relativeVelocity.getLength(), SurfaceReactionAction::Play );
                break;
            }
            case PhysicsContactPhase::Stay:
            {
                // 구름: 몸은 면을 따라 가는데 접점은 거의 서 있다(각속도 × 반경 ≈ 속도). 아니면 미끄러짐이 문턱 이상일 때 끌림이다.
                const float32             slipSpeed = Internal::computeTangentSpeed( relativeVelocity, unitNormal );
                const float32             moveSpeed = Internal::computeTangentSpeed( relativeLinearVelocity, unitNormal );
                const bool                bRolling  = moveSpeed >= _config._rollMinSpeed && slipSpeed <= _config._rollMaxSlipRatio * moveSpeed;
                const bool                bSliding  = bRolling == false && slipSpeed >= _config._slideMinSpeed;
                bool                      bSideB    = false;
                const SurfaceReactionDef* pReaction = nullptr;
                if ( bRolling || bSliding )
                    pReaction = findReaction( table, surfaceA, surfaceB, bRolling ? SurfaceEvent::Roll : SurfaceEvent::Slide, bSideB );
                const float32 speed = bRolling ? moveSpeed : slipSpeed;
                if ( loopFound != _mapLoop.end() && loopFound->second == pReaction )
                {
                    makeRequest( pReaction, bSideB, speed, SurfaceReactionAction::LoopUpdate );
                    break;
                }
                if ( loopFound != _mapLoop.end() )
                {
                    makeRequest( loopFound->second, false, 0.0f, SurfaceReactionAction::LoopStop );
                    _mapLoop.erase( loopFound );
                }
                // 상한에 닿으면 새 접촉은 조용하다 — 잡은 소리를 빼앗지 않는다(끊김이 새 소리보다 거슬린다).
                const bool bHasSound = pReaction != nullptr && pReaction->_sound.empty() == false;
                if ( bHasSound && _mapLoop.size() < _config._maxLoopVoices )
                {
                    _mapLoop.emplace( pair, pReaction );
                    makeRequest( pReaction, bSideB, speed, SurfaceReactionAction::LoopStart );
                }
                break;
            }
            case PhysicsContactPhase::End:
            {
                if ( loopFound != _mapLoop.end() )
                {
                    makeRequest( loopFound->second, false, 0.0f, SurfaceReactionAction::LoopStop );
                    _mapLoop.erase( loopFound );
                }
                break; // 충돌 기억은 `removeExpiredImpacts` 가 시간으로 지운다
            }
        }
    }

    void WaterEntryTracker::collect( const GameObjectManager& manager, float32 minSpeed, vector<PhysicsContactEvent3D>& outListEvent )
    {
        _uniqueNextAboveWater.clear();
        const ComponentRegistry& registry = manager.getComponentRegistry();
        if ( registry.getAll<WaterBodyComponent>().empty() )
        {
            _uniqueAboveWater.clear();
            return;
        }
        for ( const RigidBodyComponent* pRigid : registry.getAll<RigidBodyComponent>() )
        {
            const bool             bSkip  = pRigid == nullptr || pRigid->isPendingDestroy() || pRigid->isTrigger() || pRigid->isActiveInHierarchy() == false;
            const IPhysicsScene3D* pScene = bSkip ? nullptr : pRigid->findScene();
            PhysicsBodyHandle      body{};
            float3                 position{};
            quaternion             rotation{};
            if ( pScene == nullptr || pRigid->tryGetDynamicBodyPose( *pScene, body, position, rotation ) == false )
                continue;
            if ( pScene->isBodySleeping( body ) )
                continue; // 멈춘 바디는 수면을 지나지 않는다 — 깨어난 프레임에 다시 기억한다
            float32                         surfaceHeight{ 0.0f };
            float3                          flowVelocity{};
            const WaterBodyComponent* const pWater = WaterBodyComponent::findSurfaceAt( manager, position, surfaceHeight, flowVelocity );
            if ( pWater == nullptr )
                continue;
            if ( position._y > surfaceHeight )
            {
                _uniqueNextAboveWater.insert( body.getPacked() );
                continue;
            }
            const float3  velocity    = pScene->getLinearVelocity( body );
            const float32 fallSpeed   = -velocity._y;
            const bool    bCrossed    = ContainerUtil::contains( _uniqueAboveWater, body.getPacked() );
            const bool    bFastEnough = fallSpeed > 0.0f && fallSpeed >= minSpeed;
            if ( bCrossed == false || bFastEnough == false )
                continue;
            if ( EnumUtil::hasFlag( MaskVolumeComponent::findChannelsAt( manager, position ), MaskChannel::Underwater ) )
                continue; // 선체 안처럼 물을 뺀 자리다
            PhysicsContactEvent3D event;
            event._bodyB                  = body; // A 는 물이다(바디가 없다)
            event._point                  = float3{ position._x, surfaceHeight, position._z };
            event._normal                 = float3{ 0.0f, 1.0f, 0.0f };
            event._relativeVelocity       = velocity;
            event._relativeLinearVelocity = velocity;
            event._surfaceA               = pWater->getSurfaceType();
            event._surfaceB               = event._surfaceA;
            event._impulse                = pScene->getBodyMass( body ) * fallSpeed;
            outListEvent.push_back( event );
        }
        std::swap( _uniqueAboveWater, _uniqueNextAboveWater );
    }

    void WaterEntryTracker::clear()
    {
        _uniqueAboveWater.clear();
        _uniqueNextAboveWater.clear();
    }

    // 데칼을 세우고 풀의 VFX 오브젝트를 반응 자리로 옮기므로(`VFXEffectPoolSubsystem::play` — 틱 밖이라 바로 돈다) 씬을 고치는 서비스다.
    // `FlushEnd` 끝의 그리기 전 갱신(메시 LOD 사본 · 텍스처 스트리밍 · 오디오)이 씬을 읽어 그 앞 단계에 둔다. 만든 것의 트랜스폼은 같은 프레임의 `FlushEnd` 가 펼친다.
    SW_SCENE_SUBSYSTEM( SurfaceReactionSubsystem, ApplyPostPhysics, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) )

    SurfaceReactionSubsystem::SurfaceReactionSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _pResolver{}
        , _tableRef{}
        , _pTable{}
        , _mapVoice{}
        , _listRequest{}
        , _waterEntryTracker{}
        , _listWaterEntry{}
        , _listDecal{}
        , _lastReactionSound{}
        , _now{ 0.0 }
        , _decalSpawnedCount{ 0 }
    {
        const EngineConfig* const pConfig = ISubsystemLocator::findSubsystemFrom<EngineConfig>( manager.getSceneEngineSubsystems()._pEngineSubsystems );
        if ( pConfig != nullptr )
            _pResolver = make_unique<RigidBodyReactionResolver>( pConfig->_rigidBodyReaction );
    }

    SurfaceReactionSubsystem::~SurfaceReactionSubsystem()
    {
        onSceneCleared();
    }

    void SurfaceReactionSubsystem::onSceneCleared()
    {
        _listRequest.clear();
        if ( _pResolver != nullptr )
            _pResolver->releaseAll( _listRequest );
        for ( const SurfaceReactionRequest& request : _listRequest )
        {
            apply( request );
        }
        _listRequest.clear();
        _waterEntryTracker.clear();
        _listDecal.clear();
        _pTable.reset();
        _lastReactionSound = hashed_string{};
        _decalSpawnedCount = 0;
    }

    uint32 SurfaceReactionSubsystem::countActiveDecals() const
    {
        uint32 count = 0;
        for ( const GameObjectHandle& handle : _listDecal )
        {
            count += _manager.resolveGameObject( handle ) != nullptr ? 1u : 0u;
        }
        return count;
    }

    void SurfaceReactionSubsystem::update( GameSeconds deltaTime )
    {
        if ( build::kWithClientCode == false )
            return; // 보이고 들리는 것뿐이다
        _now += static_cast<float64>( deltaTime.count() );
        const ScenePhysicsSubsystem&         physics    = _manager.getSubsystem<ScenePhysicsSubsystem>();
        const vector<PhysicsContactEvent3D>& listEvent3 = physics.getContacts().getFrameEvents3D();
        const vector<PhysicsContactEvent2D>& listEvent2 = physics.getContacts().getFrameEvents2D();
        // 엔진 설정이 없는 씬은 엔진 없이 선 매니저(단위 테스트)다 — 엔진의 설정 파일은 `_rigidBodyReaction` 이 Required 라 값이 빠지면 읽기가 멈춘다.
        if ( _pResolver == nullptr )
            return;
        _listWaterEntry.clear();
        _waterEntryTracker.collect( _manager, _pResolver->getConfig()._waterEntryMinSpeed, _listWaterEntry );
        const bool bNothingToDo = listEvent3.empty() && listEvent2.empty() && _listWaterEntry.empty() && _pResolver->getLoopCount() == 0;
        if ( bNothingToDo )
            return;
        if ( _tableRef == nullptr )
            _tableRef = SurfaceTypeCatalog::findDefault(); // 처음 한 번만 받는다 — 읽지 못한 까닭은 findDefault 가 남겼고 다음 프레임에 다시 받는다
        if ( _tableRef == nullptr )
            return;
        _listRequest.clear();
        // 표가 바뀌었으면(다시 읽힘) 잡은 소리의 줄이 옛 표를 가리킨다 — 모두 놓고 새 표로 다시 잡는다. 옛 표는 `_pTable` 이 놓을 때까지 산다.
        if ( _pTable != nullptr && _pTable.get() != _tableRef.get() )
            _pResolver->releaseAll( _listRequest );
        if ( _pTable.get() != _tableRef.get() )
            _pTable = _tableRef.snapshot();
        const SurfaceTypeCatalog& table          = *_pTable;
        const hashed_string       unnamedSurface = SurfaceSample::resolveMaterialName( _manager, hashed_string{} );
        _pResolver->resolve( span<const PhysicsContactEvent3D>{ listEvent3.data(), listEvent3.size() }, table, unnamedSurface, _now, _listRequest );
        _pResolver->resolve( span<const PhysicsContactEvent2D>{ listEvent2.data(), listEvent2.size() }, table, unnamedSurface, _now, _listRequest );
        _pResolver->resolve( span<const PhysicsContactEvent3D>{ _listWaterEntry.data(), _listWaterEntry.size() }, table, table._waterType, _now, _listRequest );
        for ( const SurfaceReactionRequest& request : _listRequest )
        {
            apply( request );
        }
    }

    void SurfaceReactionSubsystem::apply( const SurfaceReactionRequest& request )
    {
        ISoundPlayer* const pSound = ISubsystemLocator::findSubsystemFrom<ISoundPlayer>( _manager.getSceneEngineSubsystems()._pEngineSubsystems );
        switch ( request._action )
        {
            case SurfaceReactionAction::Play:
            case SurfaceReactionAction::LoopStart:
            {
                const SurfaceReactionDef& reaction = *request._pReaction;
                if ( request._action == SurfaceReactionAction::Play )
                {
                    play( reaction, PlayDesc{ request._point, request._normal, nullptr, _pTable->_stepEffectPoolSize } );
                    break;
                }
                _lastReactionSound = reaction._sound;
                if ( reaction._effect.isSet() && _pTable != nullptr )
                    (void)_manager.getSubsystem<VFXEffectPoolSubsystem>().play( hashed_string( reaction._effect.get() ), request._point, _pTable->_stepEffectPoolSize );
                LoopVoice voice;
                if ( pSound != nullptr )
                {
                    voice._emitter = pSound->postEventHeld( reaction._sound, request._point, voice._playing );
                    pSound->updateHeldEmitter( voice._emitter, request._point, _pResolver->getConfig()._speedParameter, request._speed );
                }
                _mapVoice[request._pair] = voice;
                break;
            }
            case SurfaceReactionAction::LoopUpdate:
            {
                const auto found = _mapVoice.find( request._pair );
                if ( pSound != nullptr && found != _mapVoice.end() )
                    pSound->updateHeldEmitter( found->second._emitter, request._point, _pResolver->getConfig()._speedParameter, request._speed );
                break;
            }
            case SurfaceReactionAction::LoopStop:
            {
                const auto found = _mapVoice.find( request._pair );
                if ( found == _mapVoice.end() )
                    break;
                if ( pSound != nullptr )
                    pSound->releaseHeldEmitter( found->second._emitter, found->second._playing, _pResolver->getConfig()._loopFade );
                _mapVoice.erase( found );
                break;
            }
        }
    }

    void SurfaceReactionSubsystem::play( const SurfaceReactionDef& reaction, const PlayDesc& desc )
    {
        if ( build::kWithClientCode == false )
            return; // 보이고 들리는 것뿐이다
        if ( reaction._event != SurfaceEvent::Footstep )
            _lastReactionSound = reaction._sound; // 걷는 동안 발소리가 충돌 기록을 덮지 않는다
        if ( reaction._effect.isSet() )
        {
            const uint16 timeClock = desc._pClockSource != nullptr ? desc._pClockSource->getTimeClock() : SceneTimeClocks::kInheritClock;
            (void)_manager.getSubsystem<VFXEffectPoolSubsystem>().play( hashed_string( reaction._effect.get() ), desc._point, desc._effectPoolSize, timeClock );
        }
        ISoundPlayer* const pSound = ISubsystemLocator::findSubsystemFrom<ISoundPlayer>( _manager.getSceneEngineSubsystems()._pEngineSubsystems );
        if ( pSound != nullptr && reaction._sound.empty() == false )
            (void)pSound->postEvent( PostEventDesc{ reaction._sound, desc._point, nullptr, desc._pClockSource } );
        if ( desc._bDecal )
            spawnDecal( reaction, desc._point, desc._normal );
        SurfaceDeformSubsystem& deform = _manager.getSubsystem<SurfaceDeformSubsystem>();
        deform.applyRipple( reaction._ripple, desc._point ); // 수면에 닿은 발 · 탄 · 강체는 고리를 낸다(줄에 물결이 없으면 아무것도 하지 않는다)
        if ( desc._footprintYaw.has_value() )
            deform.stamp( reaction._footprint, desc._point, *desc._footprintYaw );
    }

    void SurfaceReactionSubsystem::spawnDecal( const SurfaceReactionDef& reaction, const float3& point, const float3& normal )
    {
        if ( build::kWithClientCode == false || reaction._decal.empty() )
            return;
        const float32 depth = _pResolver != nullptr ? _pResolver->getConfig()._decalDepth : 0.0f; // 설정이 없으면 아래 spawnDecal 이 오류로 멈춘다
        (void)spawnDecal( reaction._decal.path(), DecalComponent::computeSurfaceWorld( point, normal, 0.0f, reaction._decalSize, depth ) );
    }

    GameObject* SurfaceReactionSubsystem::spawnDecal( const string& prefabPath, const float4x4& world )
    {
        if ( build::kWithClientCode == false )
            return nullptr;
        if ( _pResolver == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "SurfaceReaction.DecalNoEngineConfig", "Decal '%#' is not spawned - the scene has no EngineConfig for the decal cap (_rigidBodyReaction._maxDecals)", prefabPath.c_str() );
            return nullptr;
        }
        GameObject* const pDecal = DecalComponent::spawnOnSurface( _manager, prefabPath, world );
        if ( pDecal == nullptr )
            return nullptr; // 까닭은 spawnOnSurface 가 남겼다
        addDecalWithLimit( _manager, _listDecal, pDecal->getHandle(), _pResolver->getConfig()._maxDecals );
        ++_decalSpawnedCount;
        return pDecal;
    }

    void SurfaceReactionSubsystem::addDecalWithLimit( GameObjectManager& manager, vector<GameObjectHandle>& inoutListDecal, GameObjectHandle decal, uint32 maxCount )
    {
        VectorUtil::removeIf( inoutListDecal, [&manager]( const GameObjectHandle& handle )
        { return manager.resolveGameObject( handle ) == nullptr; } );
        while ( inoutListDecal.empty() == false && inoutListDecal.size() >= maxCount )
        {
            manager.destroyGameObject( inoutListDecal.front() );
            inoutListDecal.erase( inoutListDecal.begin() );
        }
        inoutListDecal.push_back( decal );
    }
} // namespace sw
