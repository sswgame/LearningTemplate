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
        _floatMap[key] = value;
    }

    float32 DebugOverlaySubsystem::getFloat( const hashed_string& key, float32 defaultValue ) const
    {
        const auto it = _floatMap.find( key );
        if ( it == _floatMap.end() )
            return defaultValue;
        return it->second;
    }

    void DebugOverlaySubsystem::setString( const hashed_string& key, string_view value )
    {
        _stringMap[key] = string( value );
    }

    string DebugOverlaySubsystem::getString( const hashed_string& key ) const
    {
        const auto it = _stringMap.find( key );
        if ( it == _stringMap.end() )
            return {};
        return it->second;
    }

    void DebugOverlaySubsystem::remove( const hashed_string& key )
    {
        _floatMap.erase( key );
        _stringMap.erase( key );
    }

    void DebugOverlaySubsystem::clear()
    {
        _floatMap.clear();
        _stringMap.clear();
    }

    void DebugOverlaySubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Ended )
            clear();
    }

    const utf8* DebugOverlaySubsystem::findGameInstanceStateName() const
    {
        return _floatMap.empty() && _stringMap.empty() ? nullptr : "overlay values";
    }

    void DebugOverlaySubsystem::collectRows( vector<DebugOverlayRow>& outRows ) const
    {
        outRows.clear();
        outRows.reserve( _floatMap.size() + _stringMap.size() );
        for ( const auto& [key, value] : _floatMap )
        {
            fixed_string<constant::buffer::kMax32> text;
            formatTruncated( text, "%.2f", value );
            outRows.push_back( DebugOverlayRow{ string( key.c_str() ), text.toString() } );
        }
        for ( const auto& [key, value] : _stringMap )
        {
            if ( value.empty() == false )
                outRows.push_back( DebugOverlayRow{ string( key.c_str() ), value } );
        }
        VectorUtil::sort( outRows, Ascending<&DebugOverlayRow::_key>{} );
    }

    SW_ENGINE_SUBSYSTEM_SLOT( DebugOverlaySubsystem );
    SW_ENGINE_SUBSYSTEM( DebugOverlaySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
