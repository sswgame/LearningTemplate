#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Diagnostics/Telemetry/TelemetryEvent.h"
#include "Engine/Diagnostics/Telemetry/TelemetrySubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/MeleeHit.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Character/Socket/ResolvedSocketTable.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Physics/Field/WindComponent.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/Ballistics.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/Reaction/TagPostProcessComponent.h"
#include "Game/Samples/Hub/Shooter3D/AimAssistComponent.h"
#include "Game/Samples/Hub/Shooter3D/HitDecalComponent.h"
#include "Game/Samples/Hub/Shooter3D/KillcamComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterDeployComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterHUDViewModel.h"
#include "Game/Samples/Hub/Shooter3D/ShooterInvasionComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterViewComponent.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct ShooterPlayerComponentInternal
        {
            static constexpr uint32  kWeaponSeedSalt       = 0x51ed270bu; ///< 무기마다의 탄 퍼짐 난수 갈래를 가르는 값
            static constexpr float32 kMaxStepTime          = 0.1f;        ///< 긴 프레임을 자른다
            static constexpr float32 kFirstPersonFlashSize = 0.05f;
            static constexpr float32 kThirdPersonFlashSize = 0.12f;
            static constexpr float32 kCoverHitHeight       = 0.05f;
            static constexpr float32 kMeleeBladeStartRatio = 0.25f;

            /** @brief 맞힘 표시가 떠 있는 시간입니다. */
            static constexpr Duration kHitMarkerDuration = Duration::fromMilliseconds( 150 );

            /**
             * @brief 몸 리그가 체형의 다리 길이로 몸을 올린 높이(`rest_leg_lift` 를 내는 노드 — 발 디딤)입니다. 그 노드가 없는 리그면 0 입니다.
             * @details 쉬는 자세의 값이라 걷기 클립의 골반 출렁임이 섞이지 않는다 — 눈높이 · 조준 원점이 프레임마다 흔들리지 않는다.
             *          리그가 아직 서지 않았으면 모른다(빈 값). 되살린 직후 몸이 다시 서기 전에 0 으로 덮지 않게 한다.
             */
            static optional<float32> readBodyLegLift( const GameObject* pBody )
            {
                const PoseModifierComponent* pRig = pBody != nullptr ? pBody->getComponent<PoseModifierComponent>() : nullptr;
                if ( pRig == nullptr || pRig->isRigReady() == false )
                    return nullopt;
                const RigInstance&         instance = pRig->getRigInstance();
                static const hashed_string s_restLegLift( "rest_leg_lift" ); // 프레임마다 노드 수만큼 묻는다
                for ( uint32 nodeIndex = 0; nodeIndex < instance.getNodeCount(); ++nodeIndex )
                {
                    float32 lift = 0.0f;
                    if ( instance.getNode( nodeIndex ).tryGetOutputValue( s_restLegLift, lift ) )
                        return lift;
                }
                return 0.0f;
            }

            /** @brief 총구 섬광 구가 보이는 시간입니다. */
            static constexpr Duration kMuzzleFlashLifetimeSeconds = Duration::fromMilliseconds( 50 );

            // 폰 스키마의 버튼과 아날로그 이름이다(플레이어는 같은 이름의 입력 맵 액션을 쓰고, 자동 플레이 AI 는 그 이름을 누른다).
            static constexpr const utf8* kFireButton         = "Fire";
            static constexpr const utf8* kMeleeButton        = "Melee";
            static constexpr uint32      kMeleeBladeSamples  = 4;
            static constexpr const utf8* kReloadButton       = "Reload";
            static constexpr const utf8* kSwitchWeaponButton = "SwitchWeapon";
            static constexpr const utf8* kViewWeaponName     = "ViewWeapon";
            static constexpr const utf8* kAimButton          = "Aim";
            static constexpr const utf8* kAimSwitchButton    = "AimSwitch"; // 축: 음수는 왼쪽 대상, 양수는 오른쪽 대상
            static constexpr const utf8* kHoldBreathButton   = "HoldBreath";
            static constexpr const utf8* kCycleZeroButton    = "CycleZero";
            static constexpr const utf8* kFlashlightButton   = "Flashlight";
            static constexpr const utf8* kSpotButton         = "Spot";
            static constexpr const utf8* kThrowButton        = "Throw";
            static constexpr const utf8* kCycleThrowButton   = "CycleThrow";
            static constexpr const utf8* kCoverButton        = "Cover";
            static constexpr const utf8* kFlashlightName     = "Flashlight";
            static constexpr const utf8* kLeanLeftButton     = "LeanLeft";
            static constexpr const utf8* kLeanRightButton    = "LeanRight";
            static constexpr float32     kLeanOffset         = 0.35f; ///< 다 기울였을 때 눈이 옆으로 가는 거리(m)

            static constexpr uint32   kThrowPayload              = 16;                                       ///< 이 이상의 `_payload` 는 투척물(종류 = 값 − 16), 아래는 쏜 무기 슬롯
            static constexpr float32  kThrowLift                 = 0.17f;                                    ///< 던질 때 시선보다 올리는 각(rad)
            static constexpr float32  kBulletStep                = constant::time::kDefaultFixedStepSeconds; ///< 날아가는 탄의 걸음 — 낙차가 fps 에 덜 매이게 자른다
            static constexpr float32  kCoverBodyRadius           = 0.35f;                                    ///< 엄폐할 때 면에서 떨어지는 몸 반지름(m)
            static constexpr float32  kCoverMinHeight            = 0.6f;                                     ///< 발 위로 이보다 낮은 상자는 몸을 가리지 못한다
            static constexpr float32  kCoverSlack                = 0.3f;                                     ///< 붙은 자리에서 이만큼 멀어지면 엄폐가 풀린다
            static constexpr float32  kCoverEyeScale             = 0.65f;                                    ///< 엄폐 중(조준하지 않을 때)의 눈높이 비율
            static constexpr float32  kBlindRaise                = 0.15f;                                    ///< 블라인드 파이어가 선 눈높이 위로 총을 드는 높이(m)
            static constexpr float32  kPeekBlend                 = 0.5f;                                     ///< 정조준이 이만큼 되면 몸을 내민 것으로 본다
            static constexpr float32  kProbeBack                 = 0.2f;                                     ///< 맞은 탄의 히트 존을 다시 물을 때 물러서는 거리(m)
            static constexpr float32  kProbeLength               = 0.4f;                                     ///< 그때 쏘는 광선 길이(m)
            static constexpr float32  kSelfBlastScale            = 0.5f;                                     ///< 자기가 던진 폭발에 받는 피해 비율
            static constexpr float32  kBodyCenterHeight          = 1.0f;                                     ///< 폭발이 거리를 재는 몸 가운데의 발 위 높이(m)
            static constexpr Duration kFireTick                  = Duration::fromMilliseconds( 500 );        ///< 불 지대가 피해를 주는 간격
            static constexpr Duration kPredictHorizon            = Duration::fromSeconds( 2.0 );             ///< 예상 탄착을 내다보는 비행 시간
            static constexpr Duration kPredictMarkerLifetime     = Duration::fromMilliseconds( 30 );
            static constexpr float32  kPredictMarkerSize         = 0.05f;  ///< 예상 탄착 표시의 가장 작은 지름(m)
            static constexpr float32  kPredictMarkerSizePerMeter = 0.004f; ///< 멀어도 보이게 거리에 따라 키운다

            /**
             * @brief 광선 @p ray(씬)가 막는 상자 · 바닥에 닿는 거리입니다(닿지 않으면 @p maxDistance). 닿은 면의 밖 법선을 @p outNormal 에 씁니다(닿지 않으면 0). 물리를 묻지 않습니다.
             * @param outBlockerID 상자에 막혔으면 그 상자를 낸 오브젝트(바닥 · 막히지 않음은 0).
             */
            static float32 traceSolid( const ShooterGameModeComponent& gameMode, const Ray& ray, float32 maxDistance, float3& outNormal, uint64& outBlockerID )
            {
                outBlockerID        = 0;
                float32 nearest     = maxDistance;
                Ray     absoluteRay = ray; // 막는 상자 · 바닥은 절대 자리다
                absoluteRay._origin = gameMode.getOwner().getManager()->getWorldOrigin().toAbsolute( ray._origin );
                outNormal           = float3{};
                for ( const ShooterArenaBox& box : gameMode.getBoxes() )
                {
                    float32 distance = 0.0f;
                    float3  normal{};
                    if ( box.intersectRay( absoluteRay, nearest, distance, normal ) && distance < nearest )
                    {
                        nearest      = distance;
                        outNormal    = normal; // 돌린 상자면 돌린 면의 법선이다
                        outBlockerID = box._ownerID;
                    }
                }
                // 바닥
                float32    floorDistance = 0.0f;
                const bool bHitsFloor    = ray._direction._y < -MathUtil::kLooseEpsilon && Ray::intersectHorizontalPlane( absoluteRay, 0.0f, nearest, floorDistance );
                if ( bHitsFloor )
                {
                    nearest      = floorDistance;
                    outNormal    = float3::Up;
                    outBlockerID = 0;
                }
                return nearest;
            }

            /**
             * @brief 탄 맞음 데칼을 세울 면을 @p inoutDesc 에 적습니다. 상자 · 바닥은 맞은 면(`_point`, 밖 법선 @p normal)이고, 몸(@p bodyID 가 0 이 아님)은 탄 방향 @p direction 뒤,
             *        없으면 아래의 @p reach 안 움직이지 않는 면에 튄다(데칼은 투영이라 움직이는 몸 위에서 미끄러진다 — `HitDecalComponent::tryGetSurface` 와 같은 면 찾기).
             *        면 법선이 없으면 오류를 한 번 남긴다(폴백 없음). 몸 뒤 · 아래에 면이 없으면(허공) 조용히 false 다.
             * @return 데칼을 세울 면이 있으면 true 입니다.
             */
            [[nodiscard]] static bool tryResolveHitDecalSurface( GameObjectManager& manager, const float3& normal, uint64 bodyID, const float3& direction, float32 reach,
                                                                 vector<PhysicsCastHit3D>& inoutListCastScratch, SurfaceReactionSubsystem::PlayDesc& inoutDesc )
            {
                inoutDesc._normal = normal;
                if ( bodyID != 0 )
                {
                    HitInfo hit;
                    hit._point     = inoutDesc._point;
                    hit._direction = direction;
                    CharacterHitResult surface;
                    if ( HitDecalComponent::tryGetSurface( manager, hit, reach, bodyID, inoutListCastScratch, surface ) == false )
                        return false;
                    inoutDesc._decalPoint = surface._point;
                    inoutDesc._normal     = surface._normal;
                }
                if ( inoutDesc._normal.getLengthSquared() <= MathUtil::kEpsilon )
                {
                    const float3 surfacePoint = inoutDesc._decalPoint.value_or( inoutDesc._point );
                    SW_LOG_ERROR_ONCE_ID( "ShooterPlayer.HitNormalMissing", "[Shooter] shot hit at (%#, %#, %#) has no surface normal - the hit decal is not placed", surfacePoint._x, surfacePoint._y,
                                          surfacePoint._z );
                    return false;
                }
                return true;
            }

            /** @brief 아이템의 외형에서 소켓 에셋을 가진 첫 부품의 소켓 에셋을 반환합니다(무기의 총구). 없으면 빈 이름입니다. */
            static hashed_string findItemSocketSet( const AppearanceDatabase& database, const hashed_string& itemID )
            {
                const ItemDef*       pItem   = database.requireItemCatalog().find( itemID );
                const ItemVisualDef* pVisual = pItem != nullptr ? database.getVisuals().findVisual( pItem->_visualID ) : nullptr;
                if ( pVisual == nullptr )
                    return hashed_string{};
                for ( const AppearancePartDef& part : pVisual->_listPart )
                {
                    if ( part._socketSet.empty() == false )
                        return part._socketSet.getKey();
                }
                return hashed_string{};
            }

            /** @brief 씬 물리 설정 표에서 레이어 이름의 질의 층입니다. 표가 없거나 이름이 없으면 값이 없습니다. */
            [[nodiscard]] static optional<PhysicsLayerMask> findLayerMask( const GameObjectManager& manager, const hashed_string& layer )
            {
                const PhysicsSettings* pSettings = manager.getSubsystem<ScenePhysicsSubsystem>().findSettings();
                return pSettings != nullptr ? pSettings->findLayerMask( layer ) : nullopt;
            }
        };

        /**
         * @brief 슈터의 날아가는 탄 · 투척물이 묻는 세계입니다. 탄은 적의 히트박스(서버는 다른 플레이어의 몸도)와 막는 상자 · 바닥을, 투척물은 상자 · 바닥만 맞습니다.
         * @details 서버(@p pRewindPawn 이 있다)의 탄은 쏜 사람이 보던 지연만큼 되감은 몸에 맞는다(`ShooterNetPawnComponent::traceRewound`). 지연 목록에 없는 탄은 지금의 몸을 본다.
         */
        class ShooterShotWorld final : public IProjectileWorld
        {
        public:
            ShooterShotWorld( GameObjectManager& manager, const ShooterGameModeComponent& gameMode, PhysicsLayerMask hitboxMask, const GameObject& owner, const float3& wind, ShooterNetPawnComponent* pRewindPawn,
                              const vector<ShooterPlayerComponent::BulletRewind>& listRewind )
                : _manager{ manager }
                , _gameMode{ gameMode }
                , _owner{ owner }
                , _listRewind{ listRewind }
                , _pRewindPawn{ pRewindPawn }
                , _hitboxMask{ hitboxMask }
                , _wind{ wind }
            {
            }

            /** @brief 탄 @p bulletID 의 광선이 맞힌 몸입니다. */
            [[nodiscard]] bool traceBody( const Ray& ray, float32 maxDistance, uint32 bulletID, CharacterHitResult& outHit ) const
            {
                const uint64 ownerID = _owner.getObjectID();
                if ( _pRewindPawn == nullptr )
                    return CharacterHitResult::raycast3D( _manager, ray._origin, ray._direction, maxDistance, _hitboxMask, ownerID, outHit ) && outHit._pObject != nullptr;
                const ShooterPlayerComponent::BulletRewind* pRewind = VectorUtil::findBy<&ShooterPlayerComponent::BulletRewind::_bulletID>( _listRewind, bulletID );
                const float64                               ticks   = pRewind != nullptr ? pRewind->_ticks : 0.0;
                return _pRewindPawn->traceRewound( _manager, _owner, ray, maxDistance, _hitboxMask, ownerID, ticks, outHit );
            }

            bool sweep( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const override
            {
                const float3  delta  = to - from;
                const float32 length = delta.getLength();
                if ( length <= MathUtil::kEpsilon )
                    return false;
                Ray ray;
                ray._origin    = from;
                ray._direction = delta * ( 1.0f / length );
                float3        normal{};
                uint64        blockerID = 0;
                const float32 solid     = ShooterPlayerComponentInternal::traceSolid( _gameMode, ray, length, normal, blockerID );
                if ( projectile._payload < ShooterPlayerComponentInternal::kThrowPayload && _hitboxMask.isEmpty() == false )
                {
                    CharacterHitResult rayHit;
                    const bool         bFound  = traceBody( ray, solid, projectile._id, rayHit );
                    const bool         bEnemy  = bFound && rayHit._pObject->getComponent<ShooterEnemyComponent>() != nullptr;
                    const bool         bPlayer = bFound && _pRewindPawn != nullptr && rayHit._pObject->getComponent<ShooterPlayerComponent>() != nullptr;
                    if ( bEnemy || bPlayer )
                    {
                        outHit._position = rayHit._point;
                        outHit._normal   = rayHit._normal;
                        outHit._objectID = rayHit._pObject->getObjectID();
                        outHit._type     = ProjectileHitType::Target;
                        return true;
                    }
                }
                if ( normal.getLengthSquared() <= MathUtil::kEpsilon )
                    return false;
                outHit._position = ray.getPoint( solid );
                outHit._normal   = normal;
                outHit._objectID = projectile._payload < ShooterPlayerComponentInternal::kThrowPayload ? blockerID : 0; // 탄만 부서지는 소품을 때린다
                outHit._type     = ProjectileHitType::Surface;
                return true;
            }

            bool trySampleField( const float3& /*position*/, PhysicsFieldSample& outSample ) const override
            {
                outSample._acceleration = _wind; // 바람에 밀리는 만큼(`_windInfluence` 를 곱한 값)
                return outSample.hasEffect();
            }

        private:
            GameObjectManager&                                  _manager;
            const ShooterGameModeComponent&                     _gameMode;
            const GameObject&                                   _owner;
            const vector<ShooterPlayerComponent::BulletRewind>& _listRewind;
            ShooterNetPawnComponent*                            _pRewindPawn;
            PhysicsLayerMask                                    _hitboxMask;
            float3                                              _wind;
        };

        /** @brief 플레이어의 무기 · 체력 상태입니다. 시작에서 첫 값을 둔 뒤 이 바이트를 연다. */
        SW_COMPONENT_STATE_CODEC( ShooterPlayerComponent )
    } // namespace

    // ------------------------------------------------------------------------------
    // 내부 클래스
    // ------------------------------------------------------------------------------
    /**
     * @class ShooterPlayerComponent::FeedbackQueue
     * @brief 틱(워커)에서 낸 탄착 효과 · 탄도선 · 소리를 쌓았다가 틱 뒤 게임 스레드에서 한 번에 냅니다. 한 프레임 안에서 비므로 상태에 싣지 않는다.
     */
    class ShooterPlayerComponent::FeedbackQueue final
    {
    public:
        /** @brief 낼 탄착 효과 하나입니다. */
        struct EffectRequest
        {
            float4   _color{};
            float3   _position{};
            float32  _size{ 0.1f };
            Duration _lifetime{ Duration::fromMilliseconds( 100 ) };
        };

        /** @brief 이번 발의 탄도선 하나입니다. */
        struct TracerRequest
        {
            float4  _color{};
            float3  _from{};
            float3  _to{};
            float32 _width{ 0.0f };
        };

        void addEffect( const EffectRequest& effect ) { _listEffect.push_back( effect ); }
        void addTracer( const TracerRequest& tracer ) { _listTracer.push_back( tracer ); }
        /** @brief 낼 소리입니다(오디오는 게임 스레드에서 다룬다). */
        GameSoundQueue& getSounds() { return _soundQueue; }
        /** @brief 쌓인 것을 모두 내고 비웁니다(게임 스레드). 효과 · 탄도선은 디렉터 @p pGameMode 의 풀에서 꺼내며, 디렉터가 없으면 버립니다. */
        void flush( ShooterGameModeComponent* pGameMode, Duration tracerLifetime );

    private:
        vector<EffectRequest> _listEffect;
        vector<TracerRequest> _listTracer;
        GameSoundQueue        _soundQueue;
    };

    /**
     * @class ShooterPlayerComponent::MeleeSweep
     * @brief 근접 창의 칼날을 쌓고 쓸며, 창 하나에 한 번만 맞도록 맞힌 오브젝트를 기억합니다.
     * @details 창의 진행(열림 · 지난 시간 · 지난 칼날)은 저장하는 상태라 컴포넌트가 들고 인자로 넘긴다.
     *          맞힌 적은 복원 뒤 감독이 새로 세우는 파생 오브젝트라 핸들이 이어지지 않는다(shortcut: 근접 창 0.25 초 안에서 되살리면 같은 적을 한 번 더 맞힐 수 있다, 적 상태를 싣게 되면 함께 싣는다).
     */
    class ShooterPlayerComponent::MeleeSweep final
    {
    public:
        /** @brief 근접 창의 칼날 한 번입니다 — 걸음(네트) · 프레임(혼자)마다 하나다. */
        struct PendingSwing
        {
            ControlViewTick _viewTick{ ControlViewTick::makePresent() };
            float3          _eye{};
            float32         _yaw{ 0.0f };
            float32         _pitch{ 0.0f };
            float32         _fraction{ 0.0f };
            uint32          _step{ 0 }; ///< 휘두른 입력 틱(네트가 아니면 0)
        };

        void                        queueSwing( const PendingSwing& swing ) { _listSwing.push_back( swing ); }
        void                        clearSwings() { _listSwing.clear(); }
        const vector<PendingSwing>& getSwings() const { return _listSwing; }

        void clearHitTargets() { _listHitTarget.clear(); }
        /** @brief 이번 근접 창에서 이미 맞힌 오브젝트입니다. */
        vector<GameObjectHandle>& getHitTargets() { return _listHitTarget; }

        /** @brief @p swing 의 칼날 자리를 잡습니다. 칼날은 눈에서 시선 앞으로 뻗은 선이고, 창 동안 요로 호를 그린다. 시선은 서버 · 클라이언트가 같은 의도에서 온다. */
        void placeBlade( const PendingSwing& swing, Radians arc, float32 reach );
        /** @brief `placeBlade` 가 잡은 칼날입니다. */
        const vector<float3>& getBlade() const { return _listBlade; }
        /** @brief 이번 칼날을 지난 칼날 @p inoutListPrevious 로 넘깁니다. */
        void storeBlade( vector<float3>& inoutListPrevious ) { inoutListPrevious.swap( _listBlade ); }
        /**
         * @brief 지난 칼날에서 이번 칼날까지 쓸어 적의 히트박스를 맞힙니다. 네트 클라이언트(@p pNetPawn)는 피해를 주지 않고 맞은 것을 서버에 주장합니다.
         * @return 맞음을 정한 쪽(혼자 · 서버)이 적을 맞혔으면 true 입니다.
         */
        bool sweepEnemies( GameObjectManager& manager, GameObject& attacker, const MeleeHitParams& params, const vector<float3>& listPrevious, ShooterNetPawnComponent* pNetPawn );

    private:
        vector<PendingSwing>     _listSwing;
        vector<float3>           _listBlade;
        vector<GameObjectHandle> _listHitTarget;
        MeleeSweepScratch        _scratch; ///< 물리 질의 · 맞음 그릇 — 프레임마다 할당하지 않는다
    };

    /**
     * @class ShooterPlayerComponent::TriggerEffectBinding
     * @brief 패드에 건 방아쇠 효과의 구독과 그 효과를 건 사용자 · 값입니다. 패드에 남는 값이라 구독으로 든다 — 풀거나 사라지면 꺼진다.
     * @details 상태에 싣지 않는다. 틱 뒤마다 `syncTriggerEffects` 가 다시 맞춘다.
     */
    class ShooterPlayerComponent::TriggerEffectBinding final
    {
    public:
        /** @brief 사용자 @p userIndex 의 패드에 두 효과를 겁니다. 이미 같은 것을 걸었거나 입력이 없으면 아무 일도 없습니다. */
        void bind( uint32 userIndex, const GamepadTriggerEffect& left, const GamepadTriggerEffect& right );
        void release();

    private:
        Subscription         _subscription;
        optional<uint32>     _userIndex; ///< 비었으면 건 것이 없다
        GamepadTriggerEffect _left;      ///< `_userIndex` 가 있을 때만 뜻이 있다(아래도)
        GamepadTriggerEffect _right;
    };

    ShooterPlayerComponent::ShooterPlayerComponent( GameObject& owner )
        : GameComponent{ owner }
        , _bullets{}
        , _listBulletRewind{}
        , _weaponSockets{}
        , _listPendingShot{}
        , _meleeSweep{ make_unique<MeleeSweep>() }
        , _listDecalCastScratch{}
        , _feedbackQueue{ make_unique<FeedbackQueue>() }
        , _body{}
        , _restore{}
        , _bodyMuzzle{ 0.0f, 0.0f, 0.0f }
        , _serverHealth{ 0.0f }
        , _hudViewModel{}
        , _triggerEffectBinding{ make_unique<TriggerEffectBinding>() }
        , _bWeaponModelDirty{ SW_FALSE }
        , _bViewWeaponSynced{ SW_FALSE }
        , _bFlushScheduled{ SW_FALSE }
        , _bRoundJustRestarted{ SW_FALSE }
        , _bFirstPerson{ SW_TRUE }
        , _bViewModeDirty{ SW_TRUE }
        , _bBodyRequested{ SW_FALSE }
        , _bServerHealth{ SW_FALSE }
        , _bBodyMuzzleFound{ SW_FALSE }
        , _bServerOut{ SW_FALSE }
        , _bOut{ SW_FALSE }
        , _bRemoteBody{ SW_FALSE }
        , _bFlashlight{ SW_FALSE }
        , _bInCover{ SW_FALSE }
        , _bNoiseHeld{ SW_FALSE }
        , _bKillcamTriggered{ SW_FALSE }
    {
    }

    ShooterPlayerComponent::~ShooterPlayerComponent() = default;

    optional<PawnControllerType> ShooterPlayerComponent::findControllerType() const
    {
        return ControlSystem::findControllerType( getOwner().getComponent<PawnComponent>() );
    }

    void ShooterPlayerComponent::copySetup( const ShooterPlayerComponent& source, const float3& spawnPosition )
    {
        linkGameMode( source.getGameMode() );
        // 설정 칸은 선언이 정한다 — 새 설정도 서버가 세운 손님 몸에 함께 실린다.
        if ( PropertySerializer::copyAuthoredProperties( *StaticType(), ObjectAddress{ &source }, MutableObjectAddress{ this } ) == false )
            SW_LOG_ERROR_ID( "ShooterPlayer.SetupCopyFailed", "[Shooter] 씬 플레이어의 설정 칸을 서버가 세운 몸에 옮기지 못했다" );
        _spawnPosition     = spawnPosition;
        _bRemoteBody       = SW_TRUE;
        _bFirstPerson      = SW_FALSE;
        _bViewWeaponSynced = SW_TRUE; // 손에 든 1인칭 총이 없다
    }

    void ShooterPlayerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 데이터(무기 정의 · 체력 설정)를 들이고 첫 값(장전 · 가득 찬 체력)을 둔 뒤 받은 상태를 연다. 받은 플레이어(리플레이 키 · 세이브)는 연 값이 첫 값을 덮어
        // 탄약 · 쿨다운 · 퍼짐 난수 · 체력을 읽은 값에서 잇는다. 시작 자리 · 시작 시점은 새 판에서만 둔다.
        if ( equipWeapons() == false )
        {
            setCanEverTick( false ); // 무기 데이터가 틀리면 플레이어가 서지 않는다 — 이유는 equipWeapons 가 남겼다
            return;
        }
        HealthRules settings;
        settings._maxHealth        = _maxHealth;
        settings._healthRegenDelay = _regenDelay;
        settings._healthRegenRate  = _regenPerSecond;
        if ( _healthStateMachine.initialize( settings ) == false )
        {
            setCanEverTick( false ); // 체력 설정이 범위 밖이면 플레이어가 서지 않는다 — 이유는 HealthStateMachine 가 남겼다
            return;
        }
        _weaponIndex = 0;
        _downTimer   = 0.0f;
        refillThrows();
        const bool bFreshSpawn = _restore.open( *this ) == GameStateInitResult::Fresh;
        if ( bFreshSpawn == false && _weaponIndex >= kWeaponCount )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.RestoredWeaponSlotOutOfRange", "[Shooter] the restored weapon slot %# is not one of the %# slots - the player does not stand", _weaponIndex, kWeaponCount );
            setCanEverTick( false );
            return;
        }
        FirstPersonCameraComponent*   pCamera   = getOwner().getComponent<FirstPersonCameraComponent>();
        ShooterBodyMovementComponent* pMovement = findMovement();
        if ( pMovement == nullptr )
            SW_LOG_ERROR_ID( "ShooterPlayer.PlayerObjectNoShooterBodyMovementComponent", "[Shooter] the player object has no ShooterBodyMovementComponent - the player cannot move" );
        else if ( bFreshSpawn )
            pMovement->teleport( AbsolutePosition{ _spawnPosition } );
        if ( pCamera != nullptr )
        {
            if ( bFreshSpawn )
                pCamera->setAngles( 0.0f, 0.0f );
            pCamera->setEyePosition( getEyePosition() );
        }
        _bWeaponModelDirty = SW_TRUE;
        _bViewModeDirty    = SW_TRUE;
        _bBodyRequested    = SW_TRUE;
        scheduleFlush();
        SW_LOG_INFO_ID( "ShooterPlayer.ArenaReadyWASDMove", "[Shooter] arena is ready - WASD move, mouse look, LMB fire, R reload, 1/2/3 or Q/E weapons, Space jump, Shift sprint, C camera, Esc mouse" );
    }

    void ShooterPlayerComponent::onEndPlay()
    {
        IHUDViewModelBinder::release( getOwner(), _hudViewModel );
        _triggerEffectBinding->release(); // 플레이가 끝나면 패드 방아쇠의 효과를 끈다
        despawnViews();
        _restore.close();
        Component::onEndPlay();
    }

    void ShooterPlayerComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        // 몸 이동은 자기 코덱이 없고 오브젝트 상태도 그 상태 칸을 싣지 않는다(상태 바이트 뿌리) — 적처럼 주인의 바이트에 함께 싣는다.
        ShooterBodyMovementComponent* pMovement = findMovement();
        if ( pMovement != nullptr )
            io.reflected( *pMovement );
        _bullets.serializeState( io );
        if ( io.isReading() && io.isOk() )
            rebindAttachments();
    }

    void ShooterPlayerComponent::despawnViews()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            destroyBodyObject( *pManager, _body );
        destroyThrownObjects();
        _body             = GameObjectHandle{};
        _bodyEyeHeight    = 0.0f;
        _bodyLegLift      = 0.0f;
        _bodyArmRatio     = 1.0f;
        _bBodyMuzzleFound = SW_FALSE;
        _bBodyRequested   = SW_TRUE;
    }

    void ShooterPlayerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _bRoundJustRestarted                                  = SW_FALSE;
        GameObject&                     owner                 = getOwner();
        FirstPersonCameraComponent*     pCamera               = getOwner().getComponent<FirstPersonCameraComponent>();
        const ShooterGameModeComponent* pGameMode             = findGameMode<ShooterGameModeComponent>();
        const bool                      bMissingCameraContext = pCamera == nullptr || pGameMode == nullptr || context.getDeltaTime().count() <= 0.0f;
        if ( bMissingCameraContext )
            return;
        const GameSeconds stepTime{ MathUtil::min( context.getDeltaTime().count(), ShooterPlayerComponentInternal::kMaxStepTime ) }; // 긴 프레임을 자른 게임 시간
        const float32     step = stepTime.count();

        // 시점 카메라의 프리셋(1인칭, 3인칭, 궤도, CCTV)이 바뀌면 틱이 끝난 뒤 가시성을 맞춘다.
        const bool bFirstPerson = isViewCameraFirstPerson();
        if ( bFirstPerson != ( _bFirstPerson == SW_TRUE ) )
        {
            _bFirstPerson   = bFirstPerson ? SW_TRUE : SW_FALSE;
            _bViewModeDirty = SW_TRUE;
        }
        // 몸(같은 그룹에서 틱하는 남의 오브젝트)의 값은 틱 뒤에 사본으로 받는다 — 이 틱은 지난 프레임의 사본을 쓴다(`refreshBodySnapshot`).
        context.deferPostTickOnComponent( *this, []( ShooterPlayerComponent& player )
        { player.refreshBodySnapshot(); } );

        ShooterBodyMovementComponent* pMovement  = findMovement();
        const bool                    bNetDriven = pMovement != nullptr && pMovement->isNetDriven(); // 무기 · 발동은 네트 걸음이 한다(`stepNetCommand`)
        if ( bNetDriven == false )
            advanceWeapons( stepTime );
        _healthStateMachine.update( stepTime );
        _timeSinceShot += step;
        if ( _bNoiseHeld == SW_TRUE )
        {
            _bNoiseHeld                          = SW_FALSE;
            AIStimulusSourceComponent* pStimulus = owner.getComponent<AIStimulusSourceComponent>();
            if ( pStimulus != nullptr )
                pStimulus->clearNoise();
        }
        (void)_hitMarker._hitMarkerTimer.update( stepTime );
        if ( _hitMarker._hitMarkerTimer.isActive() == false )
            _hitMarker._markerType = kMarkerNone;
        (void)_throw._fireZone.update( stepTime );
        (void)_throw._fireTick.update( stepTime );
        // 네트의 산 몸은 명령 걸음(`stepNetCommand`)이 탄을 진행한다. 쓰러진 몸의 명령은 걷지 않으므로 틱이 진행한다 — 죽은 뒤에도 쏜 탄 · 던진 것은 날아간다.
        if ( bNetDriven == false || _healthStateMachine.isAlive() == false )
            _bulletElapsed += Duration::fromSeconds( step );
        // 쓰러진 틱에도 부른다. 쥔 대상은 조준 보조가 놓는다.
        if ( owner.getComponent<AimAssistComponent>() != nullptr )
        {
            _aimAssistStep = step;
            context.deferPostTickOnComponent( *this, []( ShooterPlayerComponent& player )
            { player.applyAimAssist(); } );
        }
        if ( _healthStateMachine.isAlive() == false )
        {
            // 쓰러짐 클립이 도는 동안 멈춰 있다가 판을 처음부터 다시 시작한다.
            _downTimer += step;
            placeViewCamera( *pCamera );
            scheduleFlush(); // HUD 갱신을 예약한다. 쓰러짐 클립이 끝나면 판도 다시 시작한다.
            return;
        }

        // 조종자(사람 또는 자동 플레이 AI)가 틱 앞에 폰에 넣은 의도만 읽는다. 조종자가 없으면 의도는 0 이다(서 있는다).
        const bool           bStill = bNetDriven || ( pMovement != nullptr && pMovement->isSuspended() );
        const PawnComponent* pPawn  = bStill ? nullptr : owner.getComponent<PawnComponent>();
        if ( pMovement != nullptr && pMovement->stepMovement( pGameMode->getBoxes(), pGameMode->getFloorSteps(), step ) )
            _feedbackQueue->getSounds().queueEvent( _landSound );
        if ( pPawn != nullptr )
            runIntent( *pGameMode, *pCamera, *pPawn, pPawn->getIntent(), step, 0u );

        _lookYaw = pCamera->getLook().getYaw();
        placeViewCamera( *pCamera );
        _arrWeapon[_weaponIndex].queueSound( _feedbackQueue->getSounds() ); // 무기 표의 소리 — 플레이어 자신의 총이라 2D 다
        // HUD 는 틱이 끝난 뒤 넣는다(위젯은 게임 스레드만 고친다). 탄약, 체력, 맞음 표시가 거의 매 프레임 바뀐다.
        scheduleFlush();
    }

    void ShooterPlayerComponent::applyAimAssist()
    {
        using Internal                            = ShooterPlayerComponentInternal;
        AimAssistComponent*       pAssist         = getOwner().getComponent<AimAssistComponent>();
        PawnComponent*            pPawn           = getOwner().getComponent<PawnComponent>();
        GameObjectManager*        pManager        = findMutableManager();
        ShooterGameModeComponent* pGameMode       = pManager != nullptr ? findMutableGameMode<ShooterGameModeComponent>( *pManager ) : nullptr;
        const bool                bMissingContext = pAssist == nullptr || pPawn == nullptr || pManager == nullptr || pGameMode == nullptr;
        if ( bMissingContext )
            return;
        const ControlIntent&      intent = pPawn->getIntent();
        AimAssistComponent::Frame frame;
        frame._eye   = pManager->getWorldOrigin().toAbsolute( getEyePosition() );
        frame._yaw   = intent._controlYaw;
        frame._pitch = intent._controlPitch;
        frame._step  = _aimAssistStep;
        // 사람이 쥔 폰만 보조한다. AI · 재생 · 원격 조종은 제 시선을 그대로 낸다.
        const bool bHumanAlive = findControllerType() == PawnControllerType::Player && isAlive();
        // 여기부터 틱마다 찾는 버튼 · 컴포넌트 이름은 한 번만 intern 한다(`static const hashed_string`)
        static const hashed_string s_aimButton( Internal::kAimButton );
        static const hashed_string s_aimSwitchButton( Internal::kAimSwitchButton );
        frame._bAim = bHumanAlive && _bFlashlight == SW_FALSE && intent.isDown( pPawn->findButton( s_aimButton ) );

        const optional<int32> analogIndex     = pPawn->findAnalog( s_aimSwitchButton );
        const bool            bSwitchHasSign  = analogIndex.has_value() && 0 <= *analogIndex && *analogIndex < ControlIntent::kAnalogCount;
        const bool            bSwitchRequired = bSwitchHasSign && intent.wasTriggered( pPawn->findButton( s_aimSwitchButton ) );
        if ( bSwitchRequired )
            frame._switchDirection = intent._arrAnalog[*analogIndex] > 0.0f ? 1 : -1;

        const InputSubsystem* pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        frame._bGamepad              = pInput != nullptr && pInput->getActiveGlyphStyle() != InputGlyphStyle::KeyboardMouse;

        vector<LockOnCandidate> listCandidate;
        if ( frame._bAim )
            pGameMode->collectAimCandidates( frame._eye, listCandidate );
        const uint64 previousTarget = pAssist->getTarget();
        const float2 delta          = pAssist->update( frame, listCandidate );
        pPawn->addControlRotationOffset( delta._x, delta._y );
        // 매크로(`_bNeedsTarget` · 거리 조건)에 조준 대상을 알린다. 놓으면 false 다.
        GameMacroComponent* const pMacro = getOwner().getComponent<GameMacroComponent>();
        if ( pMacro != nullptr )
            pMacro->setHasTarget( pAssist->hasTarget(), pAssist->getTargetDistance() );
        // 새로 잡거나 넘긴 대상 위에 표시 구를 잠깐 띄운다. 끌어당기지 않는 마우스도 누구를 쥐었는지 보인다.
        if ( pAssist->getTarget() == previousTarget )
            return;
        const LockOnCandidate* pHeld = VectorUtil::findBy<&LockOnCandidate::_id>( listCandidate, pAssist->getTarget() );
        if ( pHeld == nullptr )
            return;
        const float3 markerPoint = pManager->getWorldOrigin().toLocal( pHeld->_position + float3{ 0.0f, pAssist->getMarkerLift(), 0.0f } );
        pGameMode->spawnEffect( markerPoint, pAssist->getMarkerSize(), pAssist->getMarkerColor(), pAssist->getMarkerDuration() );
    }

    void ShooterPlayerComponent::advanceWeapons( GameSeconds frameTime )
    {
        for ( WeaponState& weapon : _arrWeapon )
        {
            weapon.update( frameTime );
        }
    }

    void ShooterPlayerComponent::runIntent( const ShooterGameModeComponent& gameMode, FirstPersonCameraComponent& camera, const PawnComponent& pawn, const ControlIntent& intent, float32 step, uint32 commandTick )
    {
        using Internal = ShooterPlayerComponentInternal;
        applyWeaponIntent( pawn, intent );
        applyHandlingIntent( gameMode, pawn, intent, step );
        // 발동은 사건마다 누른 순간의 시선 · 보던 시각으로 쏜다(서브틱). 누르고 있는 연사는 이 의도의 시선 · 시각이다.
        static const hashed_string s_fireButton( Internal::kFireButton );
        static const hashed_string s_meleeButton( Internal::kMeleeButton );
        const optional<int32>      fireButton  = pawn.findButton( s_fireButton );
        const optional<int32>      meleeButton = pawn.findButton( s_meleeButton );
        const bool                 bHandsFull  = isHandsFull( pawn, intent );
        const bool                 bCanShoot   = _bFlashlight == SW_FALSE && bHandsFull == false;
        bool                       bPressed    = false;
        bool                       bMelee      = false;
        for ( const ControlTrigger& trigger : intent._listTrigger )
        {
            bMelee = bMelee || ( meleeButton.has_value() && trigger.getButton() == *meleeButton );
            if ( fireButton.has_value() == false || trigger.getButton() != *fireButton )
                continue;
            bPressed = true;
            if ( bCanShoot )
                fireWeapon( gameMode, camera, computeAimDirection( trigger.getYaw(), trigger.getPitch() ), trigger.getViewTick(), true );
        }
        const bool bHeld = bPressed == false && intent.isDown( fireButton );
        if ( bHeld && bCanShoot )
            fireWeapon( gameMode, camera, computeAimDirection( intent._controlYaw, intent._controlPitch ), intent._viewTick, false );
        if ( _melee._bMeleeActive == SW_TRUE )
        {
            _melee._meleeElapsed += step;
        }
        else if ( bMelee && bHandsFull == false )
        {
            _melee._bMeleeActive = SW_TRUE;
            _melee._meleeElapsed = 0.0f;
            _melee._listMeleePrevious.clear();
            _meleeSweep->clearHitTargets();
        }
        if ( _melee._bMeleeActive == SW_FALSE )
            return;
        MeleeSweep::PendingSwing swing;
        swing._viewTick = intent._viewTick;
        swing._eye      = computeAimOrigin();
        swing._yaw      = intent._controlYaw;
        swing._pitch    = intent._controlPitch;
        swing._fraction = MathUtil::min( _melee._meleeElapsed / _meleeSetup._meleeDuration.toSecondsFloat32(), 1.0f );
        swing._step     = commandTick;
        _meleeSweep->queueSwing( swing );
        if ( swing._fraction >= 1.0f )
            _melee._bMeleeActive = SW_FALSE;
    }

    bool ShooterPlayerComponent::isHandsFull( const PawnComponent& pawn, const ControlIntent& intent ) const
    {
        const ShooterDeployComponent* const pDeploy = getOwner().getComponent<ShooterDeployComponent>();
        // 쌍안경 표시(`MarkComponent`)는 클라이언트 층이라 서버도 읽는 의도의 버튼으로 본다
        static const hashed_string s_spotButton( ShooterPlayerComponentInternal::kSpotButton );
        const bool                 bSpotting = intent.isDown( pawn.findButton( s_spotButton ) );
        return ( pDeploy != nullptr && pDeploy->isCarryingBody() ) || bSpotting;
    }

    void ShooterPlayerComponent::announceInvasion()
    {
        _feedbackQueue->getSounds().queueEvent( _invasionSound );
        scheduleFlush();
    }

    void ShooterPlayerComponent::stepNetCommand( GameObjectManager& manager, const ControlIntent& intent, StepSeconds commandStep, uint32 commandTick )
    {
        const float32                   step      = commandStep.count();
        FirstPersonCameraComponent*     pCamera   = getOwner().getComponent<FirstPersonCameraComponent>();
        const PawnComponent*            pPawn     = getOwner().getComponent<PawnComponent>();
        const ShooterGameModeComponent* pGameMode = findGameMode<ShooterGameModeComponent>();
        advanceWeapons( commandStep );
        const bool bIdle = pCamera == nullptr || pPawn == nullptr || pGameMode == nullptr || isAlive() == false || isServerDown();
        if ( bIdle )
        {
            _melee._bMeleeActive = SW_FALSE; // 쓰러진 동안 멈춘 창을 다시 태어난 자리에서 잇지 않는다(클라이언트는 `resetRound` 를 타지 않는다)
            return;
        }
        runIntent( *pGameMode, *pCamera, *pPawn, intent, step, commandTick );
        resolveShots( manager );
        resolveMelee( manager );
        stepBullets( manager, step );
        placeViewCamera( *pCamera ); // 걸음 뒤의 자리로 이번 프레임을 그린다
        // 몸은 이 걸음 앞(제 틱)에 발을 읽었다 — 걸음 뒤의 발로 다시 둔다. 애니메이션 단계가 이 자리의 몸으로 손을 시점 총에 붙인다.
        GameObject* const           pBody   = manager.resolveGameObject( _body );
        ShooterViewComponent* const pAvatar = pBody != nullptr ? pBody->getComponent<ShooterViewComponent>() : nullptr;
        if ( pAvatar != nullptr )
            pAvatar->placeAtFeet( getDisplayFeetPosition() );
    }

    void ShooterPlayerComponent::takeDamage( float32 amount )
    {
        if ( _bRoundJustRestarted == SW_TRUE || _healthStateMachine.isAlive() == false )
            return;
        const GameObjectManager*  pManager  = findManager();
        ShooterGameModeComponent* pGameMode = pManager != nullptr ? findMutableGameMode<ShooterGameModeComponent>( *pManager ) : nullptr;
        if ( pGameMode != nullptr )
            amount *= ContentRulesComponent::computeDifficultyScale( pManager, pGameMode->getDifficultyScales() ); // 방 설정 `difficulty` — 체력은 서버가 정본이다
        const HealthStateMachine::DamageResult result = _healthStateMachine.applyDamage( amount );
        if ( result._bIgnored == SW_TRUE )
            return;
        showHurt();
        if ( _bKillcamTriggered == SW_TRUE && pManager != nullptr )
        {
            // 맞는 중에는 처치 연출을 보지 않는다(스나이퍼 엘리트는 세상을 멈춘다 — 여기는 멈추지 않으므로 카메라를 돌려준다).
            KillcamComponent* pKillcam = KillcamComponent::findInScene( *pManager );
            if ( pKillcam != nullptr )
                pKillcam->skip();
            _bKillcamTriggered = SW_FALSE;
        }
        if ( pGameMode != nullptr )
            pGameMode->reportPlayerDamage( amount );
        if ( result._bDied == SW_FALSE )
            return;
        _downTimer = 0.0f;
        if ( pGameMode != nullptr )
        {
            SW_LOG_INFO_ID( "ShooterPlayer.YouOverrunWaveAfter", "[Shooter] you were overrun on wave %# after %# kills - starting over", pGameMode->getWave(), pGameMode->getKillCount() );
            TelemetrySubsystem* pTelemetry = GameInstanceSubsystem::findSubsystem<TelemetrySubsystem>();
            if ( pTelemetry != nullptr )
            {
                TelemetryEvent roundEnded( "progression.roundEnded" );
                roundEnded.setInt( "wave", pGameMode->getWave() ).setInt( "kills", pGameMode->getKillCount() );
                roundEnded.setFloat( "seconds", static_cast<float64>( pGameMode->getPacingDirector().getTime() ) );
                roundEnded.setFloat( "accuracy", computeShotAccuracy() );
                (void)pTelemetry->record( roundEnded );
            }
        }
    }

    void ShooterPlayerComponent::showHurt()
    {
        ++_hitMarker._hitReactionCount; // 몸(`ShooterViewComponent`)이 이 수가 바뀐 프레임에 움찔한다
        // 렌즈에 피 — 화면 값 · 시간은 씬의 `Screen Reaction` 데이터가 정한다.
        TagPostProcessComponent* const pHurtScreen = getOwner().getComponent<TagPostProcessComponent>();
        if ( pHurtScreen != nullptr )
            pHurtScreen->pulse();
    }

    void ShooterPlayerComponent::applyServerReport( uint32 confirmedHitCount, uint32 killCount, float32 health, bool bOut )
    {
        // 클라이언트에서는 `takeDamage` 가 돌지 않는다(피해는 서버가 정한다) — 서버가 알려 준 체력이 깎인 것이 맞았다는 소식이다. 첫 보고는 기준일 뿐이다.
        if ( _bServerHealth == SW_TRUE && health < _serverHealth )
            showHurt();
        _serverHealth    = health;
        _serverKillCount = killCount;
        _bServerHealth   = SW_TRUE;
        _bServerOut      = bOut ? SW_TRUE : SW_FALSE;
        if ( confirmedHitCount <= _hitCount )
            return;
        _hitCount = confirmedHitCount;
        showEnemyHit();
    }

    void ShooterPlayerComponent::recordMeleeHit()
    {
        ++_melee._meleeHitCount;
        ++_hitCount;
        showEnemyHit();
    }

    void ShooterPlayerComponent::showEnemyHit()
    {
        _hitMarker._hitMarkerTimer.start( ShooterPlayerComponentInternal::kHitMarkerDuration );
        raiseMarker( kMarkerHit );
        _feedbackQueue->getSounds().queueEvent( _hitEnemySound );
    }

    void ShooterPlayerComponent::raiseMarker( int32 type )
    {
        _hitMarker._markerType = MathUtil::max( _hitMarker._markerType, type );
    }

    float64 ShooterPlayerComponent::computeShotAccuracy() const
    {
        // 클라이언트의 `_hitCount` 는 서버가 인정한 수(근접 포함)라 근접 몫을 모른다. 명중률은 판정하는 쪽(서버 · 혼자)의 값이다.
        const uint32 shotHitCount = _hitCount > _melee._meleeHitCount ? _hitCount - _melee._meleeHitCount : 0u;
        return _shotCount > 0u ? static_cast<float64>( shotHitCount ) / static_cast<float64>( _shotCount ) : 0.0;
    }

    void ShooterPlayerComponent::addWaveAmmo()
    {
        for ( WeaponState& weapon : _arrWeapon )
        {
            weapon.addReserveAmmo( weapon.getDef()._magazineSize * 2 );
        }
    }

    void ShooterPlayerComponent::restoreHealth( float32 amount )
    {
        (void)_healthStateMachine.heal( MathUtil::max( 0.0f, amount ) );
    }

    float32 ShooterPlayerComponent::computeAmmoShortage() const
    {
        const WeaponState& weapon   = _arrWeapon[_weaponIndex];
        const float32      wanted   = static_cast<float32>( MathUtil::max( 1, weapon.getDef()._magazineSize * 4 ) );
        const float32      carrying = static_cast<float32>( weapon.getMagazineAmmo() + weapon.getReserveAmmo() );
        return MathUtil::clamp( 1.0f - carrying / wanted, 0.0f, 1.0f );
    }

    float32 ShooterPlayerComponent::chooseEyeHeight( float32 settingHeight, float32 bodyEyeHeight, float32 bodyLegLift, bool bNetDriven )
    {
        return bNetDriven || bodyEyeHeight <= 0.0f ? settingHeight : bodyEyeHeight + bodyLegLift;
    }

    float32 ShooterPlayerComponent::computeEyeHeight() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        const float32                       height    = chooseEyeHeight( _eyeHeight, _bodyEyeHeight, _bodyLegLift, pMovement != nullptr && pMovement->isNetDriven() );
        const bool                          bCrouched = _bInCover == SW_TRUE && _handling.getAimBlend() < ShooterPlayerComponentInternal::kPeekBlend;
        return bCrouched ? height * ShooterPlayerComponentInternal::kCoverEyeScale : height;
    }

    float32 ShooterPlayerComponent::computeKickAmount( float32 recoil, float32 fullRecoil, float32 timeSinceShot, float32 recoverTime )
    {
        const bool bKicked = fullRecoil > 0.0f && recoverTime > 0.0f && 0.0f <= timeSinceShot && timeSinceShot < recoverTime;
        if ( bKicked == false )
            return 0.0f;
        const float32 left = 1.0f - timeSinceShot / recoverTime; // 돌아올 길의 남은 몫 — 제곱해 처음에 빠르게 돌아온다
        return MathUtil::clamp( recoil / fullRecoil, 0.0f, 1.0f ) * left * left;
    }

    float32 ShooterPlayerComponent::computeWeaponKick( int32 weaponIndex, float32 timeSinceShot ) const
    {
        // 반동의 크기는 든 총의 정의에서 읽는다(부착물이 줄인 값) — 마지막 발의 값(`_lastShotRecoil`)은 싣지 않는 칸이라 되살린 판의 그림이 기록과 갈린다.
        return computeKickAmount( getWeapon( weaponIndex ).getDef()._recoilPitch.radians(), _fullKickRecoil.radians(), timeSinceShot, _kickRecover.toSecondsFloat32() );
    }

    void ShooterPlayerComponent::placeViewCamera( FirstPersonCameraComponent& camera ) const
    {
        camera.setViewModelKick( computeGunKick() );
        // 짧은 팔만 당긴다 — 긴 팔은 팔꿈치를 더 굽혀 닿으므로 총을 밀어 조준 그림을 바꾸지 않는다.
        camera.setViewModelReach( MathUtil::min( _bodyArmRatio, 1.0f ) );
        camera.setEyePosition( getEyePosition() );
    }

    float3 ShooterPlayerComponent::computeAimOrigin() const
    {
        return computeEyeAbove( getFeetPosition() );
    }

    float3 ShooterPlayerComponent::getEyePosition() const
    {
        return computeEyeAbove( getDisplayFeetPosition() );
    }

    float3 ShooterPlayerComponent::computeEyeAbove( const AbsolutePosition& feet ) const
    {
        const GameObjectManager* const pManager = findManager();
        // shortcut: 기울인 눈은 벽을 검사하지 않는다(0.35 m). 벽을 뚫어 보는 자리가 문제 되면 눈까지 `traceSolid` 로 막는다.
        const float32          side = _handling.getLeanBlend() * ShooterPlayerComponentInternal::kLeanOffset;
        const AbsolutePosition eye  = feet + ( OrientationUtil::computeRight( _lookYaw ) * side + float3{ 0.0f, computeEyeHeight(), 0.0f } );
        return pManager != nullptr ? pManager->getWorldOrigin().toLocal( eye ) : eye._value;
    }

    AbsolutePosition ShooterPlayerComponent::getFeetPosition() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return pMovement != nullptr ? pMovement->getFeetPosition() : AbsolutePosition{ _spawnPosition };
    }

    AbsolutePosition ShooterPlayerComponent::getDisplayFeetPosition() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return pMovement != nullptr ? pMovement->getDisplayFeetPosition() : AbsolutePosition{ _spawnPosition };
    }

    float3 ShooterPlayerComponent::getMoveVelocity() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return pMovement != nullptr ? pMovement->getMoveVelocity() : float3{ 0.0f, 0.0f, 0.0f };
    }

    bool ShooterPlayerComponent::isOnGround() const
    {
        const ShooterBodyMovementComponent* pMovement = findMovement();
        return pMovement == nullptr || pMovement->isOnGround();
    }

    ShooterBodyMovementComponent* ShooterPlayerComponent::findMovement() const
    {
        return getOwner().getComponent<ShooterBodyMovementComponent>();
    }

    hashed_string ShooterPlayerComponent::getWeaponItem( int32 weaponIndex ) const
    {
        const bool bInRange = 0 <= weaponIndex && weaponIndex < kWeaponCount;
        return bInRange ? _arrWeapon[weaponIndex].getDef()._itemID.key() : hashed_string{};
    }

    // ------------------------------------------------------------------------------
    // 입력, 이동, 사격(DuringPhysics, 자기 오브젝트)
    // ------------------------------------------------------------------------------
    bool ShooterPlayerComponent::equipWeapons()
    {
        const WeaponCatalog*     pCatalog     = GameInstanceSubsystem::findSubsystem<const WeaponCatalog>();
        const ProjectileCatalog* pProjectiles = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>();
        if ( pCatalog == nullptr || pProjectiles == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.NoWeaponCatalogGameService", "[Shooter] no WeaponCatalog or ProjectileCatalog game service - the player cannot be armed" );
            return false;
        }
        const size_t slotCount = static_cast<size_t>( kWeaponCount );
        if ( _listWeaponID.size() != slotCount )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.PlayerNeedsWeaponIds", "[Shooter] the player needs %# weapon ids (has %#) - the player cannot be armed", kWeaponCount,
                             static_cast<uint32>( _listWeaponID.size() ) );
            return false;
        }
        _pBoundWeapons     = pCatalog;
        _pBoundProjectiles = pProjectiles;
        bool bArmed        = true;
        for ( int32 weaponIndex = 0; weaponIndex < kWeaponCount; ++weaponIndex )
        {
            const CatalogKey<WeaponDef>& weaponID = _listWeaponID[static_cast<size_t>( weaponIndex )];
            const WeaponDef*             pDef     = pCatalog->find( weaponID.key() );
            if ( pDef == nullptr )
            {
                SW_LOG_ERROR_ID( "ShooterPlayer.WeaponSlotNamesWhich", "[Shooter] weapon slot %# names '%#', which is not in the weapon catalog", weaponIndex + 1, weaponID.c_str() );
                bArmed = false;
                continue;
            }
            if ( pDef->_itemID.empty() )
            {
                SW_LOG_ERROR_ID( "ShooterPlayer.WeaponNoItemWeapon", "[Shooter] weapon '%#' has no item in the weapon catalog - its name and look come from the item", weaponID.c_str() );
                bArmed = false;
                continue;
            }
            // 기본 탄과 받음은 게임이 기동할 때 봤다(`WeaponCatalog::validateProjectiles`). 여기서 틀리면 그 슬롯이 서지 않는다.
            // 받은 상태는 장전 뒤에 열려 탄약 · 쿨다운 · 퍼짐 난수를 덮는다(정의 · 탄은 지금 데이터 그대로다).
            const ProjectileDef* pProjectile = pProjectiles->find( pDef->_projectileID.key() );
            const bool           bEquipped   = pProjectile != nullptr && _arrWeapon[weaponIndex].equip( *pDef, *pProjectile, pDef->_maxReserveAmmo / 2,
                                                                                                        WorldSeed::makeForWorld( *this, ShooterPlayerComponentInternal::kWeaponSeedSalt + static_cast<uint32>( weaponIndex ) ) );
            bArmed                           = bArmed && bEquipped;
        }
        return bArmed;
    }

    bool ShooterPlayerComponent::loadProjectile( const hashed_string& projectileID )
    {
        const ProjectileCatalog* pProjectiles = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>();
        WeaponState&             weapon       = _arrWeapon[_weaponIndex];
        const hashed_string&     wanted       = projectileID.empty() ? weapon.getDef()._projectileID.key() : projectileID;
        const ProjectileDef*     pProjectile  = pProjectiles != nullptr ? pProjectiles->find( wanted ) : nullptr;
        if ( pProjectile == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.ProjectileUnknown", "[Shooter] projectile '%#' is not in the projectile catalog", wanted.c_str() );
            return false;
        }
        return weapon.loadProjectile( *pProjectile );
    }

    bool ShooterPlayerComponent::attach( const hashed_string& attachmentID )
    {
        const WeaponCatalog*             pCatalog    = GameInstanceSubsystem::findSubsystem<const WeaponCatalog>();
        const WeaponAttachmentDef* const pAttachment = pCatalog != nullptr ? pCatalog->findAttachment( attachmentID ) : nullptr;
        if ( pAttachment == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.AttachmentUnknown", "[Shooter] 부착물 '%#' 이 무기 표에 없다", attachmentID.c_str() );
            return false;
        }
        if ( _arrWeapon[_weaponIndex].attach( *pAttachment ) == false )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.AttachmentRefused", "[Shooter] 부착물 '%#' 은 '%#' 에 맞지 않는다", attachmentID.c_str(), _arrWeapon[_weaponIndex].getDef()._name.c_str() );
            return false;
        }
        return true;
    }

    void ShooterPlayerComponent::rebindAttachments()
    {
        const WeaponCatalog*     pCatalog     = GameInstanceSubsystem::findSubsystem<const WeaponCatalog>();
        const ProjectileCatalog* pProjectiles = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>();
        if ( pCatalog == nullptr || pProjectiles == nullptr )
            return;
        _pBoundWeapons     = pCatalog;
        _pBoundProjectiles = pProjectiles;
        for ( WeaponState& weapon : _arrWeapon )
        {
            const WeaponDef*     pDef        = pCatalog->find( weapon.getDef()._id );
            const ProjectileDef* pProjectile = pProjectiles->find( weapon.getShot()._id );
            if ( pDef == nullptr || pProjectile == nullptr )
                continue;
            vector<WeaponAttachmentDef> listAttachment;
            for ( const hashed_string& id : weapon.getAttachmentIDs() )
            {
                const WeaponAttachmentDef* pAttachment = pCatalog->findAttachment( id );
                if ( pAttachment != nullptr )
                    listAttachment.push_back( *pAttachment );
                else
                    SW_LOG_ERROR_ID( "ShooterPlayer.RestoredAttachmentUnknown", "[Shooter] 든 총의 부착물 '%#' 이 무기 표에 없다 - 떼고 잇는다", id.c_str() );
            }
            if ( weapon.replaceDefinition( *pDef, *pProjectile, listAttachment ) == false )
                SW_LOG_ERROR_ID( "ShooterPlayer.RestoredWeaponRefused", "[Shooter] 든 총 '%#' 을 다시 묶지 못했다", pDef->_name.c_str() );
        }
    }

    void ShooterPlayerComponent::rebindReloadedCatalogs()
    {
        const bool bSameWeapons     = GameInstanceSubsystem::findSubsystem<const WeaponCatalog>() == _pBoundWeapons;
        const bool bSameProjectiles = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>() == _pBoundProjectiles;
        if ( bSameWeapons && bSameProjectiles )
            return;
        rebindAttachments();
        _bWeaponModelDirty = SW_TRUE; // 새 정의의 아이템(외형)이 다를 수 있다
    }

    int32 ShooterPlayerComponent::chooseWeaponSlot( const PawnComponent& pawn, const ControlIntent& intent, int32 currentSlot )
    {
        using Internal = ShooterPlayerComponentInternal;
        static const hashed_string s_arrWeaponAction[kWeaponCount]{ "Weapon1", "Weapon2", "Weapon3" };
        static const hashed_string s_switchWeaponButton( Internal::kSwitchWeaponButton );

        int32 nextWeapon = currentSlot;
        for ( int32 weaponIndex = 0; weaponIndex < kWeaponCount; ++weaponIndex )
        {
            if ( intent.wasTriggered( pawn.findButton( s_arrWeaponAction[weaponIndex] ) ) )
                nextWeapon = weaponIndex;
        }
        // SwitchWeapon 은 축(Q는 -1, E는 +1)이라 버튼으로는 "발동"만 온다. 방향은 같은 이름의 아날로그 부호가 정한다.
        const optional<int32> analogIndex            = pawn.findAnalog( s_switchWeaponButton );
        const bool            bWeaponSwitchRequested = intent.wasTriggered( pawn.findButton( s_switchWeaponButton ) ) && analogIndex.has_value() && 0 <= *analogIndex &&
                                                     *analogIndex < ControlIntent::kAnalogCount;
        if ( bWeaponSwitchRequested )
        {
            const float32 direction = intent._arrAnalog[*analogIndex];
            if ( direction > 0.0f )
                nextWeapon = ( currentSlot + 1 ) % kWeaponCount;
            else if ( direction < 0.0f )
                nextWeapon = ( currentSlot + kWeaponCount - 1 ) % kWeaponCount;
        }
        return nextWeapon;
    }

    void ShooterPlayerComponent::applyWeaponIntent( const PawnComponent& pawn, const ControlIntent& intent )
    {
        switchWeapon( chooseWeaponSlot( pawn, intent, _weaponIndex ) );
        static const hashed_string s_reloadButton( ShooterPlayerComponentInternal::kReloadButton );
        if ( intent.wasTriggered( pawn.findButton( s_reloadButton ) ) == false )
            return;
        WeaponState& weapon = _arrWeapon[_weaponIndex];
        switch ( weapon.pressReload() )
        {
            case WeaponReloadResult::Started:
            {
                SW_LOG_INFO_ID( "ShooterPlayer.Reloading", "[Shooter] reloading %#", weapon.getDef()._name.c_str() );
                break;
            }
            case WeaponReloadResult::Perfect:
            {
                SW_LOG_INFO_ID( "ShooterPlayer.ReloadPerfect", "[Shooter] %# 때맞춘 장전", weapon.getDef()._name.c_str() );
                break;
            }
            case WeaponReloadResult::Jammed:
            {
                SW_LOG_INFO_ID( "ShooterPlayer.ReloadJammed", "[Shooter] %# 장전이 걸렸다", weapon.getDef()._name.c_str() );
                break;
            }
            case WeaponReloadResult::Ignored:
            {
                break;
            }
        }
    }

    void ShooterPlayerComponent::applyHandlingIntent( const ShooterGameModeComponent& gameMode, const PawnComponent& pawn, const ControlIntent& intent, float32 step )
    {
        using Internal = ShooterPlayerComponentInternal;
        static const hashed_string s_cycleZeroButton( Internal::kCycleZeroButton );
        static const hashed_string s_flashlightButton( Internal::kFlashlightButton );
        static const hashed_string s_cycleThrowButton( Internal::kCycleThrowButton );
        static const hashed_string s_throwButton( Internal::kThrowButton );
        static const hashed_string s_coverButton( Internal::kCoverButton );
        static const hashed_string s_aimButton( Internal::kAimButton );
        static const hashed_string s_holdBreathButton( Internal::kHoldBreathButton );
        static const hashed_string s_leanLeftButton( Internal::kLeanLeftButton );
        static const hashed_string s_leanRightButton( Internal::kLeanRightButton );

        WeaponState& weapon    = _arrWeapon[_weaponIndex];
        const auto   triggered = [&]( const hashed_string& name )
        { return intent.wasTriggered( pawn.findButton( name ) ); };

        if ( triggered( s_cycleZeroButton ) && weapon.cycleZero() )
            SW_LOG_INFO_ID( "ShooterPlayer.Zeroed", "[Shooter] 영점 %# m", weapon.getZeroDistance() );
        if ( triggered( s_flashlightButton ) )
            _bFlashlight = _bFlashlight == SW_TRUE ? SW_FALSE : SW_TRUE;
        if ( triggered( s_cycleThrowButton ) )
            _throw._throwType = ( _throw._throwType + 1 ) % kThrowCount;
        if ( triggered( s_throwButton ) && isHandsFull( pawn, intent ) == false )
            throwItem( OrientationUtil::computeLookDirection( intent._controlYaw, intent._controlPitch + Internal::kThrowLift ) );
        if ( triggered( s_coverButton ) )
            toggleCover( gameMode );
        updateCover( gameMode );

        WeaponHandling::Input input;
        input._bAim        = _bFlashlight == SW_FALSE && intent.isDown( pawn.findButton( s_aimButton ) );
        input._bHoldBreath = intent.isDown( pawn.findButton( s_holdBreathButton ) );
        input._bMoving     = intent._move.getLengthSquared() > MathUtil::kLooseEpsilon;
        input._bRested     = _bInCover == SW_TRUE;
        input._bLeanLeft   = intent.isDown( pawn.findButton( s_leanLeftButton ) );
        input._bLeanRight  = intent.isDown( pawn.findButton( s_leanRightButton ) );
        _handling.update( GameSeconds{ step }, weapon.getDef(), input );

        // 거리 측정기: 조준선이 닿는 상자 · 바닥까지의 거리
        _aimDistance = 0.0f;
        if ( input._bAim )
        {
            Ray ray;
            ray._origin    = computeAimOrigin();
            ray._direction = OrientationUtil::computeLookDirection( intent._controlYaw, intent._controlPitch );
            float3        normal{};
            const float32 range     = weapon.getShot()._range;
            uint64        blockerID = 0;
            const float32 distance  = Internal::traceSolid( gameMode, ray, range, normal, blockerID );
            _aimDistance            = distance < range ? distance : 0.0f;
        }

        // 숨을 참으면 탄이 닿을 자리를 보인다(스나이퍼 엘리트). 날아가는 탄만이다 — 광선 탄은 조준선이 곧 닿는 자리다. 표시는 틱 뒤에 잰다.
        // 서버가 세운 남의 몸은 보는 화면이 없다. 네트 판의 내 몸(예측)은 혼자 하는 판처럼 보인다.
        const bool bFlying = weapon.getShot()._speed > 0.0f && _bRemoteBody == SW_FALSE;
        if ( _handling.isHoldingBreath() && bFlying )
            _predictAimDirection = computeAimDirection( intent._controlYaw, intent._controlPitch );
    }

    float3 ShooterPlayerComponent::computeAimDirection( float32 yaw, float32 pitch ) const
    {
        const WeaponState&  weapon = _arrWeapon[_weaponIndex];
        const ResolvedShot& shot   = weapon.getShot();
        const float2        sway   = _handling.computeSway( weapon.getDef() );
        float32             lift   = 0.0f;
        const float32       zero   = weapon.getZeroDistance();
        float3              launch{};
        // 영점: 그 거리에서 같은 높이에 맞도록 총구를 든다(광선 탄은 떨어지지 않아 올릴 것이 없다)
        const bool bZeroed = shot._speed > 0.0f && zero > 0.0f &&
                             Ballistics::tryComputeLaunchDirection( float3{}, float3{ 0.0f, 0.0f, zero }, shot._speed, shot._gravityScale, false, launch );
        if ( bZeroed )
            lift = MathUtil::atan2( launch._y, launch._z );
        return OrientationUtil::computeLookDirection( yaw + sway._x, pitch + sway._y + lift );
    }

    void ShooterPlayerComponent::toggleCover( const ShooterGameModeComponent& gameMode )
    {
        using Internal = ShooterPlayerComponentInternal;
        if ( _bInCover == SW_TRUE )
        {
            _bInCover = SW_FALSE;
            return;
        }
        ShooterBodyMovementComponent* pMovement = findMovement();
        if ( pMovement == nullptr )
            return;
        const float3 feet    = pMovement->getFeetPosition()._value;
        float32      nearest = MathUtil::kMaxFloat;
        float3       best{};
        for ( const ShooterArenaBox& box : gameMode.getBoxes() )
        {
            float3 point{};
            float3 normal{};
            if ( box.tryGetCoverFace( feet, Internal::kCoverBodyRadius, _coverReach, feet._y + Internal::kCoverMinHeight, point, normal ) == false )
                continue;
            const float32 distance = ( point - feet ).getLength();
            if ( distance < nearest )
            {
                nearest = distance;
                best    = point;
            }
        }
        if ( nearest == MathUtil::kMaxFloat )
            return;
        pMovement->teleport( AbsolutePosition{ best } );
        _bInCover = SW_TRUE;
    }

    void ShooterPlayerComponent::updateCover( const ShooterGameModeComponent& gameMode )
    {
        using Internal = ShooterPlayerComponentInternal;
        if ( _bInCover == SW_FALSE )
            return;
        const float3 feet = getFeetPosition()._value;
        for ( const ShooterArenaBox& box : gameMode.getBoxes() )
        {
            float3 point{};
            float3 normal{};
            if ( box.tryGetCoverFace( feet, Internal::kCoverBodyRadius, Internal::kCoverBodyRadius + Internal::kCoverSlack, feet._y + Internal::kCoverMinHeight, point, normal ) )
                return;
        }
        _bInCover = SW_FALSE;
    }

    void ShooterPlayerComponent::throwItem( const float3& direction )
    {
        using Internal                        = ShooterPlayerComponentInternal;
        const ProjectileCatalog* pProjectiles = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>();
        const bool               bCannotThrow = _throwSetup._listThrowableID.size() != static_cast<size_t>( kThrowCount ) || _throw._arrThrowCount[_throw._throwType] <= 0 || pProjectiles == nullptr;
        if ( bCannotThrow )
            return;
        const ProjectileDef* pDef = pProjectiles->find( _throwSetup._listThrowableID[static_cast<size_t>( _throw._throwType )].key() );
        if ( pDef == nullptr || pDef->_speed <= 0.0f )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.ThrowableInvalid", "[Shooter] 투척물 %# 번의 탄 정의가 없거나 속도가 0 이다", _throw._throwType );
            return;
        }
        const ResolvedShot shot       = ResolvedShot::resolve( *pDef, vector<ShotModifierDef>{}, vector<ShotModifierDef>{} );
        ProjectileState    projectile = ProjectileState::launch( shot, computeAimOrigin(), direction, PhysicsSubsystem::getConfiguredGravityMagnitude() );
        projectile._payload           = Internal::kThrowPayload + static_cast<uint32>( _throw._throwType );
        (void)_bullets.spawn( projectile );
        --_throw._arrThrowCount[_throw._throwType];
    }

    float3 ShooterPlayerComponent::computeBulletWind( GameObjectManager& manager, Duration sinceShot ) const
    {
        WindSettings settings;
        if ( WindComponent::tryGetWind( manager, settings ) == false )
            return float3{};
        return settings.computeVelocity( getEyePosition(), sinceShot.toSecondsFloat32() ) * _windInfluence;
    }

    void ShooterPlayerComponent::showPredictedImpact( GameObjectManager& manager )
    {
        using Internal                            = ShooterPlayerComponentInternal;
        const float3 direction                    = _predictAimDirection;
        _predictAimDirection                      = float3{}; // 다음 걸음이 다시 쓴다 — 쓰러지거나 숨을 놓으면 비어 있다
        _predictedImpactDistance                  = 0.0f;
        const ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( manager );
        if ( pGameMode == nullptr || direction.getLengthSquared() <= MathUtil::kEpsilon )
            return;
        const ResolvedShot&              loaded     = _arrWeapon[_weaponIndex].getShot();
        const float3                     origin     = computeAimOrigin();
        ProjectileState                  projectile = ProjectileState::launch( loaded, origin, direction, PhysicsSubsystem::getConfiguredGravityMagnitude() );
        const optional<PhysicsLayerMask> mask       = Internal::findLayerMask( manager, _hitboxLayer );
        const vector<BulletRewind>       listNoRewind; // 예상 탄착은 지금의 몸을 본다
        const ShooterShotWorld           world( manager, *pGameMode, mask.value_or( PhysicsLayerMask::makeEmpty() ), getOwner(), computeBulletWind( manager, Duration{} ), nullptr, listNoRewind );
        projectile._payload = static_cast<uint32>( _weaponIndex );
        // shortcut: 숨 참는 동안 프레임마다 탄 걸음 전체를 광선으로 묻는다. 비용이 보이면 조준선이 움직였을 때만 다시 잰다.
        const optional<float3> impact = ProjectileSimulation::predictImpact( projectile, Duration::fromSeconds( Internal::kBulletStep ), Internal::kPredictHorizon, world );
        if ( impact.has_value() == false )
            return;
        _predictedImpactDistance = ( impact.value() - origin ).getLength();
        FeedbackQueue::EffectRequest marker;
        marker._position = impact.value();
        marker._size     = MathUtil::max( Internal::kPredictMarkerSize, _predictedImpactDistance * Internal::kPredictMarkerSizePerMeter );
        marker._color    = _predictMarkerColor;
        marker._lifetime = Internal::kPredictMarkerLifetime;
        _feedbackQueue->addEffect( marker );
    }

    void ShooterPlayerComponent::stepBullets( GameObjectManager& manager, float32 seconds )
    {
        using Internal = ShooterPlayerComponentInternal;
        burnFireZone( manager );
        ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( manager );
        const bool                bIdle     = pGameMode == nullptr || seconds <= 0.0f || _bullets.getProjectiles().empty();
        if ( bIdle )
            return;
        const optional<PhysicsLayerMask> mask       = Internal::findLayerMask( manager, _hitboxLayer );
        const float3                     wind       = computeBulletWind( manager, Duration::fromSeconds( _timeSinceShot ) );
        ShooterNetPawnComponent*         pNetPawn   = findNetPawn( manager );
        const bool                       bRewound   = pNetPawn != nullptr && pNetPawn->isServer();
        const bool                       bPredicted = pNetPawn != nullptr && pNetPawn->isClient();
        GameObject&                      owner      = getOwner();
        const ShooterShotWorld           world( manager, *pGameMode, mask.value_or( PhysicsLayerMask::makeEmpty() ), owner, wind, bRewound ? pNetPawn : nullptr, _listBulletRewind );
        float32                          left = seconds; // 남은 시간을 걸음만큼씩 덜며 돈다(셈을 바꾸지 않아 걸음 길이가 그대로다)
        while ( left > 0.0f )
        {
            for ( const ProjectileEvent& event : _bullets.step( MathUtil::min( left, Internal::kBulletStep ), world ) )
            {
                const ProjectileState& projectile = event._projectile;
                if ( projectile._payload >= Internal::kThrowPayload )
                {
                    if ( projectile._bAlive == SW_FALSE )
                        burst( manager, static_cast<int32>( projectile._payload - Internal::kThrowPayload ), projectile._position );
                    continue;
                }
                const bool bNotAHit = event._type != ProjectileEvent::Type::Hit || projectile._payload >= static_cast<uint32>( kWeaponCount );
                if ( bNotAHit )
                    continue;
                const ResolvedShot& shot      = _arrWeapon[projectile._payload].getShot();
                const float3        direction = float3{ projectile._velocity }.normalized();
                SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeTracer( projectile._previousPosition, event._hit._position ) );
                if ( shot._tracerWidth > 0.0f )
                    _feedbackQueue->addTracer( FeedbackQueue::TracerRequest{ shot._tracerColor, projectile._previousPosition, event._hit._position, shot._tracerWidth } );
                if ( event._hit._type == ProjectileHitType::Surface )
                {
                    FeedbackQueue::EffectRequest effect;
                    effect._position = event._hit._position;
                    effect._color    = shot._tracerColor;
                    effect._lifetime = _hitEffectLifetime;
                    _feedbackQueue->addEffect( effect );
                    _feedbackQueue->getSounds().queueEvent( _hitCoverSound );
                    if ( bPredicted == false )
                        strikeProp( manager, event._hit._objectID, shot.computeDamage( projectile._travelled, false ) );
                    continue;
                }
                CharacterHitResult rayHit;
                Ray                probe;
                probe._origin        = event._hit._position - direction * Internal::kProbeBack; // 맞은 면 바로 앞에서 다시 물어 히트 존을 얻는다
                probe._direction     = direction;
                const bool    bFound = world.traceBody( probe, Internal::kProbeLength, projectile._id, rayHit );
                const float32 damage = shot.computeDamage( projectile._travelled, false );
                if ( bFound == false || bPredicted )
                    continue;
                ShooterEnemyComponent* pEnemy = rayHit._pObject->getComponent<ShooterEnemyComponent>();
                if ( pEnemy == nullptr )
                {
                    // 다른 플레이어는 서버의 되감은 캡슐로만 맞는다(사격의 `resolveShots` 와 같다).
                    ShooterPlayerComponent* pVictim = bRewound ? rayHit.findMutableObject( manager )->getComponent<ShooterPlayerComponent>() : nullptr;
                    if ( pVictim != nullptr && strikePlayer( *pNetPawn, *pVictim, damage ) )
                    {
                        pNetPawn->recordRewoundBulletHit();
                        ++_hitCount;
                        showEnemyHit();
                        raiseMarker( pVictim->isAlive() ? kMarkerHit : kMarkerKill );
                    }
                    continue;
                }
                const bool    bAlive = pEnemy->isAlive();
                const HitInfo hit    = CharacterHitResult::makeHitInfo( rayHit, &owner, direction, damage, _shotImpulse );
                CharacterHitResult::deliverHit( *rayHit.findMutableObject( manager ), hit );
                if ( bAlive == false )
                    continue;
                if ( bRewound )
                    pNetPawn->recordRewoundBulletHit();
                ++_hitCount;
                showEnemyHit();
                if ( pEnemy->isDead() )
                    raiseMarker( kMarkerKill );
                else
                    raiseMarker( hit._damageMultiplier > 1.0f ? kMarkerHead : kMarkerHit );
                if ( pEnemy->isDead() )
                {
                    // 날아간 탄의 처치 — 곧은 탄도선으로 기록한다(낙차는 연출에 싣지 않는다).
                    KillcamHit killcamHit;
                    killcamHit._position = event._hit._position;
                    killcamHit._target   = rayHit._pObject->getHandle();
                    killcamHit._zone     = hit._zone;
                    killcamHit._distance = projectile._travelled;
                    killcamHit._bKilled  = SW_TRUE;
                    killcamHit.captureSkeleton( *rayHit._pObject );
                    KillcamShot record;
                    record.begin( event._hit._position - direction * projectile._travelled, direction );
                    (void)record.addHit( killcamHit );
                    record.finish( event._hit._position );
                    recordKillcamShot( manager, record );
                }
            }
            // 걸음마다 날아간 선분이 연막에 구멍을 내고 근처 적을 제압한다
            for ( const ProjectileState& projectile : _bullets.getProjectiles() )
            {
                if ( projectile._payload >= static_cast<uint32>( kWeaponCount ) )
                    continue;
                SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeTracer( projectile._previousPosition, projectile._position ) );
                if ( bPredicted == false )
                    suppressEnemies( manager, projectile._previousPosition, projectile._position, _arrWeapon[projectile._payload].getDef() );
            }
            left -= Internal::kBulletStep;
        }
        VectorUtil::removeIf( _listBulletRewind, [this]( const BulletRewind& rewind )
        { return VectorUtil::findBy<&ProjectileState::_id>( _bullets.getProjectiles(), rewind._bulletID ) == nullptr; } );
        for ( const ProjectileState& projectile : _bullets.getProjectiles() )
        {
            if ( projectile._payload >= static_cast<uint32>( kWeaponCount ) )
                continue;
            const ResolvedShot& shot = _arrWeapon[projectile._payload].getShot();
            if ( shot._tracerWidth > 0.0f )
                _feedbackQueue->addTracer( FeedbackQueue::TracerRequest{ shot._tracerColor, projectile._previousPosition, projectile._position, shot._tracerWidth } );
        }
    }

    void ShooterPlayerComponent::burst( GameObjectManager& manager, int32 type, const float3& position )
    {
        const ProjectileDef* pDef = findThrowableDef( type );
        if ( pDef == nullptr )
            return;
        const float32                radius = pDef->_blastRadius;
        FeedbackQueue::EffectRequest effect;
        effect._position = position;
        effect._color    = pDef->_tracerColor;
        effect._size     = radius;
        effect._lifetime = _hitEffectLifetime;
        if ( type == kThrowSmoke )
        {
            // 시야 차단 · 탄 구멍은 연막 프리팹(SmokeCloudComponent)이 하고, 구는 볼륨 안개가 꺼진 씬에서 보이는 모습이다.
            spawnThrown( manager, _throwSetup._smokePrefab, position );
            effect._size     = radius * 2.0f;
            effect._lifetime = _throwSetup._smokeDuration;
        }
        else if ( type == kThrowFire )
        {
            _throw._firePosition = position;
            _throw._fireZone.start( _throwSetup._fireDuration );
            _throw._fireTick.clear();
        }
        else if ( type == kThrowFlash )
        {
            // 눈멂 · 굉음 · 연막 구멍은 섬광탄 프리팹(FlashbangComponent)이 한다
            spawnThrown( manager, _throwSetup._flashPrefab, position );
        }
        else
        {
            SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeBlast( position, radius ) );
            const bool bHit = hurtEnemies( manager, position, radius, pDef->_damage );
            if ( bHit )
                recordMeleeHit(); // 쏜 발이 아니라 명중률에서 빠지는 몫이다
            // 파편이 닿은 드럼통 · 가스통도 피해를 받는다
            for ( ExplosiveBarrelComponent* pBarrel : manager.getComponentRegistry().getAll<ExplosiveBarrelComponent>() )
            {
                const SceneComponent* pScene = pBarrel->getOwner().getPrimarySceneComponent();
                if ( pScene != nullptr && float3::getDistance( pScene->getWorldPosition(), position ) <= radius )
                    strikeProp( manager, pBarrel->getOwner().getObjectID(), pDef->_damage );
            }
            const float32 selfDistance = ( getEyePosition() - position ).getLength();
            if ( selfDistance < radius )
                takeDamage( pDef->_damage * ShooterPlayerComponentInternal::kSelfBlastScale * GimmickUtil::computeBlastScale( selfDistance, radius, 0.0f ) );
        }
        _feedbackQueue->addEffect( effect );
    }

    void ShooterPlayerComponent::strikeProp( GameObjectManager& manager, uint64 objectID, float32 damage ) const
    {
        GameObject* pObject = objectID != 0 ? manager.findGameObjectByID( objectID ) : nullptr;
        if ( pObject == nullptr || pObject->getComponent<GimmickTriggerComponent>() == nullptr )
            return;
        ExplosiveBarrelComponent* pBarrel = pObject->getComponent<ExplosiveBarrelComponent>();
        if ( pBarrel != nullptr )
            pBarrel->setInstigator( getOwner().getHandle() );
        GimmickUtil::applyDamage( *pObject, &getOwner(), hashed_string( "Bullet" ), damage );
    }

    void ShooterPlayerComponent::spawnThrown( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const float3& position )
    {
        GameObject*     pObject = PrefabCache::spawnInScene( manager, prefab, SpawnLifetime::Derived, "ThrownEffect" );
        SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.ThrownPrefabInvalid", "[Shooter] 투척물 프리팹 '%#' 을 세우지 못했다(경로 · 씬 컴포넌트)", prefab.c_str() );
            return;
        }
        pScene->setLocalPosition( position );
        _throw._listThrownObject.push_back( pObject->getHandle() );
    }

    const ProjectileDef* ShooterPlayerComponent::findThrowableDef( int32 type ) const
    {
        const ProjectileCatalog* pProjectiles = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>();
        const bool               bUnknownType = type < 0 || type >= kThrowCount || _throwSetup._listThrowableID.size() != static_cast<size_t>( kThrowCount ) || pProjectiles == nullptr;
        return bUnknownType ? nullptr : pProjectiles->find( _throwSetup._listThrowableID[static_cast<size_t>( type )].key() );
    }

    void ShooterPlayerComponent::refillThrows()
    {
        for ( int32& count : _throw._arrThrowCount )
        {
            count = _throwSetup._listThrowableID.empty() ? 0 : _throwSetup._throwsPerType;
        }
    }

    void ShooterPlayerComponent::destroyThrownObjects()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            pManager->destroyGameObjects( _throw._listThrownObject );
        _throw._listThrownObject.clear();
    }

    void ShooterPlayerComponent::suppressEnemies( GameObjectManager& manager, const float3& from, const float3& to, const WeaponDef& weapon )
    {
        const ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( manager );
        if ( pGameMode == nullptr )
            return;
        for ( uint32 index = 0; index < pGameMode->getEnemyCount(); ++index )
        {
            ShooterEnemyComponent* pEnemy = ShooterEnemyComponent::findOn( manager, pGameMode->getEnemyObject( index ) );
            const SceneComponent*  pScene = pEnemy != nullptr ? pEnemy->getOwner().getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                continue;
            const float3 body = pScene->getWorldPosition() + float3{ 0.0f, ShooterPlayerComponentInternal::kBodyCenterHeight, 0.0f };
            if ( weapon.isSuppressing( from, to, body ) )
                pEnemy->suppress();
        }
    }

    bool ShooterPlayerComponent::hurtEnemies( GameObjectManager& manager, const float3& center, float32 radius, float32 damage )
    {
        ShooterNetPawnComponent*        pNetPawn  = findNetPawn( manager );
        const ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( manager );
        const bool                      bNoRight  = pGameMode == nullptr || radius <= 0.0f || ( pNetPawn != nullptr && pNetPawn->isClient() ); // 클라이언트는 서버가 정한다
        if ( bNoRight )
            return false;
        bool bHit = false;
        for ( uint32 index = 0; index < pGameMode->getEnemyCount(); ++index )
        {
            const ShooterEnemyComponent* pEnemy = ShooterEnemyComponent::findOn( manager, pGameMode->getEnemyObject( index ) );
            const SceneComponent*        pScene = pEnemy != nullptr ? pEnemy->getOwner().getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr || pEnemy->isAlive() == false )
                continue;
            const float3  body     = pScene->getWorldPosition() + float3{ 0.0f, ShooterPlayerComponentInternal::kBodyCenterHeight, 0.0f };
            const float32 distance = ( body - center ).getLength();
            if ( distance > radius )
                continue;
            HitInfo hit;
            hit._pInstigator = &getOwner();
            hit._point       = body;
            hit._direction   = distance > MathUtil::kEpsilon ? ( body - center ) * ( 1.0f / distance ) : float3{ 0.0f, 1.0f, 0.0f };
            hit._damage      = damage * GimmickUtil::computeBlastScale( distance, radius, GimmickUtil::kFragmentEdgeScale );
            hit._impulse     = _shotImpulse;
            CharacterHitResult::deliverHit( pEnemy->getOwner(), hit );
            bHit = true;
            if ( pEnemy->isDead() )
                raiseMarker( kMarkerKill );
        }
        return bHit;
    }

    void ShooterPlayerComponent::burnFireZone( GameObjectManager& manager )
    {
        const bool bNotBurning = _throw._fireZone.isActive() == false || _throw._fireTick.isActive();
        if ( bNotBurning )
            return;
        const ProjectileDef* pDef = findThrowableDef( kThrowFire );
        if ( pDef == nullptr )
            return;
        _throw._fireTick.start( ShooterPlayerComponentInternal::kFireTick );
        (void)hurtEnemies( manager, _throw._firePosition, pDef->_blastRadius, pDef->_damage );
        FeedbackQueue::EffectRequest fire;
        fire._position = _throw._firePosition;
        fire._color    = pDef->_tracerColor;
        fire._size     = pDef->_blastRadius;
        fire._lifetime = ShooterPlayerComponentInternal::kFireTick;
        _feedbackQueue->addEffect( fire );
    }

    void ShooterPlayerComponent::applyFlashlight()
    {
        static const hashed_string s_flashlightName( ShooterPlayerComponentInternal::kFlashlightName );
        SpotLightComponent*        pLight = getOwner().findComponentByName<SpotLightComponent>( s_flashlightName );
        if ( pLight != nullptr )
            pLight->setActive( _bFlashlight == SW_TRUE );
    }

    void ShooterPlayerComponent::fireWeapon( const ShooterGameModeComponent& gameMode, FirstPersonCameraComponent& camera, const float3& aimDirection, ControlViewTick viewTick, bool bJustPressed )
    {
        WeaponState& weapon = _arrWeapon[_weaponIndex];
        Ray          aim;
        aim._origin    = computeAimOrigin();
        aim._direction = aimDirection;
        WeaponState::Shot shot;
        // 블라인드 파이어: 숨은 채 쏘면 총만 상자 위로 올리고 크게 흩어진다(조준하면 몸을 내민다)
        const WeaponDef& def         = weapon.getDef();
        const bool       bBlind      = _bInCover == SW_TRUE && _handling.getAimBlend() < ShooterPlayerComponentInternal::kPeekBlend;
        float32          spreadScale = _handling.getSpreadScale( def );
        if ( bBlind )
        {
            spreadScale *= def._blindSpreadScale;
            aim._origin._y += computeEyeHeight() * ( 1.0f / ShooterPlayerComponentInternal::kCoverEyeScale - 1.0f ) + ShooterPlayerComponentInternal::kBlindRaise;
        }
        const WeaponFireResult result = weapon.pullTrigger( aim, bJustPressed, shot, spreadScale );
        if ( result == WeaponFireResult::Overheated && bJustPressed )
            SW_LOG_INFO_ID( "ShooterPlayer.Overheated", "[Shooter] %# 과열 - 식을 때까지 쏘지 못한다", def._name.c_str() );
        else if ( result == WeaponFireResult::EmptyMagazine )
            SW_LOG_INFO_ID( "ShooterPlayer.EmptyReloadingReserve", "[Shooter] %# empty - reloading (%# in reserve)", weapon.getDef()._name.c_str(), weapon.getReserveAmmo() );
        else if ( result == WeaponFireResult::OutOfAmmo && bJustPressed )
            SW_LOG_INFO_ID( "ShooterPlayer.OutAmmoSwitchWeapons", "[Shooter] %# is out of ammo - switch weapons", weapon.getDef()._name.c_str() );
        if ( result != WeaponFireResult::Fired )
            return;

        ++_shotCount;
        _timeSinceShot = 0.0f;
        float3     muzzle;
        const bool bHasMuzzle = _bRemoteBody == SW_FALSE && tryGetMuzzlePosition( muzzle ); // 서버가 세운 몸은 보는 화면이 없다
        // 총구 섬광은 총구에 잠깐 빛나는 구다. 총구가 없으면(오류를 남겼다) 섬광 · 탄도선 없이 판정만 한다.
        if ( bHasMuzzle )
        {
            FeedbackQueue::EffectRequest flash;
            flash._position = muzzle;
            flash._size     = _bFirstPerson == SW_TRUE ? ShooterPlayerComponentInternal::kFirstPersonFlashSize : ShooterPlayerComponentInternal::kThirdPersonFlashSize;
            flash._color    = _muzzleFlashColor;
            flash._lifetime = ShooterPlayerComponentInternal::kMuzzleFlashLifetimeSeconds;
            _feedbackQueue->addEffect( flash );
        }
        // 판정은 눈에서 한다. 상자 · 바닥까지는 여기서 재고, 적(물리 히트박스)은 틱이 끝난 뒤 그 거리 안에서 묻는다(resolveShots).
        const ResolvedShot&                 loaded    = weapon.getShot();
        const ShooterBodyMovementComponent* pMovement = findMovement();
        // 네트에서도 날아가는 탄은 날아간다 — 클라이언트는 탄도를 예측하고 서버는 쏜 사람이 보던 지연만큼 되감아 맞힌다.
        // shortcut: 남이 쏜 탄은 복제하지 않아 화면에 보이지 않는다. 보여야 하면 `_bullets` 를 복제한다.
        const bool               bBallistic = loaded._speed > 0.0f;
        const float32            gravity    = bBallistic ? PhysicsSubsystem::getConfiguredGravityMagnitude() : 0.0f;
        const bool               bNetDriven = pMovement != nullptr && pMovement->isNetDriven();
        GameObjectManager*       pManager   = bBallistic && bNetDriven ? findMutableManager() : nullptr;
        ShooterNetPawnComponent* pNetPawn   = pManager != nullptr ? findNetPawn( *pManager ) : nullptr;
        for ( const Ray& ray : shot._listRay )
        {
            if ( bBallistic )
            {
                ProjectileState projectile = ProjectileState::launch( loaded, ray._origin, ray._direction, gravity );
                projectile._payload        = static_cast<uint32>( _weaponIndex );
                projectile._pierceLeft     = 0; // shortcut: 날아가는 탄은 꿰뚫지 · 튕기지 않는다. 그런 탄이 필요해지면 `sweep` 이 `hasHit` 을 건너뛰게 한다
                projectile._bounceLeft     = 0;
                const uint32 bulletID      = _bullets.spawn( projectile );
                if ( pNetPawn != nullptr && pNetPawn->isServer() )
                    _listBulletRewind.push_back( BulletRewind{ bulletID, pNetPawn->computeRewindTicks( viewTick ) } );
                continue;
            }
            PendingShot pending;
            pending._ray           = ray;
            pending._muzzle        = muzzle;
            pending._projectileID  = loaded._id;
            pending._tracerColor   = loaded._tracerColor;
            pending._tracerWidth   = loaded._tracerWidth;
            pending._coverDistance = ShooterPlayerComponentInternal::traceSolid( gameMode, ray, loaded._range, pending._coverNormal, pending._coverBlockerID );
            pending._range         = loaded._range;
            pending._weaponIndex   = _weaponIndex;
            pending._pierceCount   = loaded._pierceCount;
            pending._volley        = _shotCount;
            pending._viewTick      = viewTick;
            pending._bHasMuzzle    = bHasMuzzle;
            _listPendingShot.push_back( pending );
        }
        // 반동은 위로 튀고 옆으로 살짝 흔든다.
        const float32 recoilScale = _handling.isRested() ? def._restedRecoilScale : 1.0f;
        _lastShotRecoil           = shot._recoilPitch.radians() * recoilScale;
        camera.addRecoil( _lastShotRecoil, shot._recoilYaw.radians() * recoilScale );
        // 총성 — 같은 오브젝트의 AI 자극 원천으로 낸다(다음 틱에 거둔다). 원천이 없는 플레이어는 소리를 내지 않는다.
        _shotNoiseRadius                     = def._noiseRadius;
        AIStimulusSourceComponent* pStimulus = getOwner().getComponent<AIStimulusSourceComponent>();
        if ( pStimulus != nullptr )
        {
            pStimulus->reportNoise( _shotNoiseRadius );
            _bNoiseHeld = SW_TRUE;
        }
    }

    void ShooterPlayerComponent::resolveShots( GameObjectManager& manager )
    {
        using Internal = ShooterPlayerComponentInternal;
        if ( _listPendingShot.empty() )
            return;
        const optional<PhysicsLayerMask> foundHitboxMask = Internal::findLayerMask( manager, _hitboxLayer );
        const bool                       bHasMask        = foundHitboxMask.has_value();
        const PhysicsLayerMask           hitboxMask      = foundHitboxMask.value_or( PhysicsLayerMask::makeEmpty() ); // 없으면 광선을 쏘지 않는다(`bHasMask`)
        if ( bHasMask == false )
            SW_LOG_ERROR_ID( "ShooterPlayer.HitboxLayerNotPhysics", "Hitbox layer '%#' is not in the physics settings - shots cannot hit enemies", _hitboxLayer.c_str() );
        GameObject&                              owner         = getOwner();
        const uint64                             ownerID       = getOwnerObjectID();
        const ProjectileCatalog*                 pProjectiles  = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>();
        const SharedAssetRef<SurfaceTypeCatalog> pSurfaceTable = SurfaceTypeCatalog::findDefault(); // 못 읽으면 까닭을 남기고 탄착 섬광만 없다
        // 네트: 서버는 쏜 클라이언트가 보던 시각으로 되감아 정하고(랙 보정), 클라이언트는 탄도선 · 탄착만 예측한다 — 맞음을 전달하지 않는다.
        ShooterNetPawnComponent* pNetPawn   = findNetPawn( manager );
        const bool               bRewound   = pNetPawn != nullptr && pNetPawn->isServer();
        const bool               bPredicted = pNetPawn != nullptr && pNetPawn->isClient();
        size_t                   shotHead   = 0;
        while ( shotHead < _listPendingShot.size() )
        {
            // 한 방아쇠(산탄은 광선 여럿)에 소리 · 맞음 수는 하나만 낸다. 적을 맞혔으면 쇳소리, 상자나 벽을 맞혔으면 나무 소리다.
            const uint32 volley    = _listPendingShot[shotHead]._volley;
            bool         bAnyHit   = false;
            bool         bHitCover = false;
            for ( ; shotHead < _listPendingShot.size() && _listPendingShot[shotHead]._volley == volley; ++shotHead )
            {
                const PendingShot&   shot        = _listPendingShot[shotHead];
                const ProjectileDef* pProjectile = pProjectiles != nullptr ? pProjectiles->find( shot._projectileID ) : nullptr;
                float32              distance    = shot._coverDistance;
                bool                 bHitBody    = false;
                float3               hitNormal   = shot._coverNormal; ///< 탄이 멈춘 면의 밖 법선(몸이면 히트박스 면, 아니면 상자 · 바닥 면)
                uint64               hitBodyID   = 0;                 ///< 탄이 멈춘 몸의 오브젝트(몸에 멈췄을 때만)
                // 관통: 맞은 적 바로 뒤에서 남은 선분을 다시 묻는다(언리얼 SweepMulti 처럼 한 발의 명중을 차례로 모은다). 관통 수가 다하면 그 몸에서 멈추고,
                // 더 맞을 적이 없으면 상자 · 바닥 · 사거리까지 간다. 명중은 킬캠 기록(판정 결과)으로도 남는다 — 연출은 다시 판정하지 않는다.
                KillcamShot record;
                record.begin( shot._ray._origin, shot._ray._direction );
                Ray     segment     = shot._ray;
                float32 travelled   = 0.0f;
                uint64  ignoreID    = ownerID;
                int32   piercesLeft = shot._pierceCount;
                bool    bPierced    = false;
                for ( ;; )
                {
                    CharacterHitResult      rayHit;
                    const float32           maxDistance = shot._coverDistance - travelled;
                    const bool              bRayHit     = bHasMask && maxDistance > 0.0f &&
                                                          ( bRewound ? pNetPawn->raycastRewound( manager, owner, segment, maxDistance, hitboxMask, ignoreID, shot._viewTick, rayHit )
                                                                     : CharacterHitResult::raycast3D( manager, segment._origin, segment._direction, maxDistance, hitboxMask, ignoreID, rayHit ) );
                    ShooterEnemyComponent*  pEnemy      = bRayHit && rayHit._pObject != nullptr ? rayHit._pObject->getComponent<ShooterEnemyComponent>() : nullptr;
                    ShooterPlayerComponent* pVictim     = bRewound && bRayHit && pEnemy == nullptr ? rayHit.findMutableObject( manager )->getComponent<ShooterPlayerComponent>() : nullptr; // 다른 플레이어는 되감은 캡슐로만 맞는다
                    if ( pEnemy == nullptr && pVictim == nullptr )
                    {
                        if ( bPierced )
                        {
                            // 꿰뚫은 뒤 더 맞을 적이 없다 — 탄은 막는 것까지 간다.
                            distance  = shot._coverDistance;
                            bHitBody  = false;
                            hitNormal = shot._coverNormal;
                        }
                        break;
                    }
                    const float32 hitDistance = travelled + rayHit._distance;
                    const float32 damage      = _arrWeapon[shot._weaponIndex].getShot().computeDamage( hitDistance, false );
                    distance                  = hitDistance;
                    bHitBody                  = true;
                    hitNormal                 = rayHit._normal;
                    hitBodyID                 = rayHit._pObject->getObjectID();
                    KillcamHit killcamHit;
                    killcamHit._position = rayHit._point;
                    killcamHit._target   = rayHit._pObject->getHandle();
                    killcamHit._distance = hitDistance;
                    if ( pVictim != nullptr )
                    {
                        const bool bHitLanded = strikePlayer( *pNetPawn, *pVictim, damage );
                        bAnyHit               = bAnyHit || bHitLanded;
                        killcamHit._bKilled   = bHitLanded && pVictim->isAlive() == false ? SW_TRUE : SW_FALSE;
                    }
                    else if ( bPredicted == false )
                    {
                        // 쓰러진 적(래그돌)도 맞고 밀린다 — 맞음 수 · 맞음 표시는 산 적만 센다.
                        const bool    bAlive = pEnemy->isAlive();
                        const HitInfo hit    = CharacterHitResult::makeHitInfo( rayHit, &owner, shot._ray._direction, damage, _shotImpulse );
                        CharacterHitResult::deliverHit( *rayHit.findMutableObject( manager ), hit );
                        bAnyHit             = bAnyHit || bAlive;
                        killcamHit._zone    = hit._zone;
                        killcamHit._bKilled = bAlive && pEnemy->isDead() ? SW_TRUE : SW_FALSE;
                        if ( killcamHit._bKilled == SW_TRUE )
                        {
                            raiseMarker( kMarkerKill );
                            killcamHit.captureSkeleton( *rayHit._pObject ); // 래그돌이 자세를 바꾸기 전 — X선 연출이 그린다
                        }
                        else if ( bAlive && hit._damageMultiplier > 1.0f )
                        {
                            raiseMarker( kMarkerHead );
                        }
                        // 탄의 맞음 동작은 맞은 적의 태그 문맥으로 부른다(상태 이상 · 표시 같은 탄 고유 반응).
                        const GameObject& enemyObject   = pEnemy->getOwner();
                        const bool        bHasHitAction = pProjectile != nullptr && pProjectile->_listHitAction.empty() == false;
                        if ( bHasHitAction )
                        {
                            ActionContext context;
                            context._world.set<SubjectTagsSlot>( &enemyObject.getTags() );
                            context._pOwner = this;
                            ProjectileDef::runHitActions( pProjectile->_listHitAction, context );
                        }
                    }
                    (void)record.addHit( killcamHit ); // 상한(`KillcamShot::kMaxHits`)을 넘는 명중은 연출에 싣지 않는다
                    if ( piercesLeft <= 0 )
                        break;
                    --piercesLeft;
                    bPierced                      = true;
                    constexpr float32 kPierceStep = 0.01f; // 맞은 면 바로 뒤에서 다시 묻는다(같은 몸은 ignoreID 로 건너뛴다)
                    segment._origin               = rayHit._point + shot._ray._direction * kPierceStep;
                    travelled                     = hitDistance + kPierceStep;
                    ignoreID                      = rayHit._pObject->getObjectID();
                }
                record.finish( shot._ray.getPoint( distance ) );
                recordKillcamShot( manager, record );
                const float3 end = shot._ray.getPoint( distance );
                SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeTracer( shot._ray._origin, end ) ); // 탄도가 지난 자리의 연막이 잠시 걷힌다
                if ( bPredicted == false )
                    suppressEnemies( manager, shot._ray._origin, end, _arrWeapon[shot._weaponIndex].getDef() );
                // 탄도선은 총구에서 맞은 위치까지 이은 선이다. 색 · 두께는 탄의 궤적이다. 1인칭이면 시점 총의 총구라 총 앞에서 시작해 화면에 보인다.
                if ( shot._bHasMuzzle )
                {
                    _feedbackQueue->addTracer( FeedbackQueue::TracerRequest{ shot._tracerColor, shot._muzzle, end, shot._tracerWidth } );
                    _lastTracerWidth      = shot._tracerWidth;
                    _lastTracerStartAhead = ( shot._muzzle - shot._ray._origin ).dot( shot._ray._direction );
                }
                // 탄착 효과는 탄과 표면의 조합이다(표면 종류 표의 탄 맞음 줄). 표면 종류는 이 게임이 정한다: 적의 몸은 Flesh, 상자 · 바닥은 Default.
                // shortcut: 맞은 콜라이더의 물리 재질(SurfaceSample::resolveHit)이 아니라 몸 · 엄폐 둘로 묻는다 — 아레나 소품마다 재질을 적으면 그 재질로 바꾼다.
                const SurfaceTypeDef* const pSurface =
                    pProjectile != nullptr && pSurfaceTable != nullptr ? pSurfaceTable->findType( hashed_string( bHitBody ? kSurfaceBody : kSurfaceCover ) ) : nullptr;
                const SurfaceReactionDef* pImpact = nullptr;
                if ( pSurface != nullptr )
                {
                    const uint32 seed = RandomMix::hashCoord( static_cast<int32>( volley ), static_cast<int32>( shotHead ), RandomMix::kGoldenRatio32 );
                    pImpact           = pSurface->findReaction( SurfaceEvent::ProjectileHit, false, pProjectile->_tags,
                                                                SurfaceContact::make( shot._ray._direction * pProjectile->_speed, hitNormal, seed ) );
                }
                if ( distance < shot._range && pImpact != nullptr )
                {
                    FeedbackQueue::EffectRequest effect;
                    effect._position = end;
                    effect._size     = pImpact->_effectSize;
                    effect._color    = pImpact->_effectColor;
                    effect._lifetime = _hitEffectLifetime;
                    _feedbackQueue->addEffect( effect );
                    ++_impactCount;
                    // 줄의 소리 · .vfx · 물결 · 데칼은 발걸음 · 충돌과 같은 `play` 로 낸다. 위의 섬광만 이 게임이 줄의 색 · 크기로 그린다.
                    SurfaceReactionSubsystem::PlayDesc desc;
                    desc._point          = end;
                    desc._effectPoolSize = pSurfaceTable->_stepEffectPoolSize;
                    desc._bDecal         = pImpact->_decal.empty() == false &&
                                           Internal::tryResolveHitDecalSurface( manager, hitNormal, bHitBody ? hitBodyID : 0, shot._ray._direction, _bodyDecalReach, _listDecalCastScratch, desc );
                    manager.getSubsystem<SurfaceReactionSubsystem>().play( *pImpact, desc );
                }
                if ( bHitBody == false && bPredicted == false )
                    strikeProp( manager, shot._coverBlockerID, _arrWeapon[shot._weaponIndex].getShot().computeDamage( distance, false ) );
                if ( distance < shot._range )
                    bHitCover = bHitCover || ( bHitBody == false && manager.getWorldOrigin().toAbsolute( end )._y > ShooterPlayerComponentInternal::kCoverHitHeight );
            }
            if ( bAnyHit )
            {
                ++_hitCount;
                showEnemyHit();
            }
            else if ( bHitCover )
            {
                _feedbackQueue->getSounds().queueEvent( _hitCoverSound );
            }
        }
        _listPendingShot.clear();
    }

    void ShooterPlayerComponent::recordKillcamShot( GameObjectManager& manager, const KillcamShot& record )
    {
        KillcamComponent* pKillcam = record.getHits().empty() ? nullptr : KillcamComponent::findInScene( manager ); // 씬에 킬캠이 없으면 기록하지 않는다
        if ( pKillcam == nullptr )
            return;
        pKillcam->recordShot( record );
        const bool bLocalSolo = findControllerType() == PawnControllerType::Player && SceneNetContextSubsystem::findBoundFor( *this ) == nullptr;
        for ( const KillcamHit& hit : record.getHits() )
        {
            if ( hit._bKilled == SW_FALSE || isKillcamWorthy( bLocalSolo, getAdsBlend(), hit._distance, _killcamDistance ) == false )
                continue;
            _bKillcamTriggered = pKillcam->play( record ) ? SW_TRUE : SW_FALSE;
            return;
        }
    }

    vector<GameObjectHandle>& ShooterPlayerComponent::getMeleeHitTargets()
    {
        return _meleeSweep->getHitTargets();
    }

    void ShooterPlayerComponent::resolveMelee( GameObjectManager& manager )
    {
        if ( _meleeSweep->getSwings().empty() )
            return;
        const optional<PhysicsLayerMask> foundHitboxMask = ShooterPlayerComponentInternal::findLayerMask( manager, _hitboxLayer );
        if ( foundHitboxMask.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.MeleeHitboxLayerNotPhysics", "Hitbox layer '%#' is not in the physics settings - melee cannot hit enemies", _hitboxLayer.c_str() );
            _melee._bMeleeActive = SW_FALSE;
            _meleeSweep->clearSwings();
            return;
        }
        MeleeHitParams params{ *foundHitboxMask };
        params._type                      = hashed_string( ShooterPlayerComponentInternal::kMeleeButton );
        params._radius                    = _meleeSetup._meleeRadius;
        params._damage                    = _meleeSetup._meleeDamage;
        params._impulse                   = _meleeSetup._meleeImpulse;
        ShooterNetPawnComponent* pNetPawn = findNetPawn( manager );
        for ( const MeleeSweep::PendingSwing& swing : _meleeSweep->getSwings() )
        {
            _meleeSweep->placeBlade( swing, _meleeSetup._meleeArc, _meleeSetup._meleeReach );
            params._step    = swing._step;
            bool bHitLanded = _meleeSweep->sweepEnemies( manager, getOwner(), params, _melee._listMeleePrevious, pNetPawn );
            if ( pNetPawn != nullptr && pNetPawn->isServer() )
            {
                // 다른 플레이어는 히트박스가 없다 — 사격과 같은 되감은 캡슐로 판정한다. 창 하나에 한 번이다.
                vector<GameObjectHandle> listPlayer;
                pNetPawn->collectRewoundMelee( manager, getOwner(), _melee._listMeleePrevious, _meleeSweep->getBlade(), _meleeSetup._meleeRadius, swing._viewTick, listPlayer );
                for ( const GameObjectHandle target : listPlayer )
                {
                    GameObject*             pTarget = manager.resolveGameObject( target );
                    ShooterPlayerComponent* pVictim = pTarget != nullptr ? pTarget->getComponent<ShooterPlayerComponent>() : nullptr;
                    if ( pVictim == nullptr || VectorUtil::addUnique( _meleeSweep->getHitTargets(), target ) == false )
                        continue;
                    bHitLanded = strikePlayer( *pNetPawn, *pVictim, _meleeSetup._meleeDamage ) || bHitLanded;
                }
            }
            if ( bHitLanded )
                recordMeleeHit();
            _meleeSweep->storeBlade( _melee._listMeleePrevious );
        }
        _meleeSweep->clearSwings();
    }

    bool ShooterPlayerComponent::strikePlayer( const ShooterNetPawnComponent& netPawn, ShooterPlayerComponent& inoutVictim, float32 damage )
    {
        if ( inoutVictim.isAlive() == false || netPawn.isPlayerDamageAllowed( getOwner(), inoutVictim.getOwner() ) == false )
            return false;
        inoutVictim.takeDamage( damage );
        if ( inoutVictim.isAlive() == false )
            recordKill();
        return true;
    }

    bool ShooterPlayerComponent::tryGetMuzzlePosition( float3& outMuzzle )
    {
        using Internal = ShooterPlayerComponentInternal;
        if ( _bFirstPerson == SW_FALSE )
        {
            // 몸이 든 무기는 외형의 소켓 이름 공간(슬롯 이름과 무기 소켓)으로 찾는다 — 몸은 남의 오브젝트라 틱 뒤에 받은 사본이다(`refreshBodySnapshot`).
            if ( _bBodyMuzzleFound == SW_FALSE )
            {
                SW_LOG_ERROR_ID( "ShooterPlayer.BodyMuzzleMissing", "[Shooter] the weapon part of the body has no '%#' socket for weapon '%#' - no tracer or muzzle flash", _muzzleSocket.c_str(),
                                 getWeaponItem( _weaponIndex ).c_str() );
                return false;
            }
            outMuzzle = _bodyMuzzle;
            return true;
        }
        // 1인칭에서는 손에 든 총(카메라 자식)과 그 무기의 총구 소켓을 쓴다. 무기 외형(*.itemvisuals.xml)의 소켓 에셋이 `_muzzleSocket` 을 가져야 한다.
        const GameObject&         owner       = getOwner();
        const MeshComponent*      pViewWeapon = owner.findComponentByName<MeshComponent>( hashed_string( Internal::kViewWeaponName ) );
        const AppearanceDatabase* pDatabase   = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
        const hashed_string       socketPath  = pDatabase != nullptr ? Internal::findItemSocketSet( *pDatabase, getWeaponItem( _weaponIndex ) ) : hashed_string{};
        const SocketSet*          pSockets    = socketPath.empty() ? nullptr : _weaponSockets.loadSocketSet( socketPath );
        const SocketDef*          pMuzzle     = pSockets != nullptr ? pSockets->findSocket( _muzzleSocket ) : nullptr;
        if ( pViewWeapon == nullptr || pMuzzle == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterPlayer.ViewMuzzleMissing", "[Shooter] first-person weapon '%#' has no '%#' socket (view weapon %#, socket set '%#') - no tracer or muzzle flash",
                             getWeaponItem( _weaponIndex ).c_str(), _muzzleSocket.c_str(), pViewWeapon != nullptr ? "found" : "missing", socketPath.c_str() );
            return false;
        }
        outMuzzle = ( pMuzzle->makeLocalTransform() * pViewWeapon->getWorldMatrix() ).getTranslation();
        return true;
    }

    void ShooterPlayerComponent::refreshBodySnapshot()
    {
        using Internal          = ShooterPlayerComponentInternal;
        const GameObject* pBody = findBodyObject();
        // 눈높이는 몸의 `_eyeSocket`(바인드 포즈)이 정하고, 체형의 다리 길이가 몸을 올린 만큼 따라 오른다. 몸이 조립되기 전에는 속성 값을 쓴다.
        const CharacterAppearanceComponent* pAppearance = pBody != nullptr ? pBody->getComponent<CharacterAppearanceComponent>() : nullptr;
        if ( _bodyEyeHeight <= 0.0f )
        {
            float4x4 eyes;
            if ( pAppearance != nullptr && pAppearance->tryGetBindSocketTransform( _eyeSocket, eyes ) )
                _bodyEyeHeight = MathUtil::max( 0.5f, eyes.getTranslation()._y );
        }
        const optional<float32> legLift = Internal::readBodyLegLift( pBody );
        if ( legLift.has_value() )
            _bodyLegLift = *legLift;
        float4x4                          muzzle;
        const ShooterViewComponent* const pAvatar  = pBody != nullptr ? pBody->getComponent<ShooterViewComponent>() : nullptr;
        const optional<float32>           armRatio = pAvatar != nullptr ? pAvatar->findArmLengthRatio() : nullopt;
        if ( armRatio.has_value() )
            _bodyArmRatio = *armRatio;
        const bool bMuzzleFound = pAppearance != nullptr && pAvatar != nullptr &&
                                  pAppearance->tryGetSocketWorldTransform( ResolvedSocketTable::makeFullName( pAvatar->getWeaponSlot(), _muzzleSocket ), muzzle );
        _bBodyMuzzleFound       = bMuzzleFound ? SW_TRUE : SW_FALSE;
        if ( _bBodyMuzzleFound == SW_TRUE )
            _bodyMuzzle = muzzle.getTranslation();
    }

    void ShooterPlayerComponent::switchWeapon( int32 weaponIndex )
    {
        const bool bInvalidWeaponSwitch = weaponIndex == _weaponIndex || weaponIndex < 0 || weaponIndex >= kWeaponCount;
        if ( bInvalidWeaponSwitch )
            return;
        _arrWeapon[_weaponIndex].cancelReload(); // 넣은 총은 뒤에서 장전되지 않는다. 새 총은 제 연사 간격만 따라 바로 쏜다
        _weaponIndex       = weaponIndex;
        _bWeaponModelDirty = SW_TRUE;
        SW_LOG_INFO_ID( "Shooter.WeaponEquipped", "[Shooter] %# - %#/%#", _arrWeapon[weaponIndex].getDef()._name.c_str(), _arrWeapon[weaponIndex].getMagazineAmmo(),
                        _arrWeapon[weaponIndex].getReserveAmmo() );
    }

    bool ShooterPlayerComponent::isViewCameraFirstPerson() const
    {
        const GameObject&        owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return true;
        if ( _bRemoteBody == SW_TRUE )
            return false;
        // 이 오브젝트를 따라가는 게임 카메라 디렉터(시점 카메라)의 프리셋 모드를 구한다.
        // 틱마다 묻는다. 씬 전체를 훑지 않고 등록된 디렉터만 본다. 이 오브젝트를 따라가는 디렉터는 하나다 — 둘이면 오류로 기본(1인칭)이다(등록 순서로 고르지 않는다).
        const GameObjectHandle         self            = owner.getHandle();
        const CameraDirectorComponent* pCameraDirector = pManager->getComponentRegistry().findUnique<CameraDirectorComponent>( [&self]( const CameraDirectorComponent& director )
        { return director.isPendingDestroy() == false && director.getTarget() == self; } );
        const CameraPresetDef*         pPreset         = pCameraDirector != nullptr ? pCameraDirector->getCatalog().find( pCameraDirector->getActivePresetID() ) : nullptr;
        return pPreset == nullptr || pPreset->_view._mode == CameraPresetMode::FirstPerson;
    }

    void ShooterPlayerComponent::updateHUD()
    {
        GameObject& owner = getOwner();
        if ( _bRemoteBody == SW_TRUE )
            return;
        // 값만 넣는다. 위젯은 HUD 문서의 바인딩이 연결한다(같은 값이면 알리지 않는다). 조준선은 1인칭에서만 보이고(다른 시점에서는 몸이 보인다),
        // 맞음 표시는 맞힌 직후 1인칭에서만 보인다. 무기 이름은 무기 테이블의 이름(원문)이 현지화 키이며, 글 위젯이 문화권에 맞게 해석한다.
        // HUD 는 클라이언트 전용이다 — 창구가 없으면(전용 서버) 값만 들고 보일 곳이 없다.
        (void)IHUDViewModelBinder::ensureBound( owner, _hudViewModel );
        ShooterHUDViewModel* pViewModel = _hudViewModel.get();
        const bool           bAlive     = _bFirstPerson == SW_TRUE && _healthStateMachine.isAlive() && isServerDown() == false;
        const bool           bMarker    = bAlive && _hitMarker._hitMarkerTimer.isActive();
        pViewModel->setShown( pViewModel->_crosshairVisibility, bAlive && _bFlashlight == SW_FALSE );
        pViewModel->setShown( pViewModel->_hitMarkerVisibility, bMarker );
        pViewModel->setShown( pViewModel->_headMarkerVisibility, bMarker && _hitMarker._markerType == kMarkerHead );
        pViewModel->setShown( pViewModel->_killMarkerVisibility, bMarker && _hitMarker._markerType == kMarkerKill );
        const ShooterInvasionComponent* const pInvasion = owner.getComponent<ShooterInvasionComponent>();
        pViewModel->setShown( pViewModel->_invasionWarningVisibility, pInvasion != nullptr && pInvasion->isWarning() );
        if ( _bServerHealth == SW_TRUE )
        {
            pViewModel->setCeil( pViewModel->_health, _serverHealth );
            pViewModel->setRatio( pViewModel->_healthRatio, _maxHealth > 0.0f ? _serverHealth / _maxHealth : 0.0f );
        }
        else
        {
            pViewModel->setCeil( pViewModel->_health, _healthStateMachine.getHealth() );
            pViewModel->setRatio( pViewModel->_healthRatio, _healthStateMachine.getHealthRatio() );
        }
        const WeaponState& weapon = getCurrentWeapon();
        pViewModel->set( pViewModel->_magazineAmmo, weapon.getMagazineAmmo() );
        pViewModel->set( pViewModel->_reserveAmmo, weapon.getReserveAmmo() );
        // 무기의 이름은 무기의 장비 아이템(무기 표의 item)의 이름 하나가 원본이고, 아이템 표의 원문이 현지화 키다.
        // 외형 데이터가 없거나 아이템이 표에 없으면 이름 줄을 비운다.
        const AppearanceDatabase* pDatabase = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
        const ItemDef*            pItem     = pDatabase != nullptr ? pDatabase->requireItemCatalog().find( getWeaponItem( _weaponIndex ) ) : nullptr;
        pViewModel->set( pViewModel->_weaponName, pItem != nullptr ? string_view( pItem->_name ) : string_view{} );
        // 거리 측정기: 정조준한 곳까지의 거리는 이름 줄 위의 제 줄에 보인다(조준하지 않으면 그 줄을 숨긴다)
        pViewModel->setAimDistance( _aimDistance );
    }

    void ShooterPlayerComponent::syncTriggerEffects()
    {
        const GameObjectManager* const   pManager    = findManager();
        GameObject* const                pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, getOwner() ) : nullptr;
        PlayerControllerComponent* const pPlayer     = pController != nullptr ? pController->getComponent<PlayerControllerComponent>() : nullptr;
        const bool                       bStanding   = _bRemoteBody == SW_FALSE && isAlive() && isServerDown() == false;
        const PawnComponent* const       pPawn       = getOwner().getComponent<PawnComponent>();
        const bool                       bHandsFree  = pPawn == nullptr || isHandsFull( *pPawn, pPawn->getIntent() ) == false;
        const bool                       bGunInHand  = _bFlashlight == SW_FALSE && bHandsFree;
        const bool                       bCanShoot   = bStanding && bGunInHand; // 방아쇠를 당겨 쏠 수 있는 몸이다
        if ( pPlayer == nullptr || bCanShoot == false )
        {
            _triggerEffectBinding->release();
            return;
        }
        const WeaponDef& weapon = getCurrentWeapon().getDef();
        _triggerEffectBinding->bind( pPlayer->getPlayerIndex(), weapon.getTriggerEffect( GamepadTrigger::Left ), weapon.getTriggerEffect( GamepadTrigger::Right ) );
    }

    void ShooterPlayerComponent::onWorldOriginShifted( const float3& delta )
    {
        Component::onWorldOriginShifted( delta );
        for ( float3& point : _melee._listMeleePrevious )
        {
            point = point + delta; // 지난 프레임의 칼날은 씬 자리다
        }
        _bodyMuzzle = _bodyMuzzle + delta; // 지난 틱 뒤에 받은 씬 자리 사본이다
        _bullets.applyWorldOffset( delta );
        _throw._firePosition = _throw._firePosition + delta;
    }

    void ShooterPlayerComponent::restartRound()
    {
        GameObjectManager*        pManager  = findMutableManager();
        ShooterGameModeComponent* pGameMode = pManager != nullptr ? findMutableGameMode<ShooterGameModeComponent>( *pManager ) : nullptr;
        if ( pGameMode != nullptr )
            pGameMode->restartRound();
        resetMatch();
    }

    void ShooterPlayerComponent::resetMatch()
    {
        _killCount = 0;
        _downCount = 0;
        _bOut      = SW_FALSE;
        resetRound();
    }

    void ShooterPlayerComponent::restoreMatch( uint32 killCount, int32 downCount, float32 health, bool bOut, const AbsolutePosition& feet )
    {
        _killCount = killCount;
        _downCount = downCount;
        _bOut      = bOut ? SW_TRUE : SW_FALSE;
        _healthStateMachine.respawn();
        const float32 lost = _healthStateMachine.getHealth() - health;
        if ( lost > 0.0f )
            (void)_healthStateMachine.applyDamage( lost + _healthStateMachine.getShield() ); // 실드가 먼저 깎인다
        _downTimer                                    = 0.0f;
        ShooterBodyMovementComponent* const pMovement = findMovement();
        if ( pMovement != nullptr )
            pMovement->teleport( feet );
    }

    void ShooterPlayerComponent::finishDown( GameObjectManager& manager, ShooterGameModeComponent* pGameMode )
    {
        ShooterNetPawnComponent* const pNetPawn = findNetPawn( manager );
        if ( pNetPawn == nullptr || pNetPawn->isServer() == false )
        {
            if ( pGameMode == nullptr || pGameMode->requestMatchEnd( pGameMode->getKillCount() ) == false ) // 매치는 쓰러지면 끝난다 — 결과를 내고 돌아간다
                restartRound();
            return;
        }
        const bool bMatch = pGameMode != nullptr && pNetPawn->isMatchServer() && pNetPawn->hasController( getOwner() );
        if ( bMatch )
        {
            ++_downCount;
            if ( _downCount >= pGameMode->getMatchDownLimit() )
            {
                _bOut = SW_TRUE; // 클라이언트가 이 표시를 보고 매치를 끝낸다 — 나갈 때까지 쓰러진 채다
                pNetPawn->reportMatchScore( getOwner() );
                SW_LOG_INFO_ID( "ShooterPlayer.MatchOver", "[Shooter] the match of one player is over after %# downs and %# kills", _downCount, _killCount );
                return;
            }
        }
        // 매치 · 여럿이 두는 서버는 그 사람만 다시 태어난다 — 남은 사람의 적 · 처치 수는 그대로다. 혼자면 예전처럼 판을 다시 연다.
        const bool bAlone = pGameMode == nullptr || pGameMode->getPlayerViews().size() <= 1u;
        if ( bMatch == false && bAlone )
        {
            restartRound();
            return;
        }
        resetRound();
        SW_LOG_INFO_ID( "ShooterPlayer.BornAgain", "[Shooter] a player is born again with %# health (down %#)", getHealth(), _downCount );
    }

    ShooterNetPawnComponent* ShooterPlayerComponent::findNetPawn( GameObjectManager& manager ) const
    {
        const ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( manager );
        GameObject*                     pSession  = pGameMode != nullptr ? manager.resolveGameObject( pGameMode->getPlayer() ) : nullptr;
        return pSession != nullptr ? pSession->getComponent<ShooterNetPawnComponent>() : nullptr;
    }

    void ShooterPlayerComponent::resetRound()
    {
        _healthStateMachine.respawn();
        _downTimer           = 0.0f;
        _bRoundJustRestarted = SW_TRUE;
        _melee._bMeleeActive = SW_FALSE; // 열린 창이 남으면 쓰러진 자리에서 처음 자리까지 칼날이 쓴다(다음 창이 지난 칼날 · 맞힌 목록을 비운다)
        _meleeSweep->clearSwings();
        _bullets.clear();
        _listBulletRewind.clear();
        _throw._fireZone.clear();
        _bInCover = SW_FALSE;
        destroyThrownObjects();
        if ( ShooterDeployComponent* const pDeploy = getOwner().getComponent<ShooterDeployComponent>() )
            pDeploy->clearPlacements();
        if ( ShooterInvasionComponent* const pInvasion = getOwner().getComponent<ShooterInvasionComponent>() )
            pInvasion->reset();
        refillThrows();
        ShooterBodyMovementComponent* pMovement = findMovement();
        if ( pMovement != nullptr )
            pMovement->teleport( AbsolutePosition{ _spawnPosition } );
        for ( WeaponState& weapon : _arrWeapon )
        {
            weapon.addReserveAmmo( weapon.getDef()._maxReserveAmmo );
        }
        FirstPersonCameraComponent* pCamera = getOwner().getComponent<FirstPersonCameraComponent>();
        if ( pCamera != nullptr )
        {
            pCamera->setAngles( 0.0f, 0.0f );
            pCamera->setEyePosition( getEyePosition() );
        }
    }

    // ------------------------------------------------------------------------------
    // 틱이 끝난 뒤(게임 스레드). 다른 오브젝트에 쓰는 일.
    // ------------------------------------------------------------------------------
    void ShooterPlayerComponent::scheduleFlush()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || _bFlushScheduled == SW_TRUE )
            return;
        _bFlushScheduled = SW_TRUE;
        pManager->executeOrDeferPostTickOnComponent( *this, []( ShooterPlayerComponent& player )
        { player.flushPending(); } );
    }

    void ShooterPlayerComponent::flushPending()
    {
        _bFlushScheduled            = SW_FALSE;
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        rebindReloadedCatalogs();
        if ( _bBodyRequested == SW_TRUE )
            spawnBody();
        // 쏜 광선을 적의 히트박스에 묻고 맞음을 보낸다. 적은 움찔하거나 쓰러지고, 디렉터가 다음 틱에 센다. 탄도선 · 탄착 · 소리도 여기서 쌓인다.
        resolveShots( *pManager );
        resolveMelee( *pManager );
        stepBullets( *pManager, _bulletElapsed.toSecondsFloat32() );
        _bulletElapsed = Duration{};
        showPredictedImpact( *pManager );
        applyFlashlight();
        ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( *pManager );
        _feedbackQueue->flush( pGameMode, _tracerLifetime );
        if ( _bWeaponModelDirty == SW_TRUE )
        {
            _bWeaponModelDirty = SW_FALSE;
            _bViewWeaponSynced = SW_FALSE; // 몸이 새 무기를 조립한 뒤(다음 틱 뒤) 1인칭 총이 그 부품을 따른다
            // 몸의 무기는 외형의 무기 슬롯이다(같은 소켓 이름이 새 무기의 총구를 가리킨다).
            GameObject* const           pBody   = findMutableBodyObject();
            ShooterViewComponent* const pAvatar = pBody != nullptr ? pBody->getComponent<ShooterViewComponent>() : nullptr;
            if ( pAvatar != nullptr )
                pAvatar->setWeaponItem( getWeaponItem( _weaponIndex ) );
        }
        if ( _bViewWeaponSynced == SW_FALSE )
            syncViewWeapon();
        if ( _bViewModeDirty == SW_TRUE )
            applyViewMode();
        updateHUD();
        syncTriggerEffects();
        const bool bDownTimeOver = _healthStateMachine.isAlive() == false && _downTimer >= _down.toSecondsFloat32();
        if ( bDownTimeOver && _bOut == SW_FALSE )
            finishDown( *pManager, pGameMode );
        // 접속한 매치의 끝은 서버가 정한다 — 서버가 센 처치 수로 끝내고 돌아간다.
        if ( _bServerOut == SW_TRUE && pGameMode != nullptr )
            (void)pGameMode->requestMatchEnd( _serverKillCount );
    }

    void ShooterPlayerComponent::spawnBody()
    {
        _bBodyRequested                     = SW_FALSE;
        GameObject&        owner            = getOwner();
        GameObjectManager* pManager         = findMutableManager();
        const bool         bCannotSpawnBody = pManager == nullptr || pManager->resolveGameObject( _body ) != nullptr;
        if ( bCannotSpawnBody )
            return;
        const GameObjectHandle body    = spawnBodyObject( *pManager, "PlayerBody" );
        GameObject*            pBody   = pManager->resolveGameObject( body );
        ShooterViewComponent*  pAvatar = pBody != nullptr ? pBody->getComponent<ShooterViewComponent>() : nullptr;
        if ( pAvatar == nullptr )
            return; // 이유는 spawnBodyObject 가 남겼다(프리팹을 적지 않은 플레이어는 몸이 없다)
        // 자기 몸만 이 플레이어가 세운 것으로 적는다. 원격 몸(`ShooterNetPawnComponent`)은 복제가 세우고 복원이 다시 세우지 않아 차례에 넣으면 자기 몸의 차례가 밀린다.
        // 시작이 건 플러시는 틱 밖이면 그 자리에서 돌아, 상태 복원이 시작을 부르는 동안 몸이 서고 리플레이 키가 (플레이어, 0)으로 짝짓는다. 몸은 한 번에 하나라 열쇠가 하나다.
        recordSpawnedChild( *pBody, SpawnedChildKey::make( 0, 0 ) );
        pAvatar->setPlayer( &owner );
        pAvatar->setWeaponItem( getWeaponItem( _weaponIndex ) );
        pAvatar->setFirstPerson( _bFirstPerson == SW_TRUE );
        _body = body;
    }

    GameObjectHandle ShooterPlayerComponent::spawnBodyObject( GameObjectManager& manager, const utf8* pName ) const
    {
        if ( _bodyPrefab.empty() )
            return GameObjectHandle{};
        GameObject* const pBody = PrefabCache::spawnInScene( manager, _bodyPrefab, SpawnLifetime::Derived, pName );
        if ( pBody != nullptr && pBody->getComponent<ShooterViewComponent>() != nullptr )
            return pBody->getHandle();
        SW_LOG_ERROR_ID( "ShooterPlayer.BodyPrefabNoShooterAvatarComponent", "[Shooter] body prefab '%#' has no ShooterViewComponent - the player has no visible body", _bodyPrefab.c_str() );
        if ( pBody != nullptr )
            manager.destroyGameObject( pBody );
        return GameObjectHandle{};
    }

    void ShooterPlayerComponent::destroyBodyObject( GameObjectManager& manager, GameObjectHandle body )
    {
        GameObject* const pBody = manager.resolveGameObject( body );
        if ( pBody == nullptr )
            return;
        // 부품(투구, 무기)은 몸의 자식으로 붙어 있지만, 외형이 스폰한 것이라 외형이 정리한다.
        CharacterAppearanceComponent* const pAppearance = pBody->getComponent<CharacterAppearanceComponent>();
        if ( pAppearance != nullptr )
            pAppearance->despawnParts();
        manager.destroyGameObject( pBody );
    }

    void ShooterPlayerComponent::syncViewWeapon()
    {
        // 1인칭 총(카메라 자식)은 몸의 무기 부품과 같은 메시 · 머티리얼이다 — 무기 외형(*.itemvisuals.xml)이 하나의 원본이다(씬에 총 메시 목록을 따로 두지 않는다).
        using Internal                            = ShooterPlayerComponentInternal;
        GameObject&                       owner   = getOwner();
        GameObject* const                 pBody   = findMutableBodyObject();
        const ShooterViewComponent* const pAvatar = pBody != nullptr ? pBody->getComponent<ShooterViewComponent>() : nullptr;
        if ( pAvatar == nullptr )
            return;
        const GameObject* const pPart     = pAvatar->findWeaponObject();
        const MeshComponent*    pPartMesh = pPart != nullptr ? pPart->getComponent<MeshComponent>() : nullptr;
        MeshComponent* const    pView     = owner.findComponentByName<MeshComponent>( hashed_string( Internal::kViewWeaponName ) );
        const bool              bBothMesh = pPartMesh != nullptr && pView != nullptr;
        if ( bBothMesh == false || pPartMesh->getMeshID().empty() )
            return; // 아직 조립 전이다 — 다음 틱에 다시 본다
        pView->setMeshID( pPartMesh->getMeshID() );
        pView->setMaterialPath( pPartMesh->getMaterialPath().view() );
        // 시점 총은 카메라를 따라 피치로 움직이고 몸은 요만 돈다 — 손을 몸의 숨은 무기에 두면 아래를 볼 때 보이는 총과 떨어진다. 몸의 리그가 보이는 총의 소켓을 잡게 한다(언리얼 True First Person 의 손 IK).
        const AppearanceDatabase* pDatabase = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
        const hashed_string       socketSet = pDatabase != nullptr ? Internal::findItemSocketSet( *pDatabase, getWeaponItem( _weaponIndex ) ) : hashed_string{};
        PoseModifierComponent*    pRig      = pBody->getComponent<PoseModifierComponent>();
        if ( pRig != nullptr && socketSet.empty() == false )
            pRig->linkRigidComponentUnit( hashed_string( Internal::kViewWeaponName ), pView, _weaponSockets.loadSharedSocketSet( socketSet ) );
        _bViewWeaponSynced = SW_TRUE;
    }

    void ShooterPlayerComponent::applyViewMode()
    {
        using Internal         = ShooterPlayerComponentInternal;
        _bViewModeDirty        = SW_FALSE;
        GameObject&    owner   = getOwner();
        MeshComponent* pWeapon = owner.findComponentByName<MeshComponent>( hashed_string( Internal::kViewWeaponName ) );
        if ( pWeapon != nullptr )
            pWeapon->setVisible( _bFirstPerson == SW_TRUE );
        // 1인칭에서는 머리만 숨긴다(눈이 머리 안에 있다). 몸 · 다리는 보이고, 몸 무기 대신 시점 무기가 보인다(`ShooterViewComponent::setFirstPerson`).
        GameObject*           pBody   = findMutableBodyObject();
        ShooterViewComponent* pAvatar = pBody != nullptr ? pBody->getComponent<ShooterViewComponent>() : nullptr;
        if ( pAvatar != nullptr )
            pAvatar->setFirstPerson( _bFirstPerson == SW_TRUE );
    }

    const GameObject* ShooterPlayerComponent::findBodyObject() const
    {
        const GameObjectManager* pManager = findManager();
        return pManager != nullptr ? pManager->resolveGameObject( _body ) : nullptr;
    }

    GameObject* ShooterPlayerComponent::findMutableBodyObject()
    {
        GameObjectManager* pManager = findMutableManager();
        return pManager != nullptr ? pManager->resolveGameObject( _body ) : nullptr;
    }

    // ------------------------------------------------------------------------------
    // FeedbackQueue
    // ------------------------------------------------------------------------------
    void ShooterPlayerComponent::FeedbackQueue::flush( ShooterGameModeComponent* pGameMode, Duration tracerLifetime )
    {
        if ( pGameMode != nullptr )
        {
            for ( const EffectRequest& effect : _listEffect )
            {
                pGameMode->spawnEffect( effect._position, effect._size, effect._color, effect._lifetime );
            }
            for ( const TracerRequest& tracer : _listTracer )
            {
                pGameMode->spawnTracer( tracer._from, tracer._to, tracer._width, tracer._color, tracerLifetime );
            }
        }
        _listEffect.clear();
        _listTracer.clear();
        _soundQueue.playAll();
    }

    // ------------------------------------------------------------------------------
    // MeleeSweep
    // ------------------------------------------------------------------------------
    void ShooterPlayerComponent::MeleeSweep::placeBlade( const PendingSwing& swing, Radians arc, float32 reach )
    {
        using Internal        = ShooterPlayerComponentInternal;
        const float32 yaw     = swing._yaw + ( swing._fraction - 0.5f ) * arc.radians();
        const float3  forward = OrientationUtil::computeLookDirection( yaw, swing._pitch );
        MeleeHit::makeBlade( swing._eye + forward * ( reach * Internal::kMeleeBladeStartRatio ), swing._eye + forward * reach, Internal::kMeleeBladeSamples, _listBlade );
    }

    bool ShooterPlayerComponent::MeleeSweep::sweepEnemies( GameObjectManager& manager, GameObject& attacker, const MeleeHitParams& params, const vector<float3>& listPrevious,
                                                           ShooterNetPawnComponent* pNetPawn )
    {
        const bool              bPredicted = pNetPawn != nullptr && pNetPawn->isClient();
        const MeleeHitAuthority authority  = bPredicted ? MeleeHitAuthority::Predicted : MeleeHitAuthority::Authority;
        const uint32            hitCount   = MeleeHit::sweep( attacker, listPrevious, _listBlade, params, authority, _listHitTarget, _scratch );
        if ( bPredicted == false )
            return hitCount > 0;
        for ( const MeleeHit& hit : _scratch._listHit )
        {
            // 예측이다 — 맞은 것을 서버에 주장하고 표시는 서버가 인정한 뒤에 낸다(`applyServerReport`).
            const ShooterEnemyComponent* pEnemy = ShooterEnemyComponent::findOn( manager, hit._target );
            if ( pEnemy != nullptr )
                pNetPawn->queueMeleeClaim( pEnemy->getNetObjectID(), params._step );
        }
        return false;
    }

    // ------------------------------------------------------------------------------
    // TriggerEffectBinding
    // ------------------------------------------------------------------------------
    void ShooterPlayerComponent::TriggerEffectBinding::bind( uint32 userIndex, const GamepadTriggerEffect& left, const GamepadTriggerEffect& right )
    {
        const bool bSameUser   = _userIndex.has_value() && *_userIndex == userIndex;
        const bool bSameEffect = _left == left && _right == right;
        if ( bSameUser && bSameEffect )
            return;
        InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
            return;
        // 새 효과를 먼저 걸고 앞 구독을 놓는다 — 총을 바꾸는 사이에 방아쇠가 꺼졌다 켜지지 않는다
        _subscription = pInput->claimTriggerEffects( userIndex, left, right );
        _userIndex    = userIndex;
        _left         = left;
        _right        = right;
    }

    void ShooterPlayerComponent::TriggerEffectBinding::release()
    {
        _subscription.reset();
        _userIndex.reset();
    }
} // namespace sw
