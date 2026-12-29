#include "pch.h"

#include "Engine/Data/Serialization/Serializer/ReflectedAny.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct ReflectedAnyInternal
        {
            static void writeReflectedAnyBinary( const void* pPointer, vector<uint8>& listBuffer )
            {
                const ReflectedAny& any                = *static_cast<const ReflectedAny*>( pPointer );
                const string_view   fullyQualifiedName = any._typeFullyQualifiedName.view();
                ByteWriter          writer{ listBuffer };
                writer.reserve( sizeof( uint32 ) * 2 + fullyQualifiedName.size() + any._bytes.size() );
                // 읽는 쪽(readStringView · readByteVector)과 같은 길이 머리 꼴이다.
                writer.writeString( fullyQualifiedName );
                writer.writeByteVector( any._bytes );
            }

            [[nodiscard]] static bool readReflectedAnyBinary( void* pPointer, const uint8* pData, size_t size, size_t& offset )
            {
                ReflectedAny& any = *static_cast<ReflectedAny*>( pPointer );
                any               = ReflectedAny{};
                if ( offset > size )
                    return false;
                ByteReader        reader( pData + offset, size - offset );
                const string_view typeName = reader.readStringView();
                vector<uint8>     bytes    = reader.readByteVector();
                if ( reader.hasFailed() )
                    return false;
                // 찾기만 한다. 모르는 타입이면 None 으로 남는다(그 값은 어차피 풀 수 없다) — 파일의 이름을 intern 하지 않는다.
                any._typeFullyQualifiedName = hashed_string::findInterned( typeName );
                any._bytes                  = std::move( bytes );
                offset                      = size - reader.getRemainingByteCount();
                return true;
            }

            static string writeReflectedAnyText( const void* pPointer )
            {
                const ReflectedAny& any = *static_cast<const ReflectedAny*>( pPointer );
                // 텍스트 표현은 `타입 정규 이름|16진수 바이트` 한 줄이다(JSON 오브젝트로 풀지 않는다).
                const string                             hex = HexUtil::encodeBytes( any._bytes.data(), any._bytes.size() );
                StringBuilder<constant::buffer::kMax128> sb;
                sb.append( any._typeFullyQualifiedName.view() ).append( '|' ).append( hex );
                return string{ sb.c_str(), sb.size() };
            }

            [[nodiscard]] static bool readReflectedAnyText( void* pPointer, string_view str )
            {
                ReflectedAny& any = *static_cast<ReflectedAny*>( pPointer );
                any               = ReflectedAny{};
                const size_t bar  = str.find( '|' );
                if ( bar == string_view::npos )
                    return false;
                // 찾기만 한다 — 바이너리 읽기(위)와 같다. 파일의 모르는 타입 이름을 전역 이름 표에 넣지 않는다.
                any._typeFullyQualifiedName = hashed_string::findInterned( str.substr( 0, bar ) );
                const string_view hex       = str.substr( bar + 1 );
                return HexUtil::decodeBytes( hex, any._bytes );
            }
        };
    } // namespace

    ReflectedAny ReflectedAny::makeFrom( const TypeInfo& info, const void* pValue )
    {
        ReflectedAny any;
        if ( pValue == nullptr )
            return any;
        // 바이너리로 싣지 못한 값은 빈 값으로 돌려준다. 반쯤 쓴 바이트를 담으면 꺼낼 때 값이 빠진다. 실패는 직렬화기가 알린다.
        if ( BinarySerializer::serialize( pValue, info, any._bytes ) == false )
            return ReflectedAny{};
        any._typeFullyQualifiedName = info._fullyQualifiedName.empty() == false ? info._fullyQualifiedName : info._name;
        return any;
    }

    bool ReflectedAny::tryGetFrom( const TypeInfo& info, void* pOut ) const
    {
        if ( pOut == nullptr || empty() )
            return false;
        const hashed_string& expectedFullyQualifiedName =
            info._fullyQualifiedName.empty() == false ? info._fullyQualifiedName : info._name;
        if ( _typeFullyQualifiedName != expectedFullyQualifiedName )
            return false;
        return BinarySerializer::deserialize( pOut, info, _bytes.data(), _bytes.size() ).isRead();
    }

    void ReflectedAny::registerHandlers( SerializeContext& context )
    {
        // 이름공간이 붙은 이름과 짧은 이름이 같은 처리기를 받는다.
        for ( const utf8* const pTypeName : { "sw::ReflectedAny", "ReflectedAny" } )
        {
            const hashed_string typeName( pTypeName );
            context.registerBinaryHandler( typeName, SW_DELEGATE_FUNCTION( SerializeContext::BinaryWriteFunction, ReflectedAnyInternal::writeReflectedAnyBinary ),
                                           SW_DELEGATE_FUNCTION( SerializeContext::BinaryReadFunction, ReflectedAnyInternal::readReflectedAnyBinary ) );
            context.registerTextHandler( typeName, SW_DELEGATE_FUNCTION( SerializeContext::TextWriteFunction, ReflectedAnyInternal::writeReflectedAnyText ),
                                         SW_DELEGATE_FUNCTION( SerializeContext::TextReadFunction, ReflectedAnyInternal::readReflectedAnyText ) );
        }
    }
} // namespace sw
