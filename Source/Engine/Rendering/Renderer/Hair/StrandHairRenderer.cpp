#include "pch.h"

#include "Engine/Rendering/Renderer/Hair/StrandHairRenderer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

namespace sw
{
    namespace
    {
        struct StrandHairRendererInternal
        {
            static constexpr float32 kGravity = 9.81f;
            /// @brief 바람 속도(m/s)를 가속도(m/s^2)로 바꾸는 항력 계수(1/s)입니다.
            static constexpr float32 kWindDrag = 0.6f;
            /// @brief 한 걸음의 상한(초)입니다. 긴 멈춤 뒤 첫 걸음이 머리카락을 날리지 않게 한다.
            static constexpr float32 kMaxStepSeconds = 1.0f / 30.0f;
            /// @brief 가닥 마디 하나의 정점 수(삼각형 둘)입니다. strand_hair.hlsl 의 kCornerTable 칸 수와 같다.
            static constexpr uint32 kVertexPerSegment = 6;
            static constexpr uint32 kGridCellCount    = SW_STRAND_HAIR_GRID_SIZE * SW_STRAND_HAIR_GRID_SIZE * SW_STRAND_HAIR_GRID_SIZE;

            /** @brief 그룸 하나의 디스패치 하나입니다. 상수 버퍼만 종류마다 다르고 나머지 바인딩은 같다. */
            static bool dispatch( IRHICommandList& cmd, const ComputePipeline& pipeline, RHIBufferSRVIndex paramsCb, RHIBufferSRVIndex rest,
                                  RHIUnorderedAccessIndex state, RHIUnorderedAccessIndex density, uint32 threadCount )
            {
                ComputeShaderParameters<StrandHairSimulateShader> parameters;
                parameters._strandHairParams = paramsCb;
                parameters._restPoints       = rest;
                parameters._state            = state;
                parameters._density          = density;
                if ( parameters.apply( cmd, pipeline ) == false )
                    return false;
                cmd.dispatchThreads( threadCount, 1, 1 );
                return true;
            }
        };
    } // namespace

    RHIPipelineStateDesc StrandHairRenderer::makePSODesc( const RHIPipelineStateDesc& opaqueDesc, const string& shaderPath )
    {
        RHIPipelineStateDesc desc = opaqueDesc;
        desc.setVertexPixelShader( shaderPath );
        desc._listShaderDefine.clear();
        desc._renderState._cullMode          = CullMode::None;
        desc._renderState._fillMode          = FillMode::Solid;
        desc._renderState._bEnableDepthWrite = SW_TRUE;
        return desc;
    }

    RHIPipelineStateDesc StrandHairRenderer::makeDepthPSODesc( const RHIPipelineStateDesc& passDesc, const string& shaderPath )
    {
        RHIPipelineStateDesc desc = passDesc;
        desc.setVertexPixelShader( shaderPath );
        desc._pixelShaderPath.clear();
        desc._pixelEntryPoint.clear();
        desc._listShaderDefine.clear();
        desc._renderState._cullMode = CullMode::None;
        desc._renderState._fillMode = FillMode::Solid;
        return desc;
    }

    StrandHairRenderer::StrandHairRenderer()
        : _listDraw{}
        , _listInstance{}
        , _listDepthPSO{}
        , _shadowDrawCount{ 0 }
        , _psoSource{ 0 }
        , _psoDescHash{ 0 }
        , _previousTime{ 0.0f }
    {
    }

    StrandHairRenderer::~StrandHairRenderer() = default;

    void StrandHairRenderer::ensureDepthPSO( FramePSOManager& psoManager, const RenderGraphPassDesc& pass )
    {
        DepthPSO* pEntry = nullptr;
        for ( DepthPSO& entry : _listDepthPSO )
        {
            if ( entry._pPass == &pass )
                pEntry = &entry;
        }
        if ( pEntry == nullptr )
        {
            _listDepthPSO.push_back( DepthPSO{ &pass } );
            pEntry = &_listDepthPSO.back();
        }
        const RHIPipelineStateHandle source   = psoManager.getPassPSO( pass );
        const bool                   bCurrent = source == pEntry->_source && ( pEntry->_descHash == 0 || psoManager.findGlobalPSO( pEntry->_descHash ).isFinished() );
        if ( bCurrent )
            return;
        pEntry->_source   = source;
        pEntry->_descHash = 0;
        RHIPipelineStateDesc passDesc{};
        if ( source == nullptr || psoManager.getCache().tryGetDesc( source, passDesc ) == false )
            return;
        const RHIPipelineStateDesc desc = makeDepthPSODesc( passDesc, engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderStrandHairDepth.get() );
        pEntry->_descHash               = desc.computeHash();
        (void)psoManager.requestGlobalPSO( desc, "strand_hair_depth" ); // 끝날 때까지 프레임마다 다시 청한다. 그동안, 또는 못 만들면(이유는 로그) 그 패스에 머리카락이 빠진다
    }

