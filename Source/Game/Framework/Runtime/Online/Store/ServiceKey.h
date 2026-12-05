/**
 * @file ServiceKey.h
 * @brief 표마다 모양이 정해진 서비스 저장소 키(`ServiceKey<TShape>`)입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <limits>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sw
{
    /** @brief `ServiceKey` 의 모양 글(`kLayout`)을 읽고 칸을 붙이거나 꺼내는 도우미입니다. 직접 부르지 않는다. */
    struct ServiceKeyLayout
    {
        enum class Kind : uint8
        {
            Hex,   ///< 64 비트 부호 없는 정수. "%x" 칸(16진 16자)만 받는다
            Hex32, ///< 32 비트 이하 부호 없는 정수. "%x" 칸과 "%h" 칸(16진 8자)을 받는다
            Time,  ///< "%t": 유닉스 시각. 음수는 0 으로 붙여 16진 16자(키 순서가 시각 순서다)
            Text   ///< "%s": 글 그대로. 뒤따르는 구분 글자를 담지 못한다(읽기가 거기서 칸을 끊는다)
        };

        template <typename U>
        struct IsUnsignedPart : std::bool_constant<std::is_integral_v<U> && std::is_unsigned_v<U> && std::is_same_v<U, bool> == false>
        {
        };

        /** @brief @p T 가 칸 값이 될 수 있으면 true 입니다. 생성자가 칸 값만 받게 해 복사 · `optional` 변환이 그 생성자로 새지 않게 한다. */
        template <typename T>
        static constexpr bool kIsPart = std::disjunction_v<std::is_same<std::decay_t<T>, UnixMilliseconds>, IsUnsignedPart<std::decay_t<T>>,
                                                           std::is_convertible<const std::decay_t<T>&, string_view>>;

        template <typename T>
        static constexpr Kind getKind()
        {
            using U = std::decay_t<T>;
            if constexpr ( std::is_same_v<U, UnixMilliseconds> )
            {
                return Kind::Time;
            }
            else if constexpr ( IsUnsignedPart<U>::value )
            {
                return sizeof( U ) <= sizeof( uint32 ) ? Kind::Hex32 : Kind::Hex;
            }
            else
            {
                // 부호 있는 정수는 받지 않는다. 음수가 16진 끝 값이 되어 키 순서가 뒤집히므로 시각은 UnixMilliseconds 로, 수는 부호 없이 넘긴다.
                static_assert( std::is_convertible_v<const U&, string_view>, "a service key part is an unsigned integer, a UnixMilliseconds or text" );
                return Kind::Text;
            }
        }

        /** @brief 칸 표시 글자 @p mark 가 값 종류 @p kind 를 받으면 true 입니다. */
        static constexpr bool canHold( utf8 mark, Kind kind )
        {
            switch ( mark )
            {
                case 'x':
                    return kind == Kind::Hex || kind == Kind::Hex32;
                case 'h':
                    return kind == Kind::Hex32;
                case 't':
                    return kind == Kind::Time;
                case 's':
                    return kind == Kind::Text;
                default:
                    return false;
            }
        }

        /**
         * @brief 모양 글 @p pLayout 의 칸 표시가 인자 @p TArgs 의 수 · 종류와 같으면 true 입니다(컴파일 때 본다).
         * @param bWhole false 면 앞 칸만 맞춘다(`makePrefix`). 인자 뒤에 칸이 더 있어도 된다.
         */
        template <typename... TArgs>
        static constexpr bool matches( const utf8* pLayout, bool bWhole = true )
        {
            const Kind arrKind[] = { getKind<TArgs>()..., Kind::Text }; // 끝 칸은 인자가 없을 때 빈 배열을 피하는 자리다
            size_t     index     = 0;
            for ( ; *pLayout != '\0'; ++pLayout )
            {
                if ( *pLayout != '%' )
                    continue;
                if ( index == sizeof...( TArgs ) )
                    return bWhole == false;
                ++pLayout;
                if ( canHold( *pLayout, arrKind[index] ) == false )
                    return false;
                ++index;
            }
            return index == sizeof...( TArgs );
        }

        /** @brief 글 칸("%s")마다 뒤에 구분 글자가 있거나 모양이 끝나면 true 입니다. 글 칸 바로 뒤에 칸이 오면 읽기가 경계를 모른다. */
        static constexpr bool isReadable( const utf8* pLayout )
        {
            for ( ; *pLayout != '\0'; ++pLayout )
            {
                if ( pLayout[0] == '%' && pLayout[1] == 's' && pLayout[2] == '%' )
                    return false;
            }
            return true;
        }

        /** @brief 다음 칸 표시 앞까지의 글자를 붙입니다. 표시가 없으면 끝까지 붙입니다. */
        static void appendLiteral( string& outKey, const utf8*& inoutLayout )
        {
            for ( ; *inoutLayout != '\0' && *inoutLayout != '%'; ++inoutLayout )
            {
                outKey.push_back( *inoutLayout );
            }
        }

        /** @brief 칸 표시 "%?" 를 지나고 그 표시 글자를 돌려줍니다. */
        static utf8 takeMark( const utf8*& inoutLayout )
        {
            const utf8 mark = inoutLayout[1];
            inoutLayout += 2;
            return mark;
        }

        /** @brief 칸 하나를 붙입니다. 글 칸이 뒤따르는 구분 글자를 담았으면 false 입니다(붙이기는 한다). */
        template <typename T>
        [[nodiscard]] static bool appendPart( string& outKey, const utf8*& inoutLayout, const T& value )
        {
            appendLiteral( outKey, inoutLayout );
            [[maybe_unused]] const utf8 mark  = takeMark( inoutLayout );
            constexpr Kind              kKind = getKind<T>();
            if constexpr ( kKind == Kind::Time )
            {
                ServiceKeyUtil::appendHex64( outKey, static_cast<uint64>( value.count() < 0 ? 0 : value.count() ) );
            }
            else if constexpr ( kKind == Kind::Text )
            {
                const string_view text( value );
                outKey.append( text );
                return *inoutLayout == '\0' || text.find( *inoutLayout ) == string_view::npos;
            }
            else if ( mark == 'h' )
            {
                ServiceKeyUtil::appendHex32( outKey, static_cast<uint32>( value ) );
            }
            else
            {
                ServiceKeyUtil::appendHex64( outKey, static_cast<uint64>( value ) );
            }
            return true;
        }

        /** @brief @p key 의 @p inoutPosition 부터 다음 칸 표시 앞까지가 모양 글자와 같으면 지납니다. */
        [[nodiscard]] static bool readLiteral( string_view key, size_t& inoutPosition, const utf8*& inoutLayout )
        {
            for ( ; *inoutLayout != '\0' && *inoutLayout != '%'; ++inoutLayout, ++inoutPosition )
            {
                if ( inoutPosition >= key.size() || key[inoutPosition] != *inoutLayout )
                    return false;
            }
            return true;
        }

        /** @brief 칸 하나를 꺼냅니다. 모양과 다르거나 값이 @p T 에 들지 않으면 false 입니다. */
        template <typename T>
        [[nodiscard]] static bool readPart( string_view key, size_t& inoutPosition, const utf8*& inoutLayout, T& outValue )
        {
            if ( readLiteral( key, inoutPosition, inoutLayout ) == false )
                return false;
            [[maybe_unused]] const utf8 mark  = takeMark( inoutLayout );
            constexpr Kind              kKind = getKind<T>();
            if constexpr ( kKind == Kind::Text )
            {
                const size_t end = *inoutLayout == '\0' ? key.size() : key.find( *inoutLayout, inoutPosition );
                if ( end == string_view::npos )
                    return false;
                outValue      = T( key.substr( inoutPosition, end - inoutPosition ) );
                inoutPosition = end;
                return true;
            }
            else
            {
                const size_t width = static_cast<size_t>( mark == 'h' ? ServiceKeyUtil::kHex32Width : ServiceKeyUtil::kHexWidth );
                if ( key.size() - inoutPosition < width )
                    return false;
                const string_view digits  = key.substr( inoutPosition, width );
                uint64            value   = 0;
                uint32            value32 = 0;
                const bool        bRead   = mark == 'h' ? ServiceKeyUtil::parseHex32( digits, value32 ) : ServiceKeyUtil::parseHex64( digits, value );
                if ( bRead == false )
                    return false;
                if ( mark == 'h' )
                    value = value32;
                inoutPosition += width;
                if constexpr ( kKind == Kind::Time )
                {
                    // 만들기는 음수를 0 으로 붙이므로 int64 밖 값은 만든 키가 아니다
                    if ( value > static_cast<uint64>( std::numeric_limits<int64>::max() ) )
                        return false;
                    outValue = T{ static_cast<int64>( value ) };
                }
                else
                {
                    if ( value > static_cast<uint64>( std::numeric_limits<T>::max() ) )
                        return false;
                    outValue = static_cast<T>( value );
                }
                return true;
            }
        }
    };

    /**
     * @class ServiceKey
     * @brief 표 하나의 저장소 키입니다. 접두 · 칸 · 구분 글자는 @p TShape 의 `kLayout` 한 줄로 정하고, 만들기 · 읽기 · 열거 접두가 모두 그 한 줄을 쓴다.
     * @details `kLayout` 의 "%x" 는 부호 없는 정수(16진 16자), "%h" 는 32 비트 이하 부호 없는 정수(16진 8자), "%t" 는 유닉스 시각(음수는 0), "%s" 는 글이고 나머지 글자는 그대로 붙는다.
     *          인자 수 · 종류가 모양과 다르면 컴파일되지 않고, 표마다 형식이 달라 다른 표의 키를 섞어 넘기지 못한다(DynamoDB 키 스키마, 언리얼 `FUniqueNetId` 처럼 종류가 붙은 키).
     *          저장된 키의 칸은 `tryParse` 로 꺼낸다. 글 칸은 뒤따르는 구분 글자까지라 그 글자를 담은 글은 읽히지 않는다. 남이 준 글을 넣을 때는 `tryMake` 가 그런 글을 거절한다.
     * @code
     *   struct SocialLinkKeyShape { static constexpr const utf8* kLayout = "%x/%x"; }; // <주인>/<상대>
     *   using SocialLinkKey = ServiceKey<SocialLinkKeyShape>;
     *   transaction.erase( table, SocialLinkKey{ ownerID, otherID }.view() );
     *   uint64 owner = 0;
     *   uint64 other = 0;
     *   if ( SocialLinkKey::tryParse( record._key, owner, other ) ) { ... }
     * @endcode
     */
    template <typename TShape>
    class ServiceKey
    {
    public:
        /** @brief 칸을 채워 키를 만듭니다. 글 칸에 구분 글자가 들 수 있으면 `tryMake` 를 쓴다. */
        template <typename... TArgs, std::enable_if_t<( ServiceKeyLayout::kIsPart<TArgs> && ... ), int32> = 0>
        explicit ServiceKey( const TArgs&... args )
            : _key{}
        {
            (void)build( args... );
        }

        /** @brief 칸을 채워 키를 만듭니다. 글 칸이 뒤따르는 구분 글자를 담으면 레이아웃 오류라 없음입니다. */
        template <typename... TArgs>
        [[nodiscard]] static optional<ServiceKey> tryMake( const TArgs&... args )
        {
            ServiceKey key{ EmptyTag{} };
            if ( key.build( args... ) == false )
                return nullopt;
            return key;
        }

        /** @brief 저장된 키 @p key 에서 칸을 꺼냅니다. 모양과 다르면 false 이고 출력은 그대로입니다. 글 칸은 `string_view`(@p key 를 가리킨다) 또는 `string` 으로 받는다. */
        template <typename... TArgs>
        [[nodiscard]] static bool tryParse( string_view key, TArgs&... outArgs )
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout ), "the outputs do not match the key layout of this table" );
            static_assert( ServiceKeyLayout::isReadable( TShape::kLayout ), "a text part must be followed by a literal character or end the layout" );
            std::tuple<TArgs...> values{};
            if ( readAll( key, values, std::index_sequence_for<TArgs...>{} ) == false )
                return false;
            std::tie( outArgs... ) = std::move( values );
            return true;
        }

        /** @brief 앞 칸 @p args 와 그 뒤 구분 글자까지의 접두입니다. 저장소 열거(`readPage` · `erasePrefix`)에 넘긴다. 인자가 없으면 모양의 앞 글자다. */
        template <typename... TArgs>
        [[nodiscard]] static string makePrefix( const TArgs&... args )
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout, false ), "the arguments do not match the leading parts of this table's key layout" );
            string      prefix;
            const utf8* pLayout = TShape::kLayout;
            ( (void)ServiceKeyLayout::appendPart( prefix, pLayout, args ), ... );
            ServiceKeyLayout::appendLiteral( prefix, pLayout );
            return prefix;
        }

        [[nodiscard]] string_view   view() const { return _key; }
        [[nodiscard]] const string& str() const { return _key; }

    private:
        struct EmptyTag
        {
        };

        explicit ServiceKey( EmptyTag )
            : _key{}
        {
        }

        template <typename... TArgs>
        [[nodiscard]] bool build( const TArgs&... args )
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout ), "the arguments do not match the key layout of this table" );
            const utf8* pLayout = TShape::kLayout;
            bool        bValid  = true;
            ( ( bValid = ServiceKeyLayout::appendPart( _key, pLayout, args ) && bValid ), ... );
            ServiceKeyLayout::appendLiteral( _key, pLayout );
            return bValid;
        }

        template <typename... TArgs, size_t... Index>
        [[nodiscard]] static bool readAll( string_view key, std::tuple<TArgs...>& outValues, std::index_sequence<Index...> )
        {
            const utf8* pLayout  = TShape::kLayout;
            size_t      position = 0;
            bool        bRead    = true;
            ( ( bRead = bRead && ServiceKeyLayout::readPart( key, position, pLayout, std::get<Index>( outValues ) ) ), ... );
            return bRead && ServiceKeyLayout::readLiteral( key, position, pLayout ) && position == key.size();
        }

    private:
        string _key;
    };
} // namespace sw
