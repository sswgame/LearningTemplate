#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Reflection/InstancedStruct.h"
#include "Engine/Visual/Component/LightComponent.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/World/Query/WorldQuery.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct GimmickComponentInternal
        {
            static constexpr float32 kFarDistance = 1.0e9f;

            static float3 toRadians( const float3& degrees ) { return degrees * MathUtil::kDegreeToRadian; }

            /** @brief 무버는 대상(없으면 회로 주인)의 스플라인에서 @p distance 위치로 옮깁니다. `faceForward` 면 진행 방향으로 돌립니다. */
            static void applyMover( const Gimmick& circuit, GimmickParamSlot faceForward, GameObject& target, const GameObject* pOwner, SceneComponent* pScene,
                                    const GimmickRestPose& pose, float32 distance )
            {
                const SplineComponent* pSpline = target.getComponent<SplineComponent>();
                if ( pSpline == nullptr && pOwner != nullptr )
                    pSpline = pOwner->getComponent<SplineComponent>();
                const bool bSplineUnavailable = pScene == nullptr || pSpline == nullptr || pSpline->getWorldPath().isValid() == false;
                if ( bSplineUnavailable )
                    return;
                const SplineSample sample = pSpline->getWorldPath().sampleAtDistance( distance );
                pScene->setWorldPosition( sample._position );
                if ( circuit.getParamNumber( faceForward ) != 0.0f )
                    pScene->setLocalRotation( float3{ pose._rotation._x, MathUtil::atan2( sample._tangent._x, sample._tangent._z ), pose._rotation._z } );
            }

            /** @brief 피해 틱 출력이 켜진 스텝마다(`recordPulse`) 대상 트리거 안의 오브젝트마다 피해를 줍니다. */
            static void applyHazard( const Gimmick& circuit, GimmickParamSlot damageParam, GameObjectManager& manager, GameObject& target )
            {
                const GimmickTriggerComponent* pTrigger = target.getComponent<GimmickTriggerComponent>();
                if ( pTrigger == nullptr )
                    return;
                static const hashed_string kind( "Hazard" ); // 틱마다 불린다 — 이름은 한 번만 만든다(applyLight · applyEnable 도 같다)
                const float32              damage = circuit.getParamNumber( damageParam );
                for ( const GameObjectHandle& handle : pTrigger->getOccupants() )
                {
                    GameObject* pVictim = manager.resolveGameObject( handle );
                    if ( pVictim != nullptr )
                        GimmickUtil::applyDamage( *pVictim, &target, kind, damage );
                }
            }

            /** @brief 라이트 세기를 바꿉니다. @p litPort 는 `Lit` 출력의 포트 번호(`linkParams`)입니다. 컴포넌트 상태를 바꾸므로 틱 뒤로 미룹니다. */
            static void applyLight( const Gimmick& circuit, int32 node, int32 litPort, GimmickParamSlot intensityParam, GameObjectManager& manager, GameObject& target,
                                    const GimmickRestPose& pose )
            {
                LightComponent* pLight = target.getComponent<LightComponent>();
                if ( pLight == nullptr )
                    return;
                const float32 intensity = circuit.getOutput( node, litPort ) ? pose._intensity * circuit.getParamNumber( intensityParam ) : 0.0f;
                if ( pLight->getIntensity() == intensity )
                    return;
                const TComponentHandle<LightComponent> light{ pLight };
                GameObjectManager*                     pManager = &manager;
                manager.executeOrDeferPostTick( [pManager, light, intensity]()
                {
                    LightComponent* pResolved = pManager->resolveComponent( light );
                    if ( pResolved != nullptr )
                        pResolved->setIntensity( intensity );
                } );
            }

            /** @brief 대상을 켜고 끕니다. @p enabledPort 는 `Enabled` 출력의 포트 번호입니다. 회로 주인은 끄지 않습니다. 활성 상태 변경은 틱 뒤로 미룹니다. */
            static void applyEnable( const Gimmick& circuit, int32 node, int32 enabledPort, GameObjectManager& manager, GameObject& target, const GameObject* pOwner )
            {
                const bool bEnabled = circuit.getOutput( node, enabledPort );
                if ( target.isActive() == bEnabled || &target == pOwner )
                    return;
                const GameObjectHandle object   = target.getHandle();
                GameObjectManager*     pManager = &manager;
                manager.executeOrDeferPostTick( [pManager, object, bEnabled]()
                {
                    GameObject* pResolved = pManager->resolveGameObject( object );
                    if ( pResolved != nullptr )
                        pResolved->setActive( bEnabled );
                } );
            }

            /** @brief 재생 출력이 켜진 스텝마다(`recordPulse`) 소리를 냅니다. 재생은 틱 뒤로 미룹니다. */
            static void applySound( const Gimmick& circuit, GimmickParamSlot soundParam, GameObjectManager& manager )
            {
                const string& sound = circuit.getParamText( soundParam );
                if ( sound.empty() )
                    return;
                manager.executeOrDeferPostTick( [sound]()
                { (void)GameSound::play( AssetID{ sound } ); } );
            }
        };

        /** @brief 회로 상태 · 쉬는 자세 · 체크포인트를 모든 게임의 상태 스냅샷에 싣는다. */
        const StatefulComponentRegistrar<GimmickComponent> s_gimmickComponentStateRegistration{ "GimmickComponent" };
    } // namespace
} // namespace sw

