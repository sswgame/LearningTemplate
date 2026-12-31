#include "pch.h"

#include "Engine/Rendering/Graphics/Diagnostics/GPUMessageChannel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

namespace sw
{
    namespace
    {
        /// 한 번 읽을 때 구별해 모으는 id 수의 상한입니다(넘는 id 의 기록은 버려진 수로 센다).
        constexpr uint32 kMaxDistinctPerPoll = 64;
    } // namespace

    void GPUMessageRecord::formatLocation( utf8* pOut, uint32 capacity ) const
    {
        if ( isPixel() )
            formatstring( pOut, capacity, "pixel %#,%#", _x, _y );
        else if ( _y == SW_GPU_MESSAGE_Y_VERTEX )
            formatstring( pOut, capacity, "vertex %#", _x );
        else if ( _y == SW_GPU_MESSAGE_Y_PRIMITIVE )
            formatstring( pOut, capacity, "primitive %#", _x );
        else if ( _x != SW_GPU_MESSAGE_NO_COORD )
            formatstring( pOut, capacity, "thread %#", _x );
        else
            formatstring( pOut, capacity, "no thread" );
    }

    GPUMessageRingRead GPUMessageRingRead::read( const uint32* pWords, uint32 wordCount, uint32 processedCounter )
    {
        GPUMessageRingRead result;
        result._counter = processedCounter;
        if ( pWords == nullptr || wordCount < SW_GPU_MESSAGE_BUFFER_UINTS )
            return result;
        const uint32 counter  = pWords[SW_GPU_MESSAGE_HEADER_COUNTER];
        const uint32 newCount = counter - processedCounter; // 32 비트로 돌아도 차는 맞는다
        result._counter       = counter;
        if ( newCount == 0 )
            return result;
        const uint32 readable = newCount < SW_GPU_MESSAGE_RING_CAPACITY ? newCount : static_cast<uint32>( SW_GPU_MESSAGE_RING_CAPACITY );
        result._dropped       = newCount - readable;
        result._listRecord.reserve( readable );
        const uint32 firstSequence = counter - readable;
        for ( uint32 offset = 0; offset < readable; ++offset )
        {
            const uint32  sequence = firstSequence + offset;
            const uint32* pRecord  = &pWords[kRecordBase + ( sequence % SW_GPU_MESSAGE_RING_CAPACITY ) * SW_GPU_MESSAGE_RECORD_UINTS];
            // 순번 + 1 이 맞는 칸만 믿는다 — 쓰다 만 칸이나 더 뒤의 기록이 덮은 칸은 버려진 것으로 센다.
            if ( pRecord[SW_GPU_MESSAGE_RECORD_SEQUENCE] != sequence + 1u )
            {
                ++result._dropped;
                continue;
            }
            GPUMessageRecord record;
            record._id = pRecord[SW_GPU_MESSAGE_RECORD_ID];
            record._x  = pRecord[SW_GPU_MESSAGE_RECORD_X];
            record._y  = pRecord[SW_GPU_MESSAGE_RECORD_Y];
            for ( uint32 argumentIndex = 0; argumentIndex < SW_GPU_MESSAGE_ARGUMENT_COUNT; ++argumentIndex )
            {
                record._arrArgument[argumentIndex] = pRecord[SW_GPU_MESSAGE_RECORD_ARGUMENT0 + argumentIndex];
            }
            result._listRecord.push_back( record );
        }
        return result;
    }

    GPUMessageChannel::GPUMessageChannel()
        : _pDevice{ nullptr }
        , _buffer{}
        , _readback{}
        , _listPollByte{}
        , _listPollWord{}
        , _frameSerial{ 0 }
        , _processedCounter{ 0 }
        , _mapText{}
        , _listPending{}
        , _textTaskGroup{}
        , _pfnRingBarrier{ nullptr }
    {
    }

    GPUMessageChannel::~GPUMessageChannel()
    {
        shutdown();
    }

