#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/LaserRedirectComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @class GimmickPlateSystem
     * @brief 매니저 하나에 하나씩 붙는 압력판 무게 사본의 프레임 일입니다(`GimmickComponent::applyPlateWeights`).
     * @details 사본은 겹친 오브젝트(같은 그룹에서 틱할 수 있는 남)의 컴포넌트를 읽으므로 틱 밖 게임 스레드에서 받는다. 시스템이 프레임마다 일 하나를 `ApplyPrePhysics` 의
     *          틱 뒤 큐에 넣는다. 기믹의 틱 그룹이 `PrePhysics` 라 다음 틱의 스텝이 읽는 사본이다.
     */
    class GimmickPlateSystem final : public ComponentFrameSystem<GimmickPlateSystem, GimmickComponent, &GimmickComponent::applyPlateWeights>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "GimmickPlateSystem";
    };

    namespace
    {
        struct GimmickComponentInternal
        {
            static constexpr float32 kFarDistance = 1.0e9f;

            static float3 toRadians( const float3& degrees ) { return degrees * MathUtil::kDegreeToRadian; }

            /** @brief 노드 문제를 적습니다. 출처 id 는 노드 id 의 해시이고(편집 모델이 그래프 노드를 찾는다), 뒤 문제가 이 노드에 붙지 않게 출처를 되돌립니다. */
            static void addNodeError( ValidationContext& context, const hashed_string& nodeID, const utf8* pIssueID, string_view message )
            {
                context.setSource( static_cast<uint64>( nodeID.getHash() ), context.getSourceLabel() );
                context.addError( pIssueID, "%#", message );
                context.setSource( 0, context.getSourceLabel() );
            }

            /** @brief 무버가 따르는 스플라인입니다. 대상에 없으면 회로 주인의 것입니다. */
            static const SplineComponent* findMoverSpline( const GameObject& target, const Component& self )
            {
                const SplineComponent* pSpline = target.getComponent<SplineComponent>();
                return pSpline != nullptr ? pSpline : self.getOwner().getComponent<SplineComponent>();
            }
        };

        /** @brief 회로 상태 · 쉬는 자세 · 체크포인트를 모든 게임의 상태 스냅샷에 싣는다. */
        const StatefulComponentAutoRegister<GimmickComponent> s_gimmickComponentStateRegistration{ "GimmickComponent" };
    } // namespace

    struct GimmickComponent::BindingInfo
    {
        /** @brief 노드의 대상에 있어야 하는 것입니다. 뒤 값은 앞 값을 포함한다. */
        enum class TargetNeed : uint8
        {
            Nothing = 0,
            Trigger,       ///< `GimmickTriggerComponent`
            OverlapSensor, ///< 트리거와 겹침 감지체(겹친 것을 읽는다)
        };

        /** @brief 트리거 읽기 한 번이 받는 것입니다. */
        struct TriggerContext
        {
            const GameObjectManager&       _manager;
            const GameObject&              _target;
            const GimmickTriggerComponent* _pTrigger; ///< `_targetNeed` 가 `Nothing` 인 줄은 찾지 않는다(nullptr)
            int32                          _node;
            bool                           _bFirstStep; ///< 이번 틱의 첫 스텝(충격은 여기서만 읽는다)
        };

        /** @brief 액추에이터 적용 한 번이 받는 것입니다. */
        struct ActuatorContext
        {
            GameObjectManager&     _manager;
            GameObject&            _target;
            SceneComponent*        _pScene;
            const GimmickRestPose& _pose;
            int32                  _node;
            float32                _value; ///< `Gimmick::getActuatorValue`(열림 · 거리 · 높이 · 각도)
        };

        using BindFunction          = bool ( * )( GimmickComponent& self, int32 node, const GameObject* pTarget );
        using ReadFunction          = void ( * )( GimmickComponent& self, const TriggerContext& context );
        using ApplyFunction         = void ( * )( GimmickComponent& self, const ActuatorContext& context );
        using OffTickSampleFunction = float32 ( GimmickTriggerComponent::* )() const;

        const utf8*           _pType;
        const utf8*           _arrParamName[kMaxBoundParam]; ///< 줄의 함수가 읽는 매개변수 이름(빈 칸은 nullptr). `getBoundParam` 의 칸 순서다
        const utf8*           _pOutput;                      ///< 작동기가 읽는 출력 이름(없으면 nullptr)
        bool                  _bPulse;                       ///< 출력이 켜진 스텝마다 한 번씩 도는 펄스 작동기(`recordPulse`). 아니면 틱의 마지막 값만 적용한다
        TargetNeed            _targetNeed;
        BindFunction          _pBind;          ///< 노드를 묶을 때 한 번 부른다(대상이 없으면 nullptr 을 받는다). false 면 그 노드를 묶지 않는다
        OffTickSampleFunction _pSampleOffTick; ///< 틱 밖에서 받아 두는 값(`_listPlateWeight`). 남의 컴포넌트를 읽어 틱의 스텝이 바로 부를 수 없는 것
        ReadFunction          _pRead;          ///< 트리거: 스텝마다 대상에서 읽어 회로에 넣는다
        ApplyFunction         _pApply;         ///< 액추에이터: 회로 값을 대상에 적용한다

        // ------------------------------------------------------------------------------
        // 묶기
        // ------------------------------------------------------------------------------
        /** @brief 근접 노드의 태그를 한 번 찾습니다. 선언되지 않은 이름이면 노드를 묶지 않는다 — 빈 태그 거르기는 모든 오브젝트에 맞는다. */
        static bool bindProximity( GimmickComponent& self, int32 node, const GameObject* /*pTarget*/ )
        {
            const string& tagText = self._circuit.getParamText( self.getBoundParam( node, 0 ) );
            if ( tagText.empty() )
                return true;
            const expected<TagID> tag = TagRegistry::resolve( tagText, self._circuit.getNodeID( node ).c_str() );
            if ( tag.has_value() )
                self._listNodeTag[static_cast<size_t>( node )].addTag( *tag );
            return tag.has_value();
        }

        /** @brief 무버가 따르는 스플라인의 길이를 회로에 넣습니다. */
        static bool bindMover( GimmickComponent& self, int32 node, const GameObject* pTarget )
        {
            const SplineComponent* pSpline = pTarget != nullptr ? GimmickComponentInternal::findMoverSpline( *pTarget, self ) : nullptr;
            if ( pSpline != nullptr && pSpline->getWorldPath().isValid() )
                self._circuit.setPathLength( node, pSpline->getWorldPath().getLength() );
            return true;
        }

        // ------------------------------------------------------------------------------
        // 트리거 읽기
        // ------------------------------------------------------------------------------
        static void readVolume( GimmickComponent& self, const TriggerContext& context )
        {
            if ( context._pTrigger != nullptr )
                self._circuit.setTriggerValue( context._node, static_cast<float32>( context._pTrigger->getOccupantCount() ) );
        }

        /** @brief 무게는 틱 밖에서 받은 사본이다(`_pSampleOffTick`). */
        static void readPressurePlate( GimmickComponent& self, const TriggerContext& context )
        {
            const size_t index = static_cast<size_t>( context._node );
            if ( context._pTrigger != nullptr && index < self._listPlateWeight.size() )
                self._circuit.setTriggerValue( context._node, self._listPlateWeight[index] );
        }

        static void readDamage( GimmickComponent& self, const TriggerContext& context )
        {
            if ( context._pTrigger == nullptr )
                return;
            const float32 impulse = self.readTriggerImpulse( *context._pTrigger, &GimmickTriggerComponent::peekDamage, &GimmickTriggerComponent::acknowledgeDamage, context._bFirstStep );
            self._circuit.addTriggerImpulse( context._node, impulse );
        }

        static void readInteraction( GimmickComponent& self, const TriggerContext& context )
        {
            if ( context._pTrigger == nullptr )
                return;
            const float32 impulse = self.readTriggerImpulse( *context._pTrigger, &GimmickTriggerComponent::peekUses, &GimmickTriggerComponent::acknowledgeUses, context._bFirstStep );
            self._circuit.addTriggerImpulse( context._node, impulse );
        }

        static void readSignal( GimmickComponent& self, const TriggerContext& context )
        {
            if ( context._pTrigger != nullptr )
                self._circuit.setTriggerValue( context._node, context._pTrigger->getSignal() );
        }

        /** @brief 대상 위치에서 `direction`(대상 회전 적용) × `range` 광선이 막혔으면 1 입니다. */
        static void readLaser( GimmickComponent& self, const TriggerContext& context )
        {
            const SceneComponent* pScene   = context._target.getPrimarySceneComponent();
            bool                  bBlocked = false;
            if ( pScene != nullptr )
            {
                const float4x4                 world     = pScene->getWorldMatrix();
                const float3                   origin    = pScene->getWorldPosition();
                const float3                   direction = float3::transformVector( self._circuit.getParamVector( self.getBoundParam( context._node, 0 ) ), world ).normalized();
                const float32                  range     = self._circuit.getParamNumber( self.getBoundParam( context._node, 1 ) );
                const ScenePhysicsRaycastQuery query{ context._manager };
                bBlocked = LaserRedirectComponent::traceBlocked( query, context._manager, origin, direction, range, context._target.getObjectID() );
            }
            self._circuit.setTriggerValue( context._node, bBlocked ? 1.0f : 0.0f );
        }

        /** @brief `tag` 를 가진 가장 가까운 오브젝트까지의 거리입니다(`planar` 면 Z 를 뺀다). 태그가 없거나 아무도 없으면 먼 값이다. */
        static void readProximity( GimmickComponent& self, const TriggerContext& context )
        {
            const size_t          index        = static_cast<size_t>( context._node );
            const SceneComponent* pScene       = context._target.getPrimarySceneComponent();
            const bool            bNoTagFilter = index >= self._listNodeTag.size() || self._listNodeTag[index].getTagCount() == 0 || pScene == nullptr;
            float32               distance     = GimmickComponentInternal::kFarDistance;
            if ( bNoTagFilter == false )
            {
                const bool              bPlanar = self._circuit.getParamNumber( self.getBoundParam( context._node, 1 ) ) != 0.0f;
                const optional<float32> nearest = GimmickUtil::findNearestTaggedDistance( context._manager, self._listNodeTag[index], pScene->getWorldPosition(),
                                                                                          context._target.getObjectID(), bPlanar, self._listTagged );
                if ( nearest.has_value() )
                    distance = *nearest;
            }
            self._circuit.setTriggerValue( context._node, distance );
        }

        /** @brief Spawner 는 제 노드가 세워 지금 살아 있는 수를 읽는다(maxAlive 가 본다). */
        static void readSpawner( GimmickComponent& self, const TriggerContext& context )
        {
            self._circuit.setTriggerValue( context._node, static_cast<float32>( self.countLiveSpawns( context._manager, context._node ) ) );
        }

        // ------------------------------------------------------------------------------
        // 액추에이터 적용
        // ------------------------------------------------------------------------------
        static void applyDoor( GimmickComponent& self, const ActuatorContext& context )
        {
            if ( context._pScene == nullptr )
                return;
            using Internal = GimmickComponentInternal;
            context._pScene->setZeroOriginPosition( context._pose._position + self._circuit.getParamVector( self.getBoundParam( context._node, 0 ) ) * context._value );
            context._pScene->setLocalRotation( context._pose._rotation + Internal::toRadians( self._circuit.getParamVector( self.getBoundParam( context._node, 1 ) ) ) * context._value );
        }

        static void applyElevator( GimmickComponent& self, const ActuatorContext& context )
        {
            if ( context._pScene != nullptr )
                context._pScene->setZeroOriginPosition( context._pose._position + self._circuit.getParamVector( self.getBoundParam( context._node, 0 ) ) * context._value );
        }

        static void applyRotator( GimmickComponent& self, const ActuatorContext& context )
        {
            using Internal = GimmickComponentInternal;
            if ( context._pScene != nullptr )
                context._pScene->setLocalRotation( context._pose._rotation + Internal::toRadians( self._circuit.getParamVector( self.getBoundParam( context._node, 0 ) ) * context._value ) );
        }

        /** @brief 무버는 대상(없으면 회로 주인)의 스플라인에서 값(거리) 위치로 옮깁니다. `faceForward` 면 진행 방향으로 돌립니다. */
        static void applyMover( GimmickComponent& self, const ActuatorContext& context )
        {
            const SplineComponent* pSpline            = GimmickComponentInternal::findMoverSpline( context._target, self );
            const bool             bSplineUnavailable = context._pScene == nullptr || pSpline == nullptr || pSpline->getWorldPath().isValid() == false;
            if ( bSplineUnavailable )
                return;
            const SplineSample sample = pSpline->getWorldPath().sampleAtDistance( context._value );
            context._pScene->setWorldPosition( sample._position );
            if ( self._circuit.getParamNumber( self.getBoundParam( context._node, 0 ) ) != 0.0f )
                context._pScene->setLocalRotation( float3{ context._pose._rotation._x, OrientationUtil::computeYaw( sample._tangent ), context._pose._rotation._z } );
        }

        /** @brief 피해 틱 출력이 켜진 스텝마다(`recordPulse`) 대상 트리거 안의 오브젝트마다 피해를 줍니다. */
        static void applyHazard( GimmickComponent& self, const ActuatorContext& context )
        {
            const GimmickTriggerComponent* pTrigger = context._target.getComponent<GimmickTriggerComponent>();
            if ( pTrigger == nullptr )
                return;
            static const hashed_string type( "Hazard" ); // 틱마다 불린다 — 이름은 한 번만 만든다
            const float32              damage = self._circuit.getParamNumber( self.getBoundParam( context._node, 0 ) );
            for ( const GameObjectHandle& handle : pTrigger->getOccupants() )
            {
                GameObject* pVictim = context._manager.resolveGameObject( handle );
                if ( pVictim != nullptr )
                    GimmickUtil::applyDamage( *pVictim, &context._target, type, damage );
            }
        }

        /** @brief 라이트 세기를 `Lit` 출력에 맞춥니다. 컴포넌트 상태를 바꾸므로 틱 뒤로 미룹니다. */
        static void applyLight( GimmickComponent& self, const ActuatorContext& context )
        {
            LightComponent* pLight = context._target.getComponent<LightComponent>();
            if ( pLight == nullptr )
                return;
            const bool    bLit      = self._circuit.getOutput( context._node, self.getBoundOutput( context._node ) );
            const float32 intensity = bLit ? context._pose._intensity * self._circuit.getParamNumber( self.getBoundParam( context._node, 0 ) ) : 0.0f;
            if ( pLight->getIntensity() == intensity )
                return;
            const TComponentHandle<LightComponent> light{ pLight };
            GameObjectManager*                     pManager = &context._manager;
            context._manager.executeOrDeferPostTick( [pManager, light, intensity]
            {
                LightComponent* pResolved = pManager->resolveComponent( light );
                if ( pResolved != nullptr )
                    pResolved->setIntensity( intensity );
            } );
        }

        /** @brief 대상을 `Enabled` 출력에 맞춰 켜고 끕니다. 회로 주인은 끄지 않습니다. 활성 상태 변경은 틱 뒤로 미룹니다. */
        static void applyEnable( GimmickComponent& self, const ActuatorContext& context )
        {
            const bool bEnabled = self._circuit.getOutput( context._node, self.getBoundOutput( context._node ) );
            if ( context._target.isActiveSelf() == bEnabled || &context._target == &self.getOwner() )
                return;
            const GameObjectHandle object   = context._target.getHandle();
            GameObjectManager*     pManager = &context._manager;
            context._manager.executeOrDeferPostTick( [pManager, object, bEnabled]
            {
                GameObject* pResolved = pManager->resolveGameObject( object );
                if ( pResolved != nullptr )
                    pResolved->setActive( bEnabled );
            } );
        }

        /** @brief 틱 뒤로 미룬 스폰 하나입니다. 칸을 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 공유 사본 하나로 넘긴다. */
        struct SpawnRequest
        {
            AssetID          _prefab;
            float3           _position;
            GameObjectHandle _spawner; ///< 세우는 기믹의 오브젝트
            hashed_string    _node;    ///< 세우는 Spawner 노드의 id
        };

        /**
         * @brief 스폰 출력이 켜진 스텝마다(`recordPulse`) 프리팹을 대상 위치(오프셋 더함)에 스폰합니다. 스폰은 틱 뒤로 미룹니다.
         * @details 세운 오브젝트에 표지(`GimmickSpawnedComponent`)를 달아 이 기믹의 이 노드가 살아 있는 수를 센다(`readSpawner`).
         */
        static void applySpawner( GimmickComponent& self, const ActuatorContext& context )
        {
            const AssetID& prefab       = self._circuit.getParamAsset( self.getBoundParam( context._node, 0 ) );
            const bool     bCannotSpawn = prefab.isEmpty() || context._pScene == nullptr;
            if ( bCannotSpawn )
                return;
            const float3       position = context._pScene->getWorldPosition() + self._circuit.getParamVector( self.getBoundParam( context._node, 1 ) );
            GameObjectManager* pManager = &context._manager;
            const SpawnRequest request{ prefab, position, self.getOwner().getHandle(), self._circuit.getNodeID( context._node ) };
            context._manager.executeOrDeferPostTick( [pManager, pRequest = sw::make_shared<const SpawnRequest>( request )]
            {
                GameObject* pSpawned = PrefabCache::spawnInScene( *pManager, pRequest->_prefab.view(), SpawnLifetime::Persistent );
                if ( pSpawned == nullptr )
                    return;
                SceneComponent* pSpawnedScene = pSpawned->getPrimarySceneComponent();
                if ( pSpawnedScene != nullptr )
                    pSpawnedScene->setWorldPosition( pRequest->_position );
                GimmickSpawnedComponent::mark( *pSpawned, pRequest->_spawner, pRequest->_node );
            } );
        }

        /** @brief 재생 출력이 켜진 스텝마다(`recordPulse`) 소리를 냅니다. 재생은 틱 뒤로 미룹니다. */
        static void applySound( GimmickComponent& self, const ActuatorContext& context )
        {
            const AssetID& sound = self._circuit.getParamAsset( self.getBoundParam( context._node, 0 ) );
            if ( sound.isEmpty() )
                return;
            context._manager.executeOrDeferPostTick( [pSound = sw::make_shared<const AssetID>( sound )]
            { (void)GameSound::play( *pSound ); } );
        }
    };

    void GimmickSpawnedComponent::mark( GameObject& spawned, GameObjectHandle spawner, const hashed_string& node )
    {
        GimmickSpawnedComponent* pMark = spawned.addComponent<GimmickSpawnedComponent>();
        if ( pMark == nullptr )
            return;
        pMark->_spawner = spawner;
        pMark->_node    = node;
    }

    GimmickComponent::GimmickComponent( GameObject& owner )
        : Component{ owner }
        , _circuit{}
        , _restore{}
        , _listBinding{}
        , _listBoundParam{}
        , _listNodeTag{}
        , _listTagged{}
        , _listPulsePort{}
        , _listPendingPulse{}
        , _listTriggerRead{}
        , _listPlateWeight{}
        , _listFlagBinding{}
        , _issues{}
        , _contentRevision{ IdentityToken::make() }
        , _bFlagOwnerMissingReported{ SW_FALSE }
    {
    }

    const GimmickComponent::BindingInfo* GimmickComponent::findBinding( const hashed_string& type )
    {
        // 매개변수 · 출력 이름은 `GimmickNodeRegistry::registerBuiltinTypes` 의 선언과 같아야 한다. 어긋나면 `linkParams` 가 회로를 멈춘다.
        // 하나를 더할 때 고치는 곳은 이 표의 한 줄과 그 줄의 함수(`BindingInfo` 의 정적 함수)다.
        using Need                                 = BindingInfo::TargetNeed;
        using Info                                 = BindingInfo;
        static constexpr BindingInfo kArrBinding[] = {
            {       "Volume",             { nullptr, nullptr },        nullptr, false, Need::OverlapSensor,              nullptr,                                         nullptr,        &Info::readVolume,              nullptr},
            {"PressurePlate",             { nullptr, nullptr },        nullptr, false, Need::OverlapSensor,              nullptr, &GimmickTriggerComponent::computeOccupantWeight, &Info::readPressurePlate,              nullptr},
            {        "Laser",         { "direction", "range" },        nullptr, false,       Need::Nothing,              nullptr,                                         nullptr,         &Info::readLaser,              nullptr},
            {    "Proximity",              { "tag", "planar" },        nullptr, false,       Need::Nothing, &Info::bindProximity,                                         nullptr,     &Info::readProximity,              nullptr},
            {       "Damage",             { nullptr, nullptr },        nullptr, false,       Need::Trigger,              nullptr,                                         nullptr,        &Info::readDamage,              nullptr},
            {  "Interaction",             { nullptr, nullptr },        nullptr, false,       Need::Trigger,              nullptr,                                         nullptr,   &Info::readInteraction,              nullptr},
            {       "Signal",             { nullptr, nullptr },        nullptr, false,       Need::Trigger,              nullptr,                                         nullptr,        &Info::readSignal,              nullptr},
            {         "Door", { "openOffset", "openRotation" },        nullptr, false,       Need::Nothing,              nullptr,                                         nullptr,                  nullptr,     &Info::applyDoor},
            {        "Mover",       { "faceForward", nullptr },        nullptr, false,       Need::Nothing,     &Info::bindMover,                                         nullptr,                  nullptr,    &Info::applyMover},
            {     "Elevator",              { "axis", nullptr },        nullptr, false,       Need::Nothing,              nullptr,                                         nullptr,                  nullptr, &Info::applyElevator},
            {      "Rotator",              { "axis", nullptr },        nullptr, false,       Need::Nothing,              nullptr,                                         nullptr,                  nullptr,  &Info::applyRotator},
            {      "Spawner",           { "prefab", "offset" },      "OnSpawn",  true,       Need::Nothing,              nullptr,                                         nullptr,       &Info::readSpawner,  &Info::applySpawner},
            {       "Hazard",            { "damage", nullptr }, "OnDamageTick",  true, Need::OverlapSensor,              nullptr,                                         nullptr,                  nullptr,   &Info::applyHazard},
            {        "Light",         { "intensity", nullptr },          "Lit", false,       Need::Nothing,              nullptr,                                         nullptr,                  nullptr,    &Info::applyLight},
            {        "Sound",             { "sound", nullptr },       "OnPlay",  true,       Need::Nothing,              nullptr,                                         nullptr,                  nullptr,    &Info::applySound},
            {       "Enable",             { nullptr, nullptr },      "Enabled", false,       Need::Nothing,              nullptr,                                         nullptr,                  nullptr,   &Info::applyEnable},
        };
        for ( const BindingInfo& entry : kArrBinding )
        {
            if ( type == hashed_string( entry._pType ) )
                return &entry;
        }
        return nullptr;
    }

    bool GimmickComponent::linkParams()
    {
        _listBoundParam.assign( static_cast<size_t>( _circuit.getNodeCount() ), BoundParams{} );
        bool       bBound           = true;
        const auto reportUndeclared = [this, &bBound]( int32 node, const utf8* pWhat, const utf8* pName )
        {
            StringBuilder<constant::buffer::kMax512> error;
            error.appendFormat( "Logic circuit node '%#' (%#) does not declare %# '%#' that the component reads", _circuit.getNodeID( node ).c_str(), _circuit.getType( node )._name.c_str(),
                                pWhat, pName );
            GimmickComponentInternal::addNodeError( _issues, _circuit.getNodeID( node ), "GimmickComponent.ParamUndeclared", error.view() );
            bBound = false;
        };
        for ( int32 node = 0; node < _circuit.getNodeCount(); ++node )
        {
            const BindingInfo* pInfo = findBinding( _circuit.getType( node )._name );
            if ( pInfo == nullptr )
                continue;
            BoundParams& bound = _listBoundParam[static_cast<size_t>( node )];
            for ( uint32 index = 0; index < kMaxBoundParam; ++index )
            {
                const utf8* pName = pInfo->_arrParamName[index];
                if ( pName == nullptr )
                    continue;
                const optional<GimmickParamSlot> slot = _circuit.resolveParam( node, hashed_string( pName ) );
                if ( slot.has_value() )
                    bound._arrSlot[index] = *slot;
                else
                    reportUndeclared( node, "parameter", pName );
            }
            if ( pInfo->_pOutput == nullptr )
                continue;
            const optional<int32> outputPort = _circuit.resolveOutput( node, hashed_string( pInfo->_pOutput ) );
            if ( outputPort.has_value() )
                bound._outputPort = *outputPort;
            else
                reportUndeclared( node, "output", pInfo->_pOutput );
        }
        return bBound;
    }

    void GimmickComponent::addNode( const hashed_string& id, const hashed_string& type, string_view params, GameObjectHandle target )
    {
        GimmickNodeDesc node;
        node._id     = id;
        node._type   = type;
        node._params = string( params );
        _listNode.push_back( node );
        _listNodeTarget.resize( _listNode.size() );
        _listNodeTarget.back() = target;
        _contentRevision       = IdentityToken::make();
    }

    void GimmickComponent::addWire( string_view from, string_view to, bool bInvert )
    {
        GimmickWireDesc wire;
        wire._from    = string( from );
        wire._to      = string( to );
        wire._bInvert = bInvert;
        _listWire.push_back( wire );
        _contentRevision = IdentityToken::make();
    }

    void GimmickComponent::clearCircuit()
    {
        _listNode.clear();
        _listNodeTarget.clear();
        _listWire.clear();
        _listRestPose.clear();
        _state      = GimmickState{};
        _checkpoint = GimmickState{};
        _circuit.clear();
        _listFlagBinding.clear(); // 빈 회로의 노드 번호를 가리키지 않게
        _contentRevision = IdentityToken::make();
    }

    void GimmickComponent::makeDef( GimmickDef& outDef, ValidationContext& context ) const
    {
        outDef.clear();
        const GameObject&                        owner = getOwner();
        StringBuilder<constant::buffer::kMax256> sourceName;
        sourceName.appendFormat( "%#.Gimmick", owner.getName().c_str() );
        outDef.setSourceName( sourceName.view() );
        outDef.setStepTime( _stepTime );
        vector<string_view> listBadPair;
        for ( const GimmickNodeDesc& desc : _listNode )
        {
            listBadPair.clear();
            outDef.addNode( desc._id, desc._type ).applyParamsText( desc._params, listBadPair );
            for ( const string_view pair : listBadPair )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: node '%#' has a parameter without name=value: '%#'", outDef.getSourceName(), desc._id.c_str(), pair );
                context.addError( message.view() );
            }
        }
        for ( const GimmickWireDesc& wire : _listWire )
        {
            if ( outDef.addWire( wire._from, wire._to, wire._bInvert ) == false )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "%#: wire '%#' -> '%#' needs node.port on both ends", outDef.getSourceName(), wire._from, wire._to );
                context.addError( message.view() );
            }
        }
    }

    bool GimmickComponent::rebuild()
    {
        _contentRevision = IdentityToken::make(); // 읽기 · 인스펙터 · 되돌리기 · 복제 · 에디터 쓰기가 저장 목록을 바꾼 뒤 모두 여기로 온다(`onPostLoad` · `onPropertyChanged`)
        _issues.clear();
        GimmickDef def;
        makeDef( def, _issues );
        const bool bParsed = _issues.getIssues().empty();
        // 매개변수 이름은 로드에서 한 번 대조한다(`linkParams`). 모르는 이름이 있거나 `Flag` 노드를 다 묶지 못하면 회로를 돌리지 않는다.
        optional<vector<GimmickFlagBinding>> listFlagBinding;
        const bool                           bCircuitReady = _circuit.populate( def, game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry(), _issues ) && bParsed;
        if ( bCircuitReady && linkParams() )
            listFlagBinding = GimmickFlagBinding::collect( _circuit, _issues ); // 묶지 못한 노드는 `getIssues` 에 오른다(아래에서 로그로도 남긴다)
        const bool bBuilt = listFlagBinding.has_value();
        if ( bBuilt == false )
        {
            _circuit.clear();
            _listBoundParam.clear();
        }
        for ( const ValidationIssue& issue : _issues.getIssues() )
        {
            SW_LOG_ERROR_ID( "GimmickComponent.CircuitInvalid", "%#", issue._message );
        }
        _listBinding.clear();
        _listNodeTag.clear();
        _listPulsePort.clear();
        _listPendingPulse.clear();
        _listTriggerRead.clear();
        _listFlagBinding.clear();
        if ( bBuilt )
            _listFlagBinding = std::move( *listFlagBinding );
        _bFlagOwnerMissingReported = SW_FALSE;
        return bBuilt;
    }

    void GimmickComponent::onPostLoad()
    {
        Component::onPostLoad();
        if ( rebuild() && _state.isEmpty() == false )
            applySavedState( _state );
    }

    void GimmickComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        (void)rebuild();
    }

    void GimmickComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)GimmickPlateSystem::getOrCreate( manager );
    }

    void GimmickComponent::onUnregister( GameObjectManager& manager )
    {
        GimmickPlateSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    void GimmickComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const bool bRestoreState = _circuit.isBuilt() == false && rebuild() && _state.isEmpty() == false;
        if ( bRestoreState )
            applySavedState( _state );
        // 받은 상태는 노드를 연결하기 전에 연다. `onStateApplied` 의 적용이 작동기를 돌리지 않는다(`onPostLoad` 와 같은 차례).
        const bool bFresh = _restore.open( *this ) == GameStateInitResult::Fresh;
        resolveNodeBindings();
        // 받은 기믹(스냅숏 · 리플레이 키)은 작동기가 옮긴 대상의 자리도 함께 되살렸다. 여기서 다시 적용하면 대상이 회로의 다음 자리로 한 걸음 앞서 간다.
        if ( bFresh == false )
            return;
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr && _circuit.isBuilt() )
            applyActuators( *pManager );
    }

    void GimmickComponent::onEndPlay()
    {
        _restore.close();
        Component::onEndPlay();
    }

    void GimmickComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void GimmickComponent::onStateApplied( bool bRestored )
    {
        const bool bCircuitRestored = bRestored && _circuit.isBuilt();
        if ( bCircuitRestored && _state.isEmpty() == false )
            applySavedState( _state );
    }

    const GameObject* GimmickComponent::resolveTarget( const GameObjectManager& manager, int32 node ) const
    {
        const size_t index = static_cast<size_t>( node );
        if ( index < _listNodeTarget.size() && _listNodeTarget[index].isValid() )
            return manager.resolveGameObject( _listNodeTarget[index] );
        return &getOwner();
    }

    GameObject* GimmickComponent::resolveTarget( GameObjectManager& manager, int32 node ) const
    {
        // 매니저가 쓰기 가능하므로 const 판이 낸 오브젝트를 풀어도 된다
        return const_cast<GameObject*>( resolveTarget( static_cast<const GameObjectManager&>( manager ), node ) );
    }

    void GimmickComponent::resolveNodeBindings()
    {
        const GameObjectManager* pManager = findManager();
        _listBinding.assign( static_cast<size_t>( _circuit.getNodeCount() ), nullptr );
        _listNodeTag.assign( static_cast<size_t>( _circuit.getNodeCount() ), TagContainer{} );
        _listPulsePort.assign( static_cast<size_t>( _circuit.getNodeCount() ), constant::invalid_index::kInt32 );
        _listRestPose.resize( static_cast<size_t>( _circuit.getNodeCount() ) );
        _listPlateWeight.assign( static_cast<size_t>( _circuit.getNodeCount() ), 0.0f );
        if ( pManager == nullptr )
            return;
        for ( int32 node = 0; node < _circuit.getNodeCount(); ++node )
        {
            const BindingInfo* pInfo                  = findBinding( _circuit.getType( node )._name );
            _listBinding[static_cast<size_t>( node )] = pInfo;
            // 펄스 작동기는 켜진 스텝마다 한 번씩 돈다(`recordPulse`). 상태 작동기는 틱의 마지막 값만 적용한다.
            if ( pInfo != nullptr && pInfo->_bPulse )
                _listPulsePort[static_cast<size_t>( node )] = getBoundOutput( node );
            const GameObject* pTarget = resolveTarget( *pManager, node );
            const bool        bBound  = pInfo == nullptr || pInfo->_pBind == nullptr || pInfo->_pBind( *this, node, pTarget );
            if ( bBound == false )
            {
                _listBinding[static_cast<size_t>( node )] = nullptr;
                continue;
            }
            if ( pTarget == nullptr )
            {
                if ( pInfo != nullptr )
                    SW_LOG_ERROR_ID( "GimmickComponent.GimmickNodePointsObject", "Logic circuit node '%#' points at an object that is not loaded", _circuit.getNodeID( node ).c_str() );
                continue;
            }
            const BindingInfo::TargetNeed targetNeed  = pInfo != nullptr ? pInfo->_targetNeed : BindingInfo::TargetNeed::Nothing;
            const bool                    bHasTrigger = targetNeed != BindingInfo::TargetNeed::Nothing && pTarget->getComponent<GimmickTriggerComponent>() != nullptr;
            if ( targetNeed != BindingInfo::TargetNeed::Nothing && bHasTrigger == false )
            {
                StringBuilder<constant::buffer::kMax512> error;
                error.appendFormat( "Logic circuit node '%#' (%#) needs a GimmickTriggerComponent on '%#'", _circuit.getNodeID( node ).c_str(), _circuit.getType( node )._name.c_str(),
                                    pTarget->getName().c_str() );
                SW_LOG_ERROR_ID( "GimmickComponent.TriggerMissing", "%#", error.view() );
                GimmickComponentInternal::addNodeError( _issues, _circuit.getNodeID( node ), "GimmickComponent.TriggerMissing", error.view() );
            }
            // 겹친 것을 읽는 노드는 대상에 감지 트리거도 있어야 한다(트리거 컴포넌트가 없는 것은 위에서 알렸다).
            if ( targetNeed == BindingInfo::TargetNeed::OverlapSensor && bHasTrigger )
                OccupantIndex::requireOverlapSensor( *pTarget, _circuit.getType( node )._name.c_str() );
            GimmickRestPose&      pose   = _listRestPose[static_cast<size_t>( node )];
            const SceneComponent* pScene = pTarget->getPrimarySceneComponent();
            if ( pose._bCaptured == false && pScene != nullptr )
            {
                pose._position               = pScene->getZeroOriginPosition();
                pose._rotation               = pScene->getLocalRotation();
                pose._bCaptured              = true;
                const LightComponent* pLight = pTarget->getComponent<LightComponent>();
                if ( pLight != nullptr )
                    pose._intensity = pLight->getIntensity();
            }
        }
        refreshPlateWeights( *pManager );
    }

    float32 GimmickComponent::readTriggerImpulse( const GimmickTriggerComponent& trigger, ImpulsePeekFunction pPeek, ImpulseAcknowledgeFunction pAcknowledge, bool bFirstStep )
    {
        // 한 틱에 한 번만 읽는다 — 옛 소비처럼 둘째 스텝이나 같은 트리거를 보는 둘째 노드는 0 을 받는다.
        // 트리거는 남의 오브젝트일 수 있어 틱에서는 읽기만 하고, 읽은 몫을 비우는 것은 틱 뒤(`applyPendingActuators`)다.
        const TComponentHandle<GimmickTriggerComponent> handle{ &trigger };
        if ( bFirstStep == false )
            return 0.0f;
        for ( const TriggerRead& read : _listTriggerRead )
        {
            if ( read._trigger == handle && read._pAcknowledge == pAcknowledge )
                return 0.0f;
        }
        TriggerRead read;
        read._trigger      = handle;
        read._read         = ( trigger.*pPeek )();
        read._pAcknowledge = pAcknowledge;
        _listTriggerRead.push_back( read );
        return read._read._amount;
    }

    int32 GimmickComponent::countLiveSpawns( const GameObjectManager& manager, int32 node ) const
    {
        const GameObjectHandle spawner = getOwner().getHandle();
        const hashed_string&   nodeID  = _circuit.getNodeID( node );
        int32                  count   = 0;
        // 표지의 칸과 등록 목록의 구조는 틱 중에 바뀌지 않는다(`GimmickSpawnedComponent::kTickReadSafe`, 구조 변경은 틱 뒤로 미뤄진다).
        for ( const GimmickSpawnedComponent* pSpawned : manager.getComponentRegistry().getAll<GimmickSpawnedComponent>() )
        {
            if ( pSpawned->isPendingDestroy() == false && pSpawned->isSpawnedBy( spawner, nodeID ) )
                ++count;
        }
        for ( const int32 pendingNode : _listPendingPulse )
        {
            if ( pendingNode == node )
                ++count;
        }
        return count;
    }

    void GimmickComponent::pullTriggers( const GameObjectManager& manager, bool bFirstStep )
    {
        for ( int32 node = 0; node < _circuit.getNodeCount() && static_cast<size_t>( node ) < _listBinding.size(); ++node )
        {
            const BindingInfo* pInfo  = _listBinding[static_cast<size_t>( node )];
            const bool         bReads = pInfo != nullptr && pInfo->_pRead != nullptr;
            if ( bReads == false )
                continue;
            const GameObject* pTarget = resolveTarget( manager, node );
            if ( pTarget == nullptr )
                continue;
            // 트리거는 남의 오브젝트지만 틱 중에 읽어도 되는 형식이다(`GimmickTriggerComponent::kTickReadSafe`).
            const bool                     bUsesTrigger = pInfo->_targetNeed != BindingInfo::TargetNeed::Nothing;
            const GimmickTriggerComponent* pTrigger     = bUsesTrigger ? pTarget->getTickSafeComponent<GimmickTriggerComponent>() : nullptr;
            pInfo->_pRead( *this, BindingInfo::TriggerContext{ manager, *pTarget, pTrigger, node, bFirstStep } );
        }
    }

    void GimmickComponent::applyPlateWeights( GameObjectManager& manager )
    {
        if ( _circuit.isBuilt() )
            refreshPlateWeights( manager );
    }

    void GimmickComponent::refreshPlateWeights( const GameObjectManager& manager )
    {
        _listPlateWeight.resize( _listBinding.size(), 0.0f );
        for ( size_t node = 0; node < _listBinding.size(); ++node )
        {
            const BindingInfo* pInfo    = _listBinding[node];
            const bool         bSamples = pInfo != nullptr && pInfo->_pSampleOffTick != nullptr;
            if ( bSamples == false )
                continue;
            const GameObject*              pTarget  = resolveTarget( manager, static_cast<int32>( node ) );
            const GimmickTriggerComponent* pTrigger = pTarget != nullptr ? pTarget->getComponent<GimmickTriggerComponent>() : nullptr;
            _listPlateWeight[node]                  = pTrigger != nullptr ? ( pTrigger->*pInfo->_pSampleOffTick )() : 0.0f;
        }
    }

    void GimmickComponent::recordPulse()
    {
        _circuit.appendRaisedOutputs( _listPulsePort, _listPendingPulse );
    }

    void GimmickComponent::applyActuators( GameObjectManager& manager )
    {
        recordPulse();
        applyPendingActuators( manager );
        applyFlags( manager, false );
    }

    void GimmickComponent::applyFlags( const GameObjectManager& manager, bool bReportMissingOwner )
    {
        if ( _listFlagBinding.empty() )
            return;
        GameFlags* pFlags = IGameFlagsOwner::findOpen( &manager );
        if ( pFlags == nullptr )
        {
            if ( bReportMissingOwner && _bFlagOwnerMissingReported == SW_FALSE )
            {
                _bFlagOwnerMissingReported = SW_TRUE;
                SW_LOG_ERROR_ID( "GimmickComponent.FlagOwnerMissing", "Gimmick '%#' has Flag node '%#' but the scene has no open GameStateComponent - the flag is not written",
                                 getOwnerName().c_str(), _circuit.getNodeID( _listFlagBinding.front()._node ).c_str() );
            }
            return;
        }
        for ( const GimmickFlagBinding& binding : _listFlagBinding )
        {
            (void)binding.apply( _circuit, *pFlags );
        }
    }

    void GimmickComponent::applyPendingActuators( GameObjectManager& manager )
    {
        for ( const TriggerRead& read : _listTriggerRead )
        {
            GimmickTriggerComponent* pTrigger = manager.resolveComponent( read._trigger );
            if ( pTrigger != nullptr )
                ( pTrigger->*read._pAcknowledge )( read._read );
        }
        _listTriggerRead.clear();
        // 펄스는 켜진 (스텝, 노드) 순서대로 모두, 상태 작동기는 마지막 스텝의 값으로 한 번(앞 스텝의 자세는 같은 틱 안에서 덮였다).
        for ( const int32 node : _listPendingPulse )
        {
            applyActuator( manager, node );
        }
        _listPendingPulse.clear();
        for ( int32 node = 0; node < _circuit.getNodeCount() && static_cast<size_t>( node ) < _listBinding.size(); ++node )
        {
            if ( _listPulsePort[static_cast<size_t>( node )] < 0 )
                applyActuator( manager, node );
        }
    }

    void GimmickComponent::applyActuator( GameObjectManager& manager, int32 node )
    {
        const BindingInfo* pInfo     = _listBinding[static_cast<size_t>( node )];
        const bool         bActuator = pInfo != nullptr && pInfo->_pApply != nullptr;
        if ( bActuator == false )
            return;
        GameObject* pTarget = resolveTarget( manager, node );
        if ( pTarget == nullptr )
            return;
        pInfo->_pApply( *this, BindingInfo::ActuatorContext{ manager, *pTarget, pTarget->getPrimarySceneComponent(), _listRestPose[static_cast<size_t>( node )], node,
                                                             _circuit.getActuatorValue( node ) } );
    }

    void GimmickComponent::storeState()
    {
        _circuit.saveState( _state );
    }

    void GimmickComponent::applySavedState( const GimmickState& state )
    {
        const utf8*            pName     = getOwnerName().c_str();
        const GimmickStateLoad loaded    = _circuit.loadState( state, GimmickStateMatch::NodeSetChanged );
        const bool             bMismatch = loaded._match == GimmickStateMatch::Mismatch;
        if ( bMismatch )
        {
            // 같은 id 인데 종류나 상태 뜻이 바뀌었거나 슬롯 값이 범위 밖인 노드다. 슬롯의 뜻을 메울 수 없으므로 처음 상태로 바꾸지 않고 멈춘다.
            const utf8* pNode = loaded._changedNode.has_value() ? _circuit.getNodeID( *loaded._changedNode ).c_str() : "(duplicate node id in the saved state)";
            utf8        arrBuffer[constant::buffer::kMax512]{};
            formatTruncated( arrBuffer, constant::buffer::kMax512,
                             "Saved gimmick state of '%#' does not fit node '%#' (its kind or state version changed, or a slot value is out of range) - the circuit does not run until the saved state is cleared",
                             pName, pNode );
            SW_LOG_ERROR_ID( "GimmickComponent.SavedStateMismatch", "%#", arrBuffer );
            _issues.addError( "GimmickComponent.SavedStateMismatch", "%#", arrBuffer );
            _circuit.clear();
            return;
        }
        if ( loaded._match == GimmickStateMatch::NodeSetChanged )
            SW_LOG_WARNING_ID( "GimmickComponent.SavedGimmickStateWritten", "Saved gimmick state of '%#' was written for a different node set - matching nodes continue, new nodes start from their initial state", pName );
        commitRestoredState();
    }

    void GimmickComponent::commitRestoredState()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            applyActuators( *pManager );
        storeState();
    }

    void GimmickComponent::stepOnce()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || _circuit.isBuilt() == false )
            return;
        if ( _listBinding.size() != static_cast<size_t>( _circuit.getNodeCount() ) )
            resolveNodeBindings();
        refreshPlateWeights( *pManager );
        pullTriggers( *pManager, true );
        _circuit.step();
        applyActuators( *pManager );
        storeState();
    }

    void GimmickComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _circuit.isBuilt() == false )
            return;
        const int32 stepCount = _circuit.consumeTime( context.getDeltaTime() );
        if ( stepCount <= 0 )
            return;
        // 스텝은 회로 자기 상태만 돈다(트리거는 읽기만). 작동기 쓰기(남의 오브젝트)는 마지막에 한 번 틱 뒤로 모은다 — 언리얼 Mass 의 Defer 자리.
        const GameObjectManager& manager = context.getManager();
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            pullTriggers( manager, stepIndex == 0 );
            _circuit.step();
            recordPulse();
        }
        storeState();
        context.deferPostTickOnComponent( *this, []( GimmickComponent& self, GameObjectManager& sceneManager )
        {
            self.applyPendingActuators( sceneManager );
            self.applyFlags( sceneManager, true );
        } );
    }

    void GimmickComponent::captureCheckpoint()
    {
        _circuit.saveState( _checkpoint );
    }

    void GimmickComponent::restoreCheckpoint()
    {
        if ( _circuit.isBuilt() == false )
            return;
        if ( _checkpoint.isEmpty() )
        {
            // 잡은 체크포인트가 없다는 뜻이다(`resetCircuit` 이 비운다). 실패를 덮는 길이 아니다.
            _circuit.resetToInitial();
            commitRestoredState();
            return;
        }
        applySavedState( _checkpoint );
    }

    void GimmickComponent::resetCircuit()
    {
        _checkpoint = GimmickState{};
        restoreCheckpoint();
    }

    bool GimmickComponent::restoreState( const GimmickState& state, const GimmickState& checkpoint )
    {
        if ( _circuit.isBuilt() == false )
            return false;
        const GimmickStateLoad loaded = _circuit.loadState( state, GimmickStateMatch::Exact );
        if ( loaded._bApplied == false )
            return false;
        _checkpoint = checkpoint;
        commitRestoredState();
        return true;
    }
} // namespace sw
