#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    RHIUploadPhase::RHIUploadPhase( IRHIDevice& device, const RHIUploadPhaseKey& )
        : _device{ device }
    {
#if defined( SW_DO_CHECKS )
        // 패스 몸통이 연 구간은 그래프가 기록한 리스트 뒤에 쓴다 — 여는 쪽은 그래프 앞에서만 연다.
        SW_ASSERT( _device._passRecordingThreadID.load( std::memory_order_relaxed ) != ThreadUtil::getCurrentThreadID() );
        ++_device._openUploadPhaseCount;
#endif
    }

    RHIUploadPhase::~RHIUploadPhase()
    {
#if defined( SW_DO_CHECKS )
        SW_ASSERT( _device._openUploadPhaseCount > 0 );
        --_device._openUploadPhaseCount;
#endif
    }
} // namespace sw
