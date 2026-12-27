#include "pch.h"

#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/Renderer/Scene/GPUTransparentSorter.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"

#include "shared/effects/vfx_simulate.hlsli"

namespace sw
{
    namespace
    {
        /**
         * @brief 프레임 그래프 자원 이름(파이프라인 XML `frame_compute.renderfeature.xml` 의 `_listResource`)입니다. 한 번만 intern 한다(전역 문자열 표의 뮤텍스를 프레임마다 잡지 않는다).
         * @details 시뮬레이션하는 방출기와 읽기만 하는 방출기는 쓰는 패스가 달라 이름을 나눈다(`VFXGPUSimulation::registerFrameResources`).
         */
        struct VFXFrameResource
        {
            static const hashed_string&        state() { return names()._state; }
            static const hashed_string&        particles() { return names()._particles; }
            static const hashed_string&        args() { return names()._args; }
            static const hashed_string&        idleParticles() { return names()._idleParticles; }
            static const hashed_string&        idleArgs() { return names()._idleArgs; }
            static const hashed_string&        order() { return names()._order; }
            static const RenderGraphBufferUAV& lightBuffer() { return names()._lightBuffer; }
            static const RenderGraphBufferUAV& instanceBuffer() { return names()._instanceBuffer; }

        private:
            /** @brief 이름 전부를 한 번에 intern 해 두는 표입니다(초기화 가드는 `names()` 하나). */
            struct Names
            {
                hashed_string        _state{ "ParticleState" };
                hashed_string        _particles{ "Particles" };
                hashed_string        _args{ "ParticleArgs" };
                hashed_string        _idleParticles{ "IdleParticles" };
                hashed_string        _idleArgs{ "IdleParticleArgs" };
                hashed_string        _order{ "ParticleOrder" };
                RenderGraphBufferUAV _lightBuffer{ hashed_string( "LightBuffer" ) };
                RenderGraphBufferUAV _instanceBuffer{ hashed_string( "InstanceBuffer" ) };
            };

            static const Names& names()
            {
                static const Names s_names{};
                return s_names;
            }
        };

        struct VFXGPUSimulationInternal
        {
            static constexpr uint32 kWordsPerRow = 4;
            /** @brief 입자 상태 원소 하나의 바이트 수입니다(vfx_simulate.hlsli 의 VFXParticleState — 셰이더와 같은 선언). */
            static constexpr uint32 kStateStride = static_cast<uint32>( sizeof( shadermath::VFXParticleState ) );
            /** @brief 입자 상태는 두 반쪽이다 — 단계마다 한쪽에서 읽어 다른 쪽에 압축한다. */
            static constexpr uint32 kStateHalfCount = 2;
            static_assert( SW_VFX_ARGS_WORD_ALIVE * sizeof( uint32 ) >= sizeof( RHIDrawIndirectCommand ), "the alive count must sit after the draw arguments" );
            static_assert( SW_VFX_ARGS_WORD_DROPPED < SW_VFX_ARGS_WORD_COUNT, "the dropped counter must sit inside the arguments buffer" );
            static_assert( SW_VFX_ARGS_WORD_DEAD_FIRST >= SW_VFX_ARGS_WORD_COUNT, "the dead slot stack must sit after the fixed words" );

            static uint32 lowWord( uint64 value ) { return static_cast<uint32>( value ); }
            static uint32 highWord( uint64 value ) { return static_cast<uint32>( value >> 32 ); }

            static void appendRow( vector<uint32>& inoutListWord, uint32 x, uint32 y, uint32 z, uint32 w )
            {
                inoutListWord.push_back( x );
                inoutListWord.push_back( y );
                inoutListWord.push_back( z );
                inoutListWord.push_back( w );
            }

            /**
             * @brief 구간의 행 @p row 에 단어 넷을 씁니다. 행 번호는 vfx_simulate.hlsli 의 SW_VFX_PARAM_ROW_* · SW_VFX_MESH_ROW_* 다.
             * @details 머리 행을 붙이는 순서가 아니라 셰이더가 읽는 번호로 쓴다. 행을 더하거나 옮겨도 C++ 쪽 순서를 따로 맞출 일이 없다.
             */
            static void setRow( vector<uint32>& inoutListWord, size_t sectionFirstWord, uint32 row, uint32 x, uint32 y, uint32 z, uint32 w )
            {
                uint32* const pRow = inoutListWord.data() + sectionFirstWord + static_cast<size_t>( row ) * kWordsPerRow;
                pRow[0]            = x;
                pRow[1]            = y;
                pRow[2]            = z;
                pRow[3]            = w;
            }
            /** @brief 실수 넷을 비트 그대로 `setRow` 합니다. 0.0f 의 비트는 0 이라 빈 칸도 0.0f 로 적는다. */
            static void setFloatRow( vector<uint32>& inoutListWord, size_t sectionFirstWord, uint32 row, float32 x, float32 y, float32 z, float32 w )
            {
                setRow( inoutListWord, sectionFirstWord, row, BitUtil::floatToBits( x ), BitUtil::floatToBits( y ), BitUtil::floatToBits( z ), BitUtil::floatToBits( w ) );
            }
            /** @brief 실수 넷을 비트 그대로 `appendRow` 합니다. */
            static void appendFloatRow( vector<uint32>& inoutListWord, float32 x, float32 y, float32 z, float32 w )
            {
                appendRow( inoutListWord, BitUtil::floatToBits( x ), BitUtil::floatToBits( y ), BitUtil::floatToBits( z ), BitUtil::floatToBits( w ) );
            }

            /** @brief 행 @p firstRow 부터 행렬 @p matrix 의 행 넷(행벡터 규약 — _11.._14 가 첫 행)을 씁니다. */
            static void setMatrixRows( vector<uint32>& inoutListWord, size_t sectionFirstWord, uint32 firstRow, const float4x4& matrix )
            {
                setFloatRow( inoutListWord, sectionFirstWord, firstRow, matrix._11, matrix._12, matrix._13, matrix._14 );
                setFloatRow( inoutListWord, sectionFirstWord, firstRow + 1u, matrix._21, matrix._22, matrix._23, matrix._24 );
                setFloatRow( inoutListWord, sectionFirstWord, firstRow + 2u, matrix._31, matrix._32, matrix._33, matrix._34 );
                setFloatRow( inoutListWord, sectionFirstWord, firstRow + 3u, matrix._41, matrix._42, matrix._43, matrix._44 );
            }

            /** @brief 커브 키 하나의 구간 모양 단어 둘(상수, 직선)입니다. 둘 다 0 이면 에르미트다 — 열거자를 더하면 이 switch 가 빌드를 멈춘다. */
            static void computeInterpolationWords( CurveInterpolation interpolation, uint32& outConstant, uint32& outLinear )
            {
                outConstant = 0;
                outLinear   = 0;
                switch ( interpolation )
                {
                    case CurveInterpolation::Constant:
                    {
                        outConstant = 1;
                        break;
                    }
                    case CurveInterpolation::Linear:
                    {
                        outLinear = 1;
                        break;
                    }
                    case CurveInterpolation::Cubic:
                    {
                        break;
                    }
                    case CurveInterpolation::Eased:
                    {
                        // GPU 커브 표에는 이징 곡선 칸이 없다 — 데이터 결함으로 알리고 직선으로 싣는다(셰이더에 BlendCurve 를 옮기기 전까지 VFX 커브는 Eased 를 쓰지 않는다).
                        SW_LOG_ERROR_ID( "VFXGPUSimulation.EasedCurveKey", "GPU VFX curves do not support Eased keys (sequencer and CPU curves only) - uploaded as Linear" );
                        outLinear = 1;
                        break;
                    }
                }
            }

            /** @brief @p curve 의 키를 @p inoutListWord 끝에 붙이고, 구간 첫 행(@p sectionFirstWord 기준) 기준의 첫 행을 돌려줍니다. */
            static uint32 appendCurve( vector<uint32>& inoutListWord, size_t sectionFirstWord, const FloatCurve& curve )
            {
                const uint32 firstRow = static_cast<uint32>( ( inoutListWord.size() - sectionFirstWord ) / kWordsPerRow );
                for ( const FloatCurveKey& key : curve._listKey )
                {
                    uint32 constantWord = 0;
                    uint32 linearWord   = 0;
                    computeInterpolationWords( key._interpolation, constantWord, linearWord );
                    appendFloatRow( inoutListWord, key._time, key._value, key._arriveTangent, key._leaveTangent );
                    appendRow( inoutListWord, constantWord, linearWord, 0u, 0u );
                }
                return firstRow;
            }

