#include "pch.h"

#include "Engine/Console/DebugOverlaySubsystem.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Foundation/EngineSubsystemRegistration.h"

namespace sw
{
    void DebugOverlaySubsystem::setFloat( hashed_string key, float32 value )
    {
        _mapFloat[key] = value;
    }

    float32 DebugOverlaySubsystem::getFloat( hashed_string key, float32 defaultValue ) const
    {
        const auto it = _mapFloat.find( key );
        if ( it == _mapFloat.end() )
            return defaultValue;
        return it->second;
    }

    void DebugOverlaySubsystem::setString( hashed_string key, string_view value )
    {
        _mapString[key] = string( value );
    }

    string DebugOverlaySubsystem::getString( hashed_string key ) const
    {
        const auto it = _mapString.find( key );
        if ( it == _mapString.end() )
            return {};
        return it->second;
    }

    void DebugOverlaySubsystem::remove( hashed_string key )
    {
        _mapFloat.erase( key );
        _mapString.erase( key );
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

    const utf8* DebugOverlaySubsystem::findGameInstanceState() const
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
            formatstring( text.data(), text.capacity(), "%.2f", value );
            outListRow.push_back( DebugOverlayRow{ string( key.c_str() ), string( text.c_str() ) } );
        }
        for ( const auto& [key, value] : _mapString )
        {
            if ( value.empty() == false )
                outListRow.push_back( DebugOverlayRow{ string( key.c_str() ), value } );
        }
        VectorUtil::sort( outListRow, Ascending<&DebugOverlayRow::_key>{} );
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( DebugOverlaySubsystem, GameVisible, GameInstance, Shared, (), SW_ENGINE_DEFAULT_FACTORY( DebugOverlaySubsystem ) );
} // namespace sw
