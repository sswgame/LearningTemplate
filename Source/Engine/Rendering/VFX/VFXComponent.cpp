#include "pch.h"

#include "Engine/Rendering/VFX/VFXComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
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

        const bool bAnyWorldSpace = ContainerUtil::containsIf( _listEmitter, []( const Emitter& emitter )
        { return emitter.getDef()._space == VFXSimulationSpace::World; } );
        // 월드 공간 방출기는 새 입자만 지금 방출기 자리에서 낸다 — 이미 태어난 입자는 기준 틀에 남는다.
        const float4x4 emitterToFrame = bAnyWorldSpace ? getWorldMatrix() * _worldSpaceFrame.inverse() : float4x4{};

        bool bAllFinished     = true;
        bool bEnvironmentRead = false;
        for ( Emitter& emitter : _listEmitter )
        {
            if ( emitter.isEnabled() == false )
                continue; // 꺼진 방출기는 시간이 흐르지 않고, 재생이 끝났는지 셈에 들지 않는다
            const VFXEmitterDef& def        = emitter.getDef();
            VFXGPUEmitter&       simulation = emitter.getSimulation();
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
                // 필드 배율이 0 인 방출기도 목록은 받는다 — 시뮬레이션이 `VFXForceDef::computeFieldCount` 로 하나도 보지 않는다.
                simulation.setForceEnvironment( _forceEnvironment );
            }
            if ( def._space == VFXSimulationSpace::World )
                simulation.setEmitterTransform( emitterToFrame );
            if ( rewound > 0.0f )
                simulation.rewind( Duration::fromSeconds( rewound ) );
            else
                simulation.update( context.getDeltaTime().count() );
            bAllFinished = bAllFinished && simulation.isFinished();
        }
        _bPlaying = bAllFinished == false;
        publishRequests();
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
        publishRequests(); // 끈 방출기의 입자를 이번 프레임부터 내리지 않는다(멈춘 미리보기 씬에서도)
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
        publishRequests();
    }

    void VFXComponent::stop()
    {
        restartSimulations();
        _bPlaying = SW_FALSE;
        publishRequests();
    }

    bool VFXComponent::hasElapsedSteps() const
    {
        return ContainerUtil::containsIf( _listEmitter, []( const Emitter& emitter )
        { return emitter.getSimulation().getStepCount() > 0; } );
    }

    void VFXComponent::restartSimulations()
    {
        for ( Emitter& emitter : _listEmitter )
        {
            emitter.getSimulation().restart();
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
            emitter.getSimulation().setUserValues( values );
        }
        publishRequests();
    }

    const VFXEmitterDef& VFXComponent::getEmitterDef( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return _listEmitter[emitterIndex].getDef();
    }

    float4x4 VFXComponent::getEmitterWorldMatrix( uint32 emitterIndex ) const
    {
        return getEmitterDef( emitterIndex )._space == VFXSimulationSpace::World ? _worldSpaceFrame : getWorldMatrix();
    }

    const VFXGPUEmitterRequest* VFXComponent::findEmitterGPURequest( uint32 emitterIndex ) const
    {
        SW_ASSERT( emitterIndex < _listEmitter.size() );
        return _listEmitter[emitterIndex].findGPURequest();
    }

    uint64 VFXComponent::getSpawnedParticleCount() const
    {
        uint64 spawnedCount = 0;
        for ( const Emitter& emitter : _listEmitter )
        {
            spawnedCount += emitter.getSimulation().getSpawnedCount();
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

    bool VFXComponent::rebuildMeshEmitters()
    {
        releaseMeshEmitters();
        if ( _pPrimitiveRegistry == nullptr )
            return false;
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
            return true;
        }
        for ( Emitter& emitter : _listEmitter )
        {
            MeshInstanceBatch* pBatch = emitter.createMeshBatch( _effectPath );
            if ( pBatch == nullptr )
                continue;
            // 등록 전이라 더티를 올리지 않는다.
            emitter.setMeshOwner( *this, _renderFlags );
            emitter.updateMeshBatch();
            _pPrimitiveRegistry->addInstanceBatch( pBatch );
        }
        return false;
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
        return self.rebuildMeshEmitters(); // 다시 묻지 않는다 — 그 사이 워커가 끝내면 배치 없이 기다리기를 놓는다
    }

    void VFXComponent::releaseMeshEmitters()
    {
        for ( Emitter& emitter : _listEmitter )
        {
            emitter.releaseMeshBatch();
        }
    }

    void VFXComponent::publishRequests()
    {
        for ( Emitter& emitter : _listEmitter )
        {
            emitter.publish( _bPlaying );
            if ( emitter.findMeshBatch() != nullptr )
                emitter.updateMeshBatch();
        }
    }

    VFXComponent::Emitter::Emitter( shared_ptr<const VFXEmitterDef> pDef, uint64 seed, float32 spawnScale )
        : _pDef{ std::move( pDef ) }
        , _seed{ seed }
        , _simulation{ _pDef, seed, spawnScale }
        , _texturePath{ _pDef->_texturePath.c_str() }
        , _gpuRequest{}
        , _meshLoad{}
        , _meshMaterial{}
        , _meshBatch{}
        , _meshRadius{ 0.0f }
        , _bEnabled{ SW_TRUE }
    {
    }

    void VFXComponent::Emitter::rebuildSimulation( float32 spawnScale )
    {
        _simulation = VFXGPUEmitter{ _pDef, _seed, spawnScale };
    }

    void VFXComponent::Emitter::publish( bool bPlaying )
    {
        // 입자는 렌더 스레드의 GPU 버퍼에 있다 — 재생 중일 때만 누적 단계 수를 싣는다(멈추면 렌더 스레드가 그 상태를 놓는다). 꺼진 방출기도 싣지 않는다.
        if ( bPlaying && isEnabled() )
            _simulation.updateRequest( _gpuRequest );
        else if ( _gpuRequest._pDef != nullptr )
            _gpuRequest = VFXGPUEmitterRequest{};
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
        // 컴퓨트가 인스턴스 칸에 행렬을 쓴다 — 투명 정렬은 CPU 행렬로 하므로 불투명 머티리얼만 받는다.
        if ( VFXComponentInternal::isGPUMeshBlendSupported( _meshMaterial->getMaterial() ) == false )
        {
            SW_LOG_ERROR_ID( "VFXComponent.VFXEmitterSimulatesGPU", "VFX '%#': emitter '%#' simulates on the GPU but material '%#' is not opaque - GPU mesh particles need an opaque material; the emitter is not drawn",
                             effectPath.c_str(), def._name, def._mesh._materialPath.c_str() );
            _meshMaterial.reset(); // 소멸자가 머티리얼을 놓는다
            return nullptr;
        }
        _meshRadius = AABB{ mesh->getLocalBoundsMin(), mesh->getLocalBoundsMax() }.getOriginRadius(); // 크기 1 기준 항목 바운드
        _meshBatch  = sw::make_unique<MeshInstanceBatch>( std::move( mesh ), _meshMaterial->getMaterial(), _meshMaterial->getInstance(), def._maxParticles, ProcessorType::GPU );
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

    void VFXComponent::Emitter::updateMeshBatch()
    {
        // 요청을 싣지 않는 동안 숨긴다 — 컴퓨트가 칸을 쓰지 않으니 배치 구성이 바뀌어 다시 올린 CPU 자리표(빈 칸 플래그 없음)가 그려지지 않게.
        _meshBatch->setVisible( findGPURequest() != nullptr );
    }
} // namespace sw
