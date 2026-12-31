#include "pch.h"

#include "Engine/Rendering/VFX/VFXComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/array.h"
#include "Core/Container/span.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/Graphics/Material/CachedMaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include <limits>

/**
 * @brief 이펙트 입자 생성 배율입니다. 사용자 설정 `graphics.effectsQuality` 선택지의 `targetValue` 가 넣는다(`engine.settings.xml`).
 * @details VFX 가 UserSettings 보다 아래 층이라 이 변수는 읽는 쪽인 여기에 둔다(설정은 이름으로 넣는다). 효과를 읽을 때 정하므로 바꾸면 다음에 읽는 효과부터 따른다.
 */
SW_GLOBAL_VARIABLE_RANGE( float32, gv_effectsSpawnScale, 1.0f, "이펙트 입자 생성 배율 (사용자 설정 graphics.effectsQuality 의 targetValue)", 0.0f, std::numeric_limits<float32>::max() );

namespace sw
{
    namespace
    {
        /**
         * @brief 물리 씬(3D)을 시뮬레이션 공간으로 감싼 충돌 질의입니다. 방출기의 틱 하나 동안만 산다(공간의 행렬을 그 틱의 값으로 든다).
         * @details 점은 행렬의 역으로, 법선은 행렬의 전치로 되돌린다(행벡터 규약에서 법선은 역전치로 옮기므로 그 역은 전치다).
         */
        class VFXPhysicsCollisionScene final : public IVFXCollisionScene
        {
        public:
            VFXPhysicsCollisionScene( const IPhysicsScene3D& scene, const float4x4& world )
                : _scene{ scene }
                , _world{ world }
                , _inverseWorld{ world.inverse() }
                , _normalToLocal{ world.transpose() }
            {
            }

            uint32 raycastSegments( span<const IVFXCollisionScene::Segment> listSegment, uint32 layerMask, span<IVFXCollisionScene::Hit> outListHit ) const override
            {
                SW_ASSERT( listSegment.size() <= IVFXCollisionScene::kMaxSegmentCount );
                array<PhysicsSegment3D, IVFXCollisionScene::kMaxSegmentCount> arrSegment{};
                for ( size_t index = 0; index < listSegment.size(); ++index )
                {
                    arrSegment[index]._from = float3::transform( listSegment[index]._from, _world );
                    arrSegment[index]._to   = float3::transform( listSegment[index]._to, _world );
                }
                const PhysicsQueryFilter                                         filter{ PhysicsLayerMask::makeFromBits( layerMask ) }; // 층은 이펙트 데이터(`VFXCollisionDef::_layerMask`)가 적는다
                array<PhysicsSegmentHit3D, IVFXCollisionScene::kMaxSegmentCount> arrHit{};
                const uint32                                                     hitCount = _scene.raycastSegments( span<const PhysicsSegment3D>{ arrSegment.data(), listSegment.size() }, filter, arrHit );
                for ( uint32 hitIndex = 0; hitIndex < hitCount; ++hitIndex )
                {
                    const PhysicsSegmentHit3D& worldHit = arrHit[hitIndex];
                    IVFXCollisionScene::Hit&   result   = outListHit[hitIndex];
                    result._segmentIndex                = worldHit._segmentIndex;
                    result._point                       = float3::transform( worldHit._hit._point, _inverseWorld );
                    result._normal                      = float3::transformVector( worldHit._hit._normal, _normalToLocal ).normalized();
                }
                return hitCount;
            }

        private:
            const IPhysicsScene3D& _scene;
            float4x4               _world;
            float4x4               _inverseWorld;
            float4x4               _normalToLocal;
        };

        struct VFXComponentInternal
        {
            static constexpr string_view kParameterPrefix = "parameter.";

            /**
             * @brief GPU 메시 입자가 쓸 수 있는 머티리얼이면 true 입니다 — 불투명만(머티리얼이 없으면 씬 기본 머티리얼이라 불투명).
             * @details 투명 배치는 CPU 의 행렬로 정렬되고 뷰마다 꼬리 순서를 다시 만든다 — GPU 가 쓴 행렬은 그 정렬에 들어가지 않는다(`ProcessorType`).
             */
            [[nodiscard]] static bool isGPUMeshBlendSupported( const Material* pMaterial )
            {
                return pMaterial == nullptr || pMaterial->getBlendMode() == BlendMode::Opaque;
            }

            /** @brief 지금 이펙트 품질의 생성 배율(0 이상)입니다. */
            static float32 getQualitySpawnScale() { return static_cast<float32>( gv_effectsSpawnScale ); }

            /**
             * @brief 방출기 @p def 의 시뮬레이션 대상입니다. 모듈이 한 곳만 허락하면(`computeSupportedTargets`) 데이터가 정한 그곳이고, 둘 다 허락하면 GPU 입니다
             *        (언리얼 Niagara 도 방출기의 Sim Target 은 데이터이고 실행 중 스위치가 없다). 허락한 곳이 하나도 없는 방출기는 검증이 로드를 막았다.
             */
            [[nodiscard]] static ProcessorType selectSimulationTarget( const VFXEmitterDef& def )
            {
                const VFXSimulationTargetSet supported = def.computeSupportedTargets();
                SW_ASSERT( supported.isEmpty() == false );
                if ( supported.has( ProcessorType::GPU ) == false )
                    return ProcessorType::CPU;
                return ProcessorType::GPU;
            }
        };
    } // namespace

