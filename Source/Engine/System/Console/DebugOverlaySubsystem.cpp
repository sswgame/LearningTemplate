#include "pch.h"

#include "Engine/System/Console/DebugOverlaySubsystem.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

namespace sw
{
    void DebugOverlaySubsystem::setFloat( const hashed_string& key, float32 value )
    {
        _mapFloat[key] = value;
    }

    void DebugOverlaySubsystem::clear()
    {
        _mapFloat.clear();
        _mapString.clear();
    }

    void DebugOverlaySubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Ended )
            clear();
    }

    const utf8* DebugOverlaySubsystem::findGameInstanceStateName() const
    {
        return _mapFloat.empty() && _mapString.empty() ? nullptr : "overlay values";
    }

    void DebugOverlaySubsystem::collectRows( vector<DebugOverlayRow>& outListRow ) const
    {
        outListRow.clear();
        outListRow.reserve( _mapFloat.size() + _mapString.size() );
        for ( const auto& [key, value] : _mapFloat )
        {
            fixed_string<constant::buffer::kMax32> text;
            formatstring( text, "%.2f", value );
            outListRow.push_back( DebugOverlayRow{ string( key.c_str() ), text.toString() } );
        }
        for ( const auto& [key, value] : _mapString )
        {
            if ( value.empty() == false )
                outListRow.push_back( DebugOverlayRow{ string( key.c_str() ), value } );
        }
        VectorUtil::sort( outListRow, Ascending<&DebugOverlayRow::_key>{} );
    }

    SW_ENGINE_SUBSYSTEM_SLOT( DebugOverlaySubsystem );
    SW_ENGINE_SUBSYSTEM( DebugOverlaySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