namespace sw
{
    GimmickComponent::GimmickComponent()
        : _circuit{}
        , _restore{}
        , _listBinding{}
        , _listBoundParam{}
        , _listNodeTag{}
        , _listTagged{}
        , _listPulsePort{}
        , _listPendingPulse{}
        , _listTriggerRead{}
        , _listSpawnInFlight{}
        , _listPlateWeight{}
        , _listFlagBinding{}
        , _issues{}
        , _bFlagOwnerMissingReported{ SW_FALSE }
    {
    }

    const GimmickComponent::BindingInfo* GimmickComponent::findBinding( const hashed_string& kind )
    {
        // 매개변수 · 출력 이름은 `GimmickNodeRegistry::registerBuiltinKinds` 의 선언과 같아야 한다. 어긋나면 `linkParams` 가 회로를 멈춘다.
        static constexpr BindingInfo kArrBinding[] = {
            {       "Volume",        Binding::Volume,             { nullptr, nullptr },        nullptr, false},
            {"PressurePlate", Binding::PressurePlate,             { nullptr, nullptr },        nullptr, false},
            {        "Laser",         Binding::Laser,         { "direction", "range" },        nullptr, false},
            {    "Proximity",     Binding::Proximity,              { "tag", "planar" },        nullptr, false},
            {       "Damage",        Binding::Damage,             { nullptr, nullptr },        nullptr, false},
            {  "Interaction",   Binding::Interaction,             { nullptr, nullptr },        nullptr, false},
            {       "Signal",        Binding::Signal,             { nullptr, nullptr },        nullptr, false},
            {         "Door",          Binding::Door, { "openOffset", "openRotation" },        nullptr, false},
            {        "Mover",         Binding::Mover,       { "faceForward", nullptr },        nullptr, false},
            {     "Elevator",      Binding::Elevator,              { "axis", nullptr },        nullptr, false},
            {      "Rotator",       Binding::Rotator,              { "axis", nullptr },        nullptr, false},
            {      "Spawner",       Binding::Spawner,           { "prefab", "offset" },      "OnSpawn",  true},
            {       "Hazard",        Binding::Hazard,            { "damage", nullptr }, "OnDamageTick",  true},
            {        "Light",         Binding::Light,         { "intensity", nullptr },          "Lit", false},
            {        "Sound",         Binding::Sound,             { "sound", nullptr },       "OnPlay",  true},
            {       "Enable",        Binding::Enable,             { nullptr, nullptr },      "Enabled", false},
        };
        for ( const BindingInfo& entry : kArrBinding )
        {
            if ( kind == hashed_string( entry._pKind ) )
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
            error.appendFormat( "Logic circuit node '%#' (%#) does not declare %# '%#' that the component reads", _circuit.getNodeID( node ).c_str(), _circuit.getKind( node )._name.c_str(),
                                pWhat, pName );
            _issues.setSource( static_cast<uint64>( _circuit.getNodeID( node ).getHash() ), _issues.getSourceLabel() );
            _issues.addError( "GimmickComponent.ParamUndeclared", "%#", error.view() );
            _issues.setSource( 0, _issues.getSourceLabel() );
            bBound = false;
        };
        for ( int32 node = 0; node < _circuit.getNodeCount(); ++node )
        {
            const BindingInfo* pInfo = findBinding( _circuit.getKind( node )._name );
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

    void GimmickComponent::addNode( const hashed_string& id, const hashed_string& kind, string_view params, GameObjectHandle target )
    {
        GimmickNodeDesc node;
        node._id     = id;
        node._kind   = kind;
        node._params = string( params );
        _listNode.push_back( node );
        _listNodeTarget.resize( _listNode.size() );
        _listNodeTarget.back() = target;
    }

    void GimmickComponent::addWire( string_view from, string_view to, bool bInvert )
    {
        GimmickWireDesc wire;
        wire._from    = string( from );
        wire._to      = string( to );
        wire._bInvert = bInvert;
        _listWire.push_back( wire );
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
    }

    void GimmickComponent::makeDef( GimmickDef& outDef, ValidationContext& context ) const
    {
        outDef.clear();
        const GameObject*                        pOwner = getOwner();
        StringBuilder<constant::buffer::kMax256> sourceName;
        if ( pOwner != nullptr )
            sourceName.appendFormat( "%#.Gimmick", pOwner->getName().c_str() );
        else
            sourceName.append( "Gimmick" );
        outDef.setSourceName( sourceName.view() );
        outDef.setStepTime( _stepTime );
        for ( const GimmickNodeDesc& desc : _listNode )
        {
            GimmickNodeDef& node = outDef.addNode( desc._id, desc._kind );
            // "name=value; name=value" 형식이다. 값에는 공백이 들어갈 수 있고("0 3 0"), `;` 가 든 값은 따옴표로 싼다.
            string unquoted;
            for ( const string_view pair : InstancedStructText::splitList( desc._params, ';' ) )
            {
                string_view name;
                string_view value;
                if ( StringUtil::trySplitKeyValue( pair, name, value ) == false || InstancedStructText::unquote( value, unquoted ) == false )
                {
                    StringBuilder<constant::buffer::kMax512> message;
                    message.appendFormat( "%#: node '%#' has a parameter without name=value: '%#'", outDef.getSourceName(), desc._id.c_str(), pair );
                    context.addError( message.view() );
                    continue;
                }
                node.setParam( hashed_string( name ), unquoted );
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
        _issues.clear();
        GimmickDef def;
        makeDef( def, _issues );
        const bool bParsed = _issues.getIssues().empty();
        // 매개변수 이름은 로드에서 한 번 대조한다(`linkParams`). 모르는 이름이 있거나 `Flag` 노드를 다 묶지 못하면 회로를 돌리지 않는다.
        optional<vector<GimmickFlagBinding>> listFlagBinding;
        if ( _circuit.populate( def, game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry(), _issues ) && bParsed && linkParams() )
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

    void GimmickComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        (void)rebuild();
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
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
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
        if ( bRestored && _circuit.isBuilt() && _state.isEmpty() == false )
            applySavedState( _state );
    }

    const GameObject* GimmickComponent::resolveTarget( const GameObjectManager& manager, int32 node ) const
    {
        const size_t index = static_cast<size_t>( node );
        if ( index < _listNodeTarget.size() && _listNodeTarget[index].isValid() )
            return manager.resolveGameObject( _listNodeTarget[index] );
        return getOwner();
    }

    GameObject* GimmickComponent::resolveTarget( GameObjectManager& manager, int32 node ) const
    {
        const size_t index = static_cast<size_t>( node );
        if ( index < _listNodeTarget.size() && _listNodeTarget[index].isValid() )
            return manager.resolveGameObject( _listNodeTarget[index] );
        return getOwner();
    }

    void GimmickComponent::resolveNodeBindings()
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        _listBinding.assign( static_cast<size_t>( _circuit.getNodeCount() ), Binding::None );
        _listNodeTag.assign( static_cast<size_t>( _circuit.getNodeCount() ), TagContainer{} );
        _listPulsePort.assign( static_cast<size_t>( _circuit.getNodeCount() ), constant::invalid_index::kInt32 );
        _listRestPose.resize( static_cast<size_t>( _circuit.getNodeCount() ) );
        _listPlateWeight.assign( static_cast<size_t>( _circuit.getNodeCount() ), 0.0f );
        if ( pManager == nullptr )
            return;
        for ( int32 node = 0; node < _circuit.getNodeCount(); ++node )
        {
            const BindingInfo* pInfo                  = findBinding( _circuit.getKind( node )._name );
            const Binding      binding                = pInfo != nullptr ? pInfo->_binding : Binding::None;
            _listBinding[static_cast<size_t>( node )] = binding;
            // 펄스 작동기는 켜진 스텝마다 한 번씩 돈다(`recordPulse`). 상태 작동기는 틱의 마지막 값만 적용한다.
            if ( pInfo != nullptr && pInfo->_bPulse )
                _listPulsePort[static_cast<size_t>( node )] = getBoundOutput( node );
            // 근접 노드의 태그는 여기서 한 번 찾는다. 선언되지 않은 이름이면 노드를 묶지 않는다 — 빈 태그 거르기는 모든 오브젝트에 맞는다.
            const string* pTag = binding == Binding::Proximity ? &_circuit.getParamText( getBoundParam( node, 0 ) ) : nullptr;
            if ( pTag != nullptr && pTag->empty() == false )
            {
                const expected<TagID> tag = TagRegistry::resolve( *pTag, _circuit.getNodeID( node ).c_str() );
                if ( tag.has_value() == false )
                {
                    _listBinding[static_cast<size_t>( node )] = Binding::None;
                    continue;
                }
                _listNodeTag[static_cast<size_t>( node )].addTag( *tag );
            }
            const GameObject* pTarget = resolveTarget( *pManager, node );
            if ( pTarget == nullptr )
            {
                if ( binding != Binding::None )
                    SW_LOG_ERROR_ID( "GimmickComponent.GimmickNodePointsObject", "Logic circuit node '%#' points at an object that is not loaded", _circuit.getNodeID( node ).c_str() );
                continue;
            }
            const bool bNeedsTrigger = binding == Binding::Volume || binding == Binding::PressurePlate || binding == Binding::Damage || binding == Binding::Interaction ||
                                       binding == Binding::Signal || binding == Binding::Hazard;
            if ( bNeedsTrigger && pTarget->getComponent<GimmickTriggerComponent>() == nullptr )
            {
                StringBuilder<constant::buffer::kMax512> error;
                error.appendFormat( "Logic circuit node '%#' (%#) needs a GimmickTriggerComponent on '%#'", _circuit.getNodeID( node ).c_str(), _circuit.getKind( node )._name.c_str(),
                                    pTarget->getName().c_str() );
                SW_LOG_ERROR_ID( "GimmickComponent.TriggerMissing", "%#", error.view() );
                _issues.setSource( static_cast<uint64>( _circuit.getNodeID( node ).getHash() ), _issues.getSourceLabel() );
                _issues.addError( "GimmickComponent.TriggerMissing", "%#", error.view() );
                _issues.setSource( 0, _issues.getSourceLabel() );
            }
            if ( binding == Binding::Mover )
            {
                const SplineComponent* pSpline = pTarget->getComponent<SplineComponent>();
                if ( pSpline == nullptr && pOwner != nullptr )
                    pSpline = pOwner->getComponent<SplineComponent>();
                if ( pSpline != nullptr && pSpline->getWorldPath().isValid() )
                    _circuit.setPathLength( node, pSpline->getWorldPath().getLength() );
            }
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

    float32 GimmickComponent::computeProximity( const GameObjectManager& manager, int32 node, const GameObject& target )
    {
        const size_t          index        = static_cast<size_t>( node );
        const SceneComponent* pScene       = target.getPrimarySceneComponent();
        const bool            bNoTagFilter = index >= _listNodeTag.size() || _listNodeTag[index].getTagCount() == 0 || pScene == nullptr;
        if ( bNoTagFilter )
            return GimmickComponentInternal::kFarDistance;
        const bool   bPlanar  = _circuit.getParamNumber( getBoundParam( node, 1 ) ) != 0.0f;
        const float3 origin   = pScene->getWorldPosition();
        float32      nearest  = GimmickComponentInternal::kFarDistance;
        const uint64 targetID = target.getObjectID();
        manager.getTagIndex().findObjectsWithTags( _listNodeTag[index], _listTagged );
        for ( const GameObject* pObject : _listTagged )
        {
            const SceneComponent* pOther         = pObject->getPrimarySceneComponent();
            const bool            bSkipCandidate = pOther == nullptr || pObject->getObjectID() == targetID || pObject->isActiveInHierarchy() == false;
            if ( bSkipCandidate )
                continue;
            float3 delta = pOther->getWorldPosition() - origin;
            if ( bPlanar )
                delta._z = 0.0f;
            nearest = MathUtil::min( nearest, delta.getLength() );
        }
        return nearest;
    }

    float32 GimmickComponent::computeLaserBlocked( const GameObjectManager& manager, int32 node, const GameObject& target ) const
    {
        const SceneComponent* pScene = target.getPrimarySceneComponent();
        if ( pScene == nullptr )
            return 0.0f;
        const float4x4 world     = pScene->getWorldMatrix();
        const float3   origin    = pScene->getWorldPosition();
        const float3   direction = float3::transformVector( _circuit.getParamVector( getBoundParam( node, 0 ) ), world ).normalize();
        const float32  range     = _circuit.getParamNumber( getBoundParam( node, 1 ) );
        WorldRayHit    hit;
        return WorldQuery::raycast( manager, origin, origin + direction * range, target.getObjectID(), hit ) ? 1.0f : 0.0f;
    }

    float32 GimmickComponent::readTriggerImpulse( const GimmickTriggerComponent& trigger, Binding binding, bool bFirstStep )
    {
        // 한 틱에 한 번만 읽는다 — 옛 소비처럼 둘째 스텝이나 같은 트리거를 보는 둘째 노드는 0 을 받는다.
        // 트리거는 남의 오브젝트일 수 있어 틱에서는 읽기만 하고, 읽은 몫을 비우는 것은 틱 뒤(`applyPendingActuators`)다.
        const TComponentHandle<GimmickTriggerComponent> handle{ &trigger };
        if ( bFirstStep == false )
            return 0.0f;
        for ( const TriggerRead& read : _listTriggerRead )
        {
            if ( read._trigger == handle && read._binding == binding )
                return 0.0f;
        }
        TriggerRead read;
        read._trigger = handle;
        read._read    = binding == Binding::Damage ? trigger.peekDamage() : trigger.peekUses();
        read._binding = binding;
        _listTriggerRead.push_back( read );
        return read._read._amount;
    }

    int32 GimmickComponent::updateLiveSpawnCount( const GameObjectManager& manager, int32 node )
    {
        const uint32 nodeHash = _circuit.getNodeID( node ).getHash();
        VectorUtil::removeIf( _listSpawned, [&manager]( const GimmickSpawnedObject& spawned )
        {
            const GameObject* pObject = manager.resolveGameObject( spawned._object );
            return pObject == nullptr || pObject->isPendingDestroy();
        } );
        const ptrdiff_t liveCount     = std::count_if( _listSpawned.begin(), _listSpawned.end(), [nodeHash]( const GimmickSpawnedObject& spawned )
            { return spawned._node == nodeHash; } );
        const ptrdiff_t inFlightCount = std::count( _listSpawnInFlight.begin(), _listSpawnInFlight.end(), nodeHash );
        const ptrdiff_t pendingCount  = std::count( _listPendingPulse.begin(), _listPendingPulse.end(), node );
        return static_cast<int32>( liveCount + inFlightCount + pendingCount );
    }

    void GimmickComponent::applySpawner( GameObjectManager& manager, int32 node, const SceneComponent* pScene )
    {
        const string& prefab       = _circuit.getParamText( getBoundParam( node, 0 ) );
        const bool    bCannotSpawn = prefab.empty() || pScene == nullptr;
        if ( bCannotSpawn )
            return;
        const float3                             position = pScene->getWorldPosition() + _circuit.getParamVector( getBoundParam( node, 1 ) );
        const uint32                             nodeHash = _circuit.getNodeID( node ).getHash();
        const TComponentHandle<GimmickComponent> self{ this };
        GameObjectManager*                       pManager = &manager;
        _listSpawnInFlight.push_back( nodeHash );
        manager.executeOrDeferPostTick( [pManager, self, nodeHash, prefab, position]()
        {
            AssetManager*   pAssetManager = game::findSubsystem<AssetManager>();
            GameObject*     pSpawned      = pAssetManager != nullptr ? pAssetManager->getAssetCache<PrefabCache>().spawn( pManager, prefab, SpawnLifetime::Persistent ) : nullptr;
            SceneComponent* pSpawnedScene = pSpawned != nullptr ? pSpawned->getPrimarySceneComponent() : nullptr;
            if ( pSpawnedScene != nullptr )
                pSpawnedScene->setWorldPosition( position );
            GimmickComponent* pSelf = pManager->resolveComponent( self );
            if ( pSelf == nullptr )
                return; // 기믹이 먼저 사라졌으면 셀 곳이 없다
            const vector<uint32>::iterator inFlight = std::find( pSelf->_listSpawnInFlight.begin(), pSelf->_listSpawnInFlight.end(), nodeHash );
            if ( inFlight != pSelf->_listSpawnInFlight.end() )
                pSelf->_listSpawnInFlight.erase( inFlight );
            if ( pSpawned == nullptr )
                return;
            GimmickSpawnedObject spawned;
            spawned._node   = nodeHash;
            spawned._object = pSpawned->getHandle();
            pSelf->_listSpawned.push_back( spawned );
        } );
    }

    void GimmickComponent::pullTriggers( const GameObjectManager& manager, bool bFirstStep )
    {
        for ( int32 node = 0; node < _circuit.getNodeCount() && static_cast<size_t>( node ) < _listBinding.size(); ++node )
        {
            const Binding binding = _listBinding[static_cast<size_t>( node )];
            if ( binding == Binding::None )
                continue;
            const GameObject* pTarget = resolveTarget( manager, node );
            if ( pTarget == nullptr )
                continue;
            // 트리거는 남의 오브젝트지만 틱 중에 읽어도 되는 형식이다(`GimmickTriggerComponent::kTickReadSafe`).
            const GimmickTriggerComponent* pTrigger = pTarget->getTickSafeComponent<GimmickTriggerComponent>();
            switch ( binding )
            {
                case Binding::Volume:
                {
                    if ( pTrigger != nullptr )
                        _circuit.setTriggerValue( node, static_cast<float32>( pTrigger->getOccupantCount() ) );
                    break;
                }
                case Binding::PressurePlate:
                {
                    if ( pTrigger != nullptr && static_cast<size_t>( node ) < _listPlateWeight.size() )
                        _circuit.setTriggerValue( node, _listPlateWeight[static_cast<size_t>( node )] );
                    break;
                }
                case Binding::Damage:
                {
                    if ( pTrigger != nullptr )
                        _circuit.addTriggerImpulse( node, readTriggerImpulse( *pTrigger, binding, bFirstStep ) );
                    break;
                }
                case Binding::Interaction:
                {
                    if ( pTrigger != nullptr )
                        _circuit.addTriggerImpulse( node, readTriggerImpulse( *pTrigger, binding, bFirstStep ) );
                    break;
                }
                case Binding::Signal:
                {
                    if ( pTrigger != nullptr )
                        _circuit.setTriggerValue( node, pTrigger->getSignal() );
                    break;
                }
                case Binding::Laser:
                {
                    _circuit.setTriggerValue( node, computeLaserBlocked( manager, node, *pTarget ) );
                    break;
                }
                case Binding::Proximity:
                {
                    _circuit.setTriggerValue( node, computeProximity( manager, node, *pTarget ) );
                    break;
                }
                case Binding::Spawner:
                {
                    _circuit.setTriggerValue( node, static_cast<float32>( updateLiveSpawnCount( manager, node ) ) );
                    break;
                }
                default:
                {
                    break;
                }
            }
        }
    }

    void GimmickComponent::refreshPlateWeights( const GameObjectManager& manager )
    {
        _listPlateWeight.resize( _listBinding.size(), 0.0f );
        for ( size_t node = 0; node < _listBinding.size(); ++node )
        {
            if ( _listBinding[node] != Binding::PressurePlate )
                continue;
            const GameObject*              pTarget  = resolveTarget( manager, static_cast<int32>( node ) );
            const GimmickTriggerComponent* pTrigger = pTarget != nullptr ? pTarget->getComponent<GimmickTriggerComponent>() : nullptr;
            _listPlateWeight[node]                  = pTrigger != nullptr ? pTrigger->computeOccupantWeight() : 0.0f;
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
                const GameObject* pOwner   = getOwner();
                SW_LOG_ERROR_ID( "GimmickComponent.FlagOwnerMissing", "Gimmick '%#' has Flag node '%#' but the scene has no open GameStateComponent - the flag is not written",
                                 pOwner != nullptr ? pOwner->getName().c_str() : "", _circuit.getNodeID( _listFlagBinding.front()._node ).c_str() );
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
            if ( pTrigger == nullptr )
                continue;
            if ( read._binding == Binding::Damage )
                pTrigger->acknowledgeDamage( read._read );
            else
                pTrigger->acknowledgeUses( read._read );
        }
        _listTriggerRead.clear();
        // 펄스는 켜진 (스텝, 노드) 순서대로 모두, 상태 작동기는 마지막 스텝의 값으로 한 번(앞 스텝의 자세는 같은 틱 안에서 덮였다).
        for ( const int32 node : _listPendingPulse )
        {
            applyActuator( manager, node, _listBinding[static_cast<size_t>( node )] );
        }
        _listPendingPulse.clear();
        for ( int32 node = 0; node < _circuit.getNodeCount() && static_cast<size_t>( node ) < _listBinding.size(); ++node )
        {
            if ( _listPulsePort[static_cast<size_t>( node )] < 0 )
                applyActuator( manager, node, _listBinding[static_cast<size_t>( node )] );
        }
    }

    void GimmickComponent::applyActuator( GameObjectManager& manager, int32 node, Binding binding )
    {
        using Internal      = GimmickComponentInternal;
        GameObject* pTarget = resolveTarget( manager, node );
        if ( pTarget == nullptr )
            return;
        SceneComponent*        pScene = pTarget->getPrimarySceneComponent();
        const GimmickRestPose& pose   = _listRestPose[static_cast<size_t>( node )];
        const float32          value  = _circuit.getActuatorValue( node );
        // 바인딩마다 짧은 분기다. 몇 줄이 넘는 액추에이터는 내부 함수로 나눴다.
        switch ( binding )
        {
            case Binding::Door:
            {
                if ( pScene == nullptr )
                    break;
                pScene->setZeroOriginPosition( pose._position + _circuit.getParamVector( getBoundParam( node, 0 ) ) * value );
                pScene->setLocalRotation( pose._rotation + Internal::toRadians( _circuit.getParamVector( getBoundParam( node, 1 ) ) ) * value );
                break;
            }
            case Binding::Elevator:
            {
                if ( pScene != nullptr )
                    pScene->setZeroOriginPosition( pose._position + _circuit.getParamVector( getBoundParam( node, 0 ) ) * value );
                break;
            }
            case Binding::Rotator:
            {
                if ( pScene != nullptr )
                    pScene->setLocalRotation( pose._rotation + Internal::toRadians( _circuit.getParamVector( getBoundParam( node, 0 ) ) * value ) );
                break;
            }
            case Binding::Mover:
            {
                Internal::applyMover( _circuit, getBoundParam( node, 0 ), *pTarget, getOwner(), pScene, pose, value );
                break;
            }
            case Binding::Hazard:
            {
                Internal::applyHazard( _circuit, getBoundParam( node, 0 ), manager, *pTarget );
                break;
            }
            case Binding::Light:
            {
                Internal::applyLight( _circuit, node, getBoundOutput( node ), getBoundParam( node, 0 ), manager, *pTarget, pose );
                break;
            }
            case Binding::Enable:
            {
                Internal::applyEnable( _circuit, node, getBoundOutput( node ), manager, *pTarget, getOwner() );
                break;
            }
            case Binding::Spawner:
            {
                applySpawner( manager, node, pScene );
                break;
            }
            case Binding::Sound:
            {
                Internal::applySound( _circuit, getBoundParam( node, 0 ), manager );
                break;
            }
            default:
            {
                break;
            }
        }
    }

    void GimmickComponent::storeState()
    {
        _circuit.saveState( _state );
    }

    void GimmickComponent::applySavedState( const GimmickState& state )
    {
        const GameObject*      pOwner    = getOwner();
        const utf8*            pName     = pOwner != nullptr ? pOwner->getName().c_str() : "";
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
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager != nullptr )
            applyActuators( *pManager );
        storeState();
    }

    void GimmickComponent::stepOnce()
    {
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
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
        // 압력판 무게 사본은 스텝이 없는 틱에도 매 틱 뒤에 받는다 — 스텝 간격이 프레임보다 길어도 사본이 한 프레임 넘게 묵지 않는다.
        if ( std::find( _listBinding.begin(), _listBinding.end(), Binding::PressurePlate ) != _listBinding.end() )
        {
            context.deferPostTickOnComponent( *this, []( GimmickComponent& self, GameObjectManager& sceneManager )
            { self.refreshPlateWeights( sceneManager ); } );
        }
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
