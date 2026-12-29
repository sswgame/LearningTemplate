/**
 * @file ReflectValueOps.h
 * @brief 값 하나로 싣는 형식(`REFLECT( Value )`)의 함수 표입니다. 이진 · 저장 글 · 사람용 글 · 상태 해시가 형식을 모른 채 이 표로 값을 다룹니다.
 * @details 보통의 `REFLECT` 구조체는 안쪽 칸으로 풀어 싣는다. 칸을 드러내지 않는 값(오브젝트 핸들)을 그렇게 올리면 칸이 0 개라 저장은 빈 객체가 되고 상태 해시에서는 조용히 빠진다.
 *          `TypeInfo::_pValueOps` 가 이 표를 가리키는 형식은 구조체가 아니라 잎이다(`TypeInfo::isStruct`). 언리얼 `TStructOpsTypeTraits` 의 `WithSerializer` · `WithExportTextItem` 과 같은 자리다.
 *          표는 함수 포인터라 가상 호출이 없고, 생성 코드가 형식마다 상수 하나를 낸다. 생성 코드와 표를 부르는 .cpp 만 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/ByteReader.h"

#include "Foundation/Reflection/ReflectionFwd.h"

namespace sw
{
    /** @brief 값 형식 하나의 함수 표입니다. 값 주소는 그 형식의 값 자체를 가리킵니다(프로퍼티 오프셋을 더한 뒤). */
    struct ReflectValueOps
    {
        /** @brief 값의 바이트를 @p outBytes 끝에 붙입니다. 앞 내용은 그대로 둡니다. */
        void ( *_pWriteBinary )( const void* pValue, vector<uint8>& outBytes );
        /** @brief @p inoutOffset 부터 값을 읽고 읽은 만큼 옮깁니다. 바이트가 모자라면 false 이고 값과 오프셋은 그대로입니다. */
        bool ( *_pReadBinary )( void* pValue, const uint8* pData, size_t size, size_t& inoutOffset );
        /** @brief 저장 글입니다(`T::toText`). 짝은 `_pAssign` 입니다. */
        string ( *_pToText )( const void* pValue );
        /** @brief 저장 글을 읽습니다(`T::assign`). 읽지 못하면 false 이고 값은 그대로입니다. */
        bool ( *_pAssign )( void* pValue, string_view text );
        /** @brief 사람이 읽는 글입니다(`T::toString`). 다시 읽지 않습니다. */
        string ( *_pToString )( const void* pValue );
        /** @brief 상태 해시에 접습니다(`T::hashState`). 그 함수가 없는 형식이면 nullptr 이고, 상태 칸에 두면 해시가 멈춥니다. */
        void ( *_pHashState )( Hasher& inoutHasher, const void* pValue, const StateHashContextBase& context );
    };

    /**
     * @brief @p T 의 `ReflectValueOps` 입니다. 생성 코드가 `REFLECT( Value )` 형식마다 `&ReflectValueOpsOf<T>::kOps` 를 적습니다.
     * @details @p T 가 낼 멤버는 `string toText() const` · `bool assign( string_view )` · `string toString() const` 셋이고, 상태 칸에 둘 형식은
     *          `void hashState( Hasher&, const StateHashContextBase& ) const` 를 더 낸다. 이진은 메모리 바이트 그대로다.
     */
    template <typename T>
    struct ReflectValueOpsOf
    {
    private:
        static_assert( std::is_trivially_copyable_v<T> && std::has_unique_object_representations_v<T>, "REFLECT( Value ) 는 메모리 바이트를 그대로 싣는다 - 빈틈 · 실수 · 소유 멤버가 없어야 한다" );

        template <typename TValue, typename = void>
        struct HasHashState : std::false_type
        {
        };
        template <typename TValue>
        struct HasHashState<TValue, std::void_t<decltype( std::declval<const TValue&>().hashState( std::declval<Hasher&>(), std::declval<const StateHashContextBase&>() ) )>> : std::true_type
        {
        };

        static void writeBinary( const void* pValue, vector<uint8>& outBytes )
        {
            ByteWriter{ outBytes }.writePod( *static_cast<const T*>( pValue ) );
        }

        [[nodiscard]] static bool readBinary( void* pValue, const uint8* pData, const size_t size, size_t& inoutOffset )
        {
            ByteReader reader{ pData, size };
            if ( reader.skipBytes( inoutOffset ) == false )
                return false;
            const T value = reader.readPod<T>();
            if ( reader.hasFailed() )
                return false;
            *static_cast<T*>( pValue ) = value;
            inoutOffset                = reader.getOffset();
            return true;
        }

        [[nodiscard]] static string toText( const void* pValue ) { return static_cast<const T*>( pValue )->toText(); }
        [[nodiscard]] static bool   assign( void* pValue, const string_view text ) { return static_cast<T*>( pValue )->assign( text ); }
        [[nodiscard]] static string toString( const void* pValue ) { return static_cast<const T*>( pValue )->toString(); }

        static void hashState( Hasher& inoutHasher, const void* pValue, const StateHashContextBase& context )
        {
            if constexpr ( HasHashState<T>::value )
                static_cast<const T*>( pValue )->hashState( inoutHasher, context );
        }

    public:
        static constexpr ReflectValueOps kOps{ &writeBinary, &readBinary, &toText, &assign, &toString, HasHashState<T>::value ? &hashState : nullptr };
    };
} // namespace sw
