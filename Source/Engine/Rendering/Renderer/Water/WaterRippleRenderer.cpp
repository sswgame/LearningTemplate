#include "pch.h"

#include "Engine/Rendering/Renderer/Water/WaterRippleRenderer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Rendering/Graphics/RHI/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"

namespace sw
{
    namespace
    {
        struct WaterRippleRendererInternal
        {
            static constexpr uint32 kTexelCount = SW_WATER_RIPPLE_SIZE * SW_WATER_RIPPLE_SIZE;
            /// @brief 원천 하나의 원소 수입니다(모양 · 거품 — water_ripple_simulate.hlsl 의 g_WaterRippleSources).
            static constexpr uint32 kElementPerSource   = 2;
            static constexpr uint32 kSourceElementCount = SW_WATER_RIPPLE_SOURCE_CAPACITY * kElementPerSource;
            /// @brief 세기를 재는 속력의 하한(m/s)입니다. 0 으로 나누지 않는다.
            static constexpr float32 kMinFullSpeed = 0.01f;
        };
    } // namespace

    WaterRippleRenderer::WaterRippleRenderer()
        : _arrState{}
        , _sources{}
        , _output{}
        , _listTracked{}
        , _listSourceElement{}
        , _constants{}
        , _sceneIdentity{}
        , _originCellX{ 0 }
        , _originCellZ{ 0 }
        , _previousTime{ 0.0f }
        , _readIndex{ 0 }
        , _sourceCount{ 0 }
        , _stepCount{}
        , _idleTime{}
        , _bStepPending{ SW_FALSE }
        , _bHasState{ SW_FALSE }
    {
    }

    WaterRippleRenderer::~WaterRippleRenderer() = default;

    int32 WaterRippleRenderer::computeOriginCell( float32 viewCoordinate )
    {
        return GridTopology::floorToCoordinate( viewCoordinate / kTexelSize ) - static_cast<int32>( SW_WATER_RIPPLE_SIZE / 2u );
    }

    float32 WaterRippleRenderer::computeSourceStrength( const WaterWakeDrawData& draw, const float3& lastPosition, float32 deltaTime )
    {
        if ( deltaTime <= 0.0f )
            return 0.0f;
        const float32 distance = float3::getHorizontalDistance( lastPosition, draw._position );
        if ( distance > draw._radius * kTeleportRadiusScale )
            return 0.0f;
        return MathUtil::saturate( distance / ( deltaTime * MathUtil::max( draw._fullSpeed, WaterRippleRendererInternal::kMinFullSpeed ) ) );
    }

    uint32 WaterRippleRenderer::writeSources( const vector<WaterWakeDrawData>& listSource, float32 deltaTime )
    {
        for ( TrackedSource& tracked : _listTracked )
        {
            tracked._bSeen = false;
        }
        _listSourceElement.clear();
        uint32 sourceCount = 0;
        for ( const WaterWakeDrawData& draw : listSource )
        {
            TrackedSource* pTracked = nullptr;
            for ( TrackedSource& tracked : _listTracked )
            {
                if ( tracked._key == draw._key )
                    pTracked = &tracked;
            }
            // 처음 본 원천은 지난 자리가 없어 이번 걸음에는 누르지 않는다.
            const float32 strength = pTracked != nullptr ? computeSourceStrength( draw, pTracked->_position, deltaTime ) : 0.0f;
            if ( pTracked == nullptr )
                pTracked = &_listTracked.emplace_back();
            pTracked->_key      = draw._key;
            pTracked->_position = draw._position;
            pTracked->_bSeen    = true;
            if ( strength <= 0.0f )
                continue;
            if ( sourceCount >= SW_WATER_RIPPLE_SOURCE_CAPACITY )
            {
                SW_LOG_WARNING_ONCE_ID( "WaterRippleRenderer.SourceOverCapacity", "움직이는 항적 원천이 %#개를 넘어 넘는 것은 물을 누르지 않는다", SW_WATER_RIPPLE_SOURCE_CAPACITY );
                continue;
            }
            _listSourceElement.push_back( float4{ draw._position._x, draw._position._z, draw._radius, draw._depth * strength } );
            _listSourceElement.push_back( float4{ draw._foam * strength, 0.0f, 0.0f, 0.0f } );
            ++sourceCount;
        }
        VectorUtil::removeIf( _listTracked, []( const TrackedSource& tracked )
        { return tracked._bSeen == false; } );
        // 버퍼 전체를 올린다 — 쓰지 않는 원소도 정해진 값(0)이다.
        _listSourceElement.resize( WaterRippleRendererInternal::kSourceElementCount, float4{} );
        return sourceCount;
    }