    void StrandHairRenderer::acceptDraws( vector<StrandHairDrawData>& inoutListDraw, bool bEnabled )
    {
        std::swap( _listDraw, inoutListDraw );
        if ( bEnabled == false )
            _listDraw.clear();
    }

    void StrandHairRenderer::ensurePSO( FramePSOManager& psoManager, const vector<RenderGraphPassDesc>& listPass )
    {
        if ( hasDraws() == false )
        {
            _listDepthPSO.clear();
        }
        else
        {
            for ( const RenderGraphPassDesc& pass : listPass )
            {
                if ( RenderPassTypeInfo::find( pass._type ).shouldDrawStrandHairDepth() )
                    ensureDepthPSO( psoManager, pass );
            }
        }
        RHIPipelineStateHandle opaquePSO = psoManager.getEnginePSO( "ForwardOpaque" );
        if ( opaquePSO == nullptr )
            opaquePSO = psoManager.getEnginePSO( "ForwardOnlyOpaque" );
        if ( hasDraws() == false || opaquePSO == nullptr )
        {
            _psoSource   = RHIPipelineStateHandle{ 0 };
            _psoDescHash = 0;
            return;
        }
        const bool bPSOCurrent = opaquePSO == _psoSource && ( _psoDescHash == 0 || psoManager.findGlobalPSO( _psoDescHash ).isFinished() );
        if ( bPSOCurrent )
            return;
        _psoSource   = opaquePSO;
        _psoDescHash = 0;
        RHIPipelineStateDesc opaqueDesc{};
        if ( psoManager.getCache().tryGetDesc( opaquePSO, opaqueDesc ) == false )
        {
            SW_LOG_ERROR_ID( "StrandHairRenderer.OpaquePSODesc", "불투명 패스 PSO 의 서술이 없어 가닥 머리카락을 그리지 않는다" );
            return;
        }
        const RHIPipelineStateDesc desc = makePSODesc( opaqueDesc, engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderStrandHair.get() );
        _psoDescHash                    = desc.computeHash();
        (void)psoManager.requestGlobalPSO( desc, "strand_hair" ); // 끝날 때까지 프레임마다 다시 청한다. 그동안, 또는 못 만들면(이유는 로그) 머리카락을 그리지 않는다
    }

    void StrandHairRenderer::prepareFrame( const RHIUploadPhase& phase, float32 time, const float4& wind )
    {
        _shadowDrawCount.store( 0 );
        IRHIDevice&   device    = phase.getDevice();
        const bool    bCompute  = device.getCapabilities()._bCompute != SW_FALSE;
        const float32 deltaTime = MathUtil::clamp( time - _previousTime, 0.0f, StrandHairRendererInternal::kMaxStepSeconds );
        _previousTime           = time;
        for ( Instance& instance : _listInstance )
        {
            instance._bSeen = false;
        }
        if ( bCompute )
        {
            for ( const StrandHairDrawData& draw : _listDraw )
            {
                prepareInstance( device, draw, deltaTime, wind );
            }
        }
        else if ( hasDraws() )
        {
            SW_LOG_WARNING_ONCE_ID( "StrandHairRenderer.NoCompute", "컴퓨트가 없는 백엔드라 가닥 머리카락을 그리지 않는다" );
        }
        for ( size_t instanceIndex = 0; instanceIndex < _listInstance.size(); )
        {
            if ( _listInstance[instanceIndex]._bSeen )
            {
                ++instanceIndex;
                continue;
            }
            releaseBuffers( &device, _listInstance[instanceIndex] );
            VectorUtil::removeAtSwap( _listInstance, instanceIndex );
        }
    }

