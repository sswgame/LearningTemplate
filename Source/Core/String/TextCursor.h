/**
 * @file TextCursor.h
 * @brief 손으로 짠 텍스트 파서가 함께 쓰는 글자 커서입니다(입력 · 위치 · 공백 건너뛰기 · 보기 · 먹기 · 이름과 수 읽기 · 오류 위치).
 * @details 무엇을 읽을지(문법)는 파서마다 다르다. 위치를 옮기는 일과 오류에 줄 · 열을 적는 일은 여기 하나로 둔다.
 *          언리얼 `FParse` + `FStringView`, 유니티 `StringReader` 자리다. Clang 토큰을 읽는 반사 파서의 `CursorReader` 는 글자 커서가 아니라서 따로 둔다.
 */
#pragma once
#include "Core/Base/CharUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @class TextCursor
     * @brief 글 하나와 그 안의 바이트 위치입니다. 위치는 늘 글 안(끝 포함)에 있다. 읽기에 실패한 함수는 위치를 옮기지 않는다.
     */
    class SW_API TextCursor
    {
    public:
        TextCursor() = default;
        explicit TextCursor( string_view text, size_t position = 0 )
            : _text{ text }
            , _position{ position < text.size() ? position : text.size() }
        {
        }

        [[nodiscard]] string_view getText() const { return _text; }
        [[nodiscard]] size_t      getPosition() const { return _position; }
        /** @brief 위치를 옮깁니다. 글 밖이면 끝입니다. */
        void               setPosition( size_t position ) { _position = position < _text.size() ? position : _text.size(); }
        [[nodiscard]] bool isAtEnd() const { return _position >= _text.size(); }
        /** @brief 지금 위치부터 끝까지입니다. */
        [[nodiscard]] string_view getRest() const { return _text.substr( _position ); }
        /** @brief @p start 부터 지금 위치 앞까지입니다(읽어 온 조각 — 원문 그대로 다시 쓸 때). */
        [[nodiscard]] string_view sliceFrom( size_t start ) const { return start < _position ? _text.substr( start, _position - start ) : string_view{}; }
        /** @brief 지금 위치에서 @p ahead 글자 뒤의 바이트입니다. 글 밖이면 `'\0'` 입니다. */
        [[nodiscard]] utf8 peek( size_t ahead = 0 ) const { return ahead < _text.size() - _position ? _text[_position + ahead] : '\0'; }
        [[nodiscard]] bool startsWith( string_view literal ) const { return _text.substr( _position, literal.size() ) == literal; }
        /** @brief @p count 바이트 넘깁니다(끝에서 멈춘다). */
        void advance( size_t count = 1 ) { _position = count < _text.size() - _position ? _position + count : _text.size(); }

        /** @brief @p predicate 가 참인 글자를 건너뜁니다. 조각을 쓰면 `readWhile` 입니다. */
        template <typename TPredicate>
        void skipWhile( TPredicate&& predicate )
        {
            while ( _position < _text.size() && predicate( _text[_position] ) )
            {
                ++_position;
            }
        }
        /** @brief @p predicate 가 참인 글자를 이어 읽어 그 조각을 돌려줍니다. 없으면 빈 뷰입니다. 건너뛰기만 하면 `skipWhile` 입니다. */
        template <typename TPredicate>
        [[nodiscard]] string_view readWhile( TPredicate&& predicate )
        {
            const size_t start = _position;
            skipWhile( predicate );
            return _text.substr( start, _position - start );
        }
        /** @brief 공백 · 탭 · 줄 바꿈(`CharUtil::isJSONSpace`)을 건너뜁니다. */
        void skipSpace()
        {
            skipWhile( []( utf8 ch )
            { return CharUtil::isJSONSpace( ch ); } );
        }

        /** @brief 다음 글자가 @p ch 이면 넘기고 true 입니다. */
        [[nodiscard]] bool consume( utf8 ch );
        /** @brief 다음이 @p literal 이면 넘기고 true 입니다. */
        [[nodiscard]] bool consume( string_view literal );
        /** @brief 다음이 낱말 @p word 이고 그 뒤가 식별자 글자가 아니면 넘기고 true 입니다(`and` 가 `android` 앞에서 맞지 않게). */
        [[nodiscard]] bool consumeWord( string_view word );
        /** @brief C 식별자 하나(영문자 · `_` 로 시작)를 읽습니다. 식별자가 아니면 빈 뷰이고 옮기지 않습니다. */
        [[nodiscard]] string_view readIdentifier();
        /**
         * @brief 부호 없는 십진 수(`12` · `0.5`) 하나를 읽습니다. 지수는 받지 않는다.
         * @details 점은 바로 뒤에 숫자가 올 때만 수에 든다(`0..5` 는 `0` 과 `..`). 숫자로 시작하지 않거나 값이 유한하지 않으면 false 이고 옮기지 않습니다.
         */
        [[nodiscard]] bool readNumber( float64& outValue );

        /** @brief 지금 위치의 읽기 오류입니다. 종류는 `InvalidArgument`, 대상은 `line N, column M` 입니다. @p pMessage 는 리터럴이어야 한다. */
        [[nodiscard]] Error makeError( const utf8* pMessage ) const;
        /** @brief @p reason 뒤에 지금 위치(` (line N, column M)`)를 붙인 글입니다. 오류를 글로 들고 다니는 파서가 쓴다. */
        [[nodiscard]] string formatError( string_view reason ) const;

    private:
        friend struct TextCursorTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 지금 위치의 줄 · 열입니다(둘 다 1 부터, 열은 UTF-8 글자 수 — `StringUtil::getLineAndColumn`). */
        void getLineAndColumn( uint32& outLine, uint32& outColumn ) const;

    private:
        string_view _text{};
        size_t      _position{ 0 };
    };
} // namespace sw
