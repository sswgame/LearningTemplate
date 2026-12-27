/**
 * @file DebugHUDSectionWriter.inl
 * @brief `DebugHUDSectionWriter::addLineFormat` 의 정의입니다. 서식 줄을 쓰는 섹션 .cpp 만 include 합니다.
 * @details 등록 헤더(`DebugHUDRegistrySubsystem.h`)는 모든 섹션 · HUD 가 include 하므로 서식 헤더(`FormatString.h`)를 거기 들이지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"

namespace sw
{
    template <typename... Args>
    void DebugHUDSectionWriter::addLineFormat( string_view label, string_view format, Args&&... args )
    {
        fixed_string<constant::buffer::kMax128> text;
        formatTruncated( text, format, std::forward<Args>( args )... );
        addLine( label, text.c_str() );
    }
} // namespace sw
