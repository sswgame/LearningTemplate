#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/Component/MotionWarpingComponent.h"
#include "Engine/AnimationNotify/AnimationNotifyComponent.h"
#include "Engine/AnimationNotify/AnimationNotifyTable.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/AssetRef.h"
#include "Engine/Character/Hit/CharacterRayHit.h"
#include "Engine/Character/Hit/MeleeHit.h"
#include "Engine/Environment/Foliage/FoliageComponent.h"
#include "Engine/Environment/Surface/SurfaceFootprintSubsystem.h"
#include "Engine/Environment/Surface/SurfaceKindTable.h"
#include "Engine/Environment/Surface/SurfaceSample.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Presentation/ISoundPlayer.h"
#include "Engine/VFX/VFXEffectPoolSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `SpawnPrefab` 처리기의 에셋 인자입니다. */
    REFLECT()
    struct AnimationNotifySpawnPrefabParams
    {
        REFLECT_BODY();

        /** @brief 소켓 자리에 스폰할 프리팹입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`). */
        PROPERTY( Required, Tooltip = "Prefab spawned at the socket" )
        AssetRef<PrefabAsset> _prefab{};
    };

    namespace
    {
        struct AnimationNotifyHandlersInternal
        {
            static constexpr uint32 kAllLayers = 0xFFFFFFFFu;

            // 처리기 인자 이름입니다. 처리기의 `kArrParam`(테이블이 받는 이름)과 읽는 쪽(`static const hashed_string`)이 같은 상수를 쓴다.
            static constexpr const utf8* kParamSound       = "sound";
            static constexpr const utf8* kParamSocket      = "socket";
            static constexpr const utf8* kParamPrefab      = "prefab";
            static constexpr const utf8* kParamOffset      = "offset";
            static constexpr const utf8* kParamAttach      = "attach";
            static constexpr const utf8* kParamDistance    = "distance";
            static constexpr const utf8* kParamSocketA     = "socketA";
            static constexpr const utf8* kParamSocketB     = "socketB";
            static constexpr const utf8* kParamSamples     = "samples";
            static constexpr const utf8* kParamRadius      = "radius";
            static constexpr const utf8* kParamDamage      = "damage";
            static constexpr const utf8* kParamImpulse     = "impulse";
            static constexpr const utf8* kParamFoliage     = "foliage";
            static constexpr const utf8* kParamAmplitude   = "amplitude";
            static constexpr const utf8* kParamDuration    = "duration";
            static constexpr const utf8* kParamFrequency   = "frequency";
            static constexpr const utf8* kParamEvent       = "event";
            static constexpr const utf8* kParamTarget      = "target";
            static constexpr const utf8* kParamTranslation = "translation";
            static constexpr const utf8* kParamRotation    = "rotation";
            static constexpr const utf8* kParamVertical    = "vertical";

            /** @brief 처리기가 한 일 하나를 컴포넌트에 적습니다. */
            static void record( AnimationNotifyContext& context, const hashed_string& detail, const float3& position, uint64 targetObjectID, AnimationNotifyPhase phase )
            {
                AnimationNotifyAction action;
                action._notify         = context._fired._name;
                action._handler        = context._entry._handlerName;
                action._detail         = detail;
                action._position       = position;
                action._targetObjectID = targetObjectID;
                action._phase          = phase;
                context._component.recordAction( action );
            }

            /**
             * @brief 알림을 받은 오브젝트가 사는 씬이 받은 소리 창구입니다. 없으면(전용 서버 — 오디오를 짓지 않는다) nullptr 입니다.
             * @details 처리기는 기본 레지스트리(프로세스 수명)에 한 번 등록되므로 창구를 들고 있지 않는다. 씬이 받은 엔진 범위에서 그때그때 찾는다.
             */
            static ISoundPlayer* findSoundPlayer( const AnimationNotifyContext& context )
            {
                GameObjectManager* pManager = context._owner.getMutableManager();
                return pManager != nullptr ? findSubsystemFrom<ISoundPlayer>( pManager->getSceneEngineSubsystems()._pEngineSubsystems ) : nullptr;
            }

            /** @class PlaySoundHandler @brief 소켓 위치에서 소리를 냅니다(현재 오디오는 위치를 받지 않으므로, 위치는 기록에만 남깁니다). */
            class PlaySoundHandler final : public IAnimationNotifyHandler
            {
            public:
                vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
                void                                             onNotify( AnimationNotifyContext& context ) const override
                {
                    static const hashed_string s_sound( kParamSound );
                    static const hashed_string s_socket( kParamSocket );
                    const string               sound    = context._entry.getTextParam( s_sound );
                    const float3               position = context._component.findSocketWorldPosition( context._entry.getNameParam( s_socket ) );
                    ISoundPlayer*              pSound   = findSoundPlayer( context );
                    if ( pSound != nullptr )
                        (void)pSound->play( AssetID{ sound }, hashed_string{} );
                    record( context, hashed_string( sound ), position, 0, AnimationNotifyPhase::Instant );
                }

            private:
                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamSound, AnimationNotifyParamKind::Text,  true},
                    {kParamSocket, AnimationNotifyParamKind::Name, false},
                };
            };

            /** @class SpawnPrefabHandler @brief 소켓 변환에 프리팹을 스폰합니다(이펙트, 탄피). `attach` 면 오브젝트에 붙입니다. */
            class SpawnPrefabHandler final : public IAnimationNotifyHandler
            {
            public:
                vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
                void                                             onNotify( AnimationNotifyContext& context ) const override
                {
                    static const hashed_string s_prefab( kParamPrefab );
                    static const hashed_string s_socket( kParamSocket );
                    static const hashed_string s_offset( kParamOffset );
                    static const hashed_string s_attach( kParamAttach );
                    // 프리팹 인자는 참조 글이다(GUID 참조 · 옮기는 동안의 경로 글) — 선언 구조체의 칸으로 받아 경로를 푼다(틀린 글 · 지운 에셋은 그 읽기가 오류를 남기고 비운다).
                    AnimationNotifySpawnPrefabParams params;
                    (void)params._prefab.assign( context._entry.getTextParam( s_prefab ) );
                    const AssetRef<PrefabAsset>& prefab = params._prefab;
                    float4x4                     world;
                    const hashed_string          socketName = context._entry.getNameParam( s_socket );
                    if ( context._component.findSocketWorldTransform( socketName, world ) == false ) // 오브젝트 루트 변환이 담긴다(선언 설명)
                        context._component.reportMissingSocket( socketName );
                    const float3       offset   = context._entry.getVectorParam( s_offset );
                    const float3       position = float3::transform( offset, world );
                    GameObjectManager* pManager = context._owner.getMutableManager();
                    GameObject*        pSpawned = pManager != nullptr ? PrefabCache::spawnInScene( *pManager, prefab.path(), SpawnLifetime::Persistent ) : nullptr;
                    SceneComponent*    pScene   = pSpawned != nullptr ? pSpawned->getPrimarySceneComponent() : nullptr;
                    if ( pScene != nullptr )
                    {
                        float4x4 spawnWorld = world;
                        spawnWorld.setTranslation( position );
                        pScene->setWorldTransform( spawnWorld );
                        SceneComponent* pOwnerRoot = context._owner.getPrimarySceneComponent();
                        if ( context._entry.getBoolParam( s_attach ) && pOwnerRoot != nullptr )
                            (void)pScene->attachToComponent( pOwnerRoot, AttachRule::KeepWorld ); // 붙일 수 없는 부모면 월드 위치에 따로 둔다.
                    }
                    record( context, prefab.key(), position, pSpawned != nullptr ? pSpawned->getObjectID() : 0, AnimationNotifyPhase::Instant );
                }

            private:
                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    {kParamPrefab,   AnimationNotifyParamKind::Text,  true},
                    {kParamSocket,   AnimationNotifyParamKind::Name, false},
                    {kParamOffset, AnimationNotifyParamKind::Vector, false},
                    {kParamAttach,   AnimationNotifyParamKind::Bool, false},
                };
            };

            /**
             * @class FootstepHandler
             * @brief 발 소켓 아래를 공통 표면 질의(`SurfaceSample` — 종류 · 땅의 젖음)로 읽어 씬의 발걸음 반응(`SurfaceFootprintSubsystem`)에 알립니다.
             * @details 소리 · 튀는 효과 · 발자국 · 젖은 자국은 모두 밟은 표면의 반응 표의 발걸음 줄이다(`SurfaceKindDef::_listReaction`). 알림은 발 소켓과 광선 길이만 적는다.
             *          효과는 고른 반응의 `_effect` 를 씬의 효과 풀(`VFXEffectPoolSubsystem`)로 발 자리에서 튼다.
             *          높이장 · 충돌은 고치지 않습니다.
             */
            class FootstepHandler final : public IAnimationNotifyHandler
            {
            public:
                vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
                void                                             onNotify( AnimationNotifyContext& context ) const override
                {
                    static const hashed_string s_socket( kParamSocket );
                    static const hashed_string s_distance( kParamDistance );
                    const float3               foot     = context._component.findSocketWorldPosition( context._entry.getNameParam( s_socket ) );
                    const float32              distance = MathUtil::max( context._entry.getFloatParam( s_distance ), 0.01f );
                    // 발 위 반 거리에서 아래로 쏜다. 발이 바닥에 조금 묻혀 있어도 바닥을 맞힌다.
                    const float3                             from     = foot + float3{ 0.0f, distance * 0.5f, 0.0f };
                    const float3                             to       = foot - float3{ 0.0f, distance, 0.0f };
                    GameObjectManager*                       pManager = context._owner.getMutableManager();
                    const shared_ptr<const SurfaceKindTable> pTable   = pManager != nullptr ? SurfaceKindTable::findDefault() : nullptr;
                    CharacterRayHit                          hit;
                    SurfaceSample                            sample;
                    const bool                               bSampled = pTable != nullptr && context._component.castFromTo( from, to, 0.0f, kAllLayers, hit ) && SurfaceSample::resolveHit( *pManager, pTable, hit, sample );
                    if ( bSampled == false )
                    {
                        record( context, hashed_string{}, foot, 0, AnimationNotifyPhase::Instant );
                        return;
                    }
                    // 발자국 방향은 몸의 앞(루트의 +Z)이다 — 발 뼈의 축은 리그마다 다르다.
                    float4x4 root;
                    (void)context._component.findSocketWorldTransform( hashed_string{}, root ); // 빈 이름은 루트 변환을 담고 false 다(선언 설명)
                    const SurfaceReactionDef* pStep = pManager->getSubsystem<SurfaceFootprintSubsystem>().addFootstep( sample, OrientationUtil::computeYawFromWorld( root ), context._owner.getObjectID() );
                    // 튀는 효과는 이 층(표면과 VFX 를 함께 본다)이 튼다 — 표면 층은 VFX 를 include 하지 않는다. 효과마다 동시에 트는 수는 표의 데이터다.
                    if ( pStep != nullptr && pStep->_effect.isSet() )
                        (void)pManager->getSubsystem<VFXEffectPoolSubsystem>().play( hashed_string( pStep->_effect.get() ), sample._point, pTable->_stepEffectPoolSize );
                    record( context, sample._pKind->_name, sample._point, sample._objectID, AnimationNotifyPhase::Instant );
                }

            private:
                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamSocket, AnimationNotifyParamKind::Name, true },
                    { kParamDistance, AnimationNotifyParamKind::Float, false, 0.5f },
                };
            };

            /**
             * @class HitWindowHandler
             * @brief 구간 동안 두 소켓 사이 칼날을 프레임마다 쓸어서 맞힙니다. 판정은 `MeleeHit::sweep` 한 길이고, 이 처리기는 소켓에서 칼날을 만들고
             *        맞음을 기록에 남기기만 합니다. 한 구간에 오브젝트 하나는 한 번만 맞고, 클라이언트는 맞음을 기록만 하고 전달하지 않습니다(서버 권위).
             *        `foliage`(m)가 0 보다 크면 칼날이 지난 벨 수 있는 풀(`FoliageComponent::cut`)도 벤다.
             */
            class HitWindowHandler final : public IAnimationNotifyHandler
            {
            public:
                vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
                bool                                             supportsState() const override { return true; }
                bool                                             usesBonesForHitDetection() const override { return true; }
                void                                             onNotify( AnimationNotifyContext& context ) const override
                {
                    // 길이 없는 판정이면 현재 칼날 하나만 측정한다(지난 칼날이 없다).
                    AnimationNotifyStateData data{};
                    vector<float3>           listCurrent;
                    collectBlade( context, listCurrent );
                    sweep( context, data, listCurrent );
                }
                void onNotifyBegin( AnimationNotifyContext& context ) const override
                {
                    if ( context._pState == nullptr )
                        return;
                    context._pState->_listHitTarget.clear();
                    collectBlade( context, context._pState->_listPreviousPoint );
                }
                void onNotifyTick( AnimationNotifyContext& context ) const override { trace( context ); }
                void onNotifyEnd( AnimationNotifyContext& context ) const override { trace( context ); }

            private:
                /** @brief 칼날 위 표본점(소켓 A → B, 양 끝 포함)입니다. 소켓이 없으면 오류를 남기고 비웁니다(루트를 칼날로 쓰지 않는다 — 발밑만 쓸어 아무도 맞지 않는 채 조용했다). */
                static void collectBlade( const AnimationNotifyContext& context, vector<float3>& outListPoint )
                {
                    static const hashed_string s_socketA( kParamSocketA );
                    static const hashed_string s_socketB( kParamSocketB );
                    static const hashed_string s_samples( kParamSamples );
                    outListPoint.clear();
                    const hashed_string socketA = context._entry.getNameParam( s_socketA );
                    const hashed_string socketB = context._entry.getNameParam( s_socketB );
                    float4x4            worldA;
                    float4x4            worldB;
                    const bool          bFoundA = context._component.findSocketWorldTransform( socketA, worldA );
                    const bool          bFoundB = context._component.findSocketWorldTransform( socketB, worldB );
                    if ( bFoundA == false || bFoundB == false )
                    {
                        context._component.reportMissingSocket( bFoundA ? socketB : socketA );
                        return;
                    }
                    const uint32 sampleCount = static_cast<uint32>( MathUtil::clamp( context._entry.getFloatParam( s_samples ), 2.0f, 16.0f ) );
                    MeleeHit::makeBlade( worldA.getTranslation(), worldB.getTranslation(), sampleCount, outListPoint );
                }

                /** @brief 지난 위치에서 현재 위치까지 쓸고, 현재 위치를 다음 기준으로 넘깁니다. */
                static void trace( AnimationNotifyContext& context )
                {
                    if ( context._pState == nullptr )
                        return;
                    vector<float3> listCurrent;
                    collectBlade( context, listCurrent );
                    sweep( context, *context._pState, listCurrent );
                    context._pState->_listPreviousPoint = std::move( listCurrent );
                }

                static void sweep( AnimationNotifyContext& context, AnimationNotifyStateData& state, const vector<float3>& listCurrent )
                {
                    static const hashed_string s_radius( kParamRadius );
                    static const hashed_string s_damage( kParamDamage );
                    static const hashed_string s_impulse( kParamImpulse );
                    static const hashed_string s_foliage( kParamFoliage );
                    MeleeHitParams             params;
                    params._kind      = context._fired._name;
                    params._radius    = MathUtil::max( context._entry.getFloatParam( s_radius ), 0.0f );
                    params._damage    = context._entry.getFloatParam( s_damage );
                    params._impulse   = context._entry.getFloatParam( s_impulse );
                    params._layerMask = kAllLayers;
                    params._bIs2D     = context._component.is2D();
                    vector<MeleeHit> listHit;
                    (void)MeleeHit::sweep( context._owner, state._listPreviousPoint, listCurrent, params, MeleeHit::getProcessAuthority(),
                                           state._listHitTarget, listHit );
                    // 칼날이 지난 풀을 벤다 — 보이는 효과라 권위와 상관없이 각자의 씬에서 벤다.
                    const float32            foliageRadius = context._entry.getFloatParam( s_foliage );
                    GameObjectManager* const pManager      = context._owner.getMutableManager();
                    for ( size_t pointIndex = 0; foliageRadius > 0.0f && pManager != nullptr && pointIndex < listCurrent.size(); ++pointIndex )
                    {
                        (void)FoliageComponent::cutAll( *pManager, listCurrent[pointIndex], foliageRadius );
                    }
                    for ( const MeleeHit& melee : listHit )
                    {
                        record( context, melee._hit._zone, melee._hit._point, melee._target.objectID(), context._fired._phase );
                    }
                }

                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamSocketA, AnimationNotifyParamKind::Name, true },
                    { kParamSocketB, AnimationNotifyParamKind::Name, true },
                    { kParamRadius, AnimationNotifyParamKind::Float, false },
                    { kParamDamage, AnimationNotifyParamKind::Float, false, 1.0f },
                    { kParamImpulse, AnimationNotifyParamKind::Float, false },
                    { kParamSamples, AnimationNotifyParamKind::Float, false, 3.0f },
                    { kParamFoliage, AnimationNotifyParamKind::Float, false },
                };
            };

            /** @class CameraShakeHandler @brief 카메라 충격을 요청합니다(같은 씬의 `CameraRegistry::getShakeChannel` 을 듣는 카메라가 받는다). */
            class CameraShakeHandler final : public IAnimationNotifyHandler
            {
            public:
                vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
                void                                             onNotify( AnimationNotifyContext& context ) const override
                {
                    static const hashed_string s_amplitude( kParamAmplitude );
                    static const hashed_string s_duration( kParamDuration );
                    static const hashed_string s_frequency( kParamFrequency );
                    static const hashed_string s_radius( kParamRadius );
                    static const hashed_string s_socket( kParamSocket );
                    CameraShakeRequest         request;
                    request._origin         = context._component.findSocketWorldPosition( context._entry.getNameParam( s_socket ) );
                    request._sourceObjectID = context._owner.getObjectID();
                    request._amplitude      = context._entry.getFloatParam( s_amplitude );
                    request._duration       = Duration::fromSeconds( context._entry.getFloatParam( s_duration ) );
                    request._frequency      = context._entry.getFloatParam( s_frequency );
                    request._falloffRadius  = context._entry.getFloatParam( s_radius );
                    // 같은 씬의 카메라만 받는다. 매니저가 없는 오브젝트(씬 밖)는 들을 카메라도 없다.
                    GameObjectManager* pManager = context._owner.getMutableManager();
                    if ( pManager != nullptr )
                        pManager->getCameraRegistry().getShakeChannel().broadcast( request );
                    record( context, hashed_string{}, request._origin, 0, AnimationNotifyPhase::Instant );
                }

            private:
                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamAmplitude, AnimationNotifyParamKind::Float, false, 0.1f },
                    { kParamDuration, AnimationNotifyParamKind::Float, false, 0.3f },
                    { kParamFrequency, AnimationNotifyParamKind::Float, false, 30.0f },
                    { kParamRadius, AnimationNotifyParamKind::Float, false },
                    { kParamSocket, AnimationNotifyParamKind::Name, false },
                };
            };

            /** @class AbilityEventHandler @brief 같은 오브젝트의 알림 사건(`GameObjectEvents::_animationNotify`)을 냅니다(구간이면 시작과 끝). */
            class AbilityEventHandler final : public IAnimationNotifyHandler
            {
            public:
                vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
                bool                                             supportsState() const override { return true; }
                void                                             onNotify( AnimationNotifyContext& context ) const override { deliver( context, AnimationNotifyPhase::Instant ); }
                void                                             onNotifyBegin( AnimationNotifyContext& context ) const override { deliver( context, AnimationNotifyPhase::Begin ); }
                void                                             onNotifyEnd( AnimationNotifyContext& context ) const override { deliver( context, AnimationNotifyPhase::End ); }

            private:
                static void deliver( AnimationNotifyContext& context, AnimationNotifyPhase phase )
                {
                    static const hashed_string s_event( kParamEvent );
                    AnimationNotifyInfo        info;
                    info._notify = context._fired._name;
                    info._event  = context._entry.getNameParam( s_event );
                    info._weight = context._fired._weight;
                    info._phase  = phase;
                    record( context, info._event, context._component.findSocketWorldPosition( hashed_string{} ), context._owner.getObjectID(), phase );
                    GameObjectEvents::broadcast( context._owner, &GameObjectEvents::_animationNotify, info );
                }

                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamEvent, AnimationNotifyParamKind::Name, true },
                };
            };

            /**
             * @class MotionWarpHandler
             * @brief 구간 동안 같은 오브젝트의 `MotionWarpingComponent` 에 워프 창을 엽니다. 창 끝(구간 끝)에서 이름 붙은 목표에 닿도록 루트 모션을 휩니다.
             */
            class MotionWarpHandler final : public IAnimationNotifyHandler
            {
            public:
                vector_reference<const AnimationNotifyParamDesc> getParams() const override { return vector_reference<const AnimationNotifyParamDesc>{ kArrParam }; }
                bool                                             supportsState() const override { return true; }
                void                                             onNotifyBegin( AnimationNotifyContext& context ) const override
                {
                    static const hashed_string s_target( kParamTarget );
                    static const hashed_string s_translation( kParamTranslation );
                    static const hashed_string s_rotation( kParamRotation );
                    static const hashed_string s_vertical( kParamVertical );
                    MotionWarpingComponent*    pWarping = context._owner.getComponent<MotionWarpingComponent>();
                    if ( pWarping == nullptr || context._fired._pSource == nullptr )
                        return;
                    MotionWarpWindow window;
                    window._target       = context._entry.getNameParam( s_target );
                    window._pClip        = context._fired._pSource;
                    window._endTime      = MathUtil::min( context._fired._time + context._fired._duration.toSecondsFloat32(), context._fired._pSource->getPlayLength() );
                    window._bTranslation = context._entry.getBoolParam( s_translation );
                    window._bRotation    = context._entry.getBoolParam( s_rotation );
                    window._bVertical    = context._entry.getBoolParam( s_vertical );
                    if ( pWarping->beginWindow( window ) == false )
                        return; // 바로 재생하는 클립이 아니다 — `beginWindow` 가 오류를 남겼다
                    record( context, window._target, context._component.findSocketWorldPosition( hashed_string{} ), 0, AnimationNotifyPhase::Begin );
                }
                void onNotifyEnd( AnimationNotifyContext& context ) const override
                {
                    static const hashed_string s_target( kParamTarget );
                    MotionWarpingComponent*    pWarping = context._owner.getComponent<MotionWarpingComponent>();
                    if ( pWarping != nullptr )
                        pWarping->endWindow( context._entry.getNameParam( s_target ), context._fired._pSource );
                }

            private:
                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamTarget, AnimationNotifyParamKind::Name, true },
                    { kParamTranslation, AnimationNotifyParamKind::Bool, false, 0.0f, true },
                    { kParamRotation, AnimationNotifyParamKind::Bool, false, 0.0f, true },
                    { kParamVertical, AnimationNotifyParamKind::Bool, false },
                };
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool AnimationNotifyHandlerRegistrySubsystem::registerBuiltInHandlers( AnimationNotifyHandlerRegistrySubsystem& registry )
    {
        return registry.registerHandler( hashed_string( "PlaySound" ), make_unique<AnimationNotifyHandlersInternal::PlaySoundHandler>() ) &&
               registry.registerHandler( hashed_string( "SpawnPrefab" ), make_unique<AnimationNotifyHandlersInternal::SpawnPrefabHandler>() ) &&
               registry.registerHandler( hashed_string( "Footstep" ), make_unique<AnimationNotifyHandlersInternal::FootstepHandler>() ) &&
               registry.registerHandler( hashed_string( "HitWindow" ), make_unique<AnimationNotifyHandlersInternal::HitWindowHandler>() ) &&
               registry.registerHandler( hashed_string( "CameraShake" ), make_unique<AnimationNotifyHandlersInternal::CameraShakeHandler>() ) &&
               registry.registerHandler( hashed_string( "AbilityEvent" ), make_unique<AnimationNotifyHandlersInternal::AbilityEventHandler>() ) &&
               registry.registerHandler( hashed_string( "MotionWarp" ), make_unique<AnimationNotifyHandlersInternal::MotionWarpHandler>() );
    }
} // namespace sw

#include "AnimationNotifyHandlerRegistrySubsystemBuiltIn.cpp.gen.inl"