            /** @brief 행 @p row 의 단어 @p word 를 고칩니다(구간 첫 단어 기준). */
            static void setWord( vector<uint32>& inoutListWord, size_t sectionFirstWord, uint32 row, uint32 word, uint32 value )
            {
                inoutListWord[sectionFirstWord + static_cast<size_t>( row ) * kWordsPerRow + word] = value;
            }

            /** @brief 비 가림 맵의 두께(m) — 맵 아래 어디에 있든 덮였다(장면 깊이처럼 "다른 물체 뒤" 를 가리지 않는다). */
            static constexpr float32 kRainOcclusionThickness = 1.0e6f;

            /** @brief 충돌을 켜고 비 가림 맵을 읽는 방법이면 true 입니다. */
            static bool usesRainOcclusionDepth( const VFXCollisionDef& collision )
            {
                return collision._mode != VFXCollisionMode::None && collision._method == VFXCollisionMethod::RainOcclusion;
            }

            /** @brief 깊이 충돌의 플래그입니다. 깊이 방법이 아니면 0 이다(물리 레이캐스트는 GPU 에 오지 않는다 — 모듈 표가 막는다). */
            static uint32 computeCollisionFlags( const VFXCollisionDef& collision )
            {
                const bool bSceneDepth = collision._mode != VFXCollisionMode::None && collision._method == VFXCollisionMethod::SceneDepth;
                if ( bSceneDepth == false && usesRainOcclusionDepth( collision ) == false )
                    return 0u;
                return collision._mode == VFXCollisionMode::Kill ? SW_VFX_FLAG_COLLIDE_KILL : SW_VFX_FLAG_COLLIDE_BOUNCE;
            }

            /** @brief 풀이 커서 단계마다 디스패치 셋으로 도는 방출기입니다(`SW_VFX_MULTI_GROUP_MIN_POOL` — 두 경로는 같은 결과다). */
            static bool usesMultiGroup( const VFXEmitterDef& def )
            {
                // 군집은 단계마다 격자 · 이웃 패스가 적분 앞에 와야 해 늘 이 경로다.
                return def._maxParticles >= SW_VFX_MULTI_GROUP_MIN_POOL || def._boids.isEnabled();
            }
        };
    } // namespace

    VFXGPUSimulation::EmitterState::EmitterState( shared_ptr<const VFXEmitterDef> pDef, float32 spawnScale )
        : _clock{ std::move( pDef ), spawnScale }
        , _doneStepCount{ 0 }
        , _stateBuffer{}
        , _particleBuffer{}
        , _argsBuffer{}
        , _drawSource{}
        , _pRunToken{}
        , _frameSlot{ constant::invalid_index::kUint32 }
        , _bNeedsReset{ SW_TRUE }
        , _bSeen{ SW_FALSE }
        , _bSimulated{ SW_FALSE }
    {
    }

    void VFXGPUSimulation::EmitterState::releaseBuffers( IRHIDevice* pDevice )
    {
        _stateBuffer.release( pDevice );
        _particleBuffer.release( pDevice );
        _argsBuffer.release( pDevice );
    }

    VFXGPUSimulation::VFXGPUSimulation()
        : _mapState{}
        , _listDispatch{}
        , _listMeshDispatch{}
        , _listBatchDrawSource{}
        , _listParamWord{}
        , _listSortDispatch{}
        , _listBatchState{}
        , _listBatchSorted{}
        , _listBatchMissing{}
        , _listLightRange{}
        , _frameInput{}
        , _paramBuffer{}
        , _orderBuffer{}
        , _pendingStepCount{ 0 }
        , _readSlotCount{ 0 }
    {
    }

    void VFXGPUSimulation::writeWorldColumns( const float4x4& world, uint32* pOutWord )
    {
        const float32 arrWord[kWorldColumnWordCount] = { world._11, world._21, world._31, world._41, world._12, world._22, world._32, world._42, world._13, world._23, world._33, world._43 };
        for ( uint32 wordIndex = 0; wordIndex < kWorldColumnWordCount; ++wordIndex )
        {
            pOutWord[wordIndex] = BitUtil::floatToBits( arrWord[wordIndex] );
        }
    }

    VFXGPUSimulation::~VFXGPUSimulation() = default;

    VFXGPULightAssignment VFXGPUSimulation::assignLightRanges( const vector<GPUParticleBatch>& listBatch, const vector<GPUVFXMeshEmitter>& listMeshEmitter,
                                                               vector<VFXGPULightRange>& outListRange )
    {
        const size_t batchCount = listBatch.size();
        outListRange.assign( batchCount + listMeshEmitter.size(), VFXGPULightRange{} );
        VFXGPULightAssignment assignment{};
        for ( size_t rangeIndex = 0; rangeIndex < outListRange.size(); ++rangeIndex )
        {
            const bool                  bBatch   = rangeIndex < batchCount;
            const VFXGPUEmitterRequest* pRequest = bBatch ? listBatch[rangeIndex].findGPURequest() : &listMeshEmitter[rangeIndex - batchCount]._request;
            // 메시 방출기는 인스턴스 칸이 있어야 시뮬레이션이 돈다(prepareFrame). 돌지 않는 방출기가 슬롯을 받으면 죽은 슬롯으로 남는다.
            const bool bDrawn      = bBatch || listMeshEmitter[rangeIndex - batchCount]._pListInstanceSlot != nullptr;
            const bool bHasRequest = pRequest != nullptr && pRequest->_pDef != nullptr;
            if ( bHasRequest == false || bDrawn == false )
                continue;
            const uint32 maxLights = pRequest->_pDef->_light._maxLights;
            if ( maxLights == 0 )
                continue;
            if ( assignment._slotCount + maxLights > GPULightBuffer::kMaxGPULight )
            {
                ++assignment._overflowEmitterCount;
                continue;
            }
            outListRange[rangeIndex] = VFXGPULightRange{ assignment._slotCount, maxLights };
            assignment._slotCount += maxLights;
        }
        return assignment;
    }

    bool VFXGPUSimulation::usesRainOcclusion( const vector<GPUParticleBatch>& listBatch, const vector<GPUVFXMeshEmitter>& listMeshEmitter )
    {
        const auto reads = []( const VFXGPUEmitterRequest* pRequest )
        { return pRequest != nullptr && pRequest->_pDef != nullptr && VFXGPUSimulationInternal::usesRainOcclusionDepth( pRequest->_pDef->_collision ); };
        return ContainerUtil::containsIf( listBatch, [&reads]( const GPUParticleBatch& batch )
        { return reads( batch.findGPURequest() ); } ) ||
               ContainerUtil::containsIf( listMeshEmitter, [&reads]( const GPUVFXMeshEmitter& emitter )
        { return reads( &emitter._request ); } );
    }

    const VFXDepthHistoryInput& VFXGPUSimulation::getCollisionDepth( const VFXCollisionDef& collision ) const
    {
        return VFXGPUSimulationInternal::usesRainOcclusionDepth( collision ) ? _frameInput._rainOcclusion : _frameInput._depth;
    }

    void VFXGPUSimulation::prepareFrame( const RHIUploadPhase& phase, const vector<GPUParticleBatch>& listBatch, const vector<GPUVFXMeshEmitter>& listMeshEmitter,
                                         vector_reference<const VFXGPUParticleSortJob> listSortJob, uint32 gpuOrderCount, const VFXSimulationFrameInput& input )
    {
        IRHIDevice& device = phase.getDevice();
        _frameInput        = input;
        _pendingStepCount  = 0;
        _listDispatch.clear();
        _listMeshDispatch.clear();
        _listParamWord.clear();
        _listBatchDrawSource.assign( listBatch.size(), nullptr );
        _listSortDispatch.clear();
        _listBatchState.assign( listBatch.size(), nullptr );
        _listBatchSorted.assign( listBatch.size(), SW_FALSE );
        _readSlotCount = 0;
        for ( [[maybe_unused]] auto& [runID, pState] : _mapState )
        {
            pState->_bSeen      = SW_FALSE;
            pState->_bSimulated = SW_FALSE;
            pState->_frameSlot  = constant::invalid_index::kUint32;
        }

        bool bAnyGPUBatch = listMeshEmitter.empty() == false;
        for ( const GPUParticleBatch& batch : listBatch )
        {
            bAnyGPUBatch = bAnyGPUBatch || batch.findGPURequest() != nullptr;
        }
        // 대신 CPU 로 그리지 않는다 — 시뮬레이션 대상은 데이터와 빌드가 정했고, 바꿔 그리면 CPU 와 GPU 를 비교하는 화면이 거짓이 된다.
        if ( bAnyGPUBatch && input._bSimulationPipelineReady == false )
            SW_LOG_ERROR_ONCE_ID( "VFXGPUSimulation.VFXSimulationComputePSO", "The VFX simulation compute PSO is missing - GPU-simulated emitters are not drawn" );

        assignParticleLights( listBatch, listMeshEmitter );

        if ( input._bSimulationPipelineReady )
        {
            SW_PROFILE_SCOPE( "RT.VFX.SimulationPrepare" );
            prepareParticleEmitters( device, listBatch );
            prepareMeshEmitters( device, listBatch, listMeshEmitter );
            prepareParticleSortJobs( device, listBatch, listSortJob, gpuOrderCount );
        }

        releaseStaleEmitters( device );

        uploadParamBuffer( phase, listBatch );
    }

