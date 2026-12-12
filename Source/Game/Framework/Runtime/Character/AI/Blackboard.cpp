#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Blackboard.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/WorldOrigin.h"

namespace sw
{
    float32 BlackboardValue::computeNumeric() const
    {
        switch ( _type )
        {
            case BlackboardValueKind::Float:
                return _float;
            case BlackboardValueKind::Int:
            case BlackboardValueKind::Bool:
                return static_cast<float32>( _int );
            case BlackboardValueKind::Object:
                return _object != 0 ? 1.0f : 0.0f;
            case BlackboardValueKind::Vector:
                return _vector.getLength();
            case BlackboardValueKind::None:
                return 0.0f;
        }
        return 0.0f;
    }

    string BlackboardValue::formatText() const
    {
        switch ( _type )
        {
            case BlackboardValueKind::Float:
            {
                return to_string( _float );
            }
            case BlackboardValueKind::Int:
            {
                return to_string( _int );
            }
            case BlackboardValueKind::Bool:
            {
                return _int != 0 ? string( "true" ) : string( "false" );
            }
            case BlackboardValueKind::Vector:
            {
                StringBuilder<constant::buffer::kMax128> text;
                text.appendFormat( "(%#, %#, %#)", _vector._x, _vector._y, _vector._z );
                return string( text.view() );
            }
            case BlackboardValueKind::Object:
            {
                StringBuilder<constant::buffer::kMax32> text;
                text.appendFormat( "#%#", _object );
                return string( text.view() );
            }
            case BlackboardValueKind::None:
            {
                return string( "-" );
            }
        }
        return string( "-" );
    }

    Blackboard::Blackboard()
        : _listEntry{}
        , _revision{ 0 }
    {
    }

    void Blackboard::declareKey( const hashed_string& name, BlackboardKeyHash hash, BlackboardValueKind kind )
    {
        const optional<uint32> index = findIndex( hash );
        if ( index.has_value() )
        {
            const Entry& entry = _listEntry[*index];
            if ( entry._kind != kind )
                SW_LOG_ERROR_ID( "Blackboard.KeyKindConflict", "blackboard key '%#' is declared twice with different kinds (%# and %#)", name.c_str(), static_cast<uint32>( entry._kind ), static_cast<uint32>( kind ) );
            SW_ASSERT( entry._kind == kind );
            return;
        }
        Entry entry{};
        entry._name = name;
        entry._hash = hash;
        entry._kind = kind;
        _listEntry.push_back( entry );
    }

    void Blackboard::declareByName( const hashed_string& name, BlackboardValueKind kind )
    {
        if ( name.empty() || kind == BlackboardValueKind::None )
        {
            SW_LOG_ERROR_ID( "Blackboard.KeyDeclarationIncomplete", "blackboard key '%#' needs a name and a kind other than None - it is not declared", name.c_str() );
            return;
        }
        declareKey( name, name.getHash(), kind );
    }

    optional<uint32> Blackboard::findIndex( BlackboardKeyHash hash ) const
    {
        for ( uint32 index = 0; index < static_cast<uint32>( _listEntry.size() ); ++index )
        {
            if ( _listEntry[index]._hash == hash )
                return index;
        }
        return nullopt;
    }

    optional<uint32> Blackboard::requireIndex( BlackboardKeyHash hash, const utf8* pName ) const
    {
        const optional<uint32> index = findIndex( hash );
        if ( index.has_value() == false )
            SW_LOG_ERROR_ID( "Blackboard.UndeclaredKey", "blackboard key '%#' is used but its owner never declared it (Blackboard::declare)", pName );
        SW_ASSERT( index.has_value() );
        return index;
    }

    const BlackboardValue* Blackboard::findDeclared( BlackboardKeyHash hash, const utf8* pName ) const
    {
        const optional<uint32> index = requireIndex( hash, pName );
        return index.has_value() ? &_listEntry[*index]._value : nullptr;
    }