    void WaterRippleRenderer::discardState()
    {
        _listTracked.clear();
        _sourceCount = 0;
        _idleTime    = Duration{};
        _bHasState   = SW_FALSE;
    }

    void WaterRippleRenderer::beginFrame( const vector<WaterWakeDrawData>& listSource, const IdentityToken& sceneIdentity, const float3& viewPosition, float32 time, bool bSupported )
    {
        // 창은 걸음을 정할 때 옮기므로, 디스패치하지 못한 걸음(PSO 준비 전 · 버린 프레임)이 남았으면 상태는 옛 창의 것이다.
        if ( _bStepPending != SW_FALSE )
            _bHasState = SW_FALSE;
        _bStepPending              = SW_FALSE;
        const float32 frameSeconds = MathUtil::max( time - _previousTime, 0.0f );
        const float32 deltaTime    = MathUtil::min( frameSeconds, kMaxStepSeconds );
        _previousTime              = time;
        const bool bSceneChanged   = _sceneIdentity != sceneIdentity;
        _sceneIdentity             = sceneIdentity;
        // 다른 씬의 물결도, 껐다 켠 층의 옛 상태도 잇지 않는다.
        if ( bSceneChanged || bSupported == false )
            discardState();
        if ( bSupported == false )
            return;
        // 속력은 자르지 않은 프레임 길이로 잰다 — 자른 길이로 나누면 30 fps 아래에서 원천이 실제보다 빠르게 움직인 것이 된다.
        _sourceCount = writeSources( listSource, frameSeconds );
        if ( _sourceCount > 0 )
            _idleTime = Duration{};
        // 원천이 없고 물이 이미 가라앉았으면(상태가 없거나 쉰 지 오래다) 걷지 않고 층을 끈다.
        const bool bHadState = _bHasState != SW_FALSE;
        const bool bIdle     = _sourceCount == 0 && ( bHadState == false || _idleTime >= kIdleLimit );
        if ( bIdle )
        {
            _bHasState = SW_FALSE;
            return;
        }
        // 멈춘 프레임은 걷지 않는다 — 상태와 창이 그대로라 층은 그대로 보인다.
        if ( deltaTime <= 0.0f )
            return;

        const int32 originCellX = computeOriginCell( viewPosition._x );
        const int32 originCellZ = computeOriginCell( viewPosition._z );
        _constants              = shadermath::WaterRippleRootConstants{};
        _constants._windowMinX  = static_cast<float32>( originCellX ) * kTexelSize;
        _constants._windowMinZ  = static_cast<float32>( originCellZ ) * kTexelSize;
        _constants._texelSize   = kTexelSize;
        _constants._deltaTime   = deltaTime;
        _constants._propagation = shadermath::WaterRippleMath::computePropagation( kWaveSpeed, deltaTime, kTexelSize );
        _constants._heightKeep  = MathUtil::exp( -kHeightDamping * deltaTime );
        _constants._foamKeep    = MathUtil::exp( -kFoamDecay * deltaTime );
        _constants._shiftX      = bHadState ? originCellX - _originCellX : 0;
        _constants._shiftZ      = bHadState ? originCellZ - _originCellZ : 0;
        _constants._sourceCount = _sourceCount;
        _constants._reset       = bHadState ? 0u : 1u;
        _originCellX            = originCellX;
        _originCellZ            = originCellZ;
        _bStepPending           = SW_TRUE;
        if ( _sourceCount == 0 )
            _idleTime += Duration::fromSeconds( deltaTime );
    }

    bool WaterRippleRenderer::ensureResources( IRHIDevice& device )
    {
        constexpr uint32 kStride = static_cast<uint32>( sizeof( float4 ) );
        bool             bReady  = _sources.ensureCapacity( &device, kStride, WaterRippleRendererInternal::kSourceElementCount, kRHIStructuredReadUsage, true, false, nullptr );
        for ( RHIStructuredBuffer& state : _arrState )
        {
            // 처음 걸음은 지난 상태를 0 으로 읽고(`_reset`) 쓰는 쪽 전체를 덮는다 — 시작 내용을 올리지 않는다.
            bReady = bReady && state.ensureCapacity( &device, kStride, WaterRippleRendererInternal::kTexelCount, kRHIStructuredReadWriteUsage, true, true, nullptr );
        }
        RHITextureDesc outputDesc{};
        outputDesc._width                         = SW_WATER_RIPPLE_SIZE;
        outputDesc._height                        = SW_WATER_RIPPLE_SIZE;
        outputDesc._format                        = RHIFormat::R16G16B16A16_FLOAT;
        outputDesc._bIsShaderResource             = SW_TRUE;
        outputDesc._bIsUnorderedAccess            = SW_TRUE;
        const RHITextureEnsureResult outputResult = _output.ensure( device, outputDesc, "WaterRipple" );
        // 새 텍스처에는 값이 없다 — 다음 디스패치가 전체를 쓸 때까지 물 셰이더가 읽지 않게 층을 끈다.
        if ( outputResult == RHITextureEnsureResult::Created )
            _bHasState = SW_FALSE;
        return bReady && outputResult != RHITextureEnsureResult::Failed;
    }

