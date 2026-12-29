#include "pch.h"

#include "Engine/Diagnostics/Telemetry/TelemetryEvent.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    TelemetryEvent::TelemetryEvent( const hashed_string& eventID )
        : _listValue{}
        , _id{ eventID }
    {
    }

    TelemetryEvent::Value& TelemetryEvent::emplaceValue( const hashed_string& name, TelemetryFieldType type )
    {
        for ( Value& value : _listValue )
        {
            if ( value._name == name )
            {
                value       = Value{};
                value._name = name;
                value._type = type;
                return value;
            }
        }
        Value value;
        value._name = name;
        value._type = type;
        _listValue.push_back( value );
        return _listValue.back();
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

    const TelemetryEvent::Value* TelemetryEvent::findValue( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&Value::_name>( _listValue, name );
    }
} // namespace sw
