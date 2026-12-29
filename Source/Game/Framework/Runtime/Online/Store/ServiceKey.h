/**
 * @file ServiceKey.h
 * @brief 표마다 모양이 정해진 서비스 저장소 키(`ServiceKey<TShape>`)입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <limits>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sw
{
    /**
     * @class ServiceKeySegment
     * @brief 키 글 칸 하나에 넣을 글입니다. `[0-9a-z_-]` 만 담아 구분 글자('/' · '.')가 없음을 만들 때 한 번 검사합니다.
     * @details 이 형식으로 넘긴 글 칸은 키 모양을 깨지 못하므로 `ServiceKey` 의 생성자 · `makePrefix` 가 받는다(`tryMake` 의 실패 분기가 없다).
     *          설정에서 읽은 id(순위표 보드 등)를 등록할 때 한 번 만들어 들고 다닌다. 기본값은 빈 글이다(빈 글도 구분 글자가 없다).
     */
    class ServiceKeySegment
    {
    public:
        ServiceKeySegment() = default;

        /** @brief @p text 가 비어 있지 않고 키 상한(`OnlineLimit::kMaxKeySize`) 안의 `[0-9a-z_-]` 만이면 그 글, 아니면 없음입니다. */
        [[nodiscard]] static optional<ServiceKeySegment> tryMake( string_view text )
        {
            if ( StringUtil::isTokenText( text, OnlineLimit::kMaxKeySize, "_-" ) == false )
                return nullopt;
            ServiceKeySegment segment;
            segment._text = string( text );
            return segment;
        }

        [[nodiscard]] string_view   view() const { return _text; }
        [[nodiscard]] const string& str() const { return _text; }

    private:
        string _text;
    };

    /** @brief `ServiceKey` 의 모양 글(`kLayout`)을 읽고 칸을 붙이거나 꺼내는 도우미입니다. 직접 부르지 않는다. */
    struct ServiceKeyLayout
    {
        ENUM()
        enum class Type : uint8
        {
            Hex,     ///< 64 비트 부호 없는 정수. "%x" 칸(16진 16자)만 받는다
            Hex32,   ///< 32 비트 이하 부호 없는 정수. "%x" 칸과 "%h" 칸(16진 8자)을 받는다
            Time,    ///< "%t": 유닉스 시각. 음수는 0 으로 붙여 16진 16자(키 순서가 시각 순서다)
            Text,    ///< "%s": 글 그대로. 뒤따르는 구분 글자를 담지 못한다(읽기가 거기서 칸을 끊는다). "%p": 구분 글자를 담는 경로 글. 뒤에는 폭이 정해진 칸과 글자만 온다(읽기가 뒤에서 센다)
            Segment, ///< "%s" · "%p" 에 넣는 `ServiceKeySegment`. 구분 글자가 없으니 만들기가 실패하지 않는다. 꺼낼 때는 `string_view` 로 받는다
        };

        template <typename U>
        struct IsUnsignedPart : std::bool_constant<std::is_integral_v<U> && std::is_unsigned_v<U> && std::is_same_v<U, bool> == false>
        {
        };

        /** @brief @p T 가 칸 값이 될 수 있으면 true 입니다. 생성자가 칸 값만 받게 해 복사 · `optional` 변환이 그 생성자로 새지 않게 한다. */
        template <typename T>
        static constexpr bool kIsPart = std::disjunction_v<std::is_same<std::decay_t<T>, UnixMilliseconds>, std::is_same<std::decay_t<T>, ServiceKeySegment>, IsUnsignedPart<std::decay_t<T>>,
                                                           std::is_convertible<const std::decay_t<T>&, string_view>>;

        /**
         * @brief 모양 글 @p pLayout 의 칸 표시가 인자 @p TArgs 의 수 · 종류와 같으면 true 입니다(컴파일 때 본다).
         * @param bWhole false 면 앞 칸만 맞춘다(`makePrefix`). 인자 뒤에 칸이 더 있어도 된다.
         */
        template <typename... TArgs>
        static constexpr bool matches( const utf8* pLayout, bool bWhole = true )
        {
            const Type arrType[] = { getType<TArgs>()..., Type::Text }; // 끝 칸은 인자가 없을 때 빈 배열을 피하는 자리다
            size_t     index     = 0;
            for ( ; *pLayout != '\0'; ++pLayout )
            {
                if ( *pLayout != '%' )
                    continue;
                if ( index == sizeof...( TArgs ) )
                    return bWhole == false;
                ++pLayout;
                if ( canHold( *pLayout, arrType[index] ) == false )
                    return false;
                ++index;
            }
            return index == sizeof...( TArgs );
        }

        /**
         * @brief 앞 칸 인자 @p TArgs 가운데 뒤에 구분 글자가 붙는 글 칸이 있으면 true 입니다. 그 칸에 구분 글자가 든 값은 키를 모양 밖으로 만들므로 만들기가 질 수 있다.
         * @details 정수 · 시각 칸, 경로 칸("%p"), 모양 끝의 글 칸은 어떤 값이든 받는다. 그래서 이 값이 false 인 인자만 생성자 · `makePrefix` 로 받고, 나머지는 `tryMake` · `tryMakePrefix` 가 실패를 돌려준다.
         */
        template <typename... TArgs>
        static constexpr bool hasBoundedText( const utf8* pLayout )
        {
            const Type arrType[] = { getType<TArgs>()..., Type::Hex }; // 끝 칸은 인자가 없을 때 빈 배열을 피하는 자리다
            size_t     index     = 0;
            for ( ; *pLayout != '\0' && index < sizeof...( TArgs ); ++pLayout )
            {
                if ( *pLayout != '%' )
                    continue;
                const bool bTextColumn = arrType[index] == Type::Text && pLayout[1] == 's';
                if ( bTextColumn && pLayout[2] != '\0' )
                    return true;
                ++pLayout;
                ++index;
            }
            return false;
        }

        /**
         * @brief 칸 경계를 읽을 수 있는 모양이면 true 입니다. 글 칸("%s") 바로 뒤에 칸이 오면 경계를 모른다.
         *        경로 칸("%p")은 끝에서 세어 읽으므로 그 뒤에 글 칸 · 경로 칸이 오면 안 된다.
         */
        static constexpr bool isReadable( const utf8* pLayout )
        {
            bool bAfterPath = false;
            for ( ; *pLayout != '\0'; ++pLayout )
            {
                if ( pLayout[0] != '%' )
                    continue;
                const bool bText           = pLayout[1] == 's' || pLayout[1] == 'p';
                const bool bTextThenColumn = pLayout[1] == 's' && pLayout[2] == '%';
                const bool bTextAfterPath  = bText && bAfterPath;
                if ( bTextThenColumn || bTextAfterPath )
                    return false;
                bAfterPath = bAfterPath || pLayout[1] == 'p';
                ++pLayout;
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

        /** @brief 칸 하나를 붙입니다. 글 칸 값이 뒤따르는 구분 글자를 담았는지는 `isWithinPart` 가 본다. */
        template <typename T>
        static void appendPart( string& outKey, const utf8*& inoutLayout, const T& value )
        {
            appendLiteral( outKey, inoutLayout );
            [[maybe_unused]] const utf8 mark  = takeMark( inoutLayout );
            constexpr Type              kType = getType<T>();
            if constexpr ( kType == Type::Time )
                ServiceKeyUtil::appendHex64( outKey, static_cast<uint64>( value.count() < 0 ? 0 : value.count() ) );
            else if constexpr ( kType == Type::Text )
                outKey.append( string_view( value ) );
            else if constexpr ( kType == Type::Segment )
                outKey.append( value.view() );
            else if ( mark == 'h' )
                ServiceKeyUtil::appendHex32( outKey, static_cast<uint32>( value ) );
            else
                ServiceKeyUtil::appendHex64( outKey, static_cast<uint64>( value ) );
        }

        /** @brief 다음 칸 @p value 가 칸 안에 드는지 봅니다. @p pLayout 은 그 칸 앞 글자부터다. 글 칸("%s")이 그 뒤 구분 글자를 담으면 false 입니다. */
        template <typename T>
        [[nodiscard]] static bool isWithinPart( const utf8* pLayout, const T& value )
        {
            if constexpr ( getType<T>() == Type::Text )
            {
                while ( *pLayout != '%' )
                {
                    ++pLayout;
                }
                const utf8 separator = pLayout[2];
                return pLayout[1] != 's' || separator == '\0' || string_view( value ).find( separator ) == string_view::npos;
            }
            else
            {
                return true;
            }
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
            constexpr Type              kType = getType<T>();
            static_assert( kType != Type::Segment, "read a segment part as string_view and check it with ServiceKeySegment::tryMake" );
            if constexpr ( kType == Type::Text )
            {
                size_t end = string_view::npos;
                if ( mark == 'p' )
                {
                    const size_t tailWidth = getFixedWidth( inoutLayout );
                    end                    = key.size() - inoutPosition >= tailWidth ? key.size() - tailWidth : string_view::npos;
                }
                else
                {
                    end = *inoutLayout == '\0' ? key.size() : key.find( *inoutLayout, inoutPosition );
                }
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
                if constexpr ( kType == Type::Time )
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

    private:
        template <typename T>
        static constexpr Type getType()
        {
            using U = std::decay_t<T>;
            if constexpr ( std::is_same_v<U, UnixMilliseconds> )
            {
                return Type::Time;
            }
            else if constexpr ( std::is_same_v<U, ServiceKeySegment> )
            {
                return Type::Segment;
            }
            else if constexpr ( IsUnsignedPart<U>::value )
            {
                return sizeof( U ) <= sizeof( uint32 ) ? Type::Hex32 : Type::Hex;
            }
            else
            {
                // 부호 있는 정수는 받지 않는다. 음수가 16진 끝 값이 되어 키 순서가 뒤집히므로 시각은 UnixMilliseconds 로, 수는 부호 없이 넘긴다.
                static_assert( std::is_convertible_v<const U&, string_view>, "a service key part is an unsigned integer, a UnixMilliseconds or text" );
                return Type::Text;
            }
        }

        /** @brief 칸 표시 글자 @p mark 가 값 종류 @p type 를 받으면 true 입니다. */
        static constexpr bool canHold( utf8 mark, Type type )
        {
            switch ( mark )
            {
                case 'x':
                    return type == Type::Hex || type == Type::Hex32;
                case 'h':
                    return type == Type::Hex32;
                case 't':
                    return type == Type::Time;
                case 's':
                case 'p':
                    return type == Type::Text || type == Type::Segment;
                default:
                    return false;
            }
        }

        /** @brief @p pLayout 부터 끝까지의 글자 수입니다. 칸은 정해진 폭으로 센다(경로 칸 뒤라 글 칸은 없다). */
        static size_t getFixedWidth( const utf8* pLayout )
        {
            size_t width = 0;
            for ( ; *pLayout != '\0'; ++pLayout )
            {
                if ( *pLayout != '%' )
                {
                    ++width;
                    continue;
                }
                ++pLayout;
                width += static_cast<size_t>( *pLayout == 'h' ? ServiceKeyUtil::kHex32Width : ServiceKeyUtil::kHexWidth );
            }
            return width;
        }

        /** @brief 칸 표시 "%?" 를 지나고 그 표시 글자를 돌려줍니다. */
        static utf8 takeMark( const utf8*& inoutLayout )
        {
            const utf8 mark = inoutLayout[1];
            inoutLayout += 2;
            return mark;
        }
    };

    /**
     * @class ServiceKey
     * @brief 표 하나의 저장소 키입니다. 접두 · 칸 · 구분 글자는 @p TShape 의 `kLayout` 한 줄로 정하고, 만들기 · 읽기 · 열거 접두가 모두 그 한 줄을 쓴다.
     * @details `kLayout` 의 "%x" 는 부호 없는 정수(16진 16자), "%h" 는 32 비트 이하 부호 없는 정수(16진 8자), "%t" 는 유닉스 시각(음수는 0), "%s" 는 글이고 나머지 글자는 그대로 붙는다.
     *          인자 수 · 종류가 모양과 다르면 컴파일되지 않고, 표마다 형식이 달라 다른 표의 키를 섞어 넘기지 못한다(DynamoDB 키 스키마, 언리얼 `FUniqueNetId` 처럼 종류가 붙은 키).
     *          저장된 키의 칸은 `tryParse` 로 꺼낸다. 글 칸은 뒤따르는 구분 글자까지라, 그 글자를 담은 값은 다른 칸 값과 같은 키가 되거나 다른 주인의 접두에 걸린다.
     *          그래서 구분 글자가 뒤에 붙는 글 칸이 있는 모양은 생성자 · `makePrefix` 를 막고(컴파일 오류) `tryMake` · `tryMakePrefix` 만 열어 그런 값을 실패로 돌려준다.
     *          그 칸에 `ServiceKeySegment`(구분 글자 없음을 검사한 글)를 넘기면 생성자 · `makePrefix` 가 열린다.
     *          "%p" 는 구분 글자를 담는 계층 이름(감사 주체 `liveops/<id>`)이다. 뒤 칸이 모두 폭이 정해져 끝에서 세어 읽고, 그 접두는 아래 이름까지 고른다(운영자 접두 조회가 바라는 동작).
     * @code
     *   struct SocialLinkKeyLayout { static constexpr const utf8* kLayout = "%x/%x"; }; // <주인>/<상대>
     *   using SocialLinkKey = ServiceKey<SocialLinkKeyLayout>;
     *   transaction.erase( table, SocialLinkKey{ ownerID, otherID }.view() );
     *   uint64 owner = 0;
     *   uint64 other = 0;
     *   if ( SocialLinkKey::tryParse( record._key, owner, other ) ) { ... }
     * @endcode
     */
    template <typename TShape>
    class ServiceKey
    {
        static_assert( ServiceKeyLayout::isReadable( TShape::kLayout ), "a text part must be followed by a literal character or end the layout, and nothing but fixed-width parts may follow a path part" );

        // 칸 값이 아닌 인자(복사 · `optional` 변환)에서는 `getType` 의 static_assert 를 부르지 않도록 `std::conjunction` 이 앞 조건이 참일 때만 연다
        template <typename... TArgs>
        struct HasNoBoundedText : std::bool_constant<ServiceKeyLayout::hasBoundedText<TArgs...>( TShape::kLayout ) == false>
        {
        };

    public:
        /** @brief 칸을 채워 키를 만듭니다. 모든 칸이 어떤 값이든 받는 모양만 연다. 구분 글자가 뒤에 붙는 글 칸이 있으면 `tryMake` 를 쓴다. */
        template <typename... TArgs,
                  std::enable_if_t<std::conjunction_v<std::bool_constant<( ServiceKeyLayout::kIsPart<TArgs> && ... )>, HasNoBoundedText<TArgs...>>, int32> = 0>
        explicit ServiceKey( const TArgs&... args )
            : _key{}
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout ), "the arguments do not match the key layout of this table" );
            const utf8* pLayout = TShape::kLayout;
            ( ServiceKeyLayout::appendPart( _key, pLayout, args ), ... );
            ServiceKeyLayout::appendLiteral( _key, pLayout );
        }

        /** @brief 칸을 채워 키를 만듭니다. 글 칸 값이 뒤따르는 구분 글자를 담으면 없음입니다(그 값은 다른 키와 겹칠 수 있다). */
        template <typename... TArgs>
        [[nodiscard]] static optional<ServiceKey> tryMake( const TArgs&... args )
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout ), "the arguments do not match the key layout of this table" );
            ServiceKey key{ EmptyTag{} };
            if ( appendChecked( key._key, args... ) == false )
                return nullopt;
            return key;
        }

        /** @brief 저장된 키 @p key 에서 칸을 꺼냅니다. 모양과 다르면 false 이고 출력은 그대로입니다. 글 칸은 `string_view`(@p key 를 가리킨다) 또는 `string` 으로 받는다. */
        template <typename... TArgs>
        [[nodiscard]] static bool tryParse( string_view key, TArgs&... outArgs )
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout ), "the outputs do not match the key layout of this table" );
            std::tuple<TArgs...> values{};
            if ( readAll( key, values, std::index_sequence_for<TArgs...>{} ) == false )
                return false;
            std::tie( outArgs... ) = std::move( values );
            return true;
        }

        /**
         * @brief 앞 칸 @p args 와 그 뒤 구분 글자까지의 접두입니다. 저장소 열거(`readPage` · `erasePrefix`)에 넘긴다. 인자가 없으면 모양의 앞 글자다.
         * @details 구분 글자가 뒤에 붙는 글 칸 인자는 받지 않는다(컴파일 오류). 그 칸은 `tryMakePrefix` 를 쓴다.
         */
        template <typename... TArgs>
        [[nodiscard]] static string makePrefix( const TArgs&... args )
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout, false ), "the arguments do not match the leading parts of this table's key layout" );
            static_assert( ServiceKeyLayout::hasBoundedText<TArgs...>( TShape::kLayout ) == false, "a text part followed by a separator can fail; use tryMakePrefix" );
            string      prefix;
            const utf8* pLayout = TShape::kLayout;
            ( ServiceKeyLayout::appendPart( prefix, pLayout, args ), ... );
            ServiceKeyLayout::appendLiteral( prefix, pLayout );
            return prefix;
        }

        /**
         * @brief `makePrefix` 와 같되 글 칸 값이 뒤따르는 구분 글자를 담으면 없음입니다.
         * @details 그런 값의 접두는 다른 주인의 키까지 고르므로(`a` 의 접두 `a/` 가 `a/b` 의 키를 고른다) 열거 · 지우기에 넘기지 않는다.
         */
        template <typename... TArgs>
        [[nodiscard]] static optional<string> tryMakePrefix( const TArgs&... args )
        {
            static_assert( ServiceKeyLayout::matches<TArgs...>( TShape::kLayout, false ), "the arguments do not match the leading parts of this table's key layout" );
            string prefix;
            if ( appendChecked( prefix, args... ) == false )
                return nullopt;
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

        /** @brief 앞 칸 @p args 와 그 뒤 글자를 @p outKey 에 붙입니다. 글 칸 값이 바로 뒤 구분 글자를 담으면 false 입니다. */
        template <typename... TArgs>
        [[nodiscard]] static bool appendChecked( string& outKey, const TArgs&... args )
        {
            const utf8* pLayout = TShape::kLayout;
            bool        bValid  = true;
            ( ( bValid = bValid && ServiceKeyLayout::isWithinPart( pLayout, args ), ServiceKeyLayout::appendPart( outKey, pLayout, args ) ), ... );
            ServiceKeyLayout::appendLiteral( outKey, pLayout );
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