    bool GPUMessageChannel::isRequested()
    {
        return RenderDiagnostics::get()._bGPUMessages == SW_TRUE; // 배포본은 상수 기본값이라 define 도 PSO 변형도 바인딩도 만들지 않는다
    }

    bool GPUMessageChannel::initialize( IRHIDevice* pDevice )
    {
        if ( isRequested() == false )
            return true;
        if ( isActive() )
            return true;
        if ( pDevice == nullptr )
        {
            SW_LOG_ERROR_ID( "GPUMessage.RequestedNoDevice", "GPU messages are requested but there is no device" );
            return false;
        }
        const RHICapabilities& caps = pDevice->getCapabilities();
        if ( caps._bCompute == SW_FALSE || caps._bGraphicsShaderWrites == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "GPUMessage.RequestedNoShaderWrites", "GPU messages are requested but this backend cannot write a buffer from compute (%#) and pixel shaders (%#)",
                             static_cast<uint32>( caps._bCompute ), static_cast<uint32>( caps._bGraphicsShaderWrites ) );
            return false;
        }
        if ( caps._bVertexPipelineShaderWrites == SW_FALSE )
        {
            SW_LOG_WARNING_ID( "GPUMessage.VertexStagesUnsupported", "%# 장치는 정점 · 헐 · 도메인 · 지오메트리 셰이더에서 버퍼에 쓰지 못한다 - 그 단계의 셰이더 메시지는 나오지 않는다(픽셀 · 컴퓨트는 나온다)",
                               pDevice->getBackendName() );
        }

