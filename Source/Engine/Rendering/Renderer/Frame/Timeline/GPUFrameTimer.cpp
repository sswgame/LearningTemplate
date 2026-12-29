#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Timeline/GPUFrameTimer.h"

#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimestampSlotLayout.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"

namespace sw
{
    namespace
    {
        // 시작 · 끝 슬롯 둘 중 큰 번호가 열려 있어야 둘 다 쓴다.
        constexpr uint32 kHighestClockSlot = GPUTimestampSlotLayout::kFrameBegin > GPUTimestampSlotLayout::kFrameEnd ? GPUTimestampSlotLayout::kFrameBegin
                                                                                                                     : GPUTimestampSlotLayout::kFrameEnd;

        uint64 packSample( uint32 serial, float32 gpuMs )
        {
            return ( static_cast<uint64>( serial ) << 32u ) | static_cast<uint64>( BitUtil::floatToBits( gpuMs ) );
        }
    } // namespace

    GPUFrameTimer::GPUFrameTimer()
        : _frame{}
        , _packedSample{ 0 }
        , _state{ GPUFrameTimerState::Off }
        , _bWanted{ SW_FALSE }
        , _closedSlotFrames{ 0 }
        , _nextSerial{ 1 }
        , _queueGapCount{ 0 }
        , _asyncSpanCount{ 0 }
        , _bWritingFrame{ SW_FALSE }
        , _bQueueGapOpen{ SW_FALSE }
        , _bAsyncSpanOpen{ SW_FALSE }
    {
    }

    void GPUFrameTimer::setWanted( bool bWanted )
    {
        _bWanted.store( bWanted ? SW_TRUE : SW_FALSE, std::memory_order_relaxed );
    }

    void GPUFrameTimer::writeFrameBegin( IRHICommandList& cmd )
    {
        _queueGapCount  = 0;
        _asyncSpanCount = 0;
        _bQueueGapOpen  = SW_FALSE;
        _bAsyncSpanOpen = SW_FALSE;
        if ( _bWritingFrame != SW_FALSE )
            cmd.writeTimestamp( GPUTimestampSlotLayout::kFrameBegin );
    }

    void GPUFrameTimer::writeQueueBoundary( IRHICommandList& cmd, RenderGraphQueueBoundary boundary )
    {
        if ( _bWritingFrame == SW_FALSE )
            return;
        switch ( boundary )
        {
            case RenderGraphQueueBoundary::GraphicsStop:
            {
                if ( _queueGapCount < GPUTimestampSlotLayout::kQueueGapCapacity )
                {
                    cmd.writeTimestamp( GPUTimestampSlotLayout::kQueueGapSlotBegin + _queueGapCount * 2u );
                    _bQueueGapOpen = SW_TRUE;
                }
                break;
            }
            case RenderGraphQueueBoundary::GraphicsResume:
            {
                if ( _bQueueGapOpen != SW_FALSE )
                {
                    cmd.writeTimestamp( GPUTimestampSlotLayout::kQueueGapSlotBegin + _queueGapCount * 2u + 1u );
                    _bQueueGapOpen = SW_FALSE;
                    ++_queueGapCount;
                }
                break;
            }
            case RenderGraphQueueBoundary::ComputeBegin:
            {
                if ( _asyncSpanCount < GPUTimestampSlotLayout::kAsyncSpanCapacity )
                {
                    cmd.writeTimestamp( GPUTimestampSlotLayout::kAsyncSpanSlotBegin + _asyncSpanCount * 2u );
                    _bAsyncSpanOpen = SW_TRUE;
                }
                break;
            }
            case RenderGraphQueueBoundary::ComputeEnd:
            {
                if ( _bAsyncSpanOpen != SW_FALSE )
                {
                    cmd.writeTimestamp( GPUTimestampSlotLayout::kAsyncSpanSlotBegin + _asyncSpanCount * 2u + 1u );
                    _bAsyncSpanOpen = SW_FALSE;
                    ++_asyncSpanCount;
                }
                break;
            }
        }
    }

    float32 GPUFrameTimer::measureBusyMicro( const vector<float32>& listMicro, float32 beginMicro, float32 endMicro )
    {
        float32 busyMicro = endMicro - beginMicro;
        if ( listMicro.size() < GPUTimestampSlotLayout::kFrameEnd )
            return busyMicro;
        for ( uint32 gap = 0; gap < GPUTimestampSlotLayout::kQueueGapCapacity; ++gap )
        {
            const float32 stopMicro   = listMicro[GPUTimestampSlotLayout::kQueueGapSlotBegin + gap * 2u];
            const float32 resumeMicro = listMicro[GPUTimestampSlotLayout::kQueueGapSlotBegin + gap * 2u + 1u];
            if ( stopMicro < 0.0f || resumeMicro < 0.0f )
                continue;
            const float32 gapBegin  = MathUtil::max( stopMicro, beginMicro );
            const float32 gapEnd    = MathUtil::min( resumeMicro, endMicro );
            float32       idleMicro = gapEnd - gapBegin;
            // 비동기 구간은 컴퓨트 큐 하나라 서로 겹치지 않는다.
            for ( uint32 span = 0; span < GPUTimestampSlotLayout::kAsyncSpanCapacity; ++span )
            {
                const float32 spanBegin = listMicro[GPUTimestampSlotLayout::kAsyncSpanSlotBegin + span * 2u];
                const float32 spanEnd   = listMicro[GPUTimestampSlotLayout::kAsyncSpanSlotBegin + span * 2u + 1u];
                if ( spanBegin < 0.0f || spanEnd < 0.0f )
                    continue;
                idleMicro -= MathUtil::max( 0.0f, MathUtil::min( spanEnd, gapEnd ) - MathUtil::max( spanBegin, gapBegin ) );
            }
            busyMicro -= MathUtil::max( 0.0f, idleMicro );
        }
        return busyMicro;
    }

