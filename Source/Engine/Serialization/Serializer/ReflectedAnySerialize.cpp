#include "pch.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"

#include "Foundation/Reflection/ReflectedAny.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct ReflectAnyInternal
        {
            static void writeReflectAnyBinary( const void* pPointer, vector<uint8>& listBuffer )
            {
                const ReflectedAny& any        = *static_cast<const ReflectedAny*>( pPointer );
                const string_view   fqn        = any._typeFqn.view();
                const uint32        nameLength = static_cast<uint32>( fqn.size() );
                const uint32        blobLength = static_cast<uint32>( any._bytes.size() );
                const uint8*        pNameBytes = reinterpret_cast<const uint8*>( &nameLength );
                const uint8*        pBlobBytes = reinterpret_cast<const uint8*>( &blobLength );

                listBuffer.reserve( listBuffer.size() + sizeof( uint32 ) * 2 + fqn.size() + any._bytes.size() );
                listBuffer.insert( listBuffer.end(), pNameBytes, pNameBytes + sizeof( uint32 ) );
                listBuffer.insert( listBuffer.end(), reinterpret_cast<const uint8*>( fqn.data() ),
                                   reinterpret_cast<const uint8*>( fqn.data() ) + fqn.size() );
                listBuffer.insert( listBuffer.end(), pBlobBytes, pBlobBytes + sizeof( uint32 ) );
                listBuffer.insert( listBuffer.end(), any._bytes.begin(), any._bytes.end() );
            }

            [[nodiscard]] static bool readReflectAnyBinary( void* pPointer, const uint8* pData, size_t size, size_t& offset )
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
                any._typeFqn = hashed_string::findInterned( typeName );
                any._bytes   = std::move( bytes );
                offset       = size - reader.getRemainingByteCount();
                return true;
            }

            static string writeReflectAnyText( const void* pPointer )
            {
                const ReflectedAny& any = *static_cast<const ReflectedAny*>( pPointer );
                // 텍스트 표현은 `타입FQN|16진수 바이트` 한 줄이다(JSON 오브젝트로 풀지 않는다).
                const string                             hex = HexUtil::encodeBytes( any._bytes.data(), any._bytes.size() );
                StringBuilder<constant::buffer::kMax128> sb;
                sb.append( any._typeFqn.view() ).append( '|' ).append( hex );
                return string{ sb.c_str(), sb.size() };
            }

            [[nodiscard]] static bool readReflectAnyText( void* pPointer, string_view str )
            {
                ReflectedAny& any = *static_cast<ReflectedAny*>( pPointer );
                any               = ReflectedAny{};
                const size_t bar  = str.find( '|' );
                if ( bar == string_view::npos )
                    return false;
                // 찾기만 한다 — 바이너리 읽기(위)와 같다. 파일의 모르는 타입 이름을 전역 이름 표에 넣지 않는다.
                any._typeFqn          = hashed_string::findInterned( str.substr( 0, bar ) );
                const string_view hex = str.substr( bar + 1 );
                return HexUtil::decodeBytes( hex, any._bytes );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ReflectedAny ReflectedAny::makeFrom( const TypeInfo& info, const void* pValue )
    {
        ReflectedAny any;
        if ( pValue == nullptr )
            return any;
        // 바이너리로 싣지 못한 값은 빈 값으로 돌려준다. 반쯤 쓴 바이트를 담으면 꺼낼 때 값이 빠진다. 실패는 직렬화기가 알린다.
        if ( BinarySerializer::serialize( pValue, info, any._bytes ) == false )
            return ReflectedAny{};
        any._typeFqn = info._fullyQualifiedName.empty() == false ? info._fullyQualifiedName : info._name;
        return any;
    }

    bool ReflectedAny::tryGetFrom( const TypeInfo& info, void* pOut ) const
    {
        if ( pOut == nullptr || empty() )
            return false;
        const hashed_string& expectedFqn =
            info._fullyQualifiedName.empty() == false ? info._fullyQualifiedName : info._name;
        if ( _typeFqn != expectedFqn )
            return false;
        return BinarySerializer::deserialize( pOut, info, _bytes.data(), _bytes.size() ).isRead();
    }

    void registerReflectAnyHandlers( SerializeContext& context )
    {
        const hashed_string typeName( "sw::ReflectedAny" );
        context.registerBinaryHandler( typeName, SW_DELEGATE_FUNCTION( SerializeContext::BinaryWriteFn, ReflectAnyInternal::writeReflectAnyBinary ),
                                       SW_DELEGATE_FUNCTION( SerializeContext::BinaryReadFn, ReflectAnyInternal::readReflectAnyBinary ) );
        context.registerTextHandler( typeName, SW_DELEGATE_FUNCTION( SerializeContext::TextWriteFn, ReflectAnyInternal::writeReflectAnyText ),
                                     SW_DELEGATE_FUNCTION( SerializeContext::TextReadFn, ReflectAnyInternal::readReflectAnyText ) );
        context.registerBinaryHandler( hashed_string( "ReflectedAny" ),
                                       SW_DELEGATE_FUNCTION( SerializeContext::BinaryWriteFn, ReflectAnyInternal::writeReflectAnyBinary ),
                                       SW_DELEGATE_FUNCTION( SerializeContext::BinaryReadFn, ReflectAnyInternal::readReflectAnyBinary ) );
        context.registerTextHandler( hashed_string( "ReflectedAny" ),
                                     SW_DELEGATE_FUNCTION( SerializeContext::TextWriteFn, ReflectAnyInternal::writeReflectAnyText ),
                                     SW_DELEGATE_FUNCTION( SerializeContext::TextReadFn, ReflectAnyInternal::readReflectAnyText ) );
    }
} // namespace sw
