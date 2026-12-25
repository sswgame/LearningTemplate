#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyDynamicsComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Facial/WrinkleMap.h"
#include "Engine/Animation/Rig/RigJiggleNode.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyProfileCatalog.h"

namespace sw
{
    /**
     * @class CharacterBodyDynamicsSystem
     * @brief 매니저 하나에 하나씩 붙는 몸 동작(굽 · 지글 · 동공 · 체액)의 프레임 일입니다(`CharacterBodyDynamicsComponent::update`).
     * @details 눈 밝기 광선 · 표면 쓰기 · 남의 컴포넌트 쓰기는 게임 스레드 일이라 컴포넌트는 틱에서 게임 초만 쌓고, 이 시스템이 `ApplyPrePhysics` 의 틱 뒤 큐
     *          (몸 동작의 틱 그룹 `DuringPhysics` 가 미루던 자리)에서 등록 순서로 한 번에 돈다. 외형(`CharacterAppearanceComponent`)의 틱 뒤 일보다 앞이지만,
     *          몸 동작이 쓰는 표면 상태는 외형의 다음 틱이 머티리얼로 올리므로 결과는 같다.
     */
    class CharacterBodyDynamicsSystem final : public ComponentFrameSystem<CharacterBodyDynamicsSystem, CharacterBodyDynamicsComponent, &CharacterBodyDynamicsComponent::update>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "CharacterBodyDynamicsSystem";
    };

    namespace
    {
        struct CharacterBodyDynamicsComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "BDYN" };
            static constexpr uint16          kSmearResolution = 64;    ///< 번짐 격자(굽기 텍스처보다 성기다 — 번짐은 부드럽다)
            static constexpr float32         kSmearDilution   = 0.5f;  ///< 흐름 한 번이 세기 대비 묽히는 비율
            static constexpr float32         kWipeRadius      = 0.08f; ///< 닦기가 끄는 UV 반지름
            /** 눈 밝기를 다시 재는 간격. 동공은 시간 상수 초 단위로 따라가므로 틱마다 해 방향 광선을 쏘지 않는다(캐릭터 수 × 해 수만큼 프레임마다 쏘던 것). */
            static constexpr Duration kLuminanceInterval = Duration::fromMilliseconds( 100 );
            static constexpr float32  kHitPaintReach     = 0.5f;  ///< 맞은 점(히트박스) 앞에서 표면까지 광선이 되짚는 거리(m)
            static constexpr float32  kTearCoverageCap   = 0.25f; ///< 부품 하나의 찢긴 면적 상한 — 옷이 통째로 사라지지 않게
            static constexpr float32  kFlushPerSecond    = 0.5f;
            static constexpr float32  kRunFlushRiseTime  = 4.0f; ///< 달려서 홍조가 다 오르는 초
            static constexpr float32  kRunFlushFallTime  = 8.0f;
            static constexpr float32  kColdFlush         = 0.6f;
            static constexpr float32  kTestHitDamage     = 10.0f;
        };

        /** @brief 피부 번짐(`_listSmear`)을 모든 게임의 상태 스냅샷(세이브 · 리플레이 키)에 싣습니다. */
        const StatefulComponentAutoRegister<CharacterBodyDynamicsComponent> s_characterBodyDynamicsComponentStateRegistration{ "CharacterBodyDynamicsComponent" };
    } // namespace

    CharacterBodyDynamicsComponent::CharacterBodyDynamicsComponent( GameObject& owner )
        : Component{ owner }
        , _listFluid{}
        , _listManualTrigger{}
        , _listSmear{}
        , _restore{}
        , _listSmearResistance{}
        , _listPendingHit{}
        , _lastPosition{}
        , _runFlush{ 0.0f }
        , _luminanceHold{}
        , _pendingImpulse{}
        , _appliedHash{ 0 }
        , _appliedRevision{ 0 }
        , _pendingSeconds{ 0.0f }
        , _motionScale{ 1.0f }
        , _pendingWipe{ 0.0f }
        , _bClothingDamage{ SW_FALSE }
        , _bJiggleApplied{ SW_FALSE }
    {
    }

    void CharacterBodyDynamicsComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( context.getDeltaTime().count() <= 0.0f )
            return;
        // 물리 질의 · 표면 쓰기 · 다른 컴포넌트 쓰기는 틱(워커) 밖에서 한다 — 쌓은 시간을 몸 동작 프레임 시스템이 틱 뒤 게임 스레드에서 한 번에 쓴다.
        _pendingSeconds += context.getDeltaTime().count();
    }

    void CharacterBodyDynamicsComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _hitSubscription    = GameObjectEvents::listen<&CharacterBodyDynamicsComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );
        _notifySubscription = GameObjectEvents::listen<&CharacterBodyDynamicsComponent::handleAnimationNotify>( *this, &GameObjectEvents::_animationNotify );
        (void)CharacterBodyDynamicsSystem::getOrCreate( manager );
    }

    void CharacterBodyDynamicsComponent::onUnregister( GameObjectManager& manager )
    {
        CharacterBodyDynamicsSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    void CharacterBodyDynamicsComponent::handleHit( const HitInfo& hit )
    {
        addImpulse( hit._direction * ( hit._impulse * _hitImpulseScale ) );
        // 전용 서버는 그리지 않는다. 표면 질의는 틱 뒤 게임 스레드의 일이라 줄에 넣는다
        const float3 direction = hit._direction.getLengthSquared() > MathUtil::kEpsilon ? hit._direction : -hit._normal;
        const bool   bPaint    = build::kWithClientCode && hit._bIs2D == false && hit._damage > 0.0f && direction.getLengthSquared() > MathUtil::kEpsilon;
        if ( bPaint )
            _listPendingHit.push_back( PendingHit{ hit._point, direction.normalized() } );
    }

    bool CharacterBodyDynamicsComponent::deliverTestHit( float32 height, float32 yawDegrees, float32 side )
    {
        GameObject&           owner  = getOwner();
        const SceneComponent* pScene = owner.getPrimarySceneComponent();
        if ( pScene == nullptr )
            return false;
        const float32 yaw = yawDegrees * MathUtil::kDegreeToRadian;
        HitInfo       hit;
        hit._direction = float3{ MathUtil::sin( yaw ), 0.0f, MathUtil::cos( yaw ) };
        hit._normal    = -hit._direction;
        hit._point     = pScene->getWorldPosition() + float3{ hit._direction._z * side, height, -hit._direction._x * side };
        hit._damage    = CharacterBodyDynamicsComponentInternal::kTestHitDamage;
        CharacterHitResult::deliverHit( owner, hit );
        return true;
    }

    void CharacterBodyDynamicsComponent::paintHits( CharacterAppearanceComponent& appearance )
    {
        using Internal = CharacterBodyDynamicsComponentInternal;
        static const hashed_string s_wound( "Wound" );
        static const hashed_string s_blood( "Blood" );
        static const hashed_string s_tear( "Tear" );
        CharacterSurfaceState&     surface = appearance.getSurfaceState();
        const bool                 bBlood  = ContentRulesComponent::isBloodShown( getOwner().getManager() );
        const auto                 paint   = [this, &surface, bBlood]( const CharacterAppearanceComponent::SurfaceSpot& spot, const hashed_string& channel )
        {
            if ( bBlood || channel != s_blood )
                (void)surface.paintHit( spot._part, CharacterGeometryConstant::kNoGroup, channel, spot._uv, _hitPaintRadius, 1.0f );
        };
        for ( const PendingHit& hit : _listPendingHit )
        {
            const float3  origin = hit._point - hit._direction * Internal::kHitPaintReach;
            const float32 reach  = Internal::kHitPaintReach * 2.0f;
            const auto    skin   = appearance.traceSurface( origin, hit._direction, reach, false );
            if ( skin.has_value() )
            {
                paint( *skin, s_wound );
                paint( *skin, s_blood );
            }
            const auto cloth = appearance.traceSurface( origin, hit._direction, reach, true );
            // 살보다 뒤의 옷(반대편 · 뒷머리)은 맞은 면이 아니다
            const bool bFrontSide = cloth.has_value() && ( skin.has_value() == false || cloth->_distance <= skin->_distance );
            if ( bFrontSide )
            {
                paint( *cloth, s_blood );
                const SurfaceMask* pTear   = surface.findMask( cloth->_part, s_tear );
                const bool         bCanCut = pTear != nullptr && pTear->computeCoverage( 0.5f ) < Internal::kTearCoverageCap;
                if ( _bClothingDamage == SW_TRUE && bCanCut )
                    paint( *cloth, s_tear );
            }
        }
        _listPendingHit.clear();
    }

    void CharacterBodyDynamicsComponent::updateFlush( CharacterAppearanceComponent& appearance, float32 seconds )
    {
        using Internal = CharacterBodyDynamicsComponentInternal;
        static const hashed_string s_flush( "Flush" );
        static const hashed_string s_snow( "Snow" );
        const SceneComponent*      pScene = getOwner().getPrimarySceneComponent();
        const bool                 bSkip  = pScene == nullptr || seconds <= 0.0f;
        if ( bSkip || appearance.hasSurfaceState() == false )
            return;
        const float3  position = pScene->getWorldPosition();
        const float32 speed    = _lastPosition.has_value() ? ( position - *_lastPosition ).getLength() / seconds : 0.0f;
        _lastPosition          = position;
        const float32 change   = speed > _runFlushSpeed ? seconds / Internal::kRunFlushRiseTime : -seconds / Internal::kRunFlushFallTime;
        _runFlush              = MathUtil::saturate( _runFlush + change );

        CharacterSurfaceState& surface = appearance.getSurfaceState();
        float32                target  = MathUtil::max( computeTriggerStrength( _flushTrigger ), _runFlush );
        const bool             bTagged = _flushTag.isValid() && getOwner().getTags().hasTag( _flushTag );
        if ( bTagged )
            target = 1.0f;
        if ( surface.computeMaxValue( s_snow ) > 0.0f )
            target = MathUtil::max( target, Internal::kColdFlush );
        const float32 step = seconds * Internal::kFlushPerSecond;
        surface.addAllRegionsValue( s_flush, MathUtil::clamp( target - surface.computeMaxValue( s_flush ), -step, step ) );
    }

    void CharacterBodyDynamicsComponent::handleAnimationNotify( const AnimationNotifyInfo& notify )
    {
        if ( notify._event == _wipeEvent && notify._phase != AnimationNotifyPhase::End )
            _pendingWipe += notify._weight;
    }

    void CharacterBodyDynamicsComponent::addImpulse( const float3& worldVelocity )
    {
        // 개발 명령(Exec) · 맞음이 넘긴 값이다. NaN · 무한이 한 번 들면 지글 입자 속도가 다시 돌아오지 않는다.
        const bool bFinite = MathUtil::isFinite( worldVelocity._x ) && MathUtil::isFinite( worldVelocity._y ) && MathUtil::isFinite( worldVelocity._z );
        if ( bFinite == false )
        {
            SW_LOG_ERROR_ID( "BodyDynamics.ImpulseNotFinite", "'%#': 유한하지 않은 지글 충격을 버린다", getOwnerName().c_str() );
            return;
        }
        _pendingImpulse += worldVelocity;
    }

    void CharacterBodyDynamicsComponent::triggerFluid( const hashed_string& trigger, float32 seconds, float32 strength )
    {
        ManualTrigger* pManual = VectorUtil::findBy<&ManualTrigger::_trigger>( _listManualTrigger, trigger );
        if ( pManual == nullptr )
        {
            _listManualTrigger.push_back( ManualTrigger{} );
            pManual           = &_listManualTrigger.back();
            pManual->_trigger = trigger;
        }
        pManual->_remaining.start( Duration::fromSeconds( seconds ) );
        pManual->_strength = strength;
    }

    void CharacterBodyDynamicsComponent::clearSmears()
    {
        for ( SkinLayerSmearState& smear : _listSmear )
        {
            smear.clear();
        }
    }

    float32 CharacterBodyDynamicsComponent::computeTriggerStrength( const hashed_string& trigger ) const
    {
        float32 strength = 0.0f;
        for ( const ManualTrigger& manual : _listManualTrigger )
        {
            if ( manual._trigger == trigger && manual._remaining.isActive() )
                strength = MathUtil::max( strength, manual._strength );
        }
        const SkeletalAnimatorComponent* pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator != nullptr )
            strength = MathUtil::max( strength, pAnimator->getCurveValue( trigger ) );
        // 세기는 0..1 이다(데이터의 비율은 "방아쇠 1 에서 초당 줄기 수"). 자르지 않으면 개발 명령 `triggerFluid` 의 큰 값 · 무한이 줄기 쌓기를
        // 수억 번 돌리거나 `RateAccumulator::add` 에서 멈추고, NaN 은 동공 크기로 번진다. 겹친 커브의 합도 같은 길이다.
        return MathUtil::saturate( strength );
    }

    void CharacterBodyDynamicsComponent::applyProfile( CharacterAppearanceComponent& appearance, const CharacterBodyProfileDef* pProfile, uint64 resolvedHash )
    {
        _appliedHash                      = resolvedHash;
        _bJiggleApplied                   = SW_FALSE;
        GameObject&               owner   = getOwner();
        FacialAnimationComponent* pFacial = owner.getComponent<FacialAnimationComponent>();
        if ( pFacial != nullptr )
        {
            pFacial->setWrinkleMap( pProfile != nullptr && pProfile->_listWrinkle.empty() == false ? make_shared<const WrinkleMap>( pProfile->_listWrinkle, pProfile->_wrinkleIntensity ) : nullptr );
        }
        else if ( pProfile != nullptr && pProfile->_listWrinkle.empty() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "BodyDynamics.WrinkleWithoutFace", "'%#': body profile '%#' maps wrinkles but the object has no FacialAnimationComponent - no wrinkles", owner.getName().c_str(),
                                  pProfile->_id.c_str() );
        }

        // 번짐 상태는 해석의 피부 층마다 하나 — 층 목록이 바뀌면 새로 시작한다.
        const vector<ResolvedSkinLayer>& listLayer = appearance.getResolvedAppearance()._listSkinLayer;
        _listSmear.assign( listLayer.size(), SkinLayerSmearState{} );
        _listSmearResistance.clear();
        for ( size_t index = 0; index < listLayer.size(); ++index )
        {
            _listSmear[index].initialize( CharacterBodyDynamicsComponentInternal::kSmearResolution );
            _listSmearResistance.push_back( listLayer[index]._smearResistance );
        }
        (void)_restore.open( *this ); // 번짐은 같은 해석의 피부 층에만 옮긴다
        removeFluidEffects();
        _listFluid.clear();
        if ( pProfile == nullptr )
            return;
        for ( const BodyFluidDef& fluid : pProfile->_listFluid )
        {
            _listFluid.push_back( FluidStream{ {}, fluid._name } );
        }
    }

    void CharacterBodyDynamicsComponent::serializeState( StateIO& io )
    {
        if ( io.isWriting() && ContainerUtil::containsIf( _listSmear, []( const SkinLayerSmearState& smear )
        { return smear.isClean() == false; } ) == false )
            return; // 번지지 않은 피부는 외형에서 그대로 선다
        uint64 resolvedHash = _appliedHash;
        io.header( CharacterBodyDynamicsComponentInternal::kStateFormat );
        io.value( resolvedHash );
        if ( io.validate( resolvedHash == _appliedHash ) == false )
            return; // 외형이 바뀌었다 — 층이 달라 번짐을 옮길 자리가 없다
        uint32 layerCount = static_cast<uint32>( _listSmear.size() );
        io.count( sizeof( uint16 ) + sizeof( uint8 ), layerCount );
        if ( io.validate( layerCount == _listSmear.size() ) == false )
            return;
        vector<SkinLayerSmearState> listSmear = _listSmear;
        for ( SkinLayerSmearState& smear : listSmear )
        {
            io.value( smear );
        }
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
            _listSmear = std::move( listSmear );
    }

    void CharacterBodyDynamicsComponent::update( GameObjectManager& manager )
    {
        if ( _pendingSeconds <= 0.0f )
            return; // 틱이 시간을 쌓지 않은 프레임(정지 · 편집 모드)에는 하지 않는다 — 시스템은 매 프레임 돈다
        const float32 seconds                     = _pendingSeconds;
        _pendingSeconds                           = 0.0f;
        GameObject&                   owner       = getOwner();
        CharacterAppearanceComponent* pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        if ( pAppearance == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "BodyDynamics.NoAppearance", "'%#' has a CharacterBodyDynamicsComponent without a CharacterAppearanceComponent - the body profile does nothing",
                                  getOwnerName().c_str() );
            _listPendingHit.clear(); // 찍을 표면이 없는 맞음은 쌓지 않는다
            return;
        }
        const AppearanceDatabase*      pDatabase = pAppearance->findDatabase();
        const ResolvedAppearance&      resolved  = pAppearance->getResolvedAppearance();
        const CharacterBodyProfileDef* pProfile  = pDatabase != nullptr && resolved._bodyProfile.empty() == false ? pDatabase->getBodyProfiles().findProfile( resolved._bodyProfile ) : nullptr;
        // 해시는 프로필 id 만 담는다. 프로필 데이터를 다시 읽으면(판이 오르면) 같은 id 라도 다시 건다.
        const uint32 revision = pDatabase != nullptr ? pDatabase->getRevision() : 0;
        if ( resolved._hash != _appliedHash || revision != _appliedRevision )
        {
            applyProfile( *pAppearance, pProfile, resolved._hash );
            _appliedRevision = revision;
        }

        // 리그 몸 입력: 굽 높이 · 지글 물성 · 동작 배율 · 충격. 리그가 아직 묶이지 않았으면 묶인 뒤 첫 프레임에 건다.
        _footLift                        = pAppearance->getFootLift();
        PoseModifierComponent* pModifier = owner.getComponent<PoseModifierComponent>();
        _motionScale                     = pProfile != nullptr ? pProfile->computeActionScale( owner.getTags() ) : 1.0f;
        if ( pModifier != nullptr && pModifier->isRigReady() )
        {
            RigCharacterInput& input = pModifier->getRigInstance().getBodyInput();
            input.setFootLift( _footLift );
            input.setMotionScale( _motionScale );
            input.addImpulse( _pendingImpulse );
            if ( _bJiggleApplied == SW_FALSE )
            {
                input.setJiggleGroups( pProfile != nullptr ? pProfile->_listJiggle : vector<RigJiggleGroupParams>{} );
                (void)RigJiggleNode::validateGroups( pModifier->getRigInstance(), pModifier->getRigPath() ); // 없는 묶음은 오류로 남는다 — 그 노드는 쉰다
                _bJiggleApplied = SW_TRUE;
            }
        }
        _pendingImpulse = float3{};
        // 탄착 · 홍조는 몸 프로필이 없어도 걸린다
        paintHits( *pAppearance );
        updateFlush( *pAppearance, seconds );
        if ( pProfile != nullptr && pProfile->_bHasPupil == SW_TRUE )
            updatePupil( manager, *pAppearance, *pProfile, seconds );
        if ( pProfile != nullptr )
            updateFluids( *pAppearance, *pProfile, seconds );
        // 수동 방아쇠는 프로필이 없어도 끝난다(홍조가 읽는다)
        for ( ManualTrigger& manual : _listManualTrigger )
        {
            (void)manual._remaining.update( GameSeconds{ seconds } ); // 켜짐은 읽는 쪽이 isActive 로 본다
        }
    }

    float32 CharacterBodyDynamicsComponent::measureEyeLuminance( GameObjectManager& manager, const float3& eye ) const
    {
        float32      luminance = 0.0f;
        const uint64 ownerID   = getOwner().getObjectID();
        for ( LightComponent* pLight : manager.getComponentRegistry().getAll<LightComponent>( LightComponent::getRegistryIndex( LightKind::Directional ) ) )
        {
            const DirectionalLightComponent* pSun = static_cast<const DirectionalLightComponent*>( pLight );
            if ( pSun == nullptr || pSun->isActiveInHierarchy() == false )
                continue;
            // 해 쪽으로 쏜 광선이 막히면 그늘 · 실내다 — 주변광만 받는다. 시간대(`DaylightComponent`) · 날씨(카탈로그의 SunIntensity 바인딩)는 해 세기에 이미 들어 있다.
            const float3       towardSun = -pSun->getLightDirection();
            CharacterHitResult blocker;
            const bool         bShaded = _sunTraceDistance > 0.0f && CharacterHitResult::raycast3D( manager, eye, towardSun, _sunTraceDistance, CharacterHitResult::kAllLayers, ownerID, blocker );
            const float32      ambient = pSun->getAmbient() * pSun->getIntensity();
            luminance += ( bShaded ? 0.0f : pSun->getIntensity() ) + ambient;
        }
        for ( LightComponent* pLight : manager.getComponentRegistry().getAll<LightComponent>( LightComponent::getRegistryIndex( LightKind::Point ) ) )
        {
            if ( pLight == nullptr || pLight->isActiveInHierarchy() == false )
                continue;
            const float32 distanceSquared = ( pLight->getLightPosition() - eye ).getLengthSquared();
            luminance += pLight->getIntensity() / ( 1.0f + distanceSquared ); // 거리 제곱 감쇠(가까운 횃불 · 실내등)
        }
        return luminance;
    }

    void CharacterBodyDynamicsComponent::updatePupil( GameObjectManager& manager, CharacterAppearanceComponent& appearance, const CharacterBodyProfileDef& profile, float32 seconds )
    {
        (void)_luminanceHold.update( GameSeconds{ seconds } );
        if ( _luminanceHold.isActive() == false )
        {
            float4x4 eyeWorld{};
            if ( appearance.tryGetSocketWorldTransform( _eyeSocket, eyeWorld ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "BodyDynamics.EyeSocketMissing", "'%#': eye socket '%#' is not in the appearance - pupil adaptation stops", getOwner().getName().c_str(), _eyeSocket.c_str() );
                return;
            }
            _eyeLuminance = measureEyeLuminance( manager, eyeWorld.getTranslation() );
            _luminanceHold.start( CharacterBodyDynamicsComponentInternal::kLuminanceInterval );
        }
        const BodyPupilDef& pupil        = profile._pupil;
        const float32       emotion      = pupil._emotionCurve.empty() ? 0.0f : computeTriggerStrength( pupil._emotionCurve );
        const float32       target       = MathUtil::saturate( pupil.computeTargetSize( _eyeLuminance ) + emotion * pupil._emotionScale );
        _pupilSize                       = pupil.advance( _pupilSize, target, seconds );
        SkeletalMeshComponent* pBody     = getOwner().getComponent<SkeletalMeshComponent>();
        MaterialInstance*      pInstance = pBody != nullptr ? pBody->getOrCreateMaterialInstance() : nullptr;
        if ( pInstance != nullptr )
            pInstance->setScalarParameter( pupil._parameter, _pupilSize ); // 눈 셰이딩 기능(머티리얼 작업)이 같은 이름을 읽는다
    }

    void CharacterBodyDynamicsComponent::updateFluids( CharacterAppearanceComponent& appearance, const CharacterBodyProfileDef& profile, float32 seconds )
    {
        CharacterSurfaceState&    surface  = appearance.getSurfaceState();
        const ResolvedAppearance& resolved = appearance.getResolvedAppearance();
        for ( size_t fluidIndex = 0; fluidIndex < profile._listFluid.size() && fluidIndex < _listFluid.size(); ++fluidIndex )
        {
            const BodyFluidDef& def    = profile._listFluid[fluidIndex];
            FluidStream&        stream = _listFluid[fluidIndex];
            const float32       amount = computeTriggerStrength( def._trigger );
            if ( appearance.hasSurfaceState() ) // 그릴 표면이 없으면 줄기가 흐르지 않는다 — 내면 사라질 길 없이 쌓인다
                stream._emitAccumulator.add( amount * def._ratePerSecond * seconds );
            else
                stream._listDistance.clear();
            while ( stream._emitAccumulator.takeOne() )
            {
                stream._listDistance.push_back( 0.0f );
            }
            if ( stream._listDistance.empty() )
            {
                updateFluidEffect( appearance, def, stream, amount, 0, seconds );
                continue;
            }
            // 자국을 찍을 부품 — 이름을 적었으면 그 몸 부품, 아니면 몸 첫 부품(해석 순서의 0 번이 몸이다).
            // 적은 이름이 차림에 없으면 몸 첫 부품에 몰래 찍지 않고 알린 뒤 이 줄기를 건너뛴다.
            optional<uint32> partIndex;
            if ( def._part.empty() )
                partIndex = 0u;
            for ( size_t index = 0; def._part.empty() == false && index < resolved._listPart.size(); ++index )
            {
                if ( resolved._listPart[index]._owner.empty() && resolved._listPart[index]._partName == def._part )
                    partIndex = static_cast<uint32>( index );
            }
            if ( partIndex.has_value() == false )
            {
                SW_LOG_ERROR_ONCE_ID( "BodyDynamics.FluidPartUnknown", "'%#': 체액 '%#' 의 부품 '%#' 이 차림의 몸 부품에 없다 - 자국을 찍지 않는다", getOwner().getName().c_str(), def._name.c_str(), def._part.c_str() );
                stream._listDistance.clear();
                updateFluidEffect( appearance, def, stream, amount, 0, seconds );
                continue;
            }
            const float32 length = def.computePathLength();
            for ( float32& distance : stream._listDistance )
            {
                const float2 from = def.samplePath( distance );
                distance += def._speed * seconds;
                const float2 to = def.samplePath( distance );
                if ( surface.paintHit( *partIndex, CharacterGeometryConstant::kNoGroup, def._channel, to, def._radius, def._wetValue ) == false )
                {
                    SW_LOG_ERROR_ONCE_ID( "BodyDynamics.FluidChannelUnknown", "'%#': fluid '%#' channel '%#' is not in the surface channels - no tears are drawn", getOwner().getName().c_str(), def._name.c_str(),
                                          def._channel.c_str() );
                }
                if ( def._residueChannel.empty() == false )
                    (void)surface.paintHit( *partIndex, CharacterGeometryConstant::kNoGroup, def._residueChannel, to, def._radius, def._residueValue );
                // 화장 번짐 — 눈물 길 아래의 층이 흐름 방향으로 끌리고 묽어진다(층의 번짐 저항만큼 덜).
                const float2  flow    = to - from;
                const float32 length2 = flow.getLength();
                if ( length2 <= 0.0f )
                    continue;
                for ( size_t layerIndex = 0; layerIndex < _listSmear.size(); ++layerIndex )
                {
                    _listSmear[layerIndex].advect( to, flow * ( 1.0f / length2 ), def._radius * 2.0f, _fluidSmearStrength * seconds, _listSmearResistance[layerIndex], CharacterBodyDynamicsComponentInternal::kSmearDilution );
                }
            }
            uint32 arrivedCount = 0; // 이번에 경로 끝(턱)에 닿은 줄기 — 방울이 된다
            for ( const float32 distance : stream._listDistance )
            {
                arrivedCount += distance > length ? 1u : 0u;
            }
            VectorUtil::removeIf( stream._listDistance, [length]( float32 distance )
            { return distance > length; } );
            updateFluidEffect( appearance, def, stream, amount, arrivedCount, seconds );
        }
        if ( _pendingWipe > 0.0f )
        {
            // 닦기: 눈가에서 옆으로 끈다(첫 체액 출처 둘레 — 출처가 없으면 얼굴 가운데로 본다).
            const float2 center = profile._listFluid.empty() ? float2{ 0.5f, 0.5f } : profile._listFluid.front().samplePath( 0.0f );
            for ( size_t layerIndex = 0; layerIndex < _listSmear.size(); ++layerIndex )
            {
                _listSmear[layerIndex].drag( center, float2{ 1.0f, 0.0f }, CharacterBodyDynamicsComponentInternal::kWipeRadius, _pendingWipe, _listSmearResistance[layerIndex] );
            }
            _pendingWipe = 0.0f;
        }
    }

    void CharacterBodyDynamicsComponent::updateFluidEffect( CharacterAppearanceComponent& appearance, const BodyFluidDef& def, FluidStream& stream, float32 amount, uint32 arrivedCount,
                                                            float32 seconds )
    {
        if ( def._effect.empty() )
            return;
        // 방울은 줄기가 턱에 닿은 뒤 잠시, 가닥은 방아쇠가 켜진 동안이다.
        if ( arrivedCount > 0 )
            stream._dripRemaining.start( def._drip );
        const bool bWanted = def._bStrand ? amount > 0.0f : stream._dripRemaining.isActive();
        (void)stream._dripRemaining.update( GameSeconds{ seconds } );

        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = owner.getMutableManager();
        VFXComponent*      pEffect  = pManager != nullptr ? pManager->resolveComponent( stream._effect ) : nullptr;
        if ( pEffect == nullptr )
        {
            if ( bWanted == false )
                return; // 아직 한 번도 켜지 않았다 — 만들지 않는다
            pEffect = owner.addComponent<VFXComponent>();
            if ( pEffect == nullptr )
                return;
            pEffect->setEffectPath( def._effect.path() );
            pEffect->play(); // 방출기는 되풀이다 — 켜고 끄기는 방출기 단위로(꺼도 떨어지던 방울은 끝까지 떨어진다)
            stream._effect    = TComponentHandle<VFXComponent>{ pEffect };
            stream._bEffectOn = SW_TRUE;
        }
        float4x4 socketWorld{};
        if ( appearance.tryGetSocketWorldTransform( def._socket, socketWorld ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "BodyDynamics.FluidSocketMissing", "'%#': fluid '%#' socket '%#' is not in the appearance - no drips or strands", owner.getName().c_str(), def._name.c_str(),
                                  def._socket.c_str() );
            return;
        }
        pEffect->setWorldPosition( socketWorld.getTranslation() );
        if ( bWanted == ( stream._bEffectOn == SW_TRUE ) )
            return;
        for ( uint32 emitterIndex = 0; emitterIndex < pEffect->getEmitterCount(); ++emitterIndex )
        {
            (void)pEffect->setEmitterEnabled( emitterIndex, bWanted );
        }
        stream._bEffectOn = bWanted ? SW_TRUE : SW_FALSE;
    }

    void CharacterBodyDynamicsComponent::removeFluidEffects()
    {
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        for ( FluidStream& stream : _listFluid )
        {
            VFXComponent* pEffect = pManager != nullptr ? pManager->resolveComponent( stream._effect ) : nullptr;
            if ( pEffect != nullptr )
                (void)owner.removeComponent( pEffect );
            stream._effect = TComponentHandle<VFXComponent>{};
        }
    }

    float32 CharacterBodyDynamicsComponent::computeActiveFluidEffects() const
    {
        float32 count = 0.0f;
        for ( const FluidStream& stream : _listFluid )
        {
            count += stream._bEffectOn == SW_TRUE ? 1.0f : 0.0f;
        }
        return count;
    }

    float32 CharacterBodyDynamicsComponent::computeJiggleDisplacement() const
    {
        const PoseModifierComponent* pModifier = getOwner().getComponent<PoseModifierComponent>();
        if ( pModifier == nullptr || pModifier->isRigReady() == false )
            return 0.0f;
        float32            largest  = 0.0f;
        const RigInstance& instance = pModifier->getRigInstance();
        for ( uint32 nodeIndex = 0; nodeIndex < instance.getNodeCount(); ++nodeIndex )
        {
            const RigNode& node = instance.getNode( nodeIndex );
            if ( node.getTypeName().view() != RigJiggleNode::kTypeName )
                continue;
            const RigSpringChain& chain        = static_cast<const RigJiggleNode&>( node ).getChain();
            const vector<float3>& listParticle = chain.getParticles();
            const vector<float3>& listAnimated = chain.getAnimatedPositions();
            if ( listParticle.empty() || listParticle.size() != listAnimated.size() )
                continue;
            largest = MathUtil::max( largest, ( listParticle.back() - listAnimated.back() ).getLength() );
        }
        return largest;
    }

    float32 CharacterBodyDynamicsComponent::computeFluidWetness() const
    {
        const CharacterAppearanceComponent* pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        const AppearanceDatabase*           pDatabase   = pAppearance != nullptr ? pAppearance->findDatabase() : nullptr;
        if ( pDatabase == nullptr || pAppearance->hasSurfaceState() == false )
            return 0.0f;
        const CharacterBodyProfileDef* pProfile = pDatabase->getBodyProfiles().findProfile( pAppearance->getResolvedAppearance()._bodyProfile );
        if ( pProfile == nullptr )
            return 0.0f;
        const CharacterSurfaceState& surface = pAppearance->getSurfaceState();
        float32                      largest = 0.0f;
        for ( const BodyFluidDef& fluid : pProfile->_listFluid )
        {
            for ( uint32 part = 0; part < surface.getPartCount(); ++part )
            {
                const SurfaceMask* pMask = surface.findMask( part, fluid._channel );
                if ( pMask == nullptr )
                    continue;
                for ( const float32 texel : pMask->getTexels() )
                {
                    largest = MathUtil::max( largest, texel );
                }
            }
        }
        return largest;
    }

    float32 CharacterBodyDynamicsComponent::computeMaxSmearDilution() const
    {
        float32 largest = 0.0f;
        for ( const SkinLayerSmearState& smear : _listSmear )
        {
            const uint32  resolution = smear.getResolution();
            const float32 last       = resolution > 1u ? static_cast<float32>( resolution - 1u ) : 1.0f;
            for ( uint32 y = 0; y < resolution; ++y )
            {
                for ( uint32 x = 0; x < resolution; ++x )
                {
                    largest = MathUtil::max( largest, smear.sampleDilution( float2{ static_cast<float32>( x ) / last, static_cast<float32>( y ) / last } ) );
                }
            }
        }
        return largest;
    }
} // namespace sw
