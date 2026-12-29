#include "pch.h"

#include "Engine/Animation/Notify/AnimationNotifyCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Animation/Component/MotionWarpingComponent.h"
#include "Engine/Animation/Core/IAnimationPlayable.h"
#include "Engine/Animation/Notify/AnimationNotifyComponent.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/Rendering/VFX/VFXEffectPoolSubsystem.h"
#include "Engine/World/Character/CharacterDataReader.h"
#include "Engine/World/Character/Hit/MeleeHit.h"
#include "Engine/World/Character/Trail/WeaponTrailComponent.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Environment/Surface/SurfaceFootprintSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 처리기가 받는 인자 하나의 선언입니다. 선택 인자의 "적지 않음" 값도 여기 한 곳에 둡니다.
     * @details 테이블을 읽을 때 적지 않은 선택 인자는 이 선언의 값으로 채운다 — 그래서 처리기는 인자를 읽을 때 대신할 값을 넘기지 않는다.
     *          이름 · 글 · 벡터의 "적지 않음" 은 빈 이름 · 빈 글 · 영벡터다.
     */
    struct AnimationNotifyParamDesc
    {
        const utf8*              _pName{ nullptr };
        AnimationNotifyParamType _type{ AnimationNotifyParamType::Name };
        bool                     _bRequired{ false };
        float32                  _absentNumber{ 0.0f }; ///< 적지 않은 선택 실수 인자의 값
        bool                     _bAbsentBool{ false }; ///< 적지 않은 선택 참거짓 인자의 값
    };

    /** @brief `SpawnPrefab` 처리기의 에셋 인자입니다. */
    REFLECT()
    struct AnimationNotifySpawnPrefabParams
    {
        REFLECT_BODY();

        /** @brief 소켓 자리에 스폰할 프리팹입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`). */
        PROPERTY( Required, Tooltip = "Prefab spawned at the socket" )
        AssetRef<PrefabAsset> _prefab{};
    };

    /** @brief 알림 항목 원소의 공통 칸입니다. 나머지 속성은 처리기가 선언한 인자(`getParams`)라 처리기마다 달라 열린 이름 목록이 받습니다. */
    REFLECT()
    struct AnimationNotifyEntryHead
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "name" )
        hashed_string _notify{};
        PROPERTY( Required, Name = "handler" )
        hashed_string _handlerName{};
        PROPERTY()
        ExtraAttributeList<NamedText> _listArgument{};
    };

    namespace
    {
        struct AnimationNotifyCatalogInternal
        {
            static constexpr float32 kMinFootstepProbeDistance = 0.01f;
            static constexpr float32 kMaxBladeSampleCount      = 16.0f;

            /** @brief 공유 캐시의 로더 — 엔진 기본 처리기 레지스트리로 읽습니다. */
            [[nodiscard]] static bool loadNotifyTable( const AssetID& assetID, AnimationNotifyCatalog& outTable ) { return outTable.loadFromAsset( assetID, sw::engine::EngineScopeUtil::getSubsystem<AnimationNotifyHandlerRegistrySubsystem>() ); }

            /** @brief 처리기 인자 선언에서 이름의 것을 찾습니다. */
            static const AnimationNotifyParamDesc* findParamDef( vector_reference<const AnimationNotifyParamDesc> listDef, const utf8* pName )
            {
                for ( const AnimationNotifyParamDesc& def : listDef )
                {
                    if ( StringUtil::equals( def._pName, pName ) )
                        return &def;
                }
                return nullptr;
            }

            /** @brief 적지 않은 선택 인자 하나를 선언의 "적지 않음" 값으로 만듭니다. */
            static AnimationNotifyParam makeAbsentParam( const AnimationNotifyParamDesc& def )
            {
                AnimationNotifyParam param;
                param._name   = hashed_string( def._pName );
                param._type   = def._type;
                param._number = def._absentNumber;
                param._bValue = def._bAbsentBool;
                return param;
            }

            /** @brief 열린 이름 목록에서 이름 @p pName 의 인자를 찾습니다. 없으면 nullptr 입니다. */
            static const NamedText* findArgument( const vector<NamedText>& listArgument, const utf8* pName )
            {
                return VectorUtil::findIf( listArgument, [pName]( const NamedText& argument )
                { return StringUtil::equals( argument._name, pName ); } );
            }

            /** @brief 인자 글 @p text 를 선언된 종류로 읽습니다(칸 읽기와 같은 글 코덱). 값이 틀리면 리더에 오류가 쌓이고 로드가 실패합니다. */
            static AnimationNotifyParam readParam( const XMLNode& node, const AnimationNotifyParamDesc& def, string_view text, CharacterDataReader& reader )
            {
                AnimationNotifyParam param;
                param._name = hashed_string( def._pName );
                param._type = def._type;
                bool bRead  = false;
                switch ( def._type )
                {
                    case AnimationNotifyParamType::Name:
                    {
                        bRead = XMLFields::readValueText( text, param._nameValue );
                        break;
                    }
                    case AnimationNotifyParamType::Text:
                    {
                        param._text = string( text );
                        bRead       = true;
                        if ( param._text.empty() )
                            reader.addError( "Character.NotifyValueEmpty", node, "has an empty '%#'", def._pName );
                        break;
                    }
                    case AnimationNotifyParamType::Float:
                    {
                        bRead = XMLFields::readValueText( text, param._number );
                        break;
                    }
                    case AnimationNotifyParamType::Vector:
                    {
                        bRead = XMLFields::readValueText( text, param._vector );
                        break;
                    }
                    case AnimationNotifyParamType::Bool:
                    {
                        bRead = XMLFields::readValueText( text, param._bValue );
                        break;
                    }
                }
                if ( bRead == false )
                    reader.addError( "Character.NotifyValueUnreadable", node, "has an unreadable '%#'", def._pName );
                return param;
            }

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
            static constexpr const utf8* kParamTrailStart  = "trailStart";
            static constexpr const utf8* kParamTrailEnd    = "trailEnd";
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
                return pManager != nullptr ? ISubsystemLocator::findSubsystemFrom<ISoundPlayer>( pManager->getSceneEngineSubsystems()._pEngineSubsystems ) : nullptr;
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
                        (void)pSound->play( AssetID{ sound }, hashed_string{}, &context._owner );
                    record( context, hashed_string( sound ), position, 0, AnimationNotifyPhase::Instant );
                }

            private:
                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamSound, AnimationNotifyParamType::Text,  true},
                    {kParamSocket, AnimationNotifyParamType::Name, false},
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
                    if ( context._component.tryGetSocketWorldTransform( socketName, world ) == false ) // 오브젝트 루트 변환이 담긴다(선언 설명)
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
                    record( context, prefab.getKey(), position, pSpawned != nullptr ? pSpawned->getObjectID() : 0, AnimationNotifyPhase::Instant );
                }

            private:
                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    {kParamPrefab,   AnimationNotifyParamType::Text,  true},
                    {kParamSocket,   AnimationNotifyParamType::Name, false},
                    {kParamOffset, AnimationNotifyParamType::Vector, false},
                    {kParamAttach,   AnimationNotifyParamType::Bool, false},
                };
            };

            /**
             * @class FootstepHandler
             * @brief 발 소켓 아래를 공통 표면 질의(`SurfaceSample` — 종류 · 땅의 젖음)로 읽어 씬의 발걸음 반응(`SurfaceFootprintSubsystem`)에 알립니다.
             * @details 소리 · 튀는 효과 · 발자국 · 젖은 자국은 모두 밟은 표면의 반응 표의 발걸음 줄이다(`SurfaceTypeDef::_listReaction`). 알림은 발 소켓과 광선 길이만 적는다.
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
                    const float32              distance = MathUtil::max( context._entry.getFloatParam( s_distance ), kMinFootstepProbeDistance );
                    // 발 위 반 거리에서 아래로 쏜다. 발이 바닥에 조금 묻혀 있어도 바닥을 맞힌다.
                    const float3                             from     = foot + float3{ 0.0f, distance * 0.5f, 0.0f };
                    const float3                             to       = foot - float3{ 0.0f, distance, 0.0f };
                    GameObjectManager*                       pManager = context._owner.getMutableManager();
                    const SharedAssetRef<SurfaceTypeCatalog> pTable   = pManager != nullptr ? SurfaceTypeCatalog::findDefault() : SharedAssetRef<SurfaceTypeCatalog>{}; // 표본 · 반응이 표 안을 가리키므로 끝까지 쥔다
                    SurfaceSample                            sample;
                    const bool                               bSampled = pTable != nullptr && SurfaceSample::trySampleBelow( *pManager, *pTable, from, to, context._owner.getObjectID(), context._component.is2D(), sample );
                    if ( bSampled == false )
                    {
                        record( context, hashed_string{}, foot, 0, AnimationNotifyPhase::Instant );
                        return;
                    }
                    // 발자국 방향은 몸의 앞(루트의 +Z)이다 — 발 뼈의 축은 리그마다 다르다.
                    float4x4 root;
                    (void)context._component.tryGetSocketWorldTransform( hashed_string{}, root ); // 빈 이름은 루트 변환을 담고 false 다(선언 설명)
                    const SurfaceReactionDef& step = pManager->getSubsystem<SurfaceFootprintSubsystem>().addFootstep( sample, *pTable, OrientationUtil::computeYawFromWorld( root ), context._owner.getObjectID() );
                    // 튀는 효과는 이 층(표면과 VFX 를 함께 본다)이 튼다 — 표면 층은 VFX 를 include 하지 않는다. 효과마다 동시에 트는 수는 표의 데이터다.
                    if ( step._effect.isSet() )
                        (void)pManager->getSubsystem<VFXEffectPoolSubsystem>().play( hashed_string( step._effect.get() ), sample._point, pTable->_stepEffectPoolSize, context._owner.getTimeClock() );
                    record( context, sample._pType->_name, sample._point, sample._objectID, AnimationNotifyPhase::Instant );
                }

            private:
                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamSocket, AnimationNotifyParamType::Name, true },
                    { kParamDistance, AnimationNotifyParamType::Float, false, 0.5f },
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
                bool                                             needsBonesWhenNotRendered() const override { return true; }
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
                    drawTrail( context, context._pState->_listPreviousPoint );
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
                    const bool          bFoundA = context._component.tryGetSocketWorldTransform( socketA, worldA );
                    const bool          bFoundB = context._component.tryGetSocketWorldTransform( socketB, worldB );
                    if ( bFoundA == false || bFoundB == false )
                    {
                        context._component.reportMissingSocket( bFoundA ? socketB : socketA );
                        return;
                    }
                    const uint32 sampleCount = static_cast<uint32>( MathUtil::clamp( context._entry.getFloatParam( s_samples ), 2.0f, kMaxBladeSampleCount ) );
                    MeleeHit::makeBlade( worldA.getTranslation(), worldB.getTranslation(), sampleCount, outListPoint );
                }

                /** @brief 칼 궤적(`WeaponTrailComponent`)이 있는 오브젝트면 판정에 쓰는 칼날을 그대로 넘깁니다. */
                static void drawTrail( AnimationNotifyContext& context, const vector<float3>& listBlade )
                {
                    WeaponTrailComponent* const pTrail = context._owner.getComponent<WeaponTrailComponent>();
                    if ( pTrail == nullptr || listBlade.empty() )
                        return;
                    // 무기의 TrailStart · TrailEnd 소켓을 알림이 적으면 띠는 그 둘 사이를 쓸고, 적지 않으면 판정 칼날 그대로다
                    static const hashed_string s_trailStart( kParamTrailStart );
                    static const hashed_string s_trailEnd( kParamTrailEnd );
                    const hashed_string        startSocket = context._entry.getNameParam( s_trailStart );
                    const hashed_string        endSocket   = context._entry.getNameParam( s_trailEnd );
                    if ( startSocket.empty() && endSocket.empty() )
                    {
                        pTrail->addSample( listBlade.front(), listBlade.back() );
                        return;
                    }
                    float4x4   worldStart;
                    float4x4   worldEnd;
                    const bool bFoundStart = context._component.tryGetSocketWorldTransform( startSocket, worldStart );
                    const bool bFoundEnd   = context._component.tryGetSocketWorldTransform( endSocket, worldEnd );
                    if ( bFoundStart && bFoundEnd )
                        pTrail->addSample( worldStart.getTranslation(), worldEnd.getTranslation() );
                    else
                        context._component.reportMissingSocket( bFoundStart ? endSocket : startSocket );
                }

                /** @brief 지난 위치에서 현재 위치까지 쓸고, 현재 위치를 다음 기준으로 넘깁니다. */
                static void trace( AnimationNotifyContext& context )
                {
                    if ( context._pState == nullptr )
                        return;
                    vector<float3> listCurrent;
                    collectBlade( context, listCurrent );
                    drawTrail( context, listCurrent );
                    sweep( context, *context._pState, listCurrent );
                    context._pState->_listPreviousPoint = std::move( listCurrent );
                }

                static void sweep( AnimationNotifyContext& context, AnimationNotifyStateData& state, const vector<float3>& listCurrent )
                {
                    static const hashed_string s_radius( kParamRadius );
                    static const hashed_string s_damage( kParamDamage );
                    static const hashed_string s_impulse( kParamImpulse );
                    static const hashed_string s_foliage( kParamFoliage );
                    MeleeHitParams             params{ PhysicsLayerMask::makeAll() }; // 칼날은 몸 · 래그돌 · 부술 것을 가리지 않고 맞힌다
                    params._type    = context._fired._name;
                    params._radius  = MathUtil::max( context._entry.getFloatParam( s_radius ), 0.0f );
                    params._damage  = context._entry.getFloatParam( s_damage );
                    params._impulse = context._entry.getFloatParam( s_impulse );
                    params._bIs2D   = context._component.is2D();
                    (void)MeleeHit::sweep( context._owner, state._listPreviousPoint, listCurrent, params, MeleeHit::getProcessAuthority(),
                                           state._listHitTarget, state._sweepScratch );
                    // 칼날이 지난 풀을 벤다 — 보이는 효과라 권위와 상관없이 각자의 씬에서 벤다.
                    const float32            foliageRadius = context._entry.getFloatParam( s_foliage );
                    GameObjectManager* const pManager      = context._owner.getMutableManager();
                    for ( size_t pointIndex = 0; foliageRadius > 0.0f && pManager != nullptr && pointIndex < listCurrent.size(); ++pointIndex )
                    {
                        (void)FoliageComponent::cutAll( *pManager, listCurrent[pointIndex], foliageRadius );
                    }
                    for ( const MeleeHit& melee : state._sweepScratch._listHit )
                    {
                        record( context, melee._hit._zone, melee._hit._point, melee._target.objectID(), context._fired._phase );
                    }
                }

                static constexpr AnimationNotifyParamDesc kArrParam[] = {
                    { kParamSocketA, AnimationNotifyParamType::Name, true },
                    { kParamSocketB, AnimationNotifyParamType::Name, true },
                    { kParamRadius, AnimationNotifyParamType::Float, false },
                    { kParamDamage, AnimationNotifyParamType::Float, false, 1.0f },
                    { kParamImpulse, AnimationNotifyParamType::Float, false },
                    { kParamSamples, AnimationNotifyParamType::Float, false, 3.0f },
                    { kParamFoliage, AnimationNotifyParamType::Float, false },
                    { kParamTrailStart, AnimationNotifyParamType::Name, false },
                    { kParamTrailEnd, AnimationNotifyParamType::Name, false },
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
                    { kParamAmplitude, AnimationNotifyParamType::Float, false, 0.1f },
                    { kParamDuration, AnimationNotifyParamType::Float, false, 0.3f },
                    { kParamFrequency, AnimationNotifyParamType::Float, false, 30.0f },
                    { kParamRadius, AnimationNotifyParamType::Float, false },
                    { kParamSocket, AnimationNotifyParamType::Name, false },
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
                    { kParamEvent, AnimationNotifyParamType::Name, true },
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
                    { kParamTarget, AnimationNotifyParamType::Name, true },
                    { kParamTranslation, AnimationNotifyParamType::Bool, false, 0.0f, true },
                    { kParamRotation, AnimationNotifyParamType::Bool, false, 0.0f, true },
                    { kParamVertical, AnimationNotifyParamType::Bool, false },
                };
            };
        };
    } // namespace

    const AnimationNotifyParam* AnimationNotifyDef::findParam( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AnimationNotifyParam::_name>( _listParam, name );
    }

    const AnimationNotifyParam* AnimationNotifyDef::findDeclaredParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findParam( name );
        SW_LOG_ASSERT( pParam != nullptr, "Handler '%#' asked for argument '%#' it does not declare", _handlerName.c_str(), name.c_str() );
        return pParam;
    }

    hashed_string AnimationNotifyDef::getNameParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr ? pParam->_nameValue : hashed_string{};
    }

    string AnimationNotifyDef::getTextParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr ? pParam->_text : string{};
    }

    float32 AnimationNotifyDef::getFloatParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr ? pParam->_number : 0.0f;
    }

    float3 AnimationNotifyDef::getVectorParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr ? pParam->_vector : float3{};
    }

    bool AnimationNotifyDef::getBoolParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr && pParam->_bValue;
    }

    bool AnimationNotifyCatalog::loadFromDetachedText( string_view xmlText, string_view sourceName, const AnimationNotifyHandlerRegistrySubsystem& registry )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( xmlText, sourceName ), "AnimationNotifies", *this, &AnimationNotifyCatalog::readRoot, registry );
    }

    bool AnimationNotifyCatalog::loadFromAsset( const AssetID& assetID, const AnimationNotifyHandlerRegistrySubsystem& registry )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromAsset( assetID ), "AnimationNotifies", *this, &AnimationNotifyCatalog::readRoot, registry );
    }

    const AnimationNotifyDef* AnimationNotifyCatalog::findEntry( const hashed_string& notify ) const
    {
        return VectorUtil::findBy<&AnimationNotifyDef::_notify>( _listEntry, notify );
    }

    void AnimationNotifyCatalog::readRoot( const XMLNode& root, const AnimationNotifyHandlerRegistrySubsystem& registry, CharacterDataReader& reader )
    {
        reader.reportUnexpectedAttributes( root );
        for ( const XMLNode child : root.children() )
        {
            if ( child.isNamed( "Notify" ) )
                readEntry( child, registry, reader );
            else if ( child.isNamed( "FootContact" ) )
                readFootContact( child, reader );
            else
                reader.reportUnknownElement( child );
        }
        // 발 닿음은 테이블의 알림을 낸다 — 줄 순서와 상관없이 다 읽은 뒤에 이름을 맞춘다.
        for ( const AnimationFootContactDef& def : _listFootContact )
        {
            if ( findEntry( def._notify ) == nullptr )
                reader.addError( "Character.FootContactNotifyMissing", "FootContact names notify '%#' that has no <Notify> entry", def._notify.c_str() );
        }
    }

    bool AnimationNotifyCatalog::isFootContactNotify( const hashed_string& notify ) const
    {
        return VectorUtil::containsBy<&AnimationFootContactDef::_notify>( _listFootContact, notify );
    }

    void AnimationNotifyCatalog::readFootContact( const XMLNode& node, CharacterDataReader& reader )
    {
        auto [def, bDefRead] = reader.readProperties<AnimationFootContactDef>( node );
        if ( bDefRead == false ) // 칸 · 양수 속도는 AnimationFootContactDef 의 PROPERTY 가 본다
            return;
        if ( def._releaseHeight <= def._contactHeight )
            reader.addError( "Character.FootContactHeightOrder", node, "needs 'release_height' above 'contact_height'" );
        if ( isFootContactNotify( def._notify ) )
        {
            reader.addError( "Character.FootContactRepeated", node, "repeats foot contact notify '%#'", def._notify.c_str() );
            return;
        }
        _listFootContact.push_back( def );
    }

    void AnimationNotifyCatalog::readEntry( const XMLNode& node, const AnimationNotifyHandlerRegistrySubsystem& registry, CharacterDataReader& reader )
    {
        // 머리 칸 밖의 속성은 열린 이름 목록이 받는다 — 아래에서 처리기 인자 선언과 대조한다
        const PropertyReadResult<AnimationNotifyEntryHead> head = XMLFields::readProperties<AnimationNotifyEntryHead>( node, reader.getIssues() );
        AnimationNotifyDef                                 entry;
        entry._notify      = head._value._notify;
        entry._handlerName = head._value._handlerName;
        if ( entry._notify.empty() || entry._handlerName.empty() )
            return;
        entry._pHandler = registry.findHandler( entry._handlerName );
        if ( entry._pHandler == nullptr )
        {
            reader.addError( "Character.NotifyHandlerUnknown", node, "names unknown handler '%#'", entry._handlerName.c_str() );
            return;
        }
        const vector_reference<const AnimationNotifyParamDesc> listDef = entry._pHandler->getParams();
        // 테이블 항목은 처리기가 선언한 인자만 쓸 수 있다. 모르는 필드는 오타이므로 오류다.
        for ( const NamedText& argument : head._value._listArgument )
        {
            if ( AnimationNotifyCatalogInternal::findParamDef( listDef, argument._name.c_str() ) == nullptr )
            {
                fixed_string<constant::buffer::kMax512> message;
                formatstring( message, "has unknown argument '%#' for handler '%#'", argument._name, entry._handlerName.c_str() );
                reader.addError( "Character.NotifyArgumentUnknown", node, message );
            }
        }
        // 선언한 인자는 모두 채운다 — 적지 않은 선택 인자는 선언의 "적지 않음" 값이고, 처리기는 대신할 값을 따로 들지 않는다.
        for ( const AnimationNotifyParamDesc& def : listDef )
        {
            const NamedText* const pArgument = AnimationNotifyCatalogInternal::findArgument( head._value._listArgument, def._pName );
            if ( pArgument != nullptr )
            {
                entry._listParam.push_back( AnimationNotifyCatalogInternal::readParam( node, def, pArgument->_value, reader ) );
            }
            else if ( def._bRequired )
            {
                fixed_string<constant::buffer::kMax512> message;
                formatstring( message, "needs argument '%#' for handler '%#'", def._pName, entry._handlerName.c_str() );
                reader.addError( "Character.NotifyArgumentMissing", node, message );
            }
            else
            {
                entry._listParam.push_back( AnimationNotifyCatalogInternal::makeAbsentParam( def ) );
            }
        }
        if ( findEntry( entry._notify ) != nullptr )
        {
            reader.addError( "Character.NotifyRepeated", node, "repeats notify '%#'", entry._notify.c_str() );
            return;
        }
        _listEntry.push_back( std::move( entry ) );
    }

    AnimationNotifyHandlerRegistrySubsystem::AnimationNotifyHandlerRegistrySubsystem()
        : _registry{ kSubsystemName, RegistrationOrder::Insertion, TextCase::IgnoreCase }
    {
        (void)AnimationNotifyHandlerRegistrySubsystem::registerBuiltInHandlers( *this ); // 빈 표의 내장 이름이다 — 겹치면 레지스트리가 오류로 알린다
    }

    AnimationNotifyHandlerRegistrySubsystem::~AnimationNotifyHandlerRegistrySubsystem() = default;

    SW_ENGINE_SUBSYSTEM_SLOT( AnimationNotifyHandlerRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( AnimationNotifyHandlerRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );

    bool AnimationNotifyHandlerRegistrySubsystem::registerHandler( const hashed_string& name, unique_ptr<IAnimationNotifyHandler> handler )
    {
        SW_ASSERT( handler != nullptr );
        return _registry.addOwnedLogged( std::move( handler ), "Animation notify handler", name.view() ) == RegistrationResult::Added;
    }

    const IAnimationNotifyHandler* AnimationNotifyHandlerRegistrySubsystem::findHandler( const hashed_string& name ) const
    {
        return _registry.findByName( name.view() );
    }

    SW_SHARED_ASSET_CACHE( AnimationNotifyCatalog, AnimationNotifyCatalog,
                           AnimationNotifyCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::with<AnimationNotifyCatalog, &AnimationNotifyCatalogInternal::loadNotifyTable>( MemoryTag::Animation ) ) );

    AnimationFootContactTracker::AnimationFootContactTracker()
        : _previousHeight{ 0.0f }
        , _bHasPrevious{ SW_FALSE }
        , _bPlanted{ SW_FALSE }
        , _bMissingBoneReported{ SW_FALSE }
    {
    }

    bool AnimationFootContactTracker::update( const AnimationFootContactDef& def, float32 footHeight, float32 deltaSeconds )
    {
        if ( deltaSeconds <= 0.0f )
            return false;
        if ( _bHasPrevious == SW_FALSE )
        {
            _previousHeight = footHeight;
            _bHasPrevious   = SW_TRUE;
            _bPlanted       = footHeight <= def._contactHeight ? SW_TRUE : SW_FALSE;
            return false;
        }
        const float32 verticalSpeed = MathUtil::abs( footHeight - _previousHeight ) / deltaSeconds;
        _previousHeight             = footHeight;
        if ( _bPlanted == SW_TRUE )
        {
            if ( footHeight > def._releaseHeight )
                _bPlanted = SW_FALSE;
            return false;
        }
        const bool bTouched = footHeight <= def._contactHeight && verticalSpeed <= def._maxVerticalSpeed;
        if ( bTouched )
            _bPlanted = SW_TRUE;
        return bTouched;
    }

    void AnimationFootContactTracker::reset()
    {
        _previousHeight = 0.0f;
        _bHasPrevious   = SW_FALSE;
        _bPlanted       = SW_FALSE;
    }

    bool AnimationNotifyHandlerRegistrySubsystem::registerBuiltInHandlers( AnimationNotifyHandlerRegistrySubsystem& registry )
    {
        return registry.registerHandler( hashed_string( "PlaySound" ), make_unique<AnimationNotifyCatalogInternal::PlaySoundHandler>() ) &&
               registry.registerHandler( hashed_string( "SpawnPrefab" ), make_unique<AnimationNotifyCatalogInternal::SpawnPrefabHandler>() ) &&
               registry.registerHandler( hashed_string( "Footstep" ), make_unique<AnimationNotifyCatalogInternal::FootstepHandler>() ) &&
               registry.registerHandler( hashed_string( "HitWindow" ), make_unique<AnimationNotifyCatalogInternal::HitWindowHandler>() ) &&
               registry.registerHandler( hashed_string( "CameraShake" ), make_unique<AnimationNotifyCatalogInternal::CameraShakeHandler>() ) &&
               registry.registerHandler( hashed_string( "AbilityEvent" ), make_unique<AnimationNotifyCatalogInternal::AbilityEventHandler>() ) &&
               registry.registerHandler( hashed_string( "MotionWarp" ), make_unique<AnimationNotifyCatalogInternal::MotionWarpHandler>() );
    }
} // namespace sw

#include "AnimationNotifyCatalog.cpp.gen.inl"