    void GPUFrameTimer::writeFrameEnd( IRHICommandList& cmd ) const
    {
        if ( _bWritingFrame != SW_FALSE )
            cmd.writeTimestamp( GPUTimestampSlotLayout::kFrameEnd );
    }

    const RHITimestampFrame* GPUFrameTimer::readBack( IRHIDevice* pDevice, bool bProfilerRecording )
    {
        const bool bWanted  = _bWanted.load( std::memory_order_relaxed ) != SW_FALSE;
        const bool bEnabled = bWanted || bProfilerRecording;
        _bWritingFrame      = SW_FALSE;
        if ( pDevice == nullptr )
        {
            setState( bWanted ? GPUFrameTimerState::Unsupported : GPUFrameTimerState::Off );
            return nullptr;
        }
        // 여기가 계측 스위치다. 아무도 원하지 않으면 백엔드는 쿼리 자원조차 만들지 않는다.
        pDevice->setTimestampEnabled( bEnabled );
        if ( bEnabled == false )
        {
            _closedSlotFrames = 0;
            setState( GPUFrameTimerState::Off );
            return nullptr;
        }
        if ( pDevice->getTimestampSlotCount() <= kHighestClockSlot )
        {
            // 켠 다음 프레임에 자원이 생긴다. 넉넉히 기다려도 열리지 않으면 드라이버가 지원하지 않는 것이다.
            if ( _closedSlotFrames < kSlotOpenWaitFrames )
                ++_closedSlotFrames;
            const bool bGaveUp = _closedSlotFrames >= kSlotOpenWaitFrames;
            setState( bGaveUp ? GPUFrameTimerState::Unsupported : GPUFrameTimerState::WarmingUp );
            return nullptr;
        }
        _closedSlotFrames = 0;
        _bWritingFrame    = SW_TRUE; // 다음 프레임부터 시작 · 끝을 쓴다
        if ( getState() != GPUFrameTimerState::Ready )
            setState( GPUFrameTimerState::WarmingUp );
        if ( pDevice->readTimestamps( _frame ) == false )
            return nullptr;
        // 표본이 서지 않아도(프로파일러만 켰던 프레임 등) 프로파일러는 읽은 프레임을 받는다.
        std::ignore = publishFrame( _frame );
        return &_frame;
    }

    bool GPUFrameTimer::publishFrame( const RHITimestampFrame& frame )
    {
        const vector<float32>& listMicro = frame._listMicro;
        if ( kHighestClockSlot >= listMicro.size() )
            return false;
        const float32 beginMicro = listMicro[GPUTimestampSlotLayout::kFrameBegin];
        const float32 endMicro   = listMicro[GPUTimestampSlotLayout::kFrameEnd];
        // 음수는 그 프레임에 기록되지 않았다는 표시다(백엔드 약속). 한쪽만 음수여도 구간이 서지 않는다.
        const bool bNotRecorded = beginMicro < 0.0f || endMicro < 0.0f;
        if ( bNotRecorded || endMicro < beginMicro )
            return false;
        const float32 gpuMs = measureBusyMicro( listMicro, beginMicro, endMicro ) / static_cast<float32>( constant::time::kMicrosecondsPerMillisecond );
        _packedSample.store( packSample( _nextSerial, gpuMs ), std::memory_order_release );
        // 0 은 "아직 없음" 이라 돌아 넘을 때 건너뛴다.
        _nextSerial = _nextSerial == 0xFFFFFFFFu ? 1u : _nextSerial + 1u;
        setState( GPUFrameTimerState::Ready );
        return true;
    }

    void GPUFrameTimer::clearDevice()
    {
        _bWritingFrame    = SW_FALSE;
        _closedSlotFrames = 0;
    }

    GPUFrameTimerState GPUFrameTimer::getState() const
    {
        return _state.load( std::memory_order_relaxed );
    }

    void GPUFrameTimer::setState( GPUFrameTimerState state )
    {
        _state.store( state, std::memory_order_relaxed );
    }

    GPUFrameSample GPUFrameTimer::getLatest() const
    {
        const uint64   packed = _packedSample.load( std::memory_order_acquire );
        GPUFrameSample sample;
        sample._serial = static_cast<uint32>( packed >> 32u );
        sample._gpuMs  = BitUtil::bitsToFloat( static_cast<uint32>( packed & 0xFFFFFFFFu ) );
        return sample;
    }
} // namespace sw
