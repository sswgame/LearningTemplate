#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCueItemDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/Time/Countdown.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/Visual/Component/DecalComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/VolumeShape.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/CameraShakeChannel.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /** @brief `<Item type="VFX" effect/>` 의 인자입니다. */
    REFLECT()
    struct AbilityCueVFXParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AssetRef<VFXEffectDef> _effect{};
    };

    /** @brief `<Item type="Prefab" prefab/>` 의 인자입니다. */
    REFLECT()
    struct AbilityCuePrefabParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AssetRef<PrefabAsset> _prefab{};
    };

    /** @brief `<Item type="Sound" event positional/>` 의 인자입니다. */
    REFLECT()
    struct AbilityCueSoundParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _event{};
        PROPERTY()
        bool _bPositional{ true }; ///< 끄면 자리 없는 2D 소리다
    };

    /** @brief `<Item type="CameraShake" amplitude duration radius/>` 의 인자입니다. */
    REFLECT()
    struct AbilityCueCameraShakeParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0001, Units = m )
        float32 _amplitude{ 0.0f };
        PROPERTY( Required, Min = 0.001, Units = s )
        Duration _duration{};
        PROPERTY( Min = 0, Units = m )
        float32 _radius{ 0.0f }; ///< 거리로 약해져 사라지는 반경. 0 이면 거리와 상관없다
    };

    /** @brief `<Item type="Decal" prefab size depth/>` 의 인자입니다. 각도는 재생마다 다르다. */
    REFLECT()
    struct AbilityCueDecalParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AssetRef<PrefabAsset> _prefab{};
        PROPERTY( Required, Min = 0.001, Units = m )
        float32 _size{ 0.0f };
        PROPERTY( Required, Min = 0.001, Units = m )
        float32 _depth{ 0.0f };
    };

    /** @brief `<Item type="Light" color intensity radius/>` 의 인자입니다. */
    REFLECT()
    struct AbilityCueLightParams
    {
        REFLECT_BODY();

        PROPERTY()
        SRGBColor _color{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Required, Min = 0.0001 )
        float32 _intensity{ 0.0f };
        PROPERTY( Min = 0.001, Units = m )
        float32 _radius{ PointLightComponent::kDefaultRadius };
    };

    /** @brief `<Item type="PostProcess" …/>` 의 인자입니다. 후처리 값(`PostProcessSettings`)은 적은 칸만 덮는다. */
    REFLECT()
    struct AbilityCuePostProcessParams : public PostProcessSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Units = m )
        float32 _radius{ 0.0f }; ///< 효과가 온전한 반경. 0 이면 어디서나 보인다
        PROPERTY( Min = 0, Units = m )
        float32 _blendRadius{ 0.0f }; ///< 반경 밖에서 옅어지는 거리
        PROPERTY( Min = 0, Max = 1 )
        float32 _weight{ 1.0f };
        PROPERTY()
        float32 _priority{ 0.0f };
    };

    /** @brief `<Item type="Haptic" effect scale/>` 의 인자입니다. */
    REFLECT()
    struct AbilityCueHapticParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AssetRef<HapticEffectDef> _effect{};
        PROPERTY( Min = 0, Max = 1 )
        float32 _scale{ 1.0f };
    };

    /** @brief `<Item type="HitStop" duration/>` 의 인자입니다. 멈춘 동안 게임 시간은 흐르지 않으므로 실제 시간이다. */
    REFLECT()
    struct AbilityCueHitStopParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.001, Units = s )
        Duration _duration{};
    };

    namespace
    {
        /** @brief 항목 종류들이 함께 쓰는 도우미입니다. */
        struct AbilityCueItemDefInternal
        {
            static constexpr const utf8* kElementName = "Item";

            /** @brief 오브젝트를 자리에 둡니다. */
            static void applyPlacement( SceneComponent& scene, const AbilityCuePlacement& placement )
            {
                if ( placement._bOriented )
                    scene.setWorldTransform( placement._world );
                else
                    scene.setWorldPosition( placement._world.getTranslation() );
            }

            /** @brief 형식 T 의 씬 컴포넌트 하나를 단 임시 오브젝트를 자리에 세웁니다. */
            template <typename T>
            static T* createObject( const AbilityCuePlayContext& context )
            {
                GameObject* const pObject = context._manager.createGameObject( hashed_string( "AbilityCueItem" ) );
                if ( pObject == nullptr )
                    return nullptr;
                pObject->setTransient( true );
                T* const pComponent = pObject->addComponent<T>();
                if ( pComponent != nullptr )
                    applyPlacement( *pComponent, context._placement );
                return pComponent;
            }

            /** @brief 진동을 받을 패드입니다. 없으면 nullptr 입니다. */
            static GamepadDevice* findPad()
            {
                const InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
                return pInput != nullptr ? pInput->getGamepad( 0 ) : nullptr;
            }

            /** @brief 이번 프레임의 실제 경과입니다. 진동 · 히트 스톱은 게임 시간이 멈춰도 흐른다. */
            static RealSeconds getRealDeltaTime() { return GameInstanceSubsystem::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime(); }

            /** @brief 인자 구조체 하나로 만들어지는 종류의 팩토리입니다. */
            template <typename TItem>
            static shared_ptr<const IAbilityCueItem> createItem( const vector<NamedText>& listArgument, ValidationContext& context )
            {
                const PropertyReadResult<typename TItem::Params> read = XMLFields::readNamedValues<typename TItem::Params>( kElementName, listArgument, context );
                if ( read._bValid == false )
                    return nullptr;
                return make_shared<const TItem>( read._value );
            }
        };

        /** @brief 세운 오브젝트 하나(프리팹 · 이펙트 · 데칼 · 빛 · 후처리 볼륨)의 재생입니다. 멈추면 오브젝트를 지운다. */
        class ObjectCuePlayback final : public IAbilityCuePlayback
        {
        public:
            /** @param bFollowsVFX 켜면 오브젝트의 이펙트가 끝날 때 함께 끝난다. 끄면 오브젝트가 사라질 때 끝난다. */
            ObjectCuePlayback( const GameObject& object, bool bEndsByItself, bool bFollowsVFX )
                : _object{ object.getHandle() }
                , _bEndsByItself{ bEndsByItself ? SW_TRUE : SW_FALSE }
                , _bFollowsVFX{ bFollowsVFX ? SW_TRUE : SW_FALSE }
                , _reserved{ 0 }
            {
            }

            bool update( GameObjectManager& manager, GameSeconds /*deltaTime*/ ) override
            {
                const GameObject* const pObject = manager.resolveGameObject( _object );
                if ( pObject == nullptr || _bFollowsVFX == SW_FALSE )
                    return pObject != nullptr;
                const VFXComponent* const pVFX = pObject->getComponent<VFXComponent>();
                return pVFX != nullptr && pVFX->isPlaying();
            }

            void move( GameObjectManager& manager, const AbilityCuePlacement& placement ) override
            {
                const GameObject* const pObject = manager.resolveGameObject( _object );
                SceneComponent* const   pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
                if ( pScene != nullptr )
                    AbilityCueItemDefInternal::applyPlacement( *pScene, placement );
            }

            void stop( GameObjectManager& manager ) override { manager.destroyGameObject( _object ); }
            bool endsByItself() const override { return _bEndsByItself == SW_TRUE; }

        private:
            GameObjectHandle       _object;
            uint8                  _bEndsByItself : 1;
            uint8                  _bFollowsVFX   : 1;
            [[maybe_unused]] uint8 _reserved      : 6;
        };

        /** @brief 소리 하나의 재생입니다. 끝난 소리를 묻는 창구가 없어 멈출 때까지 쥔다. */
        class SoundCuePlayback final : public IAbilityCuePlayback
        {
        public:
            /** @param emitterID 따라 움직이는 소리가 쥔 자리입니다. 무효면 자리를 옮기지 않는 소리다. */
            SoundCuePlayback( SoundPlayingID playingID, HeldEmitterID emitterID )
                : _playingID{ playingID }
                , _emitterID{ emitterID }
            {
            }

            bool update( GameObjectManager& /*manager*/, GameSeconds /*deltaTime*/ ) override { return _playingID.isValid(); }

            void move( GameObjectManager& /*manager*/, const AbilityCuePlacement& placement ) override
            {
                ISoundPlayer* const pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
                if ( pPlayer != nullptr && _emitterID.isValid() )
                    pPlayer->updateHeldEmitter( _emitterID, placement._world.getTranslation(), hashed_string{}, 0.0f );
            }

            void stop( GameObjectManager& /*manager*/ ) override
            {
                ISoundPlayer* const pPlayer = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
                if ( _emitterID.isValid() == false )
                    GameSound::stop( _playingID, ISoundPlayer::kEventFade );
                else if ( pPlayer != nullptr )
                    pPlayer->releaseHeldEmitter( _emitterID, _playingID, ISoundPlayer::kEventFade );
                _playingID = SoundPlayingID{};
                _emitterID = HeldEmitterID{};
            }

            bool endsByItself() const override { return _emitterID.isValid() == false; }

        private:
            SoundPlayingID _playingID;
            HeldEmitterID  _emitterID;
        };

        /** @brief 카메라 흔들림 하나의 재생입니다. 멈추면 같은 번호의 멈춤 요청을 낸다. */
        class CameraShakeCuePlayback final : public IAbilityCuePlayback
        {
        public:
            CameraShakeCuePlayback( uint32 playID, Duration duration )
                : _playID{ playID }
                , _remaining{ duration }
            {
            }

            bool update( GameObjectManager& /*manager*/, GameSeconds deltaTime ) override
            {
                _remaining.update( deltaTime );
                return _remaining.isActive();
            }

            void stop( GameObjectManager& manager ) override
            {
                if ( _remaining.isActive() == false )
                    return;
                CameraShakeRequest request;
                request._playID = _playID;
                request._bStop  = true;
                manager.getCameraRegistry().getShakeChannel().broadcast( request );
                _remaining.clear();
            }

            bool endsByItself() const override { return true; }

        private:
            uint32    _playID;
            Countdown _remaining;
        };

        /** @brief 패드 진동 하나의 재생입니다. */
        class HapticCuePlayback final : public IAbilityCuePlayback
        {
        public:
            explicit HapticCuePlayback( const SharedAssetRef<HapticEffectDef>& pEffect )
                : _pEffect{ pEffect }
                , _remaining{ pEffect->getDuration() }
            {
            }

            bool update( GameObjectManager& /*manager*/, GameSeconds /*deltaTime*/ ) override
            {
                if ( endsByItself() == false )
                    return true;
                _remaining.update( AbilityCueItemDefInternal::getRealDeltaTime() );
                return _remaining.isActive();
            }

            void stop( GameObjectManager& /*manager*/ ) override
            {
                GamepadDevice* const pPad = AbilityCueItemDefInternal::findPad();
                if ( pPad != nullptr && _remaining.isActive() )
                    pPad->stopHaptic( *_pEffect );
                _remaining.clear();
            }

            bool endsByItself() const override { return _pEffect->_loopMode == LoopMode::Once; }

        private:
            SharedAssetRef<HapticEffectDef> _pEffect;
            RealCountdown                   _remaining;
        };

        /** @brief 히트 스톱 하나의 재생입니다. 쥔 정지 요청을 놓으면 세계 시계가 다시 흐른다. */
        class HitStopCuePlayback final : public IAbilityCuePlayback
        {
        public:
            HitStopCuePlayback( Subscription pause, Duration duration )
                : _pause{ std::move( pause ) }
                , _remaining{ duration }
            {
            }

            bool update( GameObjectManager& /*manager*/, GameSeconds /*deltaTime*/ ) override
            {
                _remaining.update( AbilityCueItemDefInternal::getRealDeltaTime() );
                return _remaining.isActive();
            }

            void stop( GameObjectManager& /*manager*/ ) override { _pause = Subscription{}; }
            bool endsByItself() const override { return true; }

        private:
            Subscription  _pause;
            RealCountdown _remaining;
        };

        /** @brief 입자 이펙트를 냅니다. 풀(`VFXEffectPoolSubsystem`)은 칸을 돌려 써 하나만 끄거나 붙일 수 없어 쓰지 않는다. */
        class VFXCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCueVFXParams;

            explicit VFXCueItem( const Params& params )
                : _params{ params }
            {
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                VFXComponent* const pVFX = AbilityCueItemDefInternal::createObject<VFXComponent>( context );
                if ( pVFX == nullptr )
                    return nullptr;
                pVFX->setEffectPath( _params._effect.path() );
                pVFX->play(); // 끝난 이펙트의 오브젝트를 지워야 하므로 원샷도 늘 쥔다
                return make_unique<ObjectCuePlayback>( pVFX->getOwner(), pVFX->isLooping() == false, true );
            }

            void collectAssetPaths( vector<string>& inoutListPath ) const override { inoutListPath.emplace_back( _params._effect.path() ); }

        private:
            Params _params;
        };

        /** @brief 프리팹을 세웁니다. 스스로 사라지는 시한은 프리팹이 갖는다. */
        class PrefabCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCuePrefabParams;

            explicit PrefabCueItem( const Params& params )
                : _params{ params }
            {
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                GameObject* const     pSpawned = PrefabCache::spawnInScene( context._manager, _params._prefab.path(), SpawnLifetime::Derived );
                SceneComponent* const pScene   = pSpawned != nullptr ? pSpawned->getPrimarySceneComponent() : nullptr;
                if ( pScene == nullptr )
                {
                    // 같은 큐가 맞을 때마다 나므로 한 번만 남긴다(데이터 결함이라 첫 줄로 충분하다)
                    SW_LOG_WARNING_ONCE_ID( "AbilityCueItem.PrefabNotPlaced", "큐 항목의 프리팹 '%#' 를 세우지 못했거나 씬 컴포넌트가 없다", _params._prefab.path() );
                    if ( pSpawned != nullptr )
                        context._manager.destroyGameObject( pSpawned ); // 자리를 못 잡은 큐가 원점에 쌓이지 않게
                    return nullptr;
                }
                AbilityCueItemDefInternal::applyPlacement( *pScene, context._placement );
                if ( context._bHeld == false )
                    return nullptr;
                return make_unique<ObjectCuePlayback>( *pSpawned, true, false );
            }

            void collectAssetPaths( vector<string>& inoutListPath ) const override { inoutListPath.emplace_back( _params._prefab.path() ); }

        private:
            Params _params;
        };

        /** @brief 오디오 이벤트를 냅니다. 붙은 소리만 자리를 쥐고 따라 움직인다. */
        class SoundCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCueSoundParams;

            explicit SoundCueItem( const Params& params )
                : _params{ params }
            {
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                const float3        position = context._placement._world.getTranslation();
                ISoundPlayer* const pPlayer  = GameInstanceSubsystem::findSubsystem<ISoundPlayer>();
                SoundPlayingID      playingID{};
                HeldEmitterID       emitterID{};
                const bool          bFollows = context._bAttached && _params._bPositional && pPlayer != nullptr;
                if ( bFollows )
                    emitterID = pPlayer->postEventHeld( _params._event, position, playingID );
                else
                    playingID = GameSound::postEvent( _params._event, _params._bPositional ? optional<float3>{ position } : nullopt );
                // 오디오 서비스가 없는 구성(헤드리스)과 거절된 소리는 번호가 무효다
                if ( context._bHeld == false || playingID.isValid() == false )
                    return nullptr;
                return make_unique<SoundCuePlayback>( playingID, emitterID );
            }

        private:
            Params _params;
        };

        /** @brief 씬의 흔들림 채널로 카메라 흔들림을 냅니다. */
        class CameraShakeCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCueCameraShakeParams;

            explicit CameraShakeCueItem( const Params& params )
                : _params{ params }
            {
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                CameraShakeRequest shake;
                shake._origin        = context._placement._world.getTranslation();
                shake._amplitude     = _params._amplitude;
                shake._duration      = _params._duration;
                shake._falloffRadius = _params._radius;
                shake._playID        = context._playID;
                context._manager.getCameraRegistry().getShakeChannel().broadcast( shake );
                if ( context._bHeld == false )
                    return nullptr;
                return make_unique<CameraShakeCuePlayback>( context._playID, _params._duration );
            }

        private:
            Params _params;
        };

        /** @brief 자리 아래의 표면에 데칼 프리팹을 얹습니다. */
        class DecalCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCueDecalParams;

            explicit DecalCueItem( const Params& params )
                : _params{ params }
            {
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                SW_ASSERT( context._pSurface != nullptr ); // `needsSurface` 라 재생기가 표면을 찾은 뒤에만 부른다
                const float32     angle   = RandomMix::toUnitFloatExclusive( RandomMix::mix32( context._playID ) ) * MathUtil::kTwoPi;
                const float4x4    world   = DecalComponent::computeSurfaceWorld( context._pSurface->_point, context._pSurface->_normal, angle, _params._size, _params._depth );
                GameObject* const pObject = DecalComponent::spawnOnSurface( context._manager, _params._prefab.path(), world );
                if ( pObject == nullptr )
                    return nullptr; // 까닭은 세우는 쪽이 남겼다
                pObject->setTransient( true );
                if ( context._bHeld == false )
                    return nullptr;
                return make_unique<ObjectCuePlayback>( *pObject, true, false );
            }

            void collectAssetPaths( vector<string>& inoutListPath ) const override { inoutListPath.emplace_back( _params._prefab.path() ); }
            bool needsSurface() const override { return true; }

        private:
            Params _params;
        };

        /** @brief 점광원을 켭니다. 스스로 꺼지지 않는다. */
        class LightCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCueLightParams;

            explicit LightCueItem( const Params& params )
                : _params{ params }
            {
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                PointLightComponent* const pLight = AbilityCueItemDefInternal::createObject<PointLightComponent>( context );
                if ( pLight == nullptr )
                    return nullptr;
                pLight->setColor( _params._color );
                pLight->setIntensity( _params._intensity );
                pLight->setRadius( _params._radius );
                return make_unique<ObjectCuePlayback>( pLight->getOwner(), false, false );
            }

        private:
            Params _params;
        };

        /** @brief 후처리 볼륨을 세웁니다. 스스로 꺼지지 않는다. */
        class PostProcessCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCuePostProcessParams;

            PostProcessCueItem( const Params& params, vector<PropertyName> listOverride )
                : _params{ params }
                , _listOverride{ std::move( listOverride ) }
            {
            }

            /** @brief 적은 속성 가운데 후처리 값인 것만 덮어쓰기 목록에 넣습니다. 하나도 없으면 오류다. */
            static shared_ptr<const IAbilityCueItem> create( const vector<NamedText>& listArgument, ValidationContext& context )
            {
                const PropertyReadResult<Params> read = XMLFields::readNamedValues<Params>( AbilityCueItemDefInternal::kElementName, listArgument, context );
                if ( read._bValid == false )
                    return nullptr;
                vector<PropertyName> listOverride;
                PostProcessSettings::StaticType()->forEachProperty( [&listArgument, &listOverride]( const PropertyInfo& prop )
                {
                    if ( VectorUtil::containsBy<&NamedText::_name>( listArgument, XMLFields::getAttributeName( prop ) ) )
                        listOverride.push_back( PropertyName::fromData( prop._name ) );
                } );
                if ( listOverride.empty() )
                {
                    context.addError( "AbilityCueItem.PostProcessWithoutValue", "<Item type=\"PostProcess\"> 가 덮어쓸 후처리 값을 하나도 적지 않았다" );
                    return nullptr;
                }
                return make_shared<const PostProcessCueItem>( read._value, std::move( listOverride ) );
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                PostProcessVolumeComponent* const pVolume = AbilityCueItemDefInternal::createObject<PostProcessVolumeComponent>( context );
                if ( pVolume == nullptr )
                    return nullptr;
                pVolume->setSettings( _params, _listOverride );
                pVolume->setVolume( _params._radius > 0.0f ? VolumeShape::makeSphere( _params._radius ) : VolumeShape::makeUnbound(), _params._blendRadius, _params._weight, _params._priority );
                return make_unique<ObjectCuePlayback>( pVolume->getOwner(), false, false );
            }

        private:
            Params               _params;
            vector<PropertyName> _listOverride;
        };

        /** @brief 첫 패드에 진동을 냅니다. */
        class HapticCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCueHapticParams;

            explicit HapticCueItem( const Params& params )
                : _params{ params }
            {
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                GamepadDevice* const pPad = AbilityCueItemDefInternal::findPad();
                if ( pPad == nullptr )
                    return nullptr;
                const SharedAssetRef<HapticEffectDef> pEffect = _params._effect.load();
                if ( pPad->playHaptic( pEffect.snapshot(), _params._scale ) == false )
                    return nullptr;
                // 되풀이 진동은 던져 두면 멈출 쪽이 없다 — 재생기가 보고 거절하도록 늘 돌려준다
                if ( context._bHeld == false && pEffect->_loopMode == LoopMode::Once )
                    return nullptr;
                return make_unique<HapticCuePlayback>( pEffect );
            }

            void collectAssetPaths( vector<string>& inoutListPath ) const override { inoutListPath.emplace_back( _params._effect.path() ); }

        private:
            Params _params;
        };

        /** @brief 세계 시계를 잠깐 멈춥니다. 키트의 `HitStopClock` 은 고정 스텝 시뮬레이션 안의 상태라 쓰지 않는다. */
        class HitStopCueItem final : public IAbilityCueItem
        {
        public:
            using Params = AbilityCueHitStopParams;

            explicit HitStopCueItem( const Params& params )
                : _params{ params }
            {
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& context ) const override
            {
                return make_unique<HitStopCuePlayback>( context._manager.getTimeClocks().addPauseRequest( SceneTimeClocks::kWorldClock ), _params._duration );
            }

        private:
            Params _params;
        };

        /** @brief 다른 큐를 부릅니다(`<Item type="Cue" tag/>`). 이어진 큐의 항목은 재생기가 같은 묶음에 넣는다. */
        class LinkedCueItem final : public IAbilityCueItem
        {
        public:
            explicit LinkedCueItem( TagID cueTag )
                : _cueTag{ cueTag }
            {
            }

            static shared_ptr<const IAbilityCueItem> create( const vector<NamedText>& listArgument, ValidationContext& context )
            {
                const PropertyReadResult<AbilityTagParams> read = XMLFields::readNamedValues<AbilityTagParams>( AbilityCueItemDefInternal::kElementName, listArgument, context );
                if ( read._bValid == false )
                    return nullptr;
                const optional<TagID> cueTag = TagRegistry::find( read._value._tag );
                if ( cueTag.has_value() == false )
                {
                    context.addError( "AbilityCueItem.TagUndeclared", "<Item type=\"Cue\" tag=\"%#\"> 는 태그 표(*.tags.xml)에 없다", read._value._tag );
                    return nullptr;
                }
                return make_shared<const LinkedCueItem>( *cueTag );
            }

            unique_ptr<IAbilityCuePlayback> play( const AbilityCuePlayContext& /*context*/ ) const override { return nullptr; }
            TagID                           getLinkedCueTag() const override { return _cueTag; }

        private:
            TagID _cueTag;
        };

        SW_STATIC_REGISTRATION( AbilityCueItemEntry, VFX, "VFX", &AbilityCueItemDefInternal::createItem<VFXCueItem> );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, Prefab, "Prefab", &AbilityCueItemDefInternal::createItem<PrefabCueItem> );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, Sound, "Sound", &AbilityCueItemDefInternal::createItem<SoundCueItem> );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, CameraShake, "CameraShake", &AbilityCueItemDefInternal::createItem<CameraShakeCueItem> );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, Decal, "Decal", &AbilityCueItemDefInternal::createItem<DecalCueItem> );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, Light, "Light", &AbilityCueItemDefInternal::createItem<LightCueItem> );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, PostProcess, "PostProcess", &PostProcessCueItem::create );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, Haptic, "Haptic", &AbilityCueItemDefInternal::createItem<HapticCueItem> );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, HitStop, "HitStop", &AbilityCueItemDefInternal::createItem<HitStopCueItem> );
        SW_STATIC_REGISTRATION( AbilityCueItemEntry, Cue, AbilityCueItemEntry::kLinkedCueName, &LinkedCueItem::create );
    } // namespace

    SW_DEFINE_REGISTRY( AbilityCueItemEntry::getEntries, LockedRegistrationList<const AbilityCueItemEntry>, RegistrationOrder::ByOrderThenName, TextCase::IgnoreCase )

    shared_ptr<const AbilityCueItemDef> AbilityCueItemDef::create( const AbilityCueItemParams& params, ValidationContext& context )
    {
        const utf8* const                pType  = params._type.c_str();
        const AbilityCueItemEntry* const pEntry = AbilityCueItemRegistry::find( params._type.view() );
        if ( pEntry == nullptr )
        {
            context.addError( "AbilityCueItem.UnknownType", "<Item type=\"%#\"> 는 등록된 큐 항목 종류가 아니다", pType );
            return nullptr;
        }
        shared_ptr<AbilityCueItemDef> pDef = make_shared<AbilityCueItemDef>();
        pDef->_pContent                    = pEntry->_pCreate( params._listArgument, context );
        if ( pDef->_pContent == nullptr )
        {
            context.addError( "AbilityCueItem.InvalidArguments", "<Item type=\"%#\"> 의 인자가 틀렸다", pType );
            return nullptr;
        }
        // 받아 놓고 듣지 않는 칸을 두지 않는다 — 이어진 큐의 항목이 저마다 자리 · 수명을 갖고, 표면에 얹은 것은 움직이지 않는다.
        const bool bPlaced         = params._socket.empty() == false || params._bAttach;
        const bool bLinkWithIgnore = pDef->_pContent->getLinkedCueTag().isValid() && ( bPlaced || params._lifetime.has_value() || params._stopTag.isValid() );
        if ( bLinkWithIgnore )
        {
            context.addError( "AbilityCueItem.LinkIgnoresField", "<Item type=\"%#\"> 는 socket · attach · lifetime · stopTag 를 받지 않는다 - 부르는 큐의 항목에 적는다", pType );
            return nullptr;
        }
        if ( pDef->_pContent->needsSurface() && params._bAttach )
        {
            context.addError( "AbilityCueItem.SurfaceItemAttached", "<Item type=\"%#\"> 는 표면에 얹으므로 attach 를 받지 않는다", pType );
            return nullptr;
        }
        if ( params._lifetime.has_value() && *params._lifetime <= Duration::zero() )
        {
            context.addError( "AbilityCueItem.LifetimeNotPositive", "<Item type=\"%#\"> 의 lifetime 은 0 보다 커야 한다", pType );
            return nullptr;
        }
        const expected<void> compiled = ConditionExpr::tryCompile( params._when, pDef->_condition, GameFlags::makeNameResolver() );
        if ( compiled.has_value() == false )
        {
            context.addError( "AbilityCueItem.InvalidCondition", "<Item type=\"%#\"> 의 조건식 when=\"%#\" 가 틀렸다: %#", pType, params._when, compiled.error().detail() );
            return nullptr;
        }
        pDef->_head = params;
        pDef->_head._listArgument.clear();
        return pDef;
    }

    shared_ptr<const AbilityCueItemDef> AbilityCueItemDef::makePrefab( const hashed_string& prefabPath )
    {
        AbilityCuePrefabParams params;
        params._prefab                     = prefabPath.view();
        shared_ptr<AbilityCueItemDef> pDef = make_shared<AbilityCueItemDef>();
        pDef->_pContent                    = make_shared<const PrefabCueItem>( params );
        return pDef;
    }

    shared_ptr<const AbilityCueItemDef> AbilityCueItemDef::makeCameraShake( float32 amplitude, Duration duration, float32 radius )
    {
        AbilityCueCameraShakeParams params;
        params._amplitude                  = amplitude;
        params._duration                   = duration;
        params._radius                     = radius;
        shared_ptr<AbilityCueItemDef> pDef = make_shared<AbilityCueItemDef>();
        pDef->_pContent                    = make_shared<const CameraShakeCueItem>( params );
        return pDef;
    }
} // namespace sw

#include "AbilityCueItemDef.cpp.gen.inl"