    void VFXGPUSimulation::assignParticleLights( const vector<GPUParticleBatch>& listBatch, const vector<GPUVFXMeshEmitter>& listMeshEmitter )
    {
        // 파티클 라이트 — 라이트 버퍼가 GPU 구간을 받은 프레임에만 쓴다. 범위는 렌더러가 구간 크기를 정할 때와 같은 함수로 얻는다(어긋나면 쓰지 않는다).
        _listLightRange.clear();
        const bool bLightsReady = _frameInput._lightSlotCount > 0 && _frameInput._lightUAV != kInvalidDescriptorIndex && _frameInput._lightBuffer != nullptr;
        if ( bLightsReady )
        {
            const VFXGPULightAssignment assignment = assignLightRanges( listBatch, listMeshEmitter, _listLightRange );
            if ( assignment._slotCount != _frameInput._lightSlotCount )
            {
                SW_LOG_ERROR_ID( "VFXGPUSimulation.VFXParticleLightSlots", "VFX particle light slots (%#) differ from the light buffer's GPU section (%#) - particle lights are not drawn", assignment._slotCount,
                                 _frameInput._lightSlotCount );
                _listLightRange.clear();
            }
            else if ( assignment._overflowEmitterCount > 0 )
            {
                SW_LOG_ERROR_ONCE_ID( "VFXGPUSimulation.VFXEmittersAskedMore", "%# VFX emitters asked for more particle light slots than the GPU section holds (%#) - they have no lights", assignment._overflowEmitterCount,
                                      GPULightBuffer::kMaxGPULight );
            }
        }
    }

