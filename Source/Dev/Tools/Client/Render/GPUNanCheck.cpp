#include "pch.h"

#include "Dev/Tools/Client/Render/GPUNanCheck.h"

#include "Core/Log/LogOnce.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"

namespace sw
{
    GPUNanCheck::GPUNanCheck()
        : _pDevice{ nullptr }
        , _buffer{}
        , _readback{}
        , _listSlotName{}
        , _listPreviousCount{}
        , _listPollByte{}
        , _frameSerial{ 0 }
        , _badTexelCount{ 0 }
        , _bScannedThisFrame{ SW_FALSE }
    {
    }

    GPUNanCheck::~GPUNanCheck()
    {
        shutdown();
    }

    bool GPUNanCheck::initialize( IRHIDevice* pDevice )
    {
        if ( RenderDiagnostics::get()._bNanCheck == SW_FALSE )
        {
            shutdown(); // 실행 중에 껐다 — 버퍼를 쓰던 프레임이 남아도 장치가 지연 해제한다
            return true;
        }
        if ( isActive() )
            return true;
        if ( pDevice == nullptr )
        {
            SW_LOG_ERROR_ID( "GPUNanCheck.NaNCheckRequestedGv", "NaN check is requested but there is no device" );
            return false;
        }
        // 능력 선언 분기 - 컴퓨트가 있는 백엔드만 쓴다. 에뮬 백엔드는 텍스처를 SourceColor 칸에 건다(`scan`).
        if ( pDevice->getCapabilities()._bCompute == SW_FALSE )
        {
            SW_LOG_WARNING_ID( "GPUNanCheck.GvNanCheckIgnoredBackend", "The NaN check is ignored on this backend: the NaN scan reads output textures in a compute shader and the backend has no compute" );
            return true;
        }

        const vector<uint32> zeroed( static_cast<size_t>( kMaxSlot ) * 2, 0u );
        const bool           bCreated = _buffer.ensureCapacity( pDevice, sizeof( uint32 ), kMaxSlot * 2,
                                                                kRHIStructuredReadWriteUsage, true, true, zeroed.data() );
        if ( bCreated == false )
        {
            SW_LOG_ERROR_ID( "GPUNanCheck.FailedCreateNaNCheck", "Failed to create the NaN check counter buffer (%# uints) - the NaN check cannot run", kMaxSlot * 2 );
            _buffer.release( pDevice );
            return false;
        }
        if ( _readback.initialize( pDevice, sizeof( uint32 ), kMaxSlot * 2 ) == false )
        {
            SW_LOG_ERROR_ID( "GPUNanCheck.FailedCreateNaNCheck2", "Failed to create the NaN check readback buffers - the NaN check cannot run" );
            _buffer.release( pDevice );
            return false;
        }
        _pDevice = pDevice;
        _listSlotName.clear();
        _listPreviousCount.assign( static_cast<size_t>( kMaxSlot ) * 2, 0u );
        _frameSerial       = 0;
        _badTexelCount     = 0; // 껐다 켠 감시가 앞 구간의 수를 이어 세지 않는다
        _bScannedThisFrame = SW_FALSE;
        SW_LOG_INFO_ID( "GPUNanCheck.NaNCheckReadyOutput", "NaN check ready (%# output slots, read back a few frames late)", kMaxSlot );
        return true;
    }

    void GPUNanCheck::shutdown()
    {
        _readback.shutdown();
        if ( _pDevice != nullptr )
            _buffer.release( _pDevice );
        _pDevice = nullptr;
    }

    uint32 GPUNanCheck::getOrCreateSlot( string_view name )
    {
        for ( uint32 slot = 0; slot < static_cast<uint32>( _listSlotName.size() ); ++slot )
        {
            if ( string_view( _listSlotName[slot] ) == name )
                return slot;
        }
        if ( _listSlotName.size() >= kMaxSlot )
            return kMaxSlot;
        _listSlotName.push_back( string( name ) );
        return static_cast<uint32>( _listSlotName.size() - 1 );
    }

