/**
 * @file GrowthLogDebugLines.cpp
 * @brief `GrowthLog::writeDebugLines`(성장 기록의 디버그 HUD 줄)입니다. 개발 도구 · 테스트만 불러 `Dev/` 에 두고 배포 구성은 짓지 않는다.
 * @details 줄을 받는 글쓴이(`DebugHUDSectionWriter`)가 개발 전용이다. 키트(TacticsSRPG)의 `Dev/` 도 부르므로 GameFrameworkDev 가 아니라 이 모듈에 둔다(키트는 GameFrameworkDev 를 보지 못한다).
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Progression/GrowthLog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void GrowthLog::writeDebugLines( DebugHUDSectionWriter& writer, uint32 maxLines ) const
    {
        uint32 written = 0;
        for ( uint32 back = 0; back < _count && written < maxLines; ++back, ++written )
        {
            const GrowthEvent&                       entry = getEntry( _count - 1 - back );
            StringBuilder<constant::buffer::kMax256> value;
            value.appendFormat( "%# %# %#", getEnumName( entry._kind ), entry._what.c_str(), entry._value );
            if ( entry._source.empty() )
                value.append( " (no source)" );
            else
                value.appendFormat( " from %#", entry._source.c_str() );
            writer.addLine( entry._subject.c_str(), value.view() );
        }
        if ( _count == 0 )
            writer.addLine( "growth", "no change recorded yet" );
    }
} // namespace sw
