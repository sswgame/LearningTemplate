#include "pch.h"

#include "Engine/Graphics/RHI/Diagnostics/RHIConstantBufferWriteLog.h"

namespace sw
{
    void RHIConstantBufferWriteLog::beginFrame()
    {
        ScopedLock<mutex> lock{ _mutex };
        _setWrittenThisFrame.clear();
    }

    bool RHIConstantBufferWriteLog::recordWrite( RHIBufferHandle buffer, uint32 offset )
    {
        ScopedLock<mutex> lock{ _mutex };
        return _setWrittenThisFrame.insert( RHIBufferOffsetKey{ buffer, offset } ).second;
    }
} // namespace sw