        // 0 으로 채워 만든다 — 순번 + 1 이 0 인 칸이 "빈 칸" 이고 선택 칸은 updateControl 이 첫 프레임 앞에 채운다. Vulkan 은 새 버퍼를 지우지 않는다.
        const vector<uint32> zeroed( SW_GPU_MESSAGE_BUFFER_UINTS, 0u );
        const bool           bCreated = _buffer.ensureCapacity( pDevice, sizeof( uint32 ), SW_GPU_MESSAGE_BUFFER_UINTS,
                                                                kRHIStructuredReadWriteUsage, true, true, zeroed.data() );
        if ( bCreated == false )
        {
            SW_LOG_ERROR_ID( "GPUMessage.FailedCreateRing", "Failed to create the GPU message ring buffer (%# uints) - GPU messages cannot run", static_cast<uint32>( SW_GPU_MESSAGE_BUFFER_UINTS ) );
            _buffer.release( pDevice );
            return false;
        }
        if ( _readback.initialize( pDevice, sizeof( uint32 ), SW_GPU_MESSAGE_BUFFER_UINTS ) == false )
        {
            SW_LOG_ERROR_ID( "GPUMessage.FailedCreateReadback", "Failed to create the GPU message readback buffers - GPU messages cannot run" );
            _buffer.release( pDevice );
            return false;
        }
        _pDevice          = pDevice;
        _frameSerial      = 0;
        _processedCounter = 0;
        SW_LOG_INFO_ID( "GPUMessage.RingReady", "GPU message ring ready (%# records, read back a few frames late)", static_cast<uint32>( SW_GPU_MESSAGE_RING_CAPACITY ) );
        return true;
    }

    void GPUMessageChannel::shutdown()
    {
        if ( _textTaskGroup.isValid() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( _textTaskGroup, "GPUMessageChannel::shutdown" );
        _readback.shutdown();
        if ( _pDevice != nullptr )
        {
            if ( isActive() && _pDevice->getGPUMessageUAV() == _buffer._uav )
                _pDevice->setGPUMessageUAV( RHIUnorderedAccessIndex{} ); // 다른 렌더러가 제 링으로 바꿔 두었으면 그대로 둔다
            _buffer.release( _pDevice );
        }
        _pDevice = nullptr;
    }

    void GPUMessageChannel::updateControl( const RHIUploadPhase& phase, const GPUMessageSelection& selection, uint32 logBudget )
    {
        if ( isActive() == false )
            return;
        // 머리 [1..7] 과 예산 칸 — 예산 칸은 0 으로 되돌려 이번 프레임의 SW_GPU_LOG 가 다시 센다.
        uint32 arrControl[SW_GPU_MESSAGE_CONTROL_UINTS]{};
        arrControl[SW_GPU_MESSAGE_HEADER_SELECT_X - 1]         = selection._pixelX;
        arrControl[SW_GPU_MESSAGE_HEADER_SELECT_Y - 1]         = selection._pixelY;
        arrControl[SW_GPU_MESSAGE_HEADER_SELECT_THREAD - 1]    = selection._thread;
        arrControl[SW_GPU_MESSAGE_HEADER_LOG_BUDGET - 1]       = logBudget;
        arrControl[SW_GPU_MESSAGE_HEADER_SELECT_VERTEX - 1]    = selection._vertex;
        arrControl[SW_GPU_MESSAGE_HEADER_SELECT_PRIMITIVE - 1] = selection._primitive;
        (void)_buffer.upload( phase, arrControl, sizeof( arrControl ), sizeof( uint32 ) * SW_GPU_MESSAGE_HEADER_SELECT_X ); // 프레임마다 다시 쓴다
    }

    void GPUMessageChannel::transitionForWrite( IRHIDevice& device, IRHICommandList& commands ) const
    {
        device.setGPUMessageUAV( isActive() ? _buffer._uav : RHIUnorderedAccessIndex{} );
        if ( isActive() == false )
            return;
        commands.transitionBuffer( _buffer._buffer, RHIBufferState::UnorderedAccess );
        if ( _pfnRingBarrier != nullptr )
            _pfnRingBarrier( commands );
    }

    void GPUMessageChannel::requestReadback( IRHICommandList& commands )
    {
        if ( isActive() == false )
            return;
        if ( _pfnRingBarrier != nullptr )
            _pfnRingBarrier( commands );
        const uint64 next = _frameSerial + 1;
        // 읽기 버퍼가 모두 GPU 가 쓰는 중이면 이 프레임의 사본은 건너뛴다 — 링은 지우지 않는 누적 카운터라 다음 사본이 이번 기록까지 담는다.
        if ( _readback.request( commands, _buffer._buffer, RHIBufferState::UnorderedAccess, next ) )
            _frameSerial = next;
    }

    void GPUMessageChannel::poll()
    {
        if ( isActive() == false )
            return;
        collectArrived();
        reportPending(); // 새 사본이 없는 프레임에도 앞서 맡긴 글이 와 있을 수 있다
    }

    void GPUMessageChannel::collectArrived()
    {
        vector<uint8>& bytes = _listPollByte;
        uint64         frame = 0;
        if ( _readback.takeLatest( bytes, frame ) == false )
            return;
        if ( bytes.size() < static_cast<size_t>( SW_GPU_MESSAGE_BUFFER_UINTS ) * sizeof( uint32 ) )
        {
            SW_LOG_ERROR_ONCE_ID( "GPUMessage.ReadbackSmaller", "GPU message readback is smaller than the ring (%# bytes)", static_cast<uint32>( bytes.size() ) );
            return;
        }
        _listPollWord.resize( SW_GPU_MESSAGE_BUFFER_UINTS );
        Memory::copy( _listPollWord.data(), bytes.data(), _listPollWord.size() * sizeof( uint32 ) );

        const GPUMessageRingRead ring = GPUMessageRingRead::read( _listPollWord.data(), static_cast<uint32>( _listPollWord.size() ), _processedCounter );
        _processedCounter             = ring._counter;
        uint64 dropped                = ring._dropped;

        vector<Group> listGroup;
        for ( const GPUMessageRecord& record : ring._listRecord )
        {
            Group* pGroup = VectorUtil::findIf( listGroup, [&record]( const Group& group )
            { return group._first._id == record._id; } );
            if ( pGroup == nullptr )
            {
                if ( listGroup.size() >= kMaxDistinctPerPoll )
                {
                    ++dropped;
                    continue;
                }
                listGroup.push_back( Group{ record, 0, frame } );
                pGroup = &listGroup.back();
            }
            ++pGroup->_count;
        }
        for ( const Group& group : listGroup )
        {
            const auto [iter, bFirst] = _mapText.try_emplace( group._first._id );
            if ( bFirst )
                iter->second = launchTextRead( group._first._id );
            _listPending.push_back( group );
        }
        if ( dropped > 0 )
        {
            SW_LOG_WARNING_ID( "GPUMessage.RingDropped", "GPU message ring dropped %# records (frame %#) - the ring holds %# records between reads", dropped, frame,
                               static_cast<uint32>( SW_GPU_MESSAGE_RING_CAPACITY ) );
        }
    }

    shared_ptr<GPUMessageChannel::TextRead> GPUMessageChannel::launchTextRead( uint32 id )
    {
        shared_ptr<TextRead> pRead = sw::make_shared<TextRead>();
        // 종료 중이라 태스크를 받지 않으면 글은 오지 않고 묶음도 내지 않는다
        (void)engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().launchBackground( _textTaskGroup, "GPUMessageText", SW_DELEGATE_LAMBDA( TaskDelegate, [pRead, id]()
        {
            optional<ShaderMessageText> text = ShaderCompiler::findMessageText( id );
            if ( text.has_value() )
                pRead->getValueToFill() = std::move( *text );
            pRead->publish( text.has_value() ? AsyncLoadState::Ready : AsyncLoadState::Failed );
        } ) );
        return pRead;
    }

    void GPUMessageChannel::reportPending()
    {
        VectorUtil::removeIf( _listPending, [this]( const Group& group )
        {
            const TextRead& text = *_mapText.find( group._first._id )->second; // 묶음을 넣을 때 함께 넣었다
            if ( text.getState() == AsyncLoadState::Pending )
                return false;
            reportGroup( group, text );
            return true;
        } );
    }

    void GPUMessageChannel::reportGroup( const Group& group, const TextRead& textRead )
    {
        const uint32 id = group._first._id;
        if ( textRead.getState() == AsyncLoadState::Failed )
        {
            SW_LOG_ERROR_ID( "GPUMessage.UnknownID", "셰이더 메시지 번호 %# (x%#, 프레임 %#)의 글이 셰이더 DDC 에 없다 - 셰이더 DDC 를 비우면 다시 컴파일하며 적는다", id, group._count, group._frame );
            return;
        }
        const ShaderMessageText& text = textRead.getValue();
        utf8                     arrText[constant::buffer::kMax256];
        text.format( group._first._arrArgument, arrText, sizeof( arrText ) );
        utf8 arrWhere[constant::buffer::kMax64];
        group._first.formatLocation( arrWhere, sizeof( arrWhere ) );
        switch ( ShaderMessageText::getSeverity( id ) )
        {
            case LogLevel::Info:
            case LogLevel::Trace:
            case LogLevel::Count:
            {
                SW_LOG_INFO_ID( "GPUMessage.Print", "GPU message %# in %# (x%#, frame %#, first at %#): %#", id, text._source, group._count, group._frame, arrWhere, arrText );
                break;
            }
            case LogLevel::Warning:
            {
                SW_LOG_WARNING_ID( "GPUMessage.Warning", "GPU assert %# in %# (x%#, frame %#, first at %#): %#", id, text._source, group._count, group._frame, arrWhere, arrText );
                break;
            }
            case LogLevel::Error:
            {
                SW_LOG_ERROR_ID( "GPUMessage.Error", "GPU assert %# in %# (x%#, frame %#, first at %#): %#", id, text._source, group._count, group._frame, arrWhere, arrText );
                break;
            }
        }
    }
} // namespace sw