    void StrandHairRenderer::simulate( IRHICommandList& cmd, const ComputePipeline& pipeline )
    {
        if ( pipeline.isValid() == false )
            return;
        for ( Instance& instance : _listInstance )
        {
            cmd.transitionBuffer( instance._state._buffer, RHIBufferState::UnorderedAccess );
            cmd.transitionBuffer( instance._density._buffer, RHIBufferState::UnorderedAccess );
            // 밀어내기를 끈 그룸은 격자를 만들지 않고 풀기만 한다.
            const uint32 firstMode = 0.0f < instance._params._strandHairRepulsion ? SW_STRAND_HAIR_MODE_CLEAR : SW_STRAND_HAIR_MODE_SOLVE;
            for ( uint32 mode = firstMode; mode <= SW_STRAND_HAIR_MODE_SOLVE; ++mode )
            {
                shadermath::GPUStrandHairParams params = instance._params;
                params._strandHairMode                 = mode;
                instance._arrParamsCb[mode].update( cmd, &params, sizeof( params ) );
                const uint32 threadCount = mode == SW_STRAND_HAIR_MODE_CLEAR ? StrandHairRendererInternal::kGridCellCount : params._strandHairStrandCount;
                if ( StrandHairRendererInternal::dispatch( cmd, pipeline, instance._arrParamsCb[mode]._index, instance._rest._srv, instance._state._uav,
                                                           instance._density._uav, threadCount ) == false )
                    break;
                if ( mode == SW_STRAND_HAIR_MODE_SOLVE )
                    instance._bSimulated = true;
                else
                    cmd.uavBarrier( instance._density._buffer );
            }
            cmd.transitionBuffer( instance._state._buffer, RHIBufferState::ShaderResource );
        }
    }

    void StrandHairRenderer::draw( IRHIPassCommandList& cmd ) const
    {
        for ( const Instance& instance : _listInstance )
        {
            if ( instance._bSimulated == false )
                continue;
            cmd.bindStructuredBuffer( instance._state._srv, shaderslot::kPassBuffer );
            cmd.drawInstanced( ( instance._shape._pointCount - 1 ) * StrandHairRendererInternal::kVertexPerSegment, instance._shape._strandCount, 0, 0 );
        }
    }

    RHIPipelineStateHandle StrandHairRenderer::findPSO( const FramePSOManager& psoManager ) const
    {
        return psoManager.findGlobalPSO( _psoDescHash )._pso; // 지문 0 은 저장소에 없다
    }

    RHIPipelineStateHandle StrandHairRenderer::findDepthPSO( const FramePSOManager& psoManager, const RenderGraphPassDesc& pass ) const
    {
        for ( const DepthPSO& entry : _listDepthPSO )
        {
            if ( entry._pPass == &pass && entry._descHash != 0 )
                return psoManager.findGlobalPSO( entry._descHash )._pso;
        }
        return RHIPipelineStateHandle{ 0 };
    }

    uint32 StrandHairRenderer::computeSimulatedStrandCount() const
    {
        uint32 strandCount = 0;
        for ( const Instance& instance : _listInstance )
        {
            if ( instance._bSimulated )
                strandCount += instance._shape._strandCount;
        }
        return strandCount;
    }

    void StrandHairRenderer::release( IRHIDevice* pDevice )
    {
        for ( Instance& instance : _listInstance )
        {
            releaseBuffers( pDevice, instance );
        }
        _listInstance.clear();
        _listDepthPSO.clear();
        _psoSource    = RHIPipelineStateHandle{ 0 };
        _psoDescHash  = 0;
        _previousTime = 0.0f;
    }

    StrandHairRenderer::Instance& StrandHairRenderer::getOrCreateInstance( uint64 key )
    {
        for ( Instance& instance : _listInstance )
        {
            if ( instance._key == key )
                return instance;
        }
        _listInstance.emplace_back();
        _listInstance.back()._key = key;
        return _listInstance.back();
    }

