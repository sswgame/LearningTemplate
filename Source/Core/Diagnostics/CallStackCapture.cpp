#include "pch.h"

#include "Core/Diagnostics/CallStackCapture.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Hash/RandomMix.h"
#include "Core/String/StringBuilder.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 초기화 참조 수입니다. 교착 감시 · 메모리 프로파일러 · 크래시 처리기가 각자 `initialize` · `shutdown` 한다. bool 로 두면 먼저 내린 쪽이
         *        심볼 상태를 정리해 나머지의 심볼 변환이 멈춘다(종료 중 크래시에서 스택을 남기지 못한다). 마지막 소유자만 정리한다.
         */
        atomic<int32> s_initRefCount{ 0 };
    } // namespace

    uint64 CallStack::computeHash() const
    {
        uint64 hash{ 0 };
        for ( uint32 frameIndex = 0; frameIndex < _frameCount; ++frameIndex )
        {
            hash = RandomMix::deriveSeed( hash, reinterpret_cast<uint64>( _arrFrame[frameIndex] ) );
        }
        return ( _frameCount != 0 && hash == 0 ) ? 1 : hash;
    }

    void CallStackCapture::initialize()
    {
        if ( s_initRefCount.fetch_add( 1, std::memory_order_acq_rel ) != 0 )
            return;
        initializePlatform();
    }

    void CallStackCapture::shutdown()
    {
        const int32 previous = s_initRefCount.fetch_sub( 1, std::memory_order_acq_rel );
        if ( previous <= 0 )
        {
            // 짝이 맞지 않는 shutdown 이다. 카운트를 음수로 두지 않는다.
            s_initRefCount.store( 0, std::memory_order_release );
            return;
        }
        if ( previous == 1 )
            shutdownPlatform();
    }

    string CallStackCapture::symbolize( const CallStack& stack )
    {
        return symbolizeFrames( stack._arrFrame, stack._frameCount, nullptr );
    }

    string CallStackCapture::symbolize( const DeepCallStack& stack, atomic<uint32>* pFrameProgress )
    {
        return symbolizeFrames( stack._arrFrame, stack._frameCount, pFrameProgress );
    }

    string CallStackCapture::formatRawFrames( void* const* ppFrame, uint32 frameCount )
    {
        if ( ppFrame == nullptr || frameCount == 0 )
            return kEmptyCallStackText;

        StringBuilder<constant::buffer::kMax8192> sb;
        for ( uint32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
        {
            sb.appendFormat( "  [%#] 0x%# (symbols busy)\n", frameIndex,
                             Fmt( reinterpret_cast<uint64>( ppFrame[frameIndex] ), Format().hex() ) );
        }
        return sb.toString();
    }
} // namespace sw
