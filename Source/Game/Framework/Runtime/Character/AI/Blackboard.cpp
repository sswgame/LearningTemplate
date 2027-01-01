#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Blackboard.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Diagnostics/Observability/IStateChangeListener.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    namespace
    {
        /** @brief 값 종류 하나의 비교 수치 · 디버거 글 · 저장 칸 · 값 있음 · 수 쓰기입니다. */
        struct BlackboardValueRow
        {
            float32 ( *_pComputeNumeric )( const Blackboard::Value& value );
            void ( *_pFormat )( const Blackboard::Value& value, fixed_string<constant::buffer::kMax128>& outText );
            void ( *_pSerialize )( StateIO& io, Blackboard::Value& inoutValue, const WorldOrigin& origin );
            bool ( *_pIsSet )( const Blackboard::Value& value );
            /** @brief 수를 값 칸에 넣습니다. 칸 형식을 넘는 수면 값을 두고 false. 수 키가 아닌 종류는 nullptr. */
            bool ( *_pTryAssignNumber )( Blackboard::Value& inoutValue, float32 number );
        };

        struct BlackboardValueOps
        {
            static float32 computeNone( const Blackboard::Value& ) { return 0.0f; }
            static float32 computeFloat( const Blackboard::Value& value ) { return value._float; }
            static float32 computeInt( const Blackboard::Value& value ) { return static_cast<float32>( value._int ); }
            static float32 computeVector( const Blackboard::Value& value ) { return value._vector.getLength(); }
            static float32 computeObject( const Blackboard::Value& value ) { return value._object != 0 ? 1.0f : 0.0f; }

            static void formatNone( const Blackboard::Value&, fixed_string<constant::buffer::kMax128>& outText ) { formatstring( outText, "-" ); }
            static void formatFloat( const Blackboard::Value& value, fixed_string<constant::buffer::kMax128>& outText ) { formatstring( outText, "%#", value._float ); }
            static void formatInt( const Blackboard::Value& value, fixed_string<constant::buffer::kMax128>& outText ) { formatstring( outText, "%#", value._int ); }
            static void formatBool( const Blackboard::Value& value, fixed_string<constant::buffer::kMax128>& outText ) { formatstring( outText, "%#", value._int != 0 ? "true" : "false" ); }
            static void formatVector( const Blackboard::Value& value, fixed_string<constant::buffer::kMax128>& outText )
            {
                formatstring( outText, "(%#, %#, %#)", value._vector._x, value._vector._y, value._vector._z );
            }
            static void formatObject( const Blackboard::Value& value, fixed_string<constant::buffer::kMax128>& outText ) { formatstring( outText, "#%#", value._object ); }

            static void serializeNone( StateIO&, Blackboard::Value&, const WorldOrigin& ) {}
            static void serializeFloat( StateIO& io, Blackboard::Value& inoutValue, const WorldOrigin& ) { io.value( inoutValue._float ); }
            static void serializeInt( StateIO& io, Blackboard::Value& inoutValue, const WorldOrigin& ) { io.value( inoutValue._int ); }
            static void serializeVector( StateIO& io, Blackboard::Value& inoutValue, const WorldOrigin& origin )
            {
                float3 position = origin.toAbsolute( inoutValue._vector );
                io.value( position );
                if ( io.isReading() )
                    inoutValue._vector = origin.toLocal( position );
            }
            static void serializeObject( StateIO& io, Blackboard::Value& inoutValue, const WorldOrigin& ) { io.objectID( inoutValue._object ); }

            static bool isNeverSet( const Blackboard::Value& ) { return false; }
            static bool isAlwaysSet( const Blackboard::Value& ) { return true; }
            static bool isBoolSet( const Blackboard::Value& value ) { return value._int != 0; }
            static bool isObjectSet( const Blackboard::Value& value ) { return value._object != 0; }

            static bool tryAssignFloat( Blackboard::Value& inoutValue, float32 number )
            {
                inoutValue._float = number;
                return true;
            }
            static bool tryAssignInt( Blackboard::Value& inoutValue, float32 number )
            {
                // int32 밖의 값을 정수로 바꾸는 것은 정의되지 않은 동작이다(트리의 `AddBlackboard` 가 쌓아 넘길 수 있다).
                constexpr float32 kInt32Bound = 2147483648.0f;
                if ( number < -kInt32Bound || number >= kInt32Bound )
                    return false;
                inoutValue._int = static_cast<int32>( number );
                return true;
            }
            static bool tryAssignBool( Blackboard::Value& inoutValue, float32 number )
            {
                inoutValue._int = number != 0.0f ? 1 : 0;
                return true;
            }
        };

        using BlackboardOps                                                                 = BlackboardValueOps;
        constexpr EnumArray<BlackboardValueType, BlackboardValueRow> kArrBlackboardValueRow = EnumArray<BlackboardValueType, BlackboardValueRow>::makeKeyed( {
            {  BlackboardValueType::None,                            { &BlackboardOps::computeNone, &BlackboardOps::formatNone, &BlackboardOps::serializeNone, &BlackboardOps::isNeverSet, nullptr }},
            { BlackboardValueType::Float, { &BlackboardOps::computeFloat, &BlackboardOps::formatFloat, &BlackboardOps::serializeFloat, &BlackboardOps::isAlwaysSet, &BlackboardOps::tryAssignFloat }},
            {   BlackboardValueType::Int,         { &BlackboardOps::computeInt, &BlackboardOps::formatInt, &BlackboardOps::serializeInt, &BlackboardOps::isAlwaysSet, &BlackboardOps::tryAssignInt }},
            {  BlackboardValueType::Bool,         { &BlackboardOps::computeInt, &BlackboardOps::formatBool, &BlackboardOps::serializeInt, &BlackboardOps::isBoolSet, &BlackboardOps::tryAssignBool }},
            {BlackboardValueType::Vector,                     { &BlackboardOps::computeVector, &BlackboardOps::formatVector, &BlackboardOps::serializeVector, &BlackboardOps::isAlwaysSet, nullptr }},
            {BlackboardValueType::Object,                     { &BlackboardOps::computeObject, &BlackboardOps::formatObject, &BlackboardOps::serializeObject, &BlackboardOps::isObjectSet, nullptr }},
        } );
    } // namespace

    float32 Blackboard::Value::computeNumeric() const
    {
        return kArrBlackboardValueRow[_type]._pComputeNumeric( *this );
    }

    fixed_string<constant::buffer::kMax128> Blackboard::Value::formatText() const
    {
        fixed_string<constant::buffer::kMax128> text;
        kArrBlackboardValueRow[_type]._pFormat( *this, text );
        return text;
    }

    bool Blackboard::Value::isNumberType( BlackboardValueType type )
    {
        return kArrBlackboardValueRow[type]._pTryAssignNumber != nullptr;
    }

    Blackboard::Blackboard()
        : _listEntry{}
        , _pOwner{ nullptr }
    {
    }

    Blackboard::Blackboard( const GameObject& owner )
        : _listEntry{}
        , _pOwner{ &owner }
    {
    }

    void Blackboard::declareKey( const hashed_string& name, NameHash hash, BlackboardValueType type )
    {
        const optional<uint32> index = findIndex( hash );
        if ( index.has_value() )
        {
            const Entry& entry = _listEntry[*index];
            if ( entry._type != type )
                SW_LOG_ERROR_ID( "Blackboard.KeyTypeConflict", "blackboard key '%#' is declared twice with different types (%# and %#)", name.c_str(), static_cast<uint32>( entry._type ), static_cast<uint32>( type ) );
            SW_ASSERT( entry._type == type );
            return;
        }
        Entry entry{};
        entry._name = name;
        entry._hash = hash;
        entry._type = type;
        _listEntry.push_back( entry );
    }

    void Blackboard::declareByName( const hashed_string& name, BlackboardValueType type )
    {
        if ( name.empty() || type == BlackboardValueType::None )
        {
            SW_LOG_ERROR_ID( "Blackboard.KeyDeclarationIncomplete", "blackboard key '%#' needs a name and a type other than None - it is not declared", name.c_str() );
            return;
        }
        declareKey( name, name.getHash(), type );
    }

    optional<uint32> Blackboard::findIndex( NameHash hash ) const
    {
        return VectorUtil::findIndexBy<&Entry::_hash, uint32>( _listEntry, hash );
    }

    optional<uint32> Blackboard::requireIndex( NameHash hash, const utf8* pName ) const
    {
        const optional<uint32> index = findIndex( hash );
        if ( index.has_value() == false )
            SW_LOG_ERROR_ID( "Blackboard.UndeclaredKey", "blackboard key '%#' is used but its owner never declared it (Blackboard::declare)", pName );
        SW_ASSERT( index.has_value() );
        return index;
    }

    const Blackboard::Value* Blackboard::findDeclared( NameHash hash, const utf8* pName ) const
    {
        const optional<uint32> index = requireIndex( hash, pName );
        return index.has_value() ? &_listEntry[*index]._value : nullptr;
    }

    void Blackboard::writeDeclared( NameHash hash, const utf8* pName, const Value& value )
    {
        const optional<uint32> index = requireIndex( hash, pName );
        if ( index.has_value() == false )
            return;
        Entry& entry = _listEntry[*index];
        Value  typed = value;
        typed._type  = entry._type;
        assignValue( entry, typed );
    }

    void Blackboard::assignValue( Entry& entry, const Value& value )
    {
        const string_view       ownerName = _pOwner != nullptr ? _pOwner->getName().view() : string_view{};
        const ScopedStateChange change( StateChangeType::Blackboard, this, ownerName, entry._name, [&entry]
        { return string( entry._value.formatText().view() ); } );
        entry._value = value;
    }

    void Blackboard::clearAt( const optional<uint32> index )
    {
        if ( index.has_value() )
            assignValue( _listEntry[*index], Value{} );
    }

    bool Blackboard::Value::isSet() const
    {
        return kArrBlackboardValueRow[_type]._pIsSet( *this );
    }

    void Blackboard::clear()
    {
        for ( Entry& entry : _listEntry )
        {
            assignValue( entry, Value{} );
        }
    }

    void Blackboard::shiftWorldOrigin( const float3& delta )
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._value._type == BlackboardValueType::Vector )
                entry._value._vector = entry._value._vector + delta;
        }
    }

    void Blackboard::serializeState( StateIO& io, const WorldOrigin& origin )
    {
        struct SavedValue
        {
            hashed_string _key{};
            Value         _value{};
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
            Value& value = saved._value;
            io.value( saved._key );
            io.enumValue( value._type );
            kArrBlackboardValueRow[value._type]._pSerialize( io, value, origin );
        } );
        if ( io.isWriting() || io.isOk() == false )
            return;
        const bool bDeclared = VectorUtil::allOf( listSaved, [this]( const SavedValue& saved )
        {
            const optional<uint32> index = findIndexByName( saved._key );
            return index.has_value() && _listEntry[*index]._type == saved._value._type;
        } );
        if ( io.validate( bDeclared ) == false )
            return;
        for ( Entry& entry : _listEntry )
        {
            entry._value = Value{};
        }
        for ( const SavedValue& saved : listSaved )
        {
            _listEntry[*findIndexByName( saved._key )]._value = saved._value;
        }
    }

    optional<uint32> Blackboard::findIndexByName( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&Entry::_name, uint32>( _listEntry, name );
    }

    const Blackboard::Value* Blackboard::findValue( const hashed_string& name ) const
    {
        const optional<uint32> index = findIndexByName( name );
        return index.has_value() ? &_listEntry[*index]._value : nullptr;
    }

    BlackboardValueType Blackboard::getDeclaredType( const hashed_string& name ) const
    {
        const optional<uint32> index = findIndexByName( name );
        return index.has_value() ? _listEntry[*index]._type : BlackboardValueType::None;
    }

    optional<float3> Blackboard::findPositionByName( const hashed_string& name ) const
    {
        const optional<uint32> index = findIndexByName( name );
        if ( index.has_value() == false || _listEntry[*index]._type != BlackboardValueType::Vector )
        {
            SW_LOG_ERROR_ID( "Blackboard.NotPositionKey", "blackboard key '%#' is not a declared position key", name.c_str() );
            return nullopt;
        }
        const Value& value = _listEntry[*index]._value;
        return value._type == BlackboardValueType::Vector ? optional<float3>{ value._vector } : nullopt;
    }

    bool Blackboard::setNumberByName( const hashed_string& name, float32 value )
    {
        const optional<uint32> index      = findIndexByName( name );
        Entry*                 pEntry     = index.has_value() ? &_listEntry[*index] : nullptr;
        const bool             bNumberKey = pEntry != nullptr && Value::isNumberType( pEntry->_type );
        if ( bNumberKey == false )
        {
            SW_LOG_ERROR_ID( "Blackboard.NotNumberKey", "blackboard key '%#' is not a declared number key", name.c_str() );
            return false;
        }
        // NaN 은 모든 비교를 거짓으로 만든다. 칸 형식을 넘는 수는 줄의 수 쓰기가 거절한다.
        Value      written{};
        const bool bAssigned = MathUtil::isFinite( value ) && kArrBlackboardValueRow[pEntry->_type]._pTryAssignNumber( written, value );
        if ( bAssigned == false )
        {
            SW_LOG_ERROR_ID( "Blackboard.NumberOutOfRange", "blackboard key '%#' refused %# - the value must be finite and fit the key type", name.c_str(), value );
            return false;
        }
        written._type = pEntry->_type;
        assignValue( *pEntry, written );
        return true;
    }

    bool Blackboard::copyByName( const hashed_string& from, const hashed_string& to )
    {
        const optional<uint32> fromIndex     = findIndexByName( from );
        const optional<uint32> toIndex       = findIndexByName( to );
        const bool             bBothDeclared = fromIndex.has_value() && toIndex.has_value();
        if ( bBothDeclared == false || _listEntry[*fromIndex]._type != _listEntry[*toIndex]._type )
        {
            SW_LOG_ERROR_ID( "Blackboard.CopyTypeMismatch", "blackboard copy '%#' -> '%#' needs two declared keys of the same type", from.c_str(), to.c_str() );
            return false;
        }
        const Value& source = _listEntry[*fromIndex]._value;
        if ( source._type == BlackboardValueType::None )
            return false;
        assignValue( _listEntry[*toIndex], source );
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
            if ( entry._value._type != BlackboardValueType::None )
                outListKey.push_back( entry._name );
        }
        VectorUtil::sort( outListKey, HashedStringLexicalLess{} );
    }
} // namespace sw