    void StrandHairRenderer::prepareInstance( IRHIDevice& device, const StrandHairDrawData& draw, float32 deltaTime, const float4& wind )
    {
        Instance&  instance      = getOrCreateInstance( draw._key );
        const bool bRestChanged  = instance._shape != draw._shape || instance._pGroom != draw._pGroom;
        const bool bNeedsBuffers = instance._state.isValid() == false || bRestChanged;
        if ( bNeedsBuffers && createBuffers( device, draw, instance ) == false )
            return;
        if ( instance._teleportSerial != draw._teleportSerial )
            instance._bSimulated = false;
        instance._teleportSerial = draw._teleportSerial;
        instance._bSeen          = true;

        const float32 scale            = draw._world.getMaximumAxisLength();
        const float3  headCenter       = draw._world.getTranslation();
        const float32 windAcceleration = wind._z * StrandHairRendererInternal::kWindDrag;
        const float32 velocityRatio    = 0.0f < instance._previousDelta ? deltaTime / instance._previousDelta : 0.0f;
        instance._previousDelta        = deltaTime;

        shadermath::GPUStrandHairParams& params = instance._params;
        params._strandHairWorld                 = draw._world;
        params._strandHairColorRoughness        = float4{ draw._color._x, draw._color._y, draw._color._z, draw._roughness };
        params._strandHairAccelerationDelta     = float4{ wind._x * windAcceleration, -StrandHairRendererInternal::kGravity * draw._gravityScale, wind._y * windAcceleration, deltaTime };
        params._strandHairHead                  = float4{ headCenter._x, headCenter._y, headCenter._z, draw._shape._rootRadius * scale };
        params._strandHairControl               = float4{ draw._stiffness, draw._damping, velocityRatio, draw._width * scale };
        const float32 reach                     = instance._restReach * scale;
        params._strandHairGrid                  = float4{ headCenter._x - reach, headCenter._y - reach, headCenter._z - reach, 2.0f * reach / static_cast<float32>( SW_STRAND_HAIR_GRID_SIZE ) };
        params._strandHairRepulsion             = draw._repulsion;
        params._strandHairCapsuleCount          = MathUtil::min( draw._capsuleCount, static_cast<uint32>( SW_STRAND_HAIR_CAPSULE_CAPACITY ) );
        for ( uint32 capsuleIndex = 0; capsuleIndex < params._strandHairCapsuleCount; ++capsuleIndex )
        {
            const StrandHairCapsule& capsule                = draw._arrCapsule[capsuleIndex];
            params._arrStrandHairCapsuleStart[capsuleIndex] = float4{ capsule._start._x, capsule._start._y, capsule._start._z, capsule._radius };
            params._arrStrandHairCapsuleEnd[capsuleIndex]   = float4{ capsule._end._x, capsule._end._y, capsule._end._z, 0.0f };
        }
        params._strandHairStrandCount = draw._shape._strandCount;
        params._strandHairPointCount  = draw._shape._pointCount;
        params._strandHairReset       = instance._bSimulated ? 0u : 1u;
    }

    bool StrandHairRenderer::createBuffers( IRHIDevice& device, const StrandHairDrawData& draw, Instance& instance )
    {
        releaseBuffers( &device, instance );
        vector<float4> listPoint;
        if ( draw._pGroom != nullptr )
            draw._pGroom->computeRestPoints( listPoint );
        else
            draw._shape.computeRestPoints( listPoint );
        const uint32     pointCount = static_cast<uint32>( listPoint.size() );
        constexpr uint32 kStride    = static_cast<uint32>( sizeof( float4 ) );
        // 상태: 머리 칸, 이번 점, 지난 점
        const uint32 stateCount     = SW_STRAND_HAIR_HEADER_COUNT + pointCount + pointCount;
        const bool   bCreated       = instance._rest.ensureCapacity( &device, kStride, pointCount, kRHIStructuredReadUsage, true, false, listPoint.data() ) &&
                                      instance._state.ensureCapacity( &device, kStride, stateCount, kRHIStructuredReadWriteUsage, true, true, nullptr ) &&
                                      instance._density.ensureCapacity( &device, static_cast<uint32>( sizeof( uint32 ) ), StrandHairRendererInternal::kGridCellCount,
                                                                        kRHIStructuredReadWriteUsage, false, true, nullptr );
        bool         bParamsCreated = true;
        for ( RHIConstantBuffer& paramsCb : instance._arrParamsCb )
        {
            bParamsCreated = bParamsCreated && paramsCb.create( &device, static_cast<uint32>( sizeof( shadermath::GPUStrandHairParams ) ) );
        }
        if ( bCreated == false || bParamsCreated == false )
        {
            releaseBuffers( &device, instance );
            SW_LOG_ERROR_ONCE_ID( "StrandHairRenderer.BufferCreate", "가닥 머리카락 버퍼를 만들지 못했다(점 %#개)", pointCount );
            return false;
        }
        instance._shape     = draw._shape;
        instance._pGroom    = draw._pGroom;
        instance._restReach = 0.0f;
        for ( const float4& point : listPoint )
        {
            instance._restReach = MathUtil::max( instance._restReach, float3{ point._x, point._y, point._z }.getLength() );
        }
        return true;
    }

    void StrandHairRenderer::releaseBuffers( IRHIDevice* pDevice, Instance& instance )
    {
        instance._rest.release( pDevice );
        instance._state.release( pDevice );
        instance._density.release( pDevice );
        for ( RHIConstantBuffer& paramsCb : instance._arrParamsCb )
        {
            paramsCb.release( pDevice );
        }
        instance._bSimulated    = false;
        instance._previousDelta = 0.0f;
    }
} // namespace sw