    void WaterRippleRenderer::prepareFrame( const RHIUploadPhase& phase )
    {
        if ( _bStepPending == SW_FALSE )
            return;
        IRHIDevice& device    = phase.getDevice();
        const bool  bHadState = _bHasState != SW_FALSE;
        const bool  bReady    = ensureResources( device ) &&
                                _sources.upload( phase, _listSourceElement.data(), static_cast<uint32>( _listSourceElement.size() * sizeof( float4 ) ) ) == RHISubmitResult::Accepted;
        if ( bReady == false )
        {
            SW_LOG_ERROR_ONCE_ID( "WaterRippleRenderer.ResourceCreate", "물 잔물결 층의 버퍼 · 텍스처를 갖추지 못했다. 항적을 그리지 않는다" );
            _bStepPending = SW_FALSE;
            _bHasState    = SW_FALSE;
            return;
        }
        // 텍스처를 새로 만든 걸음은 지난 상태도 없다.
        if ( bHadState && _bHasState == SW_FALSE )
        {
            _constants._shiftX = 0;
            _constants._shiftZ = 0;
            _constants._reset  = 1u;
        }
    }

    void WaterRippleRenderer::simulate( IRHICommandList& cmd, const ComputePipeline& pipeline )
    {
        if ( _bStepPending == SW_FALSE || pipeline.isValid() == false )
            return;
        const RHIStructuredBuffer& previous = _arrState[_readIndex];
        const RHIStructuredBuffer& next     = _arrState[1u - _readIndex];
        cmd.transitionBuffer( previous._buffer, RHIBufferState::ShaderResource );
        cmd.transitionBuffer( next._buffer, RHIBufferState::UnorderedAccess );
        cmd.transitionTextureToUnorderedAccess( _output._texture );
        ComputeShaderParameters<WaterRippleSimulateShader> parameters;
        parameters.set( WaterRippleSimulateShader::Sources, _sources._srv );
        parameters.set( WaterRippleSimulateShader::Previous, previous._srv );
        parameters.set( WaterRippleSimulateShader::State, next._uav );
        if ( parameters.apply( cmd, pipeline ) )
        {
            shadermath::WaterRippleRootConstants constants = _constants;
            constants._outputIndex                         = cmd.bindComputeRWTexture( WaterRippleSimulateShader::kOutputSlot, _output._uav );
            cmd.setComputeRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
            cmd.dispatchThreads( SW_WATER_RIPPLE_SIZE, SW_WATER_RIPPLE_SIZE, 1 );
            _readIndex    = 1u - _readIndex;
            _bStepPending = SW_FALSE;
            _bHasState    = SW_TRUE;
            _stepCount.add();
        }
        cmd.transitionBuffer( next._buffer, RHIBufferState::ShaderResource );
        cmd.transitionTextureToShaderRead( _output._texture );
    }

    float4 WaterRippleRenderer::makeShaderParams() const
    {
        if ( _bHasState == SW_FALSE )
            return float4{ 0.0f, 0.0f, 0.0f, 0.0f };
        return float4{ static_cast<float32>( _originCellX ) * kTexelSize, static_cast<float32>( _originCellZ ) * kTexelSize, 1.0f / kWindowExtent, 1.0f };
    }

    float4 WaterRippleRenderer::makeShaderControl() const
    {
        return float4{ static_cast<float32>( static_cast<uint32>( _output._srv ) ), kTexelSize, 0.0f, 0.0f };
    }

    void WaterRippleRenderer::release( IRHIDevice* pDevice )
    {
        for ( RHIStructuredBuffer& state : _arrState )
        {
            state.release( pDevice );
        }
        _sources.release( pDevice );
        _output.release( pDevice );
        discardState();
        _sceneIdentity.reset();
        _readIndex    = 0;
        _bStepPending = SW_FALSE;
    }
} // namespace sw
