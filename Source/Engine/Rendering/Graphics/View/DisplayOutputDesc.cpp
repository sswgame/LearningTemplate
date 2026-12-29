#include "pch.h"

#include "Engine/Rendering/Graphics/View/DisplayOutputDesc.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    RHIDisplayMetadata DisplayOutputDesc::makeDisplayMetadata() const
    {
        RHIDisplayMetadata metadata;
        metadata._maxLuminanceNits    = _maxLuminanceNits;
        metadata._maxFrameAverageNits = _paperWhiteNits;
        return metadata;
    }

    DisplayOutputDesc DisplayOutputDesc::resolve( const DisplayOutputDesc& requested, const uint8 supportedMask )
    {
        DisplayOutputDesc resolved = requested;
        // 종이 흰색은 최대 휘도를 넘지 않는다 — 넘으면 톤 곡선 어깨가 1 아래로 내려가 장면이 SDR 보다 어두워진다(UI 합성 배율도 1 을 넘는다).
        resolved._paperWhiteNits = MathUtil::min( requested._paperWhiteNits, requested._maxLuminanceNits );
        if ( requested._colorSpace == RHIColorSpace::SRGBNonLinear || ( supportedMask & RHICapabilities::makeColorSpaceBit( requested._colorSpace ) ) != 0 )
            return resolved;
        SW_LOG_INFO_ID( "Display.OutputUnsupported", "Display output '%#' is not supported by this device or monitor - using SDR", EnumNameCache::getEnumName( requested._colorSpace ) );
        resolved._colorSpace = RHIColorSpace::SRGBNonLinear;
        return resolved;
    }
} // namespace sw