    VFXComponent::VFXComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _listEmitter{}
        , _forceEnvironment{}
        , _pEffect{}
        , _worldSpaceFrame{}
        , _pPrimitiveRegistry{ nullptr }
        , _spawnScale{ 1.0f }
        , _bPlayOnBegin{ SW_TRUE }
        , _bPlaying{ SW_FALSE }
    {
    }

    VFXComponent::~VFXComponent()
    {
        releaseMeshEmitters();
    }

    void VFXComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _pPrimitiveRegistry = &manager.getPrimitiveRegistry();
        rebuildMeshEmitters();
    }

    void VFXComponent::onUnregister( GameObjectManager& manager )
    {
        releaseMeshEmitters();
        for ( Emitter& emitter : _listEmitter )
        {
            emitter.releaseMeshLoad();
        }
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->removeAssetWaiter( this );
        _pPrimitiveRegistry = nullptr;
        SceneComponent::onUnregister( manager );
    }

    void VFXComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        if ( _bPlayOnBegin )
            play();
    }

    void VFXComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        // 객체 시계가 거꾸로 가면 입자를 앞 단계로 다시 만든다. 다 끝난 효과도 되살아나고, 멈춘(`stop`) 효과는 지난 단계가 없어 그대로다.
        const float32 rewound    = context.getManager().getTimeClocks().getRewindDelta( getOwner().getTimeClock() ).count();
        const bool    bCanRewind = rewound > 0.0f && hasElapsedSteps();
        if ( _bPlaying == false && bCanRewind == false )
            return;
        // 끝나지 않는 효과(비 · 눈 · 횃불)는 다시 재생되지 않아 품질 설정이 닿지 않는다 — 배율이 바뀌면 다시 시작한다(언리얼도 품질이 바뀌면 도는 Niagara 를 다시 세운다).
        // 한 번 도는 효과는 도중에 되풀이되지 않게 다음 재생부터 따른다.
        if ( VFXComponentInternal::getQualitySpawnScale() != _spawnScale && isLooping() )
            play();

        // 충돌하는 방출기가 있고 물리 씬(3D)이 있을 때만 질의를 만든다. 물리 씬이 없는 씬에서는 충돌 없이 돈다(닿을 것이 없다).
        bool bAnyCollision  = false;
        bool bAnyWorldSpace = false;
        for ( const Emitter& emitter : _listEmitter )
        {
            bAnyCollision  = bAnyCollision || emitter.usesPhysicsCollision();
            bAnyWorldSpace = bAnyWorldSpace || emitter.getDef()._space == VFXSimulationSpace::World;
        }
        const IPhysicsScene3D* pPhysicsScene = bAnyCollision ? context.getManager().getSubsystem<ScenePhysicsSubsystem>().findScene3D() : nullptr;
        // 월드 공간 방출기는 새 입자만 지금 방출기 자리에서 낸다 — 이미 태어난 입자는 기준 틀에 남는다.
        const float4x4 emitterToFrame = bAnyWorldSpace ? getWorldMatrix() * _worldSpaceFrame.inverse() : float4x4{};

        bool bAllFinished     = true;
        bool bEnvironmentRead = false;
        for ( Emitter& emitter : _listEmitter )
        {
            if ( emitter.isEnabled() == false )
                continue; // 꺼진 방출기는 시간이 흐르지 않고, 재생이 끝났는지 셈에 들지 않는다
            const VFXEmitterDef& def = emitter.getDef();
            if ( def._force.needsEnvironment() )
            {
                // 방출기는 모두 이 컴포넌트 자리에서 잰다 — 컴포넌트마다 한 번 모아 방출기마다 넘긴다(방출기가 든 목록의 용량을 다시 쓴다).
                if ( bEnvironmentRead == false )
                {
                    const ForceFieldSubsystem& forceField = context.getManager().getSubsystem<ForceFieldSubsystem>();
                    const float3               position   = getWorldPosition();
                    forceField.collectFieldList( position, _forceEnvironment._listForce );
                    _forceEnvironment._windVelocity = forceField.computeWindVelocity( position );
                    bEnvironmentRead                = true;
                }
                // 필드 배율이 0 인 방출기도 목록은 받는다 — 두 시뮬레이션이 `VFXForceDef::computeFieldCount` 로 하나도 보지 않는다.
                emitter.setForceEnvironment( _forceEnvironment, *this );
            }
            if ( def._space == VFXSimulationSpace::World )
                emitter.setEmitterTransform( emitterToFrame );
            optional<VFXPhysicsCollisionScene> collision;
            if ( pPhysicsScene != nullptr && emitter.usesPhysicsCollision() )
                collision.emplace( *pPhysicsScene, getEmitterWorldMatrix( emitter ) );
            if ( rewound > 0.0f )
                emitter.rewind( Duration::fromSeconds( rewound ), collision.findValue() );
            else
                emitter.update( context.getDeltaTime().count(), collision.findValue() );
            bAllFinished = bAllFinished && emitter.isFinished();
        }
        _bPlaying = bAllFinished == false;
        publishParticles();
    }

    bool VFXComponent::isLooping() const
    {
        return ContainerUtil::containsIf( _listEmitter, []( const Emitter& emitter )
        { return emitter.getDef()._loopMode == LoopMode::Loop; } );
    }

    bool VFXComponent::setEmitterEnabled( uint32 emitterIndex, bool bEnabled )
    {
        if ( emitterIndex >= _listEmitter.size() )
            return false;
        _listEmitter[emitterIndex].setEnabled( bEnabled );
        publishParticles(); // 끈 방출기의 입자를 이번 프레임부터 내리지 않는다(멈춘 미리보기 씬에서도)
        return true;
    }

    bool VFXComponent::isEmitterEnabled( uint32 emitterIndex ) const
    {
        return emitterIndex < _listEmitter.size() && _listEmitter[emitterIndex].isEnabled();
    }

    void VFXComponent::onWorldOriginShifted( const float3& delta )
    {
        _worldSpaceFrame.setTranslation( _worldSpaceFrame.getTranslation() + delta ); // 입자는 틀 안의 값 그대로다(GPU 버퍼를 고치지 않는다)
    }

    void VFXComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        loadEffect();
    }

    void VFXComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( VFXComponent, _effectPath ) )
            loadEffect();
        else if ( propertyName == SW_PROPERTY_NAME( VFXComponent, _seed ) )
            rebuildSimulations();
        else if ( propertyName == SW_PROPERTY_NAME( VFXComponent, _listUserParameter ) )
            applyUserParameters();
        else if ( propertyName == SW_PROPERTY_NAME( VFXComponent, _renderFlags ) )
            setRenderFlags( _renderFlags );
    }

    void VFXComponent::setRenderFlags( const PrimitiveRenderFlags& renderFlags )
    {
        _renderFlags = renderFlags;
        // 지금 메시 입자 배치에 다시 싣는다(값이 바뀐 배치는 항목 모두를 더티로 표시한다).
        for ( Emitter& emitter : _listEmitter )
        {
            emitter.setMeshOwner( *this, _renderFlags );
        }
    }

    void VFXComponent::play()
    {
        // 이펙트 품질(사용자 설정)이 바뀌었으면 새 배율로 다시 짓고 시작한다 — 풀의 효과(`VFXEffectPoolSubsystem`)는 파일을 다시 읽지 않아 씬이 끝날 때까지 옛 품질이었다.
        // 배율은 시뮬레이션만 정한다 — 방출기의 켜짐과 메시 배치는 그대로 둔다.
        if ( VFXComponentInternal::getQualitySpawnScale() != _spawnScale )
        {
            _spawnScale = VFXComponentInternal::getQualitySpawnScale();
            for ( Emitter& emitter : _listEmitter )
            {
                emitter.rebuildSimulation( _spawnScale );
            }
            applyUserParameters();
        }
        restartSimulations();
        // 월드 공간 입자의 기준 틀은 재생 시작의 자리와 배율이다(회전은 없다, 월드 축). 원점에서 먼 곳에서도 입자 좌표가 작아 정밀도를 지킨다(언리얼 Niagara LWC 타일과 같은 까닭).
        const float32 frameScale = getWorldMatrix().getMaximumAxisLength();
        _worldSpaceFrame         = float4x4::makeScale( frameScale > MathUtil::kEpsilon ? frameScale : 1.0f ) * float4x4::makeTranslation( getWorldPosition() ); // 배율 0 은 보이지 않는 방출기다 — 틀이 특이 행렬이 되지 않게만 한다
        _bPlaying                = _listEmitter.empty() == false;
        publishParticles();
    }

    void VFXComponent::stop()
    {
        restartSimulations();
        _bPlaying = SW_FALSE;
        publishParticles();
    }

    bool VFXComponent::hasElapsedSteps() const
    {
        return ContainerUtil::containsIf( _listEmitter, []( const Emitter& emitter )
        { return emitter.getStepCount() > 0; } );
    }

    void VFXComponent::restartSimulations()
    {
        for ( Emitter& emitter : _listEmitter )
        {
            emitter.restart();
        }
    }

    void VFXComponent::setEffectPath( string_view path )
    {
        _effectPath = string( path );
        loadEffect();
    }

    void VFXComponent::setEffect( shared_ptr<const VFXEffectDef> pEffect )
    {
        _effectPath = string{};
        _pEffect    = std::move( pEffect );
        rebuildSimulations();
    }

    bool VFXComponent::setUserParameter( string_view name, const float4& value )
    {
        const string nameText{ name };
        if ( _pEffect == nullptr || _pEffect->findUserParameter( nameText ) == nullptr )
        {
            SW_LOG_ERROR_ID( "VFXComponent.UnknownUserParameter", "VFX '%#': no user parameter '%#'", _effectPath, nameText );
            return false;
        }
        VFXUserParameterDef* pEntry = VectorUtil::findBy<&VFXUserParameterDef::_name>( _listUserParameter, nameText );
        if ( pEntry == nullptr )
        {
            pEntry        = &_listUserParameter.emplace_back();
            pEntry->_name = nameText;
        }
        pEntry->_value = value;
        applyUserParameters();
        return true;
    }

    bool VFXComponent::readAnimatedValue( const string_view path, AnimatedValue& outValue ) const
    {
        if ( StringUtil::startsWith( path, VFXComponentInternal::kParameterPrefix ) == false )
            return SceneComponent::readAnimatedValue( path, outValue );
        if ( _pEffect == nullptr )
            return false;
        const string_view          name     = path.substr( VFXComponentInternal::kParameterPrefix.size() );
        const VFXUserParameterDef* pDefault = _pEffect->findUserParameter( name );
        if ( pDefault == nullptr )
            return false;
        const VFXUserParameterDef* pEntry = VectorUtil::findIf( _listUserParameter, [name]( const VFXUserParameterDef& entry )
        { return string_view( entry._name ) == name; } );
        const float4&              value  = pEntry != nullptr ? pEntry->_value : pDefault->_value;
        outValue                          = AnimatedValue::makeFromFloat4( value, AnimatedValue::kMaxChannelCount, pEntry == nullptr );
        return true;
    }

    bool VFXComponent::writeAnimatedValue( const string_view path, const AnimatedValue& value )
    {
        if ( StringUtil::startsWith( path, VFXComponentInternal::kParameterPrefix ) == false )
            return SceneComponent::writeAnimatedValue( path, value );
        const string_view name = path.substr( VFXComponentInternal::kParameterPrefix.size() );
        if ( value._bUnset )
        {
            const bool bRemoved = VectorUtil::removeIf( _listUserParameter, [name]( const VFXUserParameterDef& entry )
            { return string_view( entry._name ) == name; } ) > 0;
            if ( bRemoved )
                applyUserParameters();
            return bRemoved;
        }
        AnimatedValue current{};
        if ( readAnimatedValue( path, current ) == false )
            return false;
        return setUserParameter( name, value.toFloat4() );
    }

    void VFXComponent::applyUserParameters()
    {
        vector<VFXUserParameterDef> listValue = _pEffect != nullptr ? _pEffect->_listUserParameter : vector<VFXUserParameterDef>{};
        for ( const VFXUserParameterDef& entry : _listUserParameter )
        {
            VFXUserParameterDef* pValue = VectorUtil::findBy<&VFXUserParameterDef::_name>( listValue, entry._name );
            if ( pValue != nullptr )
                pValue->_value = entry._value;
            else if ( _listEmitter.empty() == false ) // 효과를 읽지 못했으면 효과 데이터가 이미 오류를 남겼다
                SW_LOG_ERROR_ID( "VFXComponent.UnknownUserParameter", "VFX '%#': no user parameter '%#'", _effectPath, entry._name );
        }
        for ( Emitter& emitter : _listEmitter )
        {
            const VFXEmitterDef& def = emitter.getDef();
            VFXEmitterUserValues values{};
            // 묶음이 가리키는 이름은 효과 검증(`VFXEffectDef::validate`)이 보장한다.
            if ( def._tintParameter.empty() == false )
                values._tint = VectorUtil::findBy<&VFXUserParameterDef::_name>( listValue, def._tintParameter )->_value;
            if ( def._sizeParameter.empty() == false )
                values._sizeScale = VectorUtil::findBy<&VFXUserParameterDef::_name>( listValue, def._sizeParameter )->_value._x;
            emitter.setUserValues( values );
        }
        publishParticles();
    }

    const VFXEmitterDef& VFXComponent::getEmitterDef( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return _listEmitter[emitterIndex].getDef();
    }

    ProcessorType VFXComponent::getEmitterSimulationTarget( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return _listEmitter[emitterIndex].getSimulationTarget();
    }

    const shared_ptr<const vector<GPUParticle>>& VFXComponent::getEmitterParticles( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return _listEmitter[emitterIndex].getParticles();
    }

    float4x4 VFXComponent::getEmitterWorldMatrix( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return getEmitterWorldMatrix( _listEmitter[emitterIndex] );
    }

    float4x4 VFXComponent::getEmitterWorldMatrix( const Emitter& emitter ) const
    {
        return emitter.getDef()._space == VFXSimulationSpace::World ? _worldSpaceFrame : getWorldMatrix();
    }

    const VFXGPUEmitterRequest* VFXComponent::findEmitterGPURequest( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return _listEmitter[emitterIndex].findGPURequest();
    }

    uint32 VFXComponent::getCPUAliveParticleCount() const
    {
        uint32 aliveCount = 0;
        for ( const Emitter& emitter : _listEmitter )
        {
            aliveCount += emitter.getCPUAliveCount();
        }
        return aliveCount;
    }

    uint64 VFXComponent::getSpawnedParticleCount() const
    {
        uint64 spawnedCount = 0;
        for ( const Emitter& emitter : _listEmitter )
        {
            spawnedCount += emitter.getSpawnedCount();
        }
        return spawnedCount;
    }

    const MeshInstanceBatch* VFXComponent::findEmitterMeshBatch( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return _listEmitter[emitterIndex].findMeshBatch();
    }

    float32 VFXComponent::getEmitterMeshRadius( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return _listEmitter[emitterIndex].getMeshRadius();
    }

    void VFXComponent::appendGPULights( vector<GPULight>& outList ) const
    {
        if ( isActiveInHierarchy() == false )
            return;
        for ( const Emitter& emitter : _listEmitter )
        {
            const VFXLightDef&                           lightDef      = emitter.getDef()._light;
            const shared_ptr<const vector<GPUParticle>>& pListParticle = emitter.getParticles();
            if ( lightDef._maxLights == 0 || pListParticle == nullptr )
                continue;
            const float4x4 world      = getEmitterWorldMatrix( emitter );
            const float32  sizeScale  = world.getMaximumAxisLength();
            const uint32   lightCount = MathUtil::min( lightDef._maxLights, static_cast<uint32>( pListParticle->size() ) );
            for ( uint32 particleIndex = 0; particleIndex < lightCount; ++particleIndex )
            {
                const GPUParticle& particle = ( *pListParticle )[particleIndex];
                const float3       position = float3::transform( float3( particle._positionSize._x, particle._positionSize._y, particle._positionSize._z ), world );
                GPULight&          light    = outList.emplace_back();
                light._positionRadius       = float4{ position._x, position._y, position._z, lightDef._radius * sizeScale };
                light._colorIntensity       = float4{ particle._color._x, particle._color._y, particle._color._z, lightDef._intensity * particle._color._w };
                light._directionType        = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( shaderslot::kLightTypePoint ) };
            }
        }
    }

    void VFXComponent::loadEffect()
    {
        // 효과는 공유 캐시의 한 벌이다 — 같은 효과를 쓰는 컴포넌트가 파일을 다시 읽지 않는다. 핫 리로드는 떼어 낸 새 객체를 이 자리에서 받는다(`onPropertyChanged`).
        // 효과는 별칭 포인터를 지어 둔다 — 받은 판을 쥐고 다시 읽기 횟수로 다시 받는다. 읽지 못하면 효과 데이터가 무엇이 틀렸는지 오류를 남겼다.
        _pEffect = _effectPath.empty() ? nullptr : _effectPath.load().snapshot();
        rebuildSimulations();
    }

    void VFXComponent::rebuildSimulations()
    {
        releaseMeshEmitters();
        const vector<Emitter> listPrevious = std::move( _listEmitter ); // 새 방출기가 메시 핸들을 다 받을 때까지(`rebuildMeshEmitters`) 옛 핸들을 쥔다
        _listEmitter.clear();
        _bPlaying = SW_FALSE;
        if ( _pEffect == nullptr )
            return; // 방출기 없이 아무것도 그리지 않는다
        const VFXEffectDef& effect = *_pEffect;
        _listEmitter.reserve( effect._listEmitter.size() );
        // 이펙트 품질(사용자 설정 graphics.effectsQuality → 선택지의 targetValue)은 시뮬레이션을 지을 때 정한다 — 바꾸면 다음 재생부터(`play`), 되풀이하는 효과는 다음 틱에 다시 시작해(`onTick`) 따른다.
        _spawnScale = VFXComponentInternal::getQualitySpawnScale();
        for ( uint32 emitterIndex = 0; emitterIndex < static_cast<uint32>( effect._listEmitter.size() ); ++emitterIndex )
        {
            // 방출기 정의는 효과의 별칭 포인터다(사본 없음) — 렌더 스레드가 쥔 동안 효과가 산다.
            _listEmitter.emplace_back( shared_ptr<const VFXEmitterDef>( _pEffect, &effect._listEmitter[emitterIndex] ), RandomMix::deriveSeed( _seed, emitterIndex ), _spawnScale );
        }
        applyUserParameters();
        rebuildMeshEmitters();
    }

    void VFXComponent::rebuildMeshEmitters()
    {
        releaseMeshEmitters();
        if ( _pPrimitiveRegistry == nullptr )
            return;
        // 메시는 워커가 읽는다 — 게임 스레드가 디스크를 기다리지 않게 다 올 때까지 배치 없이 두고(시뮬레이션은 돈다), 씬 프레임의 도착 단계가 다시 만든다
        // (언리얼 나이아가라 메시 렌더러도 메시가 스트리밍되기 전에는 그리지 않는다). 항목 바운드가 메시 반지름을 쓰므로 메시 없이 미리 만들지 않는다.
        vector<MeshHandle> listReplacedLoad; // 새 핸들을 다 받은 뒤에 놓는다
        listReplacedLoad.reserve( _listEmitter.size() );
        for ( Emitter& emitter : _listEmitter )
        {
            listReplacedLoad.push_back( emitter.requestMesh() );
        }
        if ( isAnyMeshLoading() )
        {
            _pPrimitiveRegistry->addAssetWaiter( this, &VFXComponent::updateMeshLoadCompletion );
            return;
        }
        for ( Emitter& emitter : _listEmitter )
        {
            MeshInstanceBatch* pBatch = emitter.createMeshBatch( _effectPath );
            if ( pBatch == nullptr )
                continue;
            // 등록 전이라 더티를 올리지 않는다.
            emitter.setMeshOwner( *this, _renderFlags );
            emitter.updateMeshBatch( *this );
            _pPrimitiveRegistry->addInstanceBatch( pBatch );
        }
    }

    bool VFXComponent::isAnyMeshLoading() const
    {
        return ContainerUtil::containsIf( _listEmitter, []( const Emitter& emitter )
        { return emitter.isMeshLoading(); } );
    }

    bool VFXComponent::updateMeshLoadCompletion( Component& component, GameSeconds /*deltaTime*/ )
    {
        // 이 함수를 거는 것은 VFX 컴포넌트 자신뿐이다(`rebuildMeshEmitters`).
        VFXComponent& self = static_cast<VFXComponent&>( component );
        if ( self.isAnyMeshLoading() )
            return true;
        self.rebuildMeshEmitters();
        return self.isAnyMeshLoading();
    }

    void VFXComponent::releaseMeshEmitters()
    {
        for ( Emitter& emitter : _listEmitter )
        {
            emitter.releaseMeshBatch();
        }
    }

    void VFXComponent::publishParticles()
    {
        for ( Emitter& emitter : _listEmitter )
        {
            emitter.publish( _bPlaying );
            if ( emitter.findMeshBatch() != nullptr )
                emitter.updateMeshBatch( *this );
        }
    }

    VFXComponent::Emitter::Emitter( shared_ptr<const VFXEmitterDef> pDef, uint64 seed, float32 spawnScale )
        : _pDef{ std::move( pDef ) }
        , _seed{ seed }
        , _simulation{ makeSimulation( _pDef, seed, spawnScale ) }
        , _texturePath{ _pDef->_texturePath.c_str() }
        , _pListParticle{}
        , _particlePool{}
        , _gpuRequest{}
        , _meshLoad{}
        , _meshMaterial{}
        , _meshBatch{}
        , _meshVisibility{}
        , _listSlotScratch{}
        , _meshRadius{ 0.0f }
        , _bEnabled{ SW_TRUE }
    {
    }

    VFXComponent::Emitter::Simulation VFXComponent::Emitter::makeSimulation( const shared_ptr<const VFXEmitterDef>& pDef, uint64 seed, float32 spawnScale )
    {
        if ( VFXComponentInternal::selectSimulationTarget( *pDef ) == ProcessorType::CPU )
            return Simulation{ std::in_place_type<VFXCPUSimulation>, pDef, seed, spawnScale };
        return Simulation{ std::in_place_type<VFXGPUEmitter>, pDef, seed, spawnScale };
    }

    void VFXComponent::Emitter::rebuildSimulation( float32 spawnScale )
    {
        _simulation = makeSimulation( _pDef, _seed, spawnScale );
    }

    void VFXComponent::Emitter::restart()
    {
        std::visit( []( auto& simulation )
        { simulation.restart(); }, _simulation );
    }

    void VFXComponent::Emitter::update( float32 deltaSeconds, const IVFXCollisionScene* pCollision )
    {
        VFXCPUSimulation* pCPUSimulation = std::get_if<VFXCPUSimulation>( &_simulation );
        if ( pCPUSimulation != nullptr )
            pCPUSimulation->update( deltaSeconds, pCollision );
        else
            std::get<VFXGPUEmitter>( _simulation ).update( deltaSeconds );
    }

    void VFXComponent::Emitter::rewind( Duration rewound, const IVFXCollisionScene* pCollision )
    {
        VFXCPUSimulation* pCPUSimulation = std::get_if<VFXCPUSimulation>( &_simulation );
        if ( pCPUSimulation != nullptr )
            pCPUSimulation->rewind( rewound, pCollision );
        else
            std::get<VFXGPUEmitter>( _simulation ).rewind( rewound );
    }

    void VFXComponent::Emitter::publish( bool bPlaying )
    {
        const VFXCPUSimulation* pCPUSimulation = std::get_if<VFXCPUSimulation>( &_simulation );
        if ( pCPUSimulation == nullptr )
        {
            // 입자는 렌더 스레드의 GPU 버퍼에 있다 — 재생 중일 때만 누적 단계 수를 싣는다(멈추면 렌더 스레드가 그 상태를 놓는다). 꺼진 방출기도 싣지 않는다.
            if ( bPlaying && isEnabled() )
                std::get<VFXGPUEmitter>( _simulation ).updateRequest( _gpuRequest );
            else if ( _gpuRequest._pDef != nullptr )
                _gpuRequest = VFXGPUEmitterRequest{};
            return;
        }
        if ( pCPUSimulation->getAliveCount() == 0 || isEnabled() == false )
        {
            _pListParticle.reset();
            return;
        }
        // 아무도 쥐지 않은 배열이다 — 지난 배열은 렌더 스레드가 아직 읽고 있을 수 있다.
        shared_ptr<vector<GPUParticle>> pListParticle = _particlePool.allocate();
        pCPUSimulation->writeParticles( *pListParticle );
        _pListParticle = std::move( pListParticle );
    }

    void VFXComponent::Emitter::setUserValues( const VFXEmitterUserValues& values )
    {
        std::visit( [&values]( auto& simulation )
        { simulation.setUserValues( values ); }, _simulation );
    }

    void VFXComponent::Emitter::setEmitterTransform( const float4x4& emitterToSimulation )
    {
        std::visit( [&emitterToSimulation]( auto& simulation )
        { simulation.setEmitterTransform( emitterToSimulation ); }, _simulation );
    }

    void VFXComponent::Emitter::setForceEnvironment( const VFXForceEnvironment& environment, const VFXComponent& component )
    {
        VFXCPUSimulation* pCPUSimulation = std::get_if<VFXCPUSimulation>( &_simulation );
        if ( pCPUSimulation != nullptr )
            pCPUSimulation->setForceEnvironment( environment, component.getEmitterWorldMatrix( *this ) );
        else
            std::get<VFXGPUEmitter>( _simulation ).setForceEnvironment( environment );
    }

    bool VFXComponent::Emitter::isFinished() const
    {
        return std::visit( []( const auto& simulation )
        { return simulation.isFinished(); }, _simulation );
    }

    uint64 VFXComponent::Emitter::getStepCount() const
    {
        return std::visit( []( const auto& simulation )
        { return simulation.getStepCount(); }, _simulation );
    }

    uint64 VFXComponent::Emitter::getSpawnedCount() const
    {
        return std::visit( []( const auto& simulation )
        { return simulation.getSpawnedCount(); }, _simulation );
    }

    uint32 VFXComponent::Emitter::getCPUAliveCount() const
    {
        const VFXCPUSimulation* pCPUSimulation = std::get_if<VFXCPUSimulation>( &_simulation );
        return pCPUSimulation != nullptr ? pCPUSimulation->getAliveCount() : 0u;
    }

    ProcessorType VFXComponent::Emitter::getSimulationTarget() const
    {
        return std::holds_alternative<VFXCPUSimulation>( _simulation ) ? ProcessorType::CPU : ProcessorType::GPU;
    }

    bool VFXComponent::Emitter::usesPhysicsCollision() const
    {
        return getSimulationTarget() == ProcessorType::CPU && _pDef->_collision.needsPhysicsQuery();
    }

    MeshHandle VFXComponent::Emitter::requestMesh()
    {
        MeshHandle load = _pDef->_renderMode == VFXRenderMode::Mesh ? MeshCache::requestAssetPath( _pDef->_mesh._meshID.path(), MeshCPUAccess::ReleaseAfterUpload ) : MeshHandle{};
        std::swap( load, _meshLoad );
        return load;
    }

    MeshInstanceBatch* VFXComponent::Emitter::createMeshBatch( const AssetRef<VFXEffectDef>& effectPath )
    {
        const VFXEmitterDef& def = *_pDef;
        if ( def._renderMode != VFXRenderMode::Mesh )
            return nullptr;
        shared_ptr<Mesh> mesh = MeshCache::resolveRequested( _meshLoad, def._mesh._meshID.path() );
        if ( mesh == nullptr )
        {
            // 대신 그릴 메시를 고르지 않는다 — 이 방출기는 그리지 않고(시뮬레이션은 돈다) 원인을 남긴다.
            SW_LOG_ERROR_ID( "VFXComponent.VFXEmitterMeshCould", "VFX '%#': emitter '%#' mesh '%#' could not be acquired - the emitter is not drawn", effectPath.c_str(), def._name, def._mesh._meshID.c_str() );
            return nullptr;
        }
        _meshMaterial = sw::make_unique<CachedMaterialInstance>();
        if ( def._mesh._materialPath.empty() == false )
            (void)_meshMaterial->acquire( def._mesh._materialPath ); // 못 잡으면 씬 기본 머티리얼(경고는 안에서)
        // GPU 메시 입자는 컴퓨트가 인스턴스 칸에 행렬을 쓴다 — 투명 정렬은 CPU 행렬로 하므로 불투명 머티리얼만 받는다(대신 CPU 로 돌리지 않는다).
        const ProcessorType writer = getSimulationTarget();
        if ( writer == ProcessorType::GPU && VFXComponentInternal::isGPUMeshBlendSupported( _meshMaterial->getMaterial() ) == false )
        {
            SW_LOG_ERROR_ID( "VFXComponent.VFXEmitterSimulatesGPU", "VFX '%#': emitter '%#' simulates on the GPU but material '%#' is not opaque - GPU mesh particles need an opaque material; the emitter is not drawn",
                             effectPath.c_str(), def._name, def._mesh._materialPath.c_str() );
            _meshMaterial.reset(); // 소멸자가 머티리얼을 놓는다
            return nullptr;
        }
        _meshRadius = AABB{ mesh->getLocalBoundsMin(), mesh->getLocalBoundsMax() }.getOriginRadius(); // 크기 1 기준 항목 바운드
        _meshBatch  = sw::make_unique<MeshInstanceBatch>( std::move( mesh ), _meshMaterial->getMaterial(), _meshMaterial->getInstance(), def._maxParticles, writer );
        if ( writer == ProcessorType::CPU )
            _meshVisibility.reset( *_meshBatch ); // 살아 있는 칸만 `updateMeshBatch` 가 보인다
        return _meshBatch.get();
    }

    void VFXComponent::Emitter::releaseMeshBatch()
    {
        // 배치의 소멸자가 레지스트리에서 뺀다. 머티리얼은 배치보다 뒤에 놓는다(배치가 머티리얼을 빌린다).
        _meshBatch.reset();
        _meshMaterial.reset();
        _meshRadius = 0.0f;
    }

    void VFXComponent::Emitter::setMeshOwner( const Component& owner, const PrimitiveRenderFlags& renderFlags )
    {
        if ( _meshBatch != nullptr )
            _meshBatch->setOwnerComponent( &owner, renderFlags );
    }

    void VFXComponent::Emitter::updateMeshBatch( const VFXComponent& component )
    {
        const VFXCPUSimulation* pCPUSimulation = std::get_if<VFXCPUSimulation>( &_simulation );
        if ( pCPUSimulation == nullptr )
        {
            // 요청을 싣지 않는 동안 GPU 메시 배치는 숨긴다 — 컴퓨트가 칸을 쓰지 않으니 배치 구성이 바뀌어 다시 올린 CPU 자리표(빈 칸 플래그 없음)가 그려지지 않게.
            _meshBatch->setVisible( findGPURequest() != nullptr );
            return;
        }
        _listSlotScratch.clear();
        if ( _pListParticle != nullptr )
            pCPUSimulation->writeInstanceSlots( _listSlotScratch );
        SW_ASSERT( _listSlotScratch.size() == ( _pListParticle != nullptr ? _pListParticle->size() : 0u ) ); // 칸과 입자가 같은 순서 · 같은 수다
        const float4x4           world         = component.getEmitterWorldMatrix( *this );
        const uint32             particleCount = static_cast<uint32>( _listSlotScratch.size() );
        const uint32* const      pSlot         = _listSlotScratch.data();
        const GPUParticle* const pParticle     = _pListParticle != nullptr ? _pListParticle->data() : nullptr;
        for ( uint32 particleIndex = 0; particleIndex < particleCount; ++particleIndex )
        {
            const uint32       slot     = pSlot[particleIndex];
            const GPUParticle& particle = pParticle[particleIndex];
            const float32      size     = particle._positionSize._w;
            const float3       local{ particle._positionSize._x, particle._positionSize._y, particle._positionSize._z };
            _meshBatch->setWorld( slot, float4x4::makeScale( size ) * float4x4::makeTranslation( local ) * world );
            _meshBatch->setLocalBoundsRadius( slot, _meshRadius );
            _meshBatch->setSprite( slot, InstanceSpriteFrame{
                                             float4{ 0.0f, 0.0f, 1.0f, 1.0f },
                                             particle._color
            } );
        }
        // 죽은 칸은 행렬을 고치지 않고 숨기기만 한다 — 다음에 그 칸을 받는 입자가 값을 다시 쓴다.
        _meshVisibility.update( *_meshBatch, _listSlotScratch );
    }

    void VFXMeshSlotVisibility::reset( MeshInstanceBatch& batch )
    {
        for ( uint32 entry = 0; entry < batch.getCount(); ++entry )
        {
            batch.setEntryVisible( entry, false );
        }
        _listVisibleSlot.clear();
        _listSlotMark.assign( batch.getCount(), 0 );
    }

    void VFXMeshSlotVisibility::update( MeshInstanceBatch& batch, const vector<uint32>& listSlot )
    {
        SW_ASSERT( _listSlotMark.size() == batch.getCount() ); // `reset` 을 먼저 부른다
        for ( const uint32 slot : listSlot )
        {
            SW_ASSERT( slot < _listSlotMark.size() );
            _listSlotMark[slot] = 1;
            batch.setEntryVisible( slot, true ); // 이미 보이면 아무것도 하지 않는다
        }
        // 지난번 보였고 이번 표시가 없으면 이번에 죽은 칸이다. 표시는 이번 칸만 켰으므로 여기서 다시 끈다.
        for ( const uint32 slot : _listVisibleSlot )
        {
            if ( _listSlotMark[slot] == 0 )
                batch.setEntryVisible( slot, false );
        }
        for ( const uint32 slot : listSlot )
        {
            _listSlotMark[slot] = 0;
        }
        _listVisibleSlot = listSlot;
    }
} // namespace sw