    void VFXGPUSimulation::prepareParticleEmitters( IRHIDevice& device, const vector<GPUParticleBatch>& listBatch )
    {
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( listBatch.size() ); ++batchIndex )
        {
            const GPUParticleBatch&     batch    = listBatch[batchIndex];
            const VFXGPUEmitterRequest* pRequest = batch.findGPURequest();
            if ( pRequest == nullptr || pRequest->_pDef == nullptr )
                continue;
            EmitterState* pState = prepareEmitterState( device, *pRequest );
            if ( pState == nullptr )
                continue;
            const VFXGPULightRange lightRange = batchIndex < _listLightRange.size() ? _listLightRange[batchIndex] : VFXGPULightRange{};
            appendSimulation( *pState, *pRequest, batch._world, batch._bRibbon == SW_TRUE, lightRange );
            _listBatchDrawSource[batchIndex] = &pState->_drawSource;
            _listBatchState[batchIndex]      = pState;
        }
    }

    void VFXGPUSimulation::prepareParticleSortJobs( IRHIDevice& device, const vector<GPUParticleBatch>& listBatch, vector_reference<const VFXGPUParticleSortJob> listSortJob,
                                                    uint32 gpuOrderCount )
    {
        using Internal = VFXGPUSimulationInternal;
        if ( listSortJob.empty() )
            return;
        // 정렬 PSO 가 없으면 순서 없이 그린다(옛 순서 칸을 읽지 않게 배치를 정렬 안 됨으로 둔다) — 시뮬레이션 PSO 와 같은 규칙으로 한 번 알린다.
        if ( _frameInput._bSortPipelineReady == false )
        {
            SW_LOG_ERROR_ONCE_ID( "VFXGPUSimulation.VFXParticleSortPSO", "The VFX particle sort compute PSO is missing - sorted GPU emitters draw unsorted" );
            return;
        }
        if ( _orderBuffer.ensureCapacity( &device, static_cast<uint32>( sizeof( uint32 ) ), MathUtil::max( 1u, gpuOrderCount ), kRHIStructuredReadWriteUsage, true, true, nullptr ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "VFXGPUSimulation.FailedCreateOrderBuffer", "Failed to create the GPU particle order buffer (%# entries) - sorted GPU emitters draw unsorted", gpuOrderCount );
            return;
        }
        // 배치마다 일이 하나라도 빠지면(상태를 만들지 못했다) 그 배치는 순서 없이 그린다 — 일부 뷰만 옛 칸을 읽지 않게.
        _listBatchMissing.assign( _listBatchState.size(), SW_FALSE );
        for ( const VFXGPUParticleSortJob& job : listSortJob )
        {
            EmitterState* pState = job._batchIndex < _listBatchState.size() ? _listBatchState[job._batchIndex] : nullptr;
            if ( pState == nullptr )
            {
                if ( job._batchIndex < _listBatchMissing.size() )
                    _listBatchMissing[job._batchIndex] = SW_TRUE;
                continue;
            }
            const uint32 paramRow = static_cast<uint32>( _listParamWord.size() / Internal::kWordsPerRow );
            const bool   bUseAxis = GPUTransparentSorter::usesAxis( job._axis ); // 깊이 식은 셰이더가 메시 투명 후보와 같게 적는다
            Internal::appendRow( _listParamWord, job._orderFirst, static_cast<uint32>( job._sortMode ), 0u, 0u );
            const size_t columnFirst = _listParamWord.size();
            _listParamWord.resize( columnFirst + kWorldColumnWordCount );
            writeWorldColumns( listBatch[job._batchIndex]._world, _listParamWord.data() + columnFirst );
            Internal::appendRow( _listParamWord, BitUtil::floatToBits( job._eye._x ), BitUtil::floatToBits( job._eye._y ), BitUtil::floatToBits( job._eye._z ), bUseAxis ? 1u : 0u );
            Internal::appendFloatRow( _listParamWord, job._axis._x, job._axis._y, job._axis._z, 0.0f );
            assignReadSlot( *pState );
            SortDispatch& dispatch            = _listSortDispatch.emplace_back();
            dispatch._pState                  = pState;
            dispatch._paramRow                = paramRow;
            _listBatchSorted[job._batchIndex] = SW_TRUE;
        }
        for ( size_t batchIndex = 0; batchIndex < _listBatchMissing.size(); ++batchIndex )
        {
            if ( _listBatchMissing[batchIndex] != SW_FALSE )
                _listBatchSorted[batchIndex] = SW_FALSE;
        }
    }

    void VFXGPUSimulation::prepareMeshEmitters( IRHIDevice& device, const vector<GPUParticleBatch>& listBatch, const vector<GPUVFXMeshEmitter>& listMeshEmitter )
    {
        // 메시 방출기 — 인스턴스 버퍼 UAV 와 쓰기 PSO 가 있어야 그린다(없으면 한 번 알리고 그리지 않는다).
        const bool bMeshReady = _frameInput._bMeshPipelineReady && _frameInput._instanceUAV != kInvalidDescriptorIndex && _frameInput._instanceBuffer != nullptr;
        if ( listMeshEmitter.empty() == false && bMeshReady == false )
            SW_LOG_ERROR_ONCE_ID( "VFXGPUSimulation.GPUMeshParticlesNeed", "GPU mesh particles need the VFX mesh instance PSO and a GPUScene instance UAV - GPU mesh emitters are not drawn" );
        for ( size_t meshIndex = 0; meshIndex < listMeshEmitter.size(); ++meshIndex )
        {
            const GPUVFXMeshEmitter& emitter       = listMeshEmitter[meshIndex];
            const bool               bEmitterReady = emitter._request._pDef != nullptr && emitter._pListInstanceSlot != nullptr;
            if ( bMeshReady == false || bEmitterReady == false )
                continue;
            EmitterState* pState = prepareEmitterState( device, emitter._request );
            if ( pState == nullptr )
                continue;
            const size_t           rangeIndex = listBatch.size() + meshIndex;
            const VFXGPULightRange lightRange = rangeIndex < _listLightRange.size() ? _listLightRange[rangeIndex] : VFXGPULightRange{};
            appendSimulation( *pState, emitter._request, emitter._world, false, lightRange );
            appendMeshInstance( *pState, emitter );
            assignReadSlot( *pState );
        }
    }

    void VFXGPUSimulation::releaseStaleEmitters( IRHIDevice& device )
    {
        // 재생 토큰을 이 상태만 들고 있으면(다시 재생 · 컴포넌트 제거) 놓는다. 한 프레임 숨은 재생(비활성 컴포넌트)은 토큰이 살아 있어 상태를 이어 쓴다.
        for ( auto it = _mapState.begin(); it != _mapState.end(); )
        {
            EmitterState& state     = *it->second;
            const bool    bRunEnded = state._pRunToken.use_count() <= 1;
            if ( state._bSeen != 0 || bRunEnded == false )
            {
                ++it;
                continue;
            }
            state.releaseBuffers( &device );
            it = _mapState.erase( it ); // 마지막 원소가 이 자리로 온다 — 같은 자리를 다시 본다
        }
    }

    void VFXGPUSimulation::uploadParamBuffer( const RHIUploadPhase& phase, const vector<GPUParticleBatch>& listBatch )
    {
        IRHIDevice& device          = phase.getDevice();
        using Internal              = VFXGPUSimulationInternal;
        const bool bNothingToUpload = _listDispatch.empty() && _listMeshDispatch.empty() && _listSortDispatch.empty();
        if ( bNothingToUpload )
            return;
        const uint32 rowCount = static_cast<uint32>( _listParamWord.size() / Internal::kWordsPerRow );
        if ( _paramBuffer.ensureCapacity( &device, static_cast<uint32>( sizeof( uint32 ) ) * Internal::kWordsPerRow, rowCount,
                                          kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            SW_LOG_ERROR_ID( "VFXGPUSimulation.FailedCreateVFXSimulation", "Failed to create the VFX simulation parameter buffer (%# rows) - GPU-simulated emitters are not drawn", rowCount );
            discardFrameDispatches( listBatch.size() );
            return;
        }
        // 프레임마다 통째로 올린다. 못 올렸으면 이번 프레임은 디스패치하지 않는다(낡은 인자로 돌리지 않는다).
        if ( _paramBuffer.upload( phase, _listParamWord.data(), static_cast<uint32>( _listParamWord.size() * sizeof( uint32 ) ) ) != RHISubmitResult::Accepted )
            discardFrameDispatches( listBatch.size() );
    }

    void VFXGPUSimulation::discardFrameDispatches( size_t batchCount )
    {
        _listDispatch.clear();
        _listMeshDispatch.clear();
        _listSortDispatch.clear();
        _listBatchDrawSource.assign( batchCount, nullptr );
        _listBatchSorted.assign( batchCount, SW_FALSE );
    }

    VFXGPUSimulation::EmitterState* VFXGPUSimulation::prepareEmitterState( IRHIDevice& device, const VFXGPUEmitterRequest& request )
    {
        using Internal = VFXGPUSimulationInternal;
        // 열쇠는 재생 토큰의 주소다. 상태가 토큰을 들어(`EmitterState::_pRunToken`) 상태가 사는 동안 그 주소가 다른 재생에 다시 쓰이지 않는다.
        const uint64                                              runKey = reinterpret_cast<uint64>( request._pRunToken.get() );
        unordered_map<uint64, unique_ptr<EmitterState>>::iterator found  = _mapState.find( runKey );
        if ( found == _mapState.end() )
        {
            found                     = _mapState.emplace( runKey, sw::make_unique<EmitterState>( request._pDef, request._spawnScale ) ).first;
            found->second->_pRunToken = request._pRunToken;
        }
        EmitterState& state = *found->second;
        state._bSeen        = SW_TRUE;

        const VFXEmitterDef&     def = state._clock.getDef();
        constexpr RHIBufferUsage kArgsUsage =
            RHIBufferUsage::UnorderedAccess | RHIBufferUsage::IndirectArgs | RHIBufferUsage::Raw | RHIBufferUsage::ShaderResource;
        // 고정 단어 뒤에 빈 인스턴스 칸 스택 · 살아 있는 칸 목록(풀 크기씩 — 셰이더가 재생 시작에 채운다), 다중 그룹 경로는 그 뒤에 그룹마다 한 칸(생존 수 · 시작 위치)이 더 든다.
        const uint32 gridWordCount = def._boids.isEnabled() ? SW_VFX_BOIDS_GRID_WORD_COUNT( def._maxParticles ) : 0u;
        const uint32 argsWordCount =
            SW_VFX_ARGS_WORD_GROUP_FIRST( def._maxParticles ) + ( VFXGPUSimulationInternal::usesMultiGroup( def ) ? getGroupCount( def ) : 0u ) + gridWordCount;
        // 시작 내용은 버퍼를 새로 만들 때만 쓰인다(`ensureCapacity` 가 충분하면 그대로 둔다) — 방출기마다 프레임마다 풀 크기의 벡터를 할당하지 않는다.
        const bool     bArgsExists = state._argsBuffer.hasCapacity( static_cast<uint32>( sizeof( uint32 ) ), argsWordCount, true, true );
        vector<uint32> listInitialArgs( bArgsExists ? 0u : argsWordCount, 0u );
        if ( bArgsExists == false )
            listInitialArgs[0] = SW_VFX_PARTICLE_VERTEX_COUNT;
        const uint32 stateCount = def._maxParticles * Internal::kStateHalfCount;
        // ensureCapacity 가 true 면 요청한 뷰(SRV · UAV)가 모두 있다.
        const bool bStateReady    = state._stateBuffer.ensureCapacity( &device, Internal::kStateStride, stateCount, kRHIStructuredReadWriteUsage, false, true, nullptr );
        const bool bParticleReady = state._particleBuffer.ensureCapacity( &device, static_cast<uint32>( sizeof( GPUParticle ) ), def._maxParticles, kRHIStructuredReadWriteUsage, true, true, nullptr );
        // 인자 버퍼는 메시 인스턴스 쓰기가 살아 있는 수를 읽으므로 SRV 도 둔다.
        const bool bArgsReady    = state._argsBuffer.ensureCapacity( &device, static_cast<uint32>( sizeof( uint32 ) ), argsWordCount, kArgsUsage, true, true, listInitialArgs.data() );
        const bool bBuffersReady = bStateReady && bParticleReady && bArgsReady;
        if ( bBuffersReady == false )
        {
            SW_LOG_ERROR_ID( "VFXGPUSimulation.FailedCreateGPUBuffers", "Failed to create the GPU buffers of VFX emitter '%#' (%# particles) - it is not drawn", def._name, def._maxParticles );
            return nullptr;
        }
        state._drawSource._particleSRV   = state._particleBuffer._srv;
        state._drawSource._particleCount = state._particleBuffer._capacityElements;
        state._drawSource._argsBuffer    = state._argsBuffer._buffer;
        return &state;
    }

    void VFXGPUSimulation::appendSimulation( EmitterState& state, const VFXGPUEmitterRequest& request, const float4x4& world, bool bRibbon, const VFXGPULightRange& lightRange )
    {
        using Internal         = VFXGPUSimulationInternal;
        const uint32 paramRow  = static_cast<uint32>( _listParamWord.size() / Internal::kWordsPerRow );
        const uint32 stepCount = appendParams( state, request, world, bRibbon, lightRange );
        // 밀린 단계가 없고 이미 한 번 돌았으면 렌더 입력과 인자가 그대로다 — 디스패치하지 않는다(매개변수 구간은 버린다).
        // 파티클 라이트가 있으면 그래도 돈다: 라이트는 월드 좌표로 쓰이고 구간의 위치(CPU 라이트 수)도 프레임마다 바뀌어 매 프레임 다시 써야 한다.
        const bool bLights   = lightRange._count > 0;
        const bool bUpToDate = stepCount == 0 && state._bNeedsReset == false;
        if ( bUpToDate && bLights == false )
        {
            _listParamWord.resize( static_cast<size_t>( paramRow ) * Internal::kWordsPerRow );
            return;
        }
        // 표 칸은 디스패치 번호다(`registerFrameResources` — 시뮬레이션하는 방출기의 이름 `ParticleState` · `Particles` · `ParticleArgs`).
        state._frameSlot    = static_cast<uint32>( _listDispatch.size() );
        state._bSimulated   = SW_TRUE;
        Dispatch& dispatch  = _listDispatch.emplace_back();
        dispatch._pState    = &state;
        dispatch._paramRow  = paramRow;
        dispatch._bLights   = bLights;
        dispatch._bReset    = state._bNeedsReset;
        dispatch._stepCount = stepCount;
        state._bNeedsReset  = SW_FALSE;
    }

    uint32 VFXGPUSimulation::appendParams( EmitterState& state, const VFXGPUEmitterRequest& request, const float4x4& world, bool bRibbon, const VFXGPULightRange& lightRange )
    {
        using Internal                       = VFXGPUSimulationInternal;
        const VFXEmitterDef&        def      = state._clock.getDef();
        const VFXDepthHistoryInput& depth    = getCollisionDepth( def._collision );
        const size_t                first    = _listParamWord.size();
        const float32               stepTime = constant::time::kDefaultFixedStepSeconds;
        // 수명 창보다 오래 밀린 단계(오래 숨었다 다시 실린 재생)는 일정만 옮긴다 — 그 입자는 이미 죽었다. 처음부터 디스패치당 상한씩 빨리감지 않는다.
        // 단계 수가 줄었으면 되감기다 — 상태를 지우고 그 단계까지 다시 돈다.
        const bool bRewound = request._stepCount < state._doneStepCount;
        if ( bRewound )
        {
            state._clock.restart();
            state._doneStepCount = 0;
            state._bNeedsReset   = SW_TRUE;
        }
        state._doneStepCount += state._clock.skipExpiredSteps( state._doneStepCount, request._stepCount, stepTime );
        const uint64 behind = request._stepCount > state._doneStepCount ? request._stepCount - state._doneStepCount : 0u;
        // shortcut: 되감은 프레임은 수명 창을 한 번에 돈다(상한을 두면 다음 프레임이 다시 지워 영영 닿지 못한다). 수명이 긴 GPU 효과가 되감기에서 무거우면 상태 스냅숏을 둔다.
        const uint32 steps          = bRewound || behind < SW_VFX_MAX_STEPS_PER_DISPATCH ? static_cast<uint32>( behind ) : SW_VFX_MAX_STEPS_PER_DISPATCH;
        const uint64 baseSeed       = RandomMix::mix64( request._seed );
        const uint32 collisionFlags = Internal::computeCollisionFlags( def._collision );
        const bool   bDepthReady    = collisionFlags != 0u && depth._texture != nullptr && depth._uav != kInvalidDescriptorIndex;
        const uint32 flags          = ( state._bNeedsReset ? SW_VFX_FLAG_RESET : 0u ) | ( bRibbon ? SW_VFX_FLAG_RIBBON : 0u ) | collisionFlags |
                                      ( bDepthReady ? SW_VFX_FLAG_DEPTH_READY : 0u );
        // `bindComputeRWTexture` 가 돌려주는 값과 같은 규칙이다 — 번호를 매개변수 버퍼에 먼저 적어야 해 거는 호출보다 앞서 정한다. 네이티브 bindless 는 RW 배열 번호, 에뮬은 칸의 서수다.
        const uint32 historyIndex = _frameInput._bNativeBindless ? static_cast<uint32>( depth._uav ) : static_cast<uint32>( VFXSimulationShader::kSceneDepthSlot );

        // 머리 행(0 ~ 첫 단계 앞)은 셰이더가 읽는 행 번호로 쓴다. 비워 둔 커브 행 셋은 키를 붙인 뒤 채운다.
        _listParamWord.resize( first + static_cast<size_t>( SW_VFX_PARAM_ROW_FIRST_STEP ) * Internal::kWordsPerRow, 0u );
        Internal::setRow( _listParamWord, first, SW_VFX_PARAM_ROW_HEADER, def._maxParticles, steps, flags, SW_VFX_PARTICLE_VERTEX_COUNT );
        Internal::setRow( _listParamWord, first, SW_VFX_PARAM_ROW_SEED, Internal::lowWord( baseSeed ), Internal::highWord( baseSeed ), Internal::lowWord( RandomMix::kGoldenRatio64 ),
                          Internal::highWord( RandomMix::kGoldenRatio64 ) );
        Internal::setRow( _listParamWord, first, SW_VFX_PARAM_ROW_MIXER, Internal::lowWord( RandomMix::kSplitMixMultiplier0 ), Internal::highWord( RandomMix::kSplitMixMultiplier0 ),
                          Internal::lowWord( RandomMix::kSplitMixMultiplier1 ), Internal::highWord( RandomMix::kSplitMixMultiplier1 ) );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_VELOCITY_MIN, def._velocityMin._x, def._velocityMin._y, def._velocityMin._z, def._lifetimeMin.toSecondsFloat32() );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_VELOCITY_MAX, def._velocityMax._x, def._velocityMax._y, def._velocityMax._z, def._lifetimeMax.toSecondsFloat32() );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_GRAVITY, def._gravity._x, def._gravity._y, def._gravity._z, stepTime );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_COLLISION, def._collision._restitution, def._collision._friction, VFXCollisionDef::kSurfaceSkin,
                               Internal::usesRainOcclusionDepth( def._collision ) ? Internal::kRainOcclusionThickness : def._collision._depthThickness );
        Internal::setRow( _listParamWord, first, SW_VFX_PARAM_ROW_DEPTH_INFO, depth._width, depth._height, historyIndex, 0u );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_DEPTH_EYE, depth._eye._x, depth._eye._y, depth._eye._z, 0.0f );
        Internal::setMatrixRows( _listParamWord, first, SW_VFX_PARAM_ROW_WORLD, world );
        Internal::setMatrixRows( _listParamWord, first, SW_VFX_PARAM_ROW_INVERSE_WORLD, world.inverse() );
        // 깊이 행렬은 충돌이 깊이를 읽을 때만 셰이더가 읽는다(SW_VFX_FLAG_DEPTH_READY — vfx_simulate.hlsl bCollideDepth). 그 밖에는 0 으로 두어 방출기마다의 4x4 역행렬을 프레임마다 풀지 않는다.
        if ( bDepthReady )
        {
            Internal::setMatrixRows( _listParamWord, first, SW_VFX_PARAM_ROW_DEPTH_VIEW_PROJ, depth._viewProj );
            Internal::setMatrixRows( _listParamWord, first, SW_VFX_PARAM_ROW_DEPTH_INVERSE_VIEW_PROJ, depth._viewProj.inverse() );
        }
        // 파티클 라이트 — 구간의 첫 라이트 번호(절대) · 슬롯 수 · 반경(방출기 배율을 곱한 월드 반경) · 세기. 슬롯 수 0 이면 셰이더가 쓰지 않는다(행은 0 으로 남는다).
        if ( lightRange._count > 0 )
        {
            const VFXLightDef& light = def._light;
            Internal::setRow( _listParamWord, first, SW_VFX_PARAM_ROW_LIGHT, _frameInput._lightBase + lightRange._first, lightRange._count,
                              BitUtil::floatToBits( light._radius * world.getMaximumAxisLength() ), BitUtil::floatToBits( light._intensity ) );
        }
        // 사용자 값 — 렌더 출력에 곱한다(`VFXCPUSimulation::writeParticles` 와 같은 식).
        const VFXEmitterUserValues& userValues = request._userValues;
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_USER_TINT, userValues._tint._x, userValues._tint._y, userValues._tint._z, userValues._tint._w );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_USER_SIZE, userValues._sizeScale, 0.0f, 0.0f, 0.0f );
        const VFXSpawnShapeDef& shape = def._shape;
        Internal::setRow( _listParamWord, first, SW_VFX_PARAM_ROW_SPAWN_SHAPE, BitUtil::floatToBits( shape._halfExtents._x ), BitUtil::floatToBits( shape._halfExtents._y ),
                          BitUtil::floatToBits( shape._halfExtents._z ), static_cast<uint32>( shape._type ) );
        // 새 입자를 시뮬레이션 공간으로(`VFXCPUSimulation::spawnParticles` 와 같은 식).
        Internal::setMatrixRows( _listParamWord, first, SW_VFX_PARAM_ROW_EMITTER_TO_SIMULATION, request._emitterToSimulation );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_SPAWN_RADIUS, shape._radius, shape._radiusThickness, shape._coneAngle, shape._outwardSpeed );
        const VFXRotationDef& rotation = def._rotation;
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_ROTATION, rotation._angleMin, rotation._angleMax, rotation._angularVelocityMin, rotation._angularVelocityMax );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_FORCE, def._force._drag, def._force._turbulenceStrength, def._force._turbulenceFrequency, 0.0f );
        // 바람 · 힘장 — `VFXCPUSimulation::applyForceEnvironment` 와 같은 입력. 배율 0 인 방출기는 개수 · 응답이 0 이라 셰이더가 건너뛴다.
        const VFXForceEnvironment& environment = request._environment;
        const uint32               fieldCount  = def._force.computeFieldCount( MathUtil::min( static_cast<uint32>( environment._listField.size() ), SW_VFX_MAX_FORCE_FIELD ) );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_WIND, environment._windVelocity._x, environment._windVelocity._y, environment._windVelocity._z,
                               def._force._windResponse );
        Internal::setRow( _listParamWord, first, SW_VFX_PARAM_ROW_FIELD_INFO, fieldCount, BitUtil::floatToBits( def._force._fieldScale ), 0u, 0u );
        for ( uint32 fieldIndex = 0; fieldIndex < fieldCount; ++fieldIndex )
        {
            const shadermath::VFXForceField& field = environment._listField[fieldIndex];
            const uint32                     row   = SW_VFX_PARAM_ROW_FIELD_FIRST + fieldIndex * SW_VFX_FIELD_ROWS;
            Internal::setRow( _listParamWord, first, row, BitUtil::floatToBits( field._center._x ), BitUtil::floatToBits( field._center._y ),
                              BitUtil::floatToBits( field._center._z ), field._direction );
            Internal::setRow( _listParamWord, first, row + 1u, BitUtil::floatToBits( field._halfExtents._x ), BitUtil::floatToBits( field._halfExtents._y ),
                              BitUtil::floatToBits( field._halfExtents._z ), field._shape );
            Internal::setFloatRow( _listParamWord, first, row + 2u, field._axis._x, field._axis._y, field._axis._z, field._drag );
            Internal::setFloatRow( _listParamWord, first, row + 3u, field._strength._x, field._strength._y, field._strength._z, field._gravityScale );
            Internal::setFloatRow( _listParamWord, first, row + 4u, field._flow._x, field._flow._y, field._flow._z, 0.0f );
        }
        const VFXBoidsDef& boids = def._boids; // 꺼져 있으면 이웃 반지름 0 — 셰이더가 건너뛴다
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_BOIDS, boids._neighborRadius, boids._separationRadius, boids._separationWeight, boids._alignmentWeight );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_BOIDS + 1u, boids._cohesionWeight, boids._maxSpeed, boids._avoidRadius, boids._avoidWeight );
        Internal::setFloatRow( _listParamWord, first, SW_VFX_PARAM_ROW_BOIDS + 2u, boids._avoidCenter._x, boids._avoidCenter._y, boids._avoidCenter._z, 0.0f );
        static_assert( static_cast<uint32>( VFXSpawnShape::Box ) == SW_VFX_SPAWN_SHAPE_BOX && static_cast<uint32>( VFXSpawnShape::Sphere ) == SW_VFX_SPAWN_SHAPE_SPHERE &&
                           static_cast<uint32>( VFXSpawnShape::Cone ) == SW_VFX_SPAWN_SHAPE_CONE && static_cast<uint32>( VFXSpawnShape::Circle ) == SW_VFX_SPAWN_SHAPE_CIRCLE,
                       "VFXSpawnShape values must match SW_VFX_SPAWN_SHAPE_* in vfx_simulate.hlsli" );

        // 일정 — 게임 스레드와 같은 시계를 같은 단계 수만큼 돌린다.
        for ( uint32 stepIndex = 0; stepIndex < steps; ++stepIndex )
        {
            const VFXSpawnStep spawn = state._clock.spawnStep( stepTime );
            Internal::appendRow( _listParamWord, spawn._count, Internal::lowWord( spawn._firstParticleIndex ), Internal::highWord( spawn._firstParticleIndex ), 0u );
        }
        state._doneStepCount += steps;
        _pendingStepCount = MathUtil::max( _pendingStepCount, behind - steps );

        const uint32 sizeRow  = Internal::appendCurve( _listParamWord, first, def._sizeOverLife );
        const uint32 redRow   = Internal::appendCurve( _listParamWord, first, def._colorOverLife._red );
        const uint32 greenRow = Internal::appendCurve( _listParamWord, first, def._colorOverLife._green );
        const uint32 blueRow  = Internal::appendCurve( _listParamWord, first, def._colorOverLife._blue );
        const uint32 alphaRow = Internal::appendCurve( _listParamWord, first, def._colorOverLife._alpha );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_SIZE_RED, 0, sizeRow );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_SIZE_RED, 1, static_cast<uint32>( def._sizeOverLife._listKey.size() ) );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_SIZE_RED, 2, redRow );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_SIZE_RED, 3, static_cast<uint32>( def._colorOverLife._red._listKey.size() ) );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_GREEN_BLUE, 0, greenRow );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_GREEN_BLUE, 1, static_cast<uint32>( def._colorOverLife._green._listKey.size() ) );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_GREEN_BLUE, 2, blueRow );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_GREEN_BLUE, 3, static_cast<uint32>( def._colorOverLife._blue._listKey.size() ) );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_ALPHA, 0, alphaRow );
        Internal::setWord( _listParamWord, first, SW_VFX_PARAM_ROW_CURVE_ALPHA, 1, static_cast<uint32>( def._colorOverLife._alpha._listKey.size() ) );
        return steps;
    }

    void VFXGPUSimulation::appendMeshInstance( const EmitterState& state, const GPUVFXMeshEmitter& emitter )
    {
        using Internal                 = VFXGPUSimulationInternal;
        const uint32          poolSize = state._clock.getDef()._maxParticles;
        const vector<uint32>& listSlot = *emitter._pListInstanceSlot;
        const uint32          paramRow = static_cast<uint32>( _listParamWord.size() / Internal::kWordsPerRow );
        const size_t          first    = _listParamWord.size();
        _listParamWord.resize( first + static_cast<size_t>( SW_VFX_MESH_ROW_FIRST_SLOT ) * Internal::kWordsPerRow, 0u );
        Internal::setRow( _listParamWord, first, SW_VFX_MESH_ROW_HEADER, poolSize, 0u, BitUtil::floatToBits( emitter._meshRadius ), BitUtil::floatToBits( emitter._sizeScale ) );
        Internal::setMatrixRows( _listParamWord, first, SW_VFX_MESH_ROW_WORLD, emitter._world );
        // 입자 인스턴스 칸(0 ~ 풀 - 1, 입자가 수명 내내 쥔다, vfx_simulate.hlsl 의 빈 칸 스택)마다 GPUScene 칸이 있고 행 하나에 넷. 배치 항목 수는 풀 크기와 같다(`VFXComponent::rebuildMeshEmitters`). 모자란 칸은 쓰지 않는다.
        const uint32 slotRowCount = MathUtil::divideAndRoundUp<uint32>( poolSize, Internal::kWordsPerRow );
        for ( uint32 slotRow = 0; slotRow < slotRowCount; ++slotRow )
        {
            uint32 arrSlot[Internal::kWordsPerRow]{ SW_VFX_INVALID_SLOT, SW_VFX_INVALID_SLOT, SW_VFX_INVALID_SLOT, SW_VFX_INVALID_SLOT };
            for ( uint32 wordIndex = 0; wordIndex < Internal::kWordsPerRow; ++wordIndex )
            {
                const uint32 poolIndex = slotRow * Internal::kWordsPerRow + wordIndex;
                if ( poolIndex < listSlot.size() )
                    arrSlot[wordIndex] = listSlot[poolIndex];
            }
            Internal::appendRow( _listParamWord, arrSlot[0], arrSlot[1], arrSlot[2], arrSlot[3] );
        }
        MeshDispatch& dispatch = _listMeshDispatch.emplace_back();
        dispatch._pState       = &state;
        dispatch._paramRow     = paramRow;
        dispatch._groupCount   = MathUtil::divideAndRoundUp<uint32>( poolSize, SW_VFX_MESH_INSTANCE_THREAD_COUNT );
        for ( const uint32 slot : listSlot )
        {
            if ( slot == SW_VFX_INVALID_SLOT )
                continue;
            dispatch._firstInstanceSlot = slot;
            break;
        }
    }

    void VFXGPUSimulation::collectMeshProbeSources( vector<MeshProbeSource>& outListSource ) const
    {
        outListSource.clear();
        for ( const MeshDispatch& dispatch : _listMeshDispatch )
        {
            if ( dispatch._firstInstanceSlot != SW_VFX_INVALID_SLOT )
                outListSource.push_back( MeshProbeSource{ dispatch._pState->_argsBuffer._buffer, dispatch._firstInstanceSlot } );
        }
    }

    uint32 VFXGPUSimulation::getGroupCount( const VFXEmitterDef& def )
    {
        return MathUtil::divideAndRoundUp<uint32>( def._maxParticles, SW_VFX_SIMULATE_THREAD_COUNT );
    }

    void VFXGPUSimulation::assignReadSlot( EmitterState& state )
    {
        // 시뮬레이션한 방출기는 디스패치 칸을 그대로 읽는다. 한 방출기를 여러 정렬 일(뷰마다)과 메시 쓰기가 읽어도 칸은 하나다.
        if ( state._frameSlot != constant::invalid_index::kUint32 )
            return;
        state._frameSlot = _readSlotCount;
        ++_readSlotCount;
    }

    RenderGraphBufferUAV VFXGPUSimulation::getLightBufferUAV()
    {
        return VFXFrameResource::lightBuffer();
    }

    RenderGraphBufferUAV VFXGPUSimulation::getInstanceBufferUAV()
    {
        return VFXFrameResource::instanceBuffer();
    }

    bool VFXGPUSimulation::writesParticleLights() const
    {
        const bool bLightBufferReady = _frameInput._lightUAV != kInvalidDescriptorIndex && _frameInput._lightBuffer != nullptr;
        bool       bAnyLights        = false;
        for ( const Dispatch& dispatch : _listDispatch )
        {
            bAnyLights = bAnyLights || dispatch._bLights;
        }
        return bLightBufferReady && bAnyLights;
    }

    void VFXGPUSimulation::registerFrameResources( RenderGraphImportedResourceTable& table ) const
    {
        // 등록 접근은 프레임 시작이자 끝의 상태다(그래프가 끝에 되돌린다): 상태는 다음 디스패치만 읽어 UAV, 렌더 입력은 투명 패스의 정점 셰이더(t11)가 읽어 셰이더 읽기,
        // 인자는 투명 패스의 간접 그리기 상태다(메시 되읽기 `VFXGPUMeshReadback` 도 그 상태로 되돌린다). 칸은 `appendSimulation` · `assignReadSlot` 이 정했다.
        for ( const Dispatch& dispatch : _listDispatch )
        {
            const EmitterState& state = *dispatch._pState;
            table.registerBuffer( VFXFrameResource::state(), state._frameSlot, state._stateBuffer, RenderGraphAccess::UnorderedAccess );
            table.registerBuffer( VFXFrameResource::particles(), state._frameSlot, state._particleBuffer, RenderGraphAccess::ShaderRead );
            table.registerBuffer( VFXFrameResource::args(), state._frameSlot, state._argsBuffer, RenderGraphAccess::IndirectArgs );
        }
        // 시뮬레이션하지 않고 읽기만 하는 방출기(밀린 단계가 없는 프레임의 정렬 · 메시 쓰기) — 한 방출기를 여러 정렬 일이 읽어도 한 번만 등록한다.
        const auto registerReads = [&table]( const EmitterState& state )
        {
            if ( state._bSimulated != SW_FALSE || table.findBuffer( VFXFrameResource::idleParticles(), state._frameSlot ) != nullptr )
                return;
            table.registerBuffer( VFXFrameResource::idleParticles(), state._frameSlot, state._particleBuffer, RenderGraphAccess::ShaderRead );
            table.registerBuffer( VFXFrameResource::idleArgs(), state._frameSlot, state._argsBuffer, RenderGraphAccess::IndirectArgs );
        };
        for ( const SortDispatch& dispatch : _listSortDispatch )
        {
            registerReads( *dispatch._pState );
        }
        for ( const MeshDispatch& dispatch : _listMeshDispatch )
        {
            registerReads( *dispatch._pState );
        }
        if ( _listSortDispatch.empty() == false )
            table.registerBuffer( VFXFrameResource::order(), 0, _orderBuffer, RenderGraphAccess::ShaderRead );
    }

    bool VFXGPUSimulation::hasDeclaredReads( const RenderGraphPassContext& context, const EmitterState& state )
    {
        const bool          bSimulated = state._bSimulated != SW_FALSE;
        const hashed_string particles  = bSimulated ? VFXFrameResource::particles() : VFXFrameResource::idleParticles();
        const hashed_string args       = bSimulated ? VFXFrameResource::args() : VFXFrameResource::idleArgs();
        return context.getBuffer( RenderGraphBufferSRV{ particles }, state._frameSlot ) != nullptr && context.getBuffer( RenderGraphBufferSRV{ args }, state._frameSlot ) != nullptr;
    }

    void VFXGPUSimulation::recordEmitterPasses( const RenderGraphPassContext& context, const Dispatch& dispatch ) const
    {
        IRHIPassCommandList& cmd        = *context.getCommandList();
        const EmitterState&  state      = *dispatch._pState;
        const uint32         slot       = state._frameSlot;
        const auto           recordPass = [&]( uint32 pass, uint32 stepIndex, uint32 groupCount )
        {
            const shadermath::VFXSimulateRootConstants root{ dispatch._paramRow, pass | ( stepIndex << SW_VFX_PASS_STEP_SHIFT ) };
            cmd.setComputeRootConstants( sizeof( root ) / sizeof( uint32 ), &root, 0 );
            cmd.dispatchCompute( groupCount, 1, 1 );
        };
        if ( VFXGPUSimulationInternal::usesMultiGroup( state._clock.getDef() ) == false )
        {
            recordPass( SW_VFX_PASS_SINGLE, 0u, 1u );
            return;
        }
        // 다중 그룹: 패스마다 앞 패스가 쓴 상태 · 인자 버퍼를 읽는다 - 패스 사이에 선언한 UAV 핸들의 장벽을 둔다(같은 상태의 연속이라 전이로는 알 수 없다).
        // 한 단계 = 적분 -> 접두사 합 -> 압축.
        const uint32 groupCount = getGroupCount( state._clock.getDef() );
        const auto   barrier    = [&]
        {
            context.uavBarrier( RenderGraphBufferUAV{ VFXFrameResource::state() }, slot );
            context.uavBarrier( RenderGraphBufferUAV{ VFXFrameResource::args() }, slot );
        };
        if ( dispatch._bReset )
        {
            recordPass( SW_VFX_PASS_BEGIN, 0u, 1u );
            barrier();
        }
        for ( uint32 stepIndex = 0; stepIndex < dispatch._stepCount; ++stepIndex )
        {
            if ( state._clock.getDef()._boids.isEnabled() )
            {
                // 격자는 스레드 하나가 칸 · 입자 하나인 패스 셋으로 짓는다(vfx_simulate.hlsl passGridClear · passGridLink · passGridOrder).
                recordPass( SW_VFX_PASS_GRID_CLEAR, stepIndex, SW_VFX_BOIDS_CELL_COUNT / SW_VFX_SIMULATE_THREAD_COUNT );
                barrier();
                recordPass( SW_VFX_PASS_GRID_LINK, stepIndex, groupCount );
                barrier();
                recordPass( SW_VFX_PASS_GRID_ORDER, stepIndex, groupCount );
                barrier();
                recordPass( SW_VFX_PASS_BOIDS, stepIndex, groupCount );
                barrier();
            }
            recordPass( SW_VFX_PASS_INTEGRATE, stepIndex, groupCount );
            barrier();
            recordPass( SW_VFX_PASS_SCAN, stepIndex, 1u );
            barrier();
            recordPass( SW_VFX_PASS_COMPACT, stepIndex, groupCount );
            barrier();
        }
        recordPass( SW_VFX_PASS_OUTPUT, 0u, groupCount );
        context.uavBarrier( RenderGraphBufferUAV{ VFXFrameResource::particles() }, slot );
    }

    void VFXGPUSimulation::recordSimulation( const RenderGraphPassContext& context, const ComputePipeline& pipeline ) const
    {
        const bool bNothingToDispatch = _listDispatch.empty() || pipeline.isValid() == false || _paramBuffer.isValid() == false || context.getCommandList() == nullptr;
        if ( bNothingToDispatch )
            return;
        SW_PROFILE_SCOPE( "RT.VFX.Simulate" );
        IRHIPassCommandList& cmd = *context.getCommandList();
        // 깊이 히스토리 — 지난 프레임 그 뷰가 남긴 깊이를 옮긴 R32 실수 텍스처. RW 텍스처로 읽는다(에뮬 백엔드의 컴퓨트는 샘플 텍스처를 읽지 못한다).
        // 생산자(`FramePassRecorder::recordDepthHistory` — 입력을 채운 판정 `canCopyDepthHistory` 와 같다)가 RW 텍스처 상태로 넘겨 두었다.
        // 비 가림 맵을 읽는 방출기는 그 맵의 사본을 같은 자리에 건다(`getCollisionDepth`).
        // 전이는 그래프 레벨 콜백이 냈다(`registerFrameResources` 가 등록한 칸). 라이트 버퍼는 쓰는 프레임에만 등록했다(`writesParticleLights` — 등록 조건이 곧 실행 조건).
        const bool bLightBufferReady = context.isRegistered( getLightBufferUAV() );
        for ( const Dispatch& dispatch : _listDispatch )
        {
            const EmitterState& state = *dispatch._pState;
            // 선언 · 등록이 없으면 그래프가 전이를 내지 않았다 — 디스패치하지 않는다(오류는 문맥이 남겼다). 파이프라인 XML 의 `VFXSimulation` 이 세 이름을 출력으로 적어야 한다.
            const bool bDeclared = context.getBuffer( RenderGraphBufferUAV{ VFXFrameResource::state() }, state._frameSlot ) != nullptr &&
                                   context.getBuffer( RenderGraphBufferUAV{ VFXFrameResource::particles() }, state._frameSlot ) != nullptr &&
                                   context.getBuffer( RenderGraphBufferUAV{ VFXFrameResource::args() }, state._frameSlot ) != nullptr;
            if ( bDeclared == false )
                continue;
            // 루트 상수 g_VFXParamBase 는 패스마다 `recordEmitterPasses` 가 쓴다.
            ComputeShaderParameters<VFXSimulationShader> parameters;
            parameters.set( VFXSimulationShader::Params, _paramBuffer._srv );
            parameters.set( VFXSimulationShader::State, state._stateBuffer._uav );
            parameters.set( VFXSimulationShader::Particles, state._particleBuffer._uav );
            parameters.set( VFXSimulationShader::Args, state._argsBuffer._uav );
            // 라이트 버퍼 — 라이트를 쓰는 방출기만 건다. 매개변수의 라이트 행이 슬롯 수 0 이면 셰이더는 읽지도 쓰지도 않는다.
            const bool bWritesLights = dispatch._bLights && bLightBufferReady;
            if ( bWritesLights )
                parameters.set( VFXSimulationShader::Lights, _frameInput._lightUAV );
            if ( parameters.apply( cmd, pipeline ) == false )
                return;
            // 깊이는 RW 칸 kSceneDepthSlot 이다. 번호는 기록 전에 매개변수 버퍼에 적었다(`appendParams` 의 historyIndex 가 같은 규약이라 돌려받은 번호는 버린다).
            const VFXDepthHistoryInput& depth = getCollisionDepth( state._clock.getDef()._collision );
            if ( depth._texture != nullptr )
                (void)cmd.bindComputeRWTexture( VFXSimulationShader::kSceneDepthSlot, depth._uav );
            recordEmitterPasses( context, dispatch );
            if ( bWritesLights )
                context.uavBarrier( getLightBufferUAV() ); // 다음 방출기가 같은 버퍼의 다른 슬롯 범위를 쓴다 — 범위가 겹치지 않아도 상태 추적을 맞춘다
        }
    }

    void VFXGPUSimulation::recordSort( const RenderGraphPassContext& context, const ComputePipeline& pipeline ) const
    {
        // 정렬 — 방출기(ViewDepth 는 방출기 × 뷰)마다 워크그룹 하나가 살아 있는 입자를 정렬해 순서 버퍼의 그 구간에 쓴다(vfx_particle_sort.hlsl).
        const bool bSortReady = _listSortDispatch.empty() == false && pipeline.isValid() && _orderBuffer.isValid() && _paramBuffer.isValid() && context.getCommandList() != nullptr;
        if ( bSortReady == false || context.getBuffer( RenderGraphBufferUAV{ VFXFrameResource::order() } ) == nullptr )
            return;
        SW_PROFILE_SCOPE( "RT.VFX.SortParticles" );
        IRHIPassCommandList& cmd = *context.getCommandList();
        for ( const SortDispatch& dispatch : _listSortDispatch )
        {
            const EmitterState& state = *dispatch._pState;
            if ( hasDeclaredReads( context, state ) == false )
                continue;
            // 루트 상수는 g_VFXSortParamBase 다.
            ComputeShaderParameters<VFXParticleSortShader> parameters;
            parameters.set( VFXParticleSortShader::Params, _paramBuffer._srv );
            parameters.set( VFXParticleSortShader::Particles, state._particleBuffer._srv );
            parameters.set( VFXParticleSortShader::Args, state._argsBuffer._srv );
            parameters.set( VFXParticleSortShader::Order, _orderBuffer._uav );
            if ( parameters.apply( cmd, pipeline ) == false )
                return;
            static_assert( sizeof( dispatch._paramRow ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/effects/vfx_particle_sort.hlsl", shaderslot::cbname::kRootConstants ),
                           "vfx_particle_sort.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kGPUStructSizes)" );
            cmd.setComputeRootConstants( 1, &dispatch._paramRow, 0 );
            cmd.dispatchCompute( 1, 1, 1 );
        }
    }

    void VFXGPUSimulation::recordMeshInstances( const RenderGraphPassContext& context, const ComputePipeline& pipeline ) const
    {
        // 메시 입자 — 렌더 입력을 인스턴스 칸으로 옮긴다. 인스턴스 애니메이션 · 컬링이 이어서 이 버퍼를 읽는다(그 앞 전이도 그래프가 낸다).
        const bool bMeshWrites =
            _listMeshDispatch.empty() == false && pipeline.isValid() && _frameInput._instanceUAV != kInvalidDescriptorIndex && _paramBuffer.isValid() && context.getCommandList() != nullptr;
        if ( bMeshWrites == false || context.getBuffer( getInstanceBufferUAV() ) == nullptr )
            return;
        IRHIPassCommandList& cmd = *context.getCommandList();
        for ( const MeshDispatch& dispatch : _listMeshDispatch )
        {
            const EmitterState& state = *dispatch._pState;
            if ( hasDeclaredReads( context, state ) == false )
                continue;
            // 루트 상수는 g_VFXMeshParamBase 다.
            ComputeShaderParameters<VFXMeshInstanceShader> parameters;
            parameters.set( VFXMeshInstanceShader::Params, _paramBuffer._srv );
            parameters.set( VFXMeshInstanceShader::Particles, state._particleBuffer._srv );
            parameters.set( VFXMeshInstanceShader::Args, state._argsBuffer._srv );
            parameters.set( VFXMeshInstanceShader::Instances, _frameInput._instanceUAV );
            if ( parameters.apply( cmd, pipeline ) == false )
                return;
            static_assert( sizeof( dispatch._paramRow ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/effects/vfx_mesh_instance.hlsl", shaderslot::cbname::kRootConstants ),
                           "vfx_mesh_instance.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kGPUStructSizes)" );
            cmd.setComputeRootConstants( 1, &dispatch._paramRow, 0 );
            cmd.dispatchCompute( dispatch._groupCount, 1, 1 );
            context.uavBarrier( getInstanceBufferUAV() ); // 다음 방출기가 같은 버퍼의 다른 칸을 쓴다 — 칸이 겹치지 않아도 상태 추적을 맞춘다
        }
    }

    const VFXGPUSimulation::DrawSource* VFXGPUSimulation::findDrawSource( uint32 batchIndex ) const
    {
        return batchIndex < _listBatchDrawSource.size() ? _listBatchDrawSource[batchIndex] : nullptr;
    }

    void VFXGPUSimulation::release( IRHIDevice* pDevice )
    {
        for ( [[maybe_unused]] auto& [runID, pState] : _mapState )
        {
            pState->releaseBuffers( pDevice );
        }
        _mapState.clear();
        _paramBuffer.release( pDevice );
        _orderBuffer.release( pDevice );
        _listSortDispatch.clear();
        _listBatchState.clear();
        _listBatchSorted.clear();
        _listDispatch.clear();
        _listMeshDispatch.clear();
        _listBatchDrawSource.clear();
        _listParamWord.clear();
        _frameInput = VFXSimulationFrameInput{};
    }
} // namespace sw