    BlackboardValue* Blackboard::acquireValue( BlackboardKeyHash hash, const utf8* pName )
    {
        const optional<uint32> index = requireIndex( hash, pName );
        if ( index.has_value() == false )
            return nullptr;
        Entry& entry       = _listEntry[*index];
        entry._value._type = entry._kind;
        ++_revision;
        return &entry._value;
    }

    void Blackboard::clearAt( const optional<uint32>& index )
    {
        if ( index.has_value() == false )
            return;
        BlackboardValue& value = _listEntry[*index]._value;
        if ( value._type == BlackboardValueKind::None )
            return;
        value = BlackboardValue{};
        ++_revision;
    }

    bool Blackboard::isValueSet( const BlackboardValue* pValue )
    {
        if ( pValue == nullptr )
            return false;
        if ( pValue->_type == BlackboardValueKind::Object )
            return pValue->_object != 0;
        if ( pValue->_type == BlackboardValueKind::Bool )
            return pValue->_int != 0;
        return pValue->_type != BlackboardValueKind::None;
    }

    void Blackboard::clear()
    {
        for ( Entry& entry : _listEntry )
        {
            entry._value = BlackboardValue{};
        }
        ++_revision;
    }

    void Blackboard::shiftWorldOrigin( const float3& delta )
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._value._type == BlackboardValueKind::Vector )
                entry._value._vector = entry._value._vector + delta;
        }
    }

    void Blackboard::serializeState( StateIO& io, const WorldOrigin& origin )
    {
        struct SavedValue
        {
            hashed_string   _key{};
            BlackboardValue _value{};
        };
        vector<SavedValue> listSaved;
        if ( io.isWriting() )
        {
            vector<hashed_string> listKey;
            collectKeys( listKey ); // 이름순이라 같은 값이면 같은 바이트다
            for ( const hashed_string& key : listKey )
            {
                listSaved.push_back( SavedValue{ key, *findValue( key ) } );
            }
        }
        io.list( listSaved, sizeof( uint32 ) + sizeof( uint8 ), [&io, &origin]( SavedValue& saved )
        {
            BlackboardValue& value = saved._value;
            io.value( saved._key );
            io.enumValue( value._type, BlackboardValueKind::Object );
            switch ( value._type )
            {
                case BlackboardValueKind::None:
                {
                    break;
                }
                case BlackboardValueKind::Float:
                {
                    io.value( value._float );
                    break;
                }
                case BlackboardValueKind::Int:
                case BlackboardValueKind::Bool:
                {
                    io.value( value._int );
                    break;
                }
                case BlackboardValueKind::Vector:
                {
                    float3 position = origin.toAbsolute( value._vector );
                    io.value( position );
                    if ( io.isReading() )
                        value._vector = origin.toLocal( position );
                    break;
                }
                case BlackboardValueKind::Object:
                {
                    io.value( value._object );
                    break;
                }
            }
        } );
        if ( io.isWriting() || io.isOk() == false )
            return;
        bool bDeclared = true;
        for ( const SavedValue& saved : listSaved )
        {
            const optional<uint32> index = findIndexByName( saved._key );
            bDeclared                    = bDeclared && index.has_value() && _listEntry[*index]._kind == saved._value._type;
        }
        if ( io.check( bDeclared ) == false )
            return;
        for ( Entry& entry : _listEntry )
        {
            entry._value = BlackboardValue{};
        }
        for ( const SavedValue& saved : listSaved )
        {
            _listEntry[*findIndexByName( saved._key )]._value = saved._value;
        }
        ++_revision;
    }

    optional<uint32> Blackboard::findIndexByName( const hashed_string& name ) const
    {
        for ( uint32 index = 0; index < static_cast<uint32>( _listEntry.size() ); ++index )
        {
            if ( _listEntry[index]._name == name )
                return index;
        }
        return nullopt;
    }

    const BlackboardValue* Blackboard::findValue( const hashed_string& name ) const
    {
        const optional<uint32> index = findIndexByName( name );
        return index.has_value() ? &_listEntry[*index]._value : nullptr;
    }

    BlackboardValueKind Blackboard::getDeclaredKind( const hashed_string& name ) const
    {
        const optional<uint32> index = findIndexByName( name );
        return index.has_value() ? _listEntry[*index]._kind : BlackboardValueKind::None;
    }

    optional<float3> Blackboard::findPositionByName( const hashed_string& name ) const
    {
        const optional<uint32> index = findIndexByName( name );
        if ( index.has_value() == false || _listEntry[*index]._kind != BlackboardValueKind::Vector )
        {
            SW_LOG_ERROR_ID( "Blackboard.NotPositionKey", "blackboard key '%#' is not a declared position key", name.c_str() );
            return nullopt;
        }
        const BlackboardValue& value = _listEntry[*index]._value;
        return value._type == BlackboardValueKind::Vector ? optional<float3>{ value._vector } : nullopt;
    }

    bool Blackboard::setNumberByName( const hashed_string& name, float32 value )
    {
        const optional<uint32> index      = findIndexByName( name );
        Entry*                 pEntry     = index.has_value() ? &_listEntry[*index] : nullptr;
        const bool             bNumberKey = pEntry != nullptr && ( pEntry->_kind == BlackboardValueKind::Float || pEntry->_kind == BlackboardValueKind::Int || pEntry->_kind == BlackboardValueKind::Bool );
        if ( bNumberKey == false )
        {
            SW_LOG_ERROR_ID( "Blackboard.NotNumberKey", "blackboard key '%#' is not a declared number key", name.c_str() );
            return false;
        }
        // NaN 은 모든 비교를 거짓으로 만들고, int32 밖의 값을 정수로 바꾸는 것은 정의되지 않은 동작이다(트리의 `AddBlackboard` 가 쌓아 넘길 수 있다).
        constexpr float32 kInt32Bound = 2147483648.0f;
        const bool        bOutOfRange = pEntry->_kind == BlackboardValueKind::Int && ( value < -kInt32Bound || value >= kInt32Bound );
        if ( MathUtil::isFinite( value ) == false || bOutOfRange )
        {
            SW_LOG_ERROR_ID( "Blackboard.NumberOutOfRange", "blackboard key '%#' refused %# - the value must be finite and fit the key kind", name.c_str(), value );
            return false;
        }
        pEntry->_value._type = pEntry->_kind;
        if ( pEntry->_kind == BlackboardValueKind::Float )
            pEntry->_value._float = value;
        else if ( pEntry->_kind == BlackboardValueKind::Int )
            pEntry->_value._int = static_cast<int32>( value );
        else
            pEntry->_value._int = value != 0.0f ? 1 : 0;
        ++_revision;
        return true;
    }

    bool Blackboard::copyByName( const hashed_string& from, const hashed_string& to )
    {
        const optional<uint32> fromIndex     = findIndexByName( from );
        const optional<uint32> toIndex       = findIndexByName( to );
        const bool             bBothDeclared = fromIndex.has_value() && toIndex.has_value();
        if ( bBothDeclared == false || _listEntry[*fromIndex]._kind != _listEntry[*toIndex]._kind )
        {
            SW_LOG_ERROR_ID( "Blackboard.CopyKindMismatch", "blackboard copy '%#' -> '%#' needs two declared keys of the same kind", from.c_str(), to.c_str() );
            return false;
        }
        const BlackboardValue& source = _listEntry[*fromIndex]._value;
        if ( source._type == BlackboardValueKind::None )
            return false;
        _listEntry[*toIndex]._value = source;
        ++_revision;
        return true;
    }

    bool Blackboard::clearByName( const hashed_string& name )
    {
        const optional<uint32> index = findIndexByName( name );
        if ( index.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Blackboard.UndeclaredKey", "blackboard key '%#' is used but its owner never declared it (Blackboard::declare)", name.c_str() );
            return false;
        }
        clearAt( index );
        return true;
    }

    void Blackboard::collectKeys( vector<hashed_string>& outListKey ) const
    {
        outListKey.clear();
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._value._type != BlackboardValueKind::None )
                outListKey.push_back( entry._name );
        }
        VectorUtil::sort( outListKey, []( const hashed_string& left, const hashed_string& right )
        { return string_view( left.c_str() ) < string_view( right.c_str() ); } );
    }
} // namespace sw