    void GPUNanCheck::scan( IRHICommandList& commands, const ComputePipeline& pipeline, string_view name, RHITextureSRVIndex srv, uint32 width, uint32 height )
    {
        const bool bScannable  = isActive() && pipeline.isValid() && srv != kInvalidDescriptorIndex;
        const bool bEmptyImage = width == 0 || height == 0;
        if ( bScannable == false || bEmptyImage )
            return;
        const uint32 slot = getOrCreateSlot( name );
        if ( slot >= kMaxSlot )
        {
            SW_LOG_ERROR_ONCE_ID( "GPUNanCheck.NaNCheckMoreOutputs", "NaN check has more than %# outputs - the rest are not scanned", kMaxSlot );
            return;
        }
        shadermath::NanCheckRootConstants constants{ srv, width, height, slot };
        commands.transitionBuffer( _buffer._buffer, RHIBufferState::UnorderedAccess );
        ComputeShaderParameters<GPUNanCheckShader> parameters;
        parameters.set( GPUNanCheckShader::Counts, _buffer._uav );
        if ( parameters.apply( commands, pipeline ) == false )
            return;
        constants._textureIndex = commands.bindComputeTextureParameter( EngineTextureRole::SourceColor, srv ); // gpu_nan_check.hlsl 이 SourceColor 칸으로 읽는다
        commands.setComputeRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
        commands.dispatchThreads( width, height, 1 );
        _bScannedThisFrame = SW_TRUE;
    }

    void GPUNanCheck::requestReadback( IRHICommandList& commands )
    {
        if ( isActive() == false || _bScannedThisFrame == SW_FALSE )
            return;
        _bScannedThisFrame = SW_FALSE;
        const uint64 next  = _frameSerial + 1;
        // 읽기 버퍼가 모두 GPU 가 쓰는 중이면 이 프레임의 사본은 건너뛴다 - 카운터는 누적이라 다음 사본이 이번 수까지 담는다.
        if ( _readback.request( commands, _buffer._buffer, RHIBufferState::UnorderedAccess, next ) )
            _frameSerial = next;
    }

    void GPUNanCheck::poll()
    {
        if ( isActive() == false )
            return;
        vector<uint8>& bytes = _listPollByte;
        uint64         frame = 0;
        if ( _readback.takeLatest( bytes, frame ) == false )
            return;
        if ( bytes.size() < static_cast<size_t>( kMaxSlot ) * 2 * sizeof( uint32 ) )
        {
            SW_LOG_ERROR_ONCE_ID( "GPUNanCheck.NaNCheckReadbackSmaller", "NaN check readback is smaller than the counter buffer (%# bytes)", static_cast<uint32>( bytes.size() ) );
            return;
        }
        for ( uint32 slot = 0; slot < static_cast<uint32>( _listSlotName.size() ); ++slot )
        {
            const size_t nanIndex = static_cast<size_t>( slot ) * 2;
            uint32       nanTotal = 0; // 바이트 버퍼의 정렬이 보장되지 않아 쓰는 칸만 복사해 읽는다(매 프레임 전체 사본을 만들지 않는다)
            uint32       infTotal = 0;
            Memory::copy( &nanTotal, bytes.data() + nanIndex * sizeof( uint32 ), sizeof( uint32 ) );
            Memory::copy( &infTotal, bytes.data() + ( nanIndex + 1 ) * sizeof( uint32 ), sizeof( uint32 ) );
            // 부호 없는 뺄셈이라 카운터가 한 바퀴 돌아도 맞는다.
            const uint32 nanCount            = nanTotal - _listPreviousCount[nanIndex];
            const uint32 infCount            = infTotal - _listPreviousCount[nanIndex + 1];
            _listPreviousCount[nanIndex]     = nanTotal;
            _listPreviousCount[nanIndex + 1] = infTotal;
            if ( nanCount == 0 && infCount == 0 )
                continue;
            _badTexelCount += static_cast<uint64>( nanCount ) + infCount;
            SW_LOG_ERROR_ID( "GPUNanCheck.NaNInfOutputFrames", "NaN/Inf in the output of %# (frames up to %#): %# NaN texels, %# Inf texels", _listSlotName[slot].c_str(), frame, nanCount, infCount );
        }
    }
} // namespace sw
