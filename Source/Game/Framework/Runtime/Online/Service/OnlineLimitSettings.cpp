#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimitSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void OnlineLimitSettings::validate( ValidationContext& context ) const
    {
        const int32 largestPart = _maxUserContentBytes < _maxReceiptBytes ? _maxReceiptBytes : _maxUserContentBytes;
        if ( _maxRequestBytes < largestPart + kBodyHeadroom )
        {
            context.addError( "OnlineLimitSettings.RequestTooSmall", "_limit._maxRequestBytes %# 는 _maxUserContentBytes %# · _maxReceiptBytes %# 보다 %# 바이트 이상 커야 한다", _maxRequestBytes, _maxUserContentBytes,
                              _maxReceiptBytes, kBodyHeadroom );
        }
        if ( _maxRecordBytes < _maxUserContentBytes + kBodyHeadroom )
            context.addError( "OnlineLimitSettings.RecordTooSmall", "_limit._maxRecordBytes %# 는 _maxUserContentBytes %# 보다 %# 바이트 이상 커야 한다", _maxRecordBytes, _maxUserContentBytes, kBodyHeadroom );
        if ( _maxFrameBytes < _maxRequestBytes + kBodyHeadroom )
            context.addError( "OnlineLimitSettings.FrameTooSmall", "_limit._maxFrameBytes %# 는 _maxRequestBytes %# 보다 %# 바이트 이상 커야 한다", _maxFrameBytes, _maxRequestBytes, kBodyHeadroom );
    }
} // namespace sw
