/**
 * @file DebugReplyLine.h
 * @brief 서버 디버깅의 "한 줄 답"(개발 명령이 로그 한 줄로 내는 보고)의 길이 상한과, 그 상한을 강제하는 줄 만들기 · `key=value` 칸 표 쓰기와 읽기입니다.
 * @details 한 줄 답은 자식 프로세스의 로그 한 줄로 나가 부모의 파이프 읽기를 거친다. 그 길이 상한이 이 파일의 `kMaxBytes` 하나다 —
 *          줄을 쓰는 곳(`GameObjectHash` · `StateHashHistorySubsystem` · `NetStatsReport` · `NetEmulationReport`)과 읽는 곳, 에디터의 질의 한도가 모두 이 상수를 본다.
 *          길이가 열린 줄은 `makeCapped` 로, 길이가 정해진 줄은 `makeFixed` 로 만든다 — 개별 보고가 상한을 따로 지키지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/StringUtil.h"

#include <limits>
#include <type_traits>
#include <utility>

namespace sw
{
    /**
     * @struct DebugReplyLine
     * @brief 한 줄 답의 바이트 상한 · 잘림 표시 · 상한을 지키는 줄 만들기입니다.
     */
    struct SW_API DebugReplyLine
    {
        /**
         * @brief 한 줄 답의 최대 바이트(머리 포함, 로그 머리 · 꼬리 제외)입니다. 쓰는 쪽과 읽는 쪽이 이 상수 하나를 본다.
         * @details 답은 자식의 로그 한 줄로 나가 부모의 파이프 읽기를 거친다. 가장 작은 상한은 로그 줄 버퍼(`AsyncLogBackend` 의 8192 바이트, 로그 머리 · 꼬리 포함)이고, 파이프 읽기의
         *          줄 상한(`Process::kMaxBufferedLineBytes` 1 MB)은 그보다 넉넉하다. 3500 은 그 버퍼에 로그 머리(시각 · 태그 · 호출자 · 문맥)가 붙을 몫을 넉넉히 남긴 값이다.
         *          넘는 줄을 그대로 내보내면 로그 버퍼가 조용히 자른다.
         */
        static constexpr size_t kMaxBytes = 3500;
        /** @brief 잘림 표시 ` truncated=<20자리 길이>` 의 최대 바이트입니다(꼬리를 담을 때 미리 비워 둔다). */
        static constexpr size_t kTruncatedMarkerBytes = 32;
        /**
         * @brief 잘림 표시의 머리입니다. 뒤에 잘리기 전 줄의 바이트 수가 붙는다.
         * @details 표시 글의 표지(`FormatString::kEllipsis`)를 쓰지 않는다. 답 줄은 도구 · 에디터가 `key=value` 로 읽는 줄이라 잘림도 칸 하나이고, 버린 양을 길이로 알린다.
         */
        static constexpr const utf8* kTruncatedMarker = " truncated=";

        /** @brief @p byteCount 바이트의 줄이 상한 안인가입니다(상한을 넘으면 거절하는 줄, 곧 목록이 줄여 담을 수 없는 형식이 쓴다). */
        [[nodiscard]] static constexpr bool canFit( size_t byteCount )
        {
            return byteCount <= kMaxBytes;
        }

        /**
         * @brief 고정 머리 뒤에 줄일 수 있는 꼬리를 붙여 상한 안의 줄을 만듭니다.
         * @details @p appendTail 은 `void( string& inoutText, size_t maxBytes )` 이고 @p inoutText 길이가 @p maxBytes 를 넘지 않게 꼬리를 항목 단위로 붙인다.
         *          전부 담겨 상한 안이면 그대로 쓰고, 넘으면 꼬리를 `kMaxBytes - kTruncatedMarkerBytes` 안에서만 다시 붙이고 줄 끝에 ` truncated=<전부 담았을 때의 길이>` 를 붙인다 — 말없이 자르지 않는다.
         *          머리만으로 그 길이를 넘으면 머리를 자른다(머리는 길이가 정해진 칸이어야 한다).
         */
        template <typename TAppendTail>
        [[nodiscard]] static string makeCapped( string head, TAppendTail&& appendTail )
        {
            string fullText = head;
            appendTail( fullText, std::numeric_limits<size_t>::max() );
            if ( canFit( fullText.size() ) )
                return fullText;
            constexpr size_t kBodyBytes = kMaxBytes - kTruncatedMarkerBytes;
            if ( head.size() > kBodyBytes )
                head.resize( StringUtil::floorToUTF8Boundary( head, kBodyBytes ) );
            appendTail( head, kBodyBytes );
            head += kTruncatedMarker;
            head += to_string( static_cast<uint64>( fullText.size() ) );
            return head;
        }

        /**
         * @brief @p piece 를 @p inoutText 길이가 @p maxBytes 를 넘지 않는 만큼만, 글자 경계에서 잘라 덧붙입니다(한글 · 이모지가 반 토막으로 남지 않는다).
         * @details 항목 단위로 담을 수 없는 꼬리(자유 글)의 `appendTail` 이 쓴다. 바이트로 직접 자르지 않는다.
         */
        static void appendWithinBytes( string& inoutText, string_view piece, size_t maxBytes )
        {
            if ( inoutText.size() >= maxBytes )
                return;
            const size_t room = maxBytes - inoutText.size();
            inoutText.append( piece.substr( 0, StringUtil::floorToUTF8Boundary( piece, room ) ) );
        }

        /** @brief 길이가 정해진 줄(꼬리가 없다)에도 같은 상한 · 잘림 표시를 적용합니다. 정해진 길이가 상한을 넘는 일은 없어야 하지만 넘으면 말없이 나가지 않고 표시가 붙는다. */
        [[nodiscard]] static string makeFixed( string text )
        {
            return makeCapped( std::move( text ), []( string&, size_t ) {} );
        }

        /**
         * @brief `key=value` 답 줄의 칸 하나입니다. 보고 형식이 칸 표 하나를 두고 쓰기(`appendKeyValues`)와 읽기(`tryParseKeyValues`)가 같은 표를 돈다(두 쪽이 키 글을 따로 적지 않는다).
         * @tparam TReport 줄 하나에 담기는 보고 형식
         */
        template <typename TReport>
        struct Field
        {
            string_view _key;
            void ( *_pAppend )( string& inoutText, const TReport& report ); ///< `=` 뒤의 값을 쓴다. nullptr 이면 다른 곳이 쓰는 칸이다(꼬리 · 잘림 표시)
            bool ( *_pParse )( string_view text, TReport& outReport );
        };

        /** @brief 수 칸(int32 · uint64 · float32)의 `_pAppend` 입니다. 실수는 소수 둘째 자리 고정 소수점이다(큰 값이 지수 표기로 나가지 않는다). */
        template <auto TMember, typename TReport>
        static void appendNumberField( string& inoutText, const TReport& report )
        {
            if constexpr ( std::is_floating_point_v<std::decay_t<decltype( report.*TMember )>> )
                StringUtil::appendNumber( inoutText, report.*TMember, 2 );
            else
                StringUtil::appendNumber( inoutText, report.*TMember );
        }

        /** @brief 수 칸(int32 · uint64 · float32)의 `_pParse` 입니다. */
        template <auto TMember, typename TReport>
        [[nodiscard]] static bool parseNumberField( string_view text, TReport& outReport )
        {
            using TValue = std::decay_t<decltype( outReport.*TMember )>;
            if constexpr ( std::is_same_v<TValue, int32> )
                return StringUtil::parseInt( text, outReport.*TMember );
            else if constexpr ( std::is_same_v<TValue, uint64> )
                return StringUtil::parseUint64( text, outReport.*TMember );
            else
                return StringUtil::parseFloat( text, outReport.*TMember );
        }

        /** @brief @p fieldArray 차례로 ` key=value` 를 붙입니다(`_pAppend` 가 없는 칸은 건너뛴다). */
        template <typename TReport, size_t N>
        static void appendKeyValues( string& inoutText, const Field<TReport> ( &fieldArray )[N], const TReport& report )
        {
            for ( const Field<TReport>& field : fieldArray )
            {
                if ( field._pAppend == nullptr )
                    continue;
                inoutText += ' ';
                inoutText += field._key;
                inoutText += '=';
                field._pAppend( inoutText, report );
            }
        }

        /**
         * @brief @p line 에서 @p prefix 를 찾아 뒤의 ` key=value` 를 @p fieldArray 로 읽습니다.
         * @details `=` 없는 토큰(로그 꼬리)은 건너뛰고, 모르는 키나 읽지 못한 값은 다른 형식의 줄이라 거절한다. 머리가 없거나 거절이면 false 이고 @p outReport 를 바꾸지 않는다.
         */
        template <typename TReport, size_t N>
        [[nodiscard]] static bool tryParseKeyValues( string_view line, string_view prefix, const Field<TReport> ( &fieldArray )[N], TReport& outReport )
        {
            const size_t prefixAt = line.find( prefix );
            if ( prefixAt == string_view::npos )
                return false;
            TReport parsed{};
            bool    bValid = true;
            StringUtil::forEachToken( line.substr( prefixAt + prefix.size() ), " \t", [&fieldArray, &parsed, &bValid]( string_view token ) -> bool
            {
                string_view key;
                string_view value;
                if ( StringUtil::trySplitKeyValue( token, key, value ) == false )
                    return true;
                const Field<TReport>* pField = nullptr;
                for ( const Field<TReport>& field : fieldArray )
                {
                    if ( field._key == key )
                    {
                        pField = &field;
                        break;
                    }
                }
                bValid = pField != nullptr && pField->_pParse( value, parsed );
                return bValid;
            } );
            if ( bValid )
                outReport = std::move( parsed );
            return bValid;
        }
    };
} // namespace sw
