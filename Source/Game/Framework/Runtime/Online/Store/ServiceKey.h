/**
 * @file ServiceKey.h
 * @brief 표마다 모양이 정해진 서비스 저장소 키(`ServiceKey<TShape>`)입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <type_traits>

namespace sw
{
    /** @brief `ServiceKey` 의 모양 글(`kLayout`)을 읽고 칸을 붙이는 도우미입니다. 직접 부르지 않는다. */
    struct ServiceKeyLayout
    {
        enum class Kind : uint8
        {
            Hex,  ///< "%x": 부호 없는 정수, 소문자 16진 16자
            Time, ///< "%t": 유닉스 시각. 음수는 0 으로 붙여 16진 16자(키 순서가 시각 순서다)
            Text  ///< "%s": 글 그대로
        };

        template <typename T>
        static constexpr Kind getKind()
        {
            using U = std::decay_t<T>;
            if constexpr ( std::is_same_v<U, UnixMilliseconds> )
            {
                return Kind::Time;
            }
            else if constexpr ( std::is_integral_v<U> && std::is_unsigned_v<U> && std::is_same_v<U, bool> == false )
            {
                return Kind::Hex;
            }
            else
            {
                // 부호 있는 정수는 받지 않는다. 음수가 16진 끝 값이 되어 키 순서가 뒤집히므로 시각은 UnixMilliseconds 로, 수는 부호 없이 넘긴다.
                static_assert( std::is_convertible_v<const U&, string_view>, "a service key part is an unsigned integer, a UnixMilliseconds or text" );
                return Kind::Text;
            }
        }

        /** @brief 모양 글 @p pLayout 의 칸 표시가 인자 @p TArgs 의 수 · 종류와 같으면 true 입니다(컴파일 때 본다). */
        template <typename... TArgs>
        static constexpr bool matches( const utf8* pLayout )
        {
            const Kind arrKind[] = { getKind<TArgs>()..., Kind::Text }; // 끝 칸은 인자가 없을 때 빈 배열을 피하는 자리다
            size_t     index     = 0;
            for ( ; *pLayout != '\0'; ++pLayout )
            {
                if ( *pLayout != '%' )
                    continue;
                ++pLayout;
                Kind expected = Kind::Text;
                if ( *pLayout == 'x' )
                    expected = Kind::Hex;
                else if ( *pLayout == 't' )
                    expected = Kind::Time;
                else if ( *pLayout != 's' )
                    return false;
                if ( index >= sizeof...( TArgs ) || arrKind[index] != expected )
                    return false;
                ++index;
            }
            return index == sizeof...( TArgs );
        }

        /** @brief 다음 칸 표시 앞까지의 글자를 붙이고 그 표시를 지납니다. 표시가 없으면 끝까지 붙입니다. */
        static void appendLiteral( string& outKey, const utf8*& inoutLayout )
        {
            for ( ; *inoutLayout != '\0' && *inoutLayout != '%'; ++inoutLayout )
            {
                outKey.push_back( *inoutLayout );
            }
            if ( *inoutLayout == '%' )
                inoutLayout += 2;
        }

        template <typename T>
        static void appendPart( string& outKey, const utf8*& inoutLayout, const T& value )
        {
            appendLiteral( outKey, inoutLayout );
            constexpr Kind kKind = getKind<T>();
            if constexpr ( kKind == Kind::Time )
                ServiceKeyUtil::appendHex64( outKey, static_cast<uint64>( value.count() < 0 ? 0 : value.count() ) );
            else if constexpr ( kKind == Kind::Hex )
                ServiceKeyUtil::appendHex64( outKey, static_cast<uint64>( value ) );
            else
                outKey.append( string_view( value ) );
        }
    };

    /**
     * @class ServiceKey
     * @brief 표 하나의 저장소 키입니다. 접두 · 칸 · 구분 글자는 @p TShape 의 `kLayout` 한 줄로 정하고, 만드는 길은 생성자 하나입니다.
     * @details `kLayout` 의 "%x" 는 부호 없는 정수(16진 16자), "%t" 는 유닉스 시각(음수는 0), "%s" 는 글이고 나머지 글자는 그대로 붙는다.
     *          인자 수 · 종류가 모양과 다르면 컴파일되지 않고, 표마다 형식이 달라 다른 표의 키를 섞어 넘기지 못한다(DynamoDB 키 스키마, 언리얼 `FUniqueNetId` 처럼 종류가 붙은 키).
     *          저장소 호출은 글을 받으므로 경계에서 `view()` 로 넘긴다. 저장된 키에서 칸을 꺼낼 때는 `ServiceKeyUtil::parseHex64` · `parseHexPair` 를 쓴다.
     * @code
     *   struct SocialLinkKeyShape { static constexpr const utf8* kLayout = "%x/%x"; }; // <주인>/<상대>
     *   using SocialLinkKey = ServiceKey<SocialLinkKeyShape>;
     *   transaction.erase( table, SocialLinkKey{ ownerID, otherID }.view() );
     * @endcode
     */
    template <typename TShape>
    class ServiceKey
    {
    public:
        template <typename... TArgs>
        explicit ServiceKey( const TArgs&... args )
            : _key{}
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout ), "the arguments do not match the key layout of this table" );
            const utf8* pLayout = TShape::kLayout;
            ( ServiceKeyLayout::appendPart( _key, pLayout, args ), ... );
            ServiceKeyLayout::appendLiteral( _key, pLayout );
        }

        [[nodiscard]] string_view   view() const { return _key; }
        [[nodiscard]] const string& str() const { return _key; }

    private:
        string _key;
    };
} // namespace sw
