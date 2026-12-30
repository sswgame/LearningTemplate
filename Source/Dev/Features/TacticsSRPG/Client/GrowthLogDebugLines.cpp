#include "pch.h"

#include "Dev/Features/TacticsSRPG/Client/GrowthLogDebugLines.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/GrowthLog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void GrowthLogDebugLines::write( DebugHUDSectionWriter& writer, const GrowthLog& log, uint32 maxLines )
    {
        const uint32 count   = log.getCount();
        uint32       written = 0;
        for ( uint32 back = 0; back < count && written < maxLines; ++back, ++written )
        {
            const GrowthLog::Event&                  entry = log.getEntry( count - 1 - back );
            StringBuilder<constant::buffer::kMax256> value;
            value.appendFormat( "%# %# %#", EnumNameCache::getEnumName( entry._type ), entry._what.c_str(), entry._value );
            if ( entry._source.empty() )
                value.append( " (no source)" );
            else
                value.appendFormat( " from %#", entry._source.c_str() );
            writer.addLine( entry._subject.c_str(), value.view() );
        }
        if ( count == 0 )
            writer.addLine( "growth", "no change recorded yet" );
    }
} // namespace sw
