#include "pch.h"

#include "Engine/Diagnostics/Telemetry/TelemetryEvent.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    TelemetryEvent::TelemetryEvent( const hashed_string& eventID )
        : _valueList{}
        , _id{ eventID }
    {
    }

    TelemetryValue& TelemetryEvent::emplaceValue( const hashed_string& name, TelemetryFieldType type )
    {
        for ( TelemetryValue& value : _valueList )
        {
            if ( value._name == name )
            {
                value       = TelemetryValue{};
                value._name = name;
                value._type = type;
                return value;
            }
        }
        TelemetryValue value;
        value._name = name;
        value._type = type;
        _valueList.push_back( value );
        return _valueList.back();
    }

    TelemetryEvent& TelemetryEvent::setBool( const hashed_string& name, bool bValue )
    {
        emplaceValue( name, TelemetryFieldType::Bool )._bValue = bValue ? SW_TRUE : SW_FALSE;
        return *this;
    }

    TelemetryEvent& TelemetryEvent::setInt( const hashed_string& name, int64 value )
    {
        emplaceValue( name, TelemetryFieldType::Int )._integer = value;
        return *this;
    }

    TelemetryEvent& TelemetryEvent::setFloat( const hashed_string& name, float64 value )
    {
        emplaceValue( name, TelemetryFieldType::Float )._number = value;
        return *this;
    }

    TelemetryEvent& TelemetryEvent::setString( const hashed_string& name, string_view value )
    {
        emplaceValue( name, TelemetryFieldType::String )._text.assign( value.data(), value.size() );
        return *this;
    }

    const TelemetryValue* TelemetryEvent::findValue( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&TelemetryValue::_name>( _valueList, name );
    }
} // namespace sw
