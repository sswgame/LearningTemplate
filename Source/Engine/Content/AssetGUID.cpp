#include "pch.h"

#include "Engine/Content/AssetGUID.h"

#include "Core/Foundation/CharUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct AssetGUIDInternal
        {
            static constexpr string_view kDeclaration = "<?xml";
            static constexpr string_view kEndPI       = "?>";
            static constexpr string_view kGUIDKey     = "guid=\"";
            static constexpr string_view kOpening     = "<?asset";
            /** @brief 이름 기반 GUID 아래 반쪽의 첫 상태입니다(파이썬 `asset_guid.py` 와 같은 값). */
            static constexpr uint64 kLowHalfState = Hash::kSeed64 ^ RandomMix::kGoldenRatio64;

            /**
             * @brief 이름의 ASCII 소문자 바이트를 FNV-1a 64 상태 @p state 에 길이 없이 잇습니다.
             * @details 이름공간 글 뒤에 이름을 이으면 이은 글 하나의 해시와 같다. 이름공간 글은 길이가 고정(GUID 32 자)이라 경계가 섞이지 않고, 값은 파이썬 도구 ·
             *          `.meta` 의 산출물 표와 같아야 해서 길이를 넣지 않는다.
             */
            static uint64 foldName( const uint64 state, const string_view name )
            {
                Hasher hasher{ state };
                for ( const auto ch : name )
                {
                    const uint8 lower = static_cast<uint8>( CharUtil::toLower( ch ) );
                    hasher.add( &lower, 1 );
                }
                return hasher.finish();
            }

            /** @brief 글 맨 앞의 머리 자리입니다. `_insertAt` 은 머리를 넣을 곳(선언 뒤), 머리가 있으면 `[_headerBegin, _headerEnd)` 가 그 처리 지시입니다. */
            struct HeadSpan
            {
                size_t _insertAt{ 0 };
                size_t _headerBegin{ string_view::npos };
                size_t _headerEnd{ string_view::npos };
                bool   _bBrokenDeclaration{ false };
            };

            static size_t skipSpace( string_view text, size_t position )
            {
                while ( position < text.size() && CharUtil::isSpace( text[position] ) )
                {
                    ++position;
                }
                return position;
            }

            /** @brief @p position 에서 처리 지시 `<?<target>` 이 시작하면 true 입니다(대상 이름 뒤가 공백이나 `?`). */
            static bool startsPI( string_view text, size_t position, string_view opening )
            {
                if ( text.substr( position, opening.size() ) != opening )
                    return false;
                const size_t after = position + opening.size();
                return after < text.size() && ( CharUtil::isSpace( text[after] ) || text[after] == '?' );
            }

            static HeadSpan findHead( string_view text )
            {
                HeadSpan span{};
                size_t   position = skipSpace( text, text.size() - StringUtil::skipUTF8Bom( text ).size() );
                if ( startsPI( text, position, kDeclaration ) )
                {
                    const size_t declarationEnd = text.find( kEndPI, position );
                    if ( declarationEnd == string_view::npos )
                    {
                        span._bBrokenDeclaration = true;
                        return span;
                    }
                    position = declarationEnd + kEndPI.size();
                    // 머리는 선언 다음 줄에 넣는다 — 선언 줄의 줄 끝 뒤.
                    if ( position < text.size() && text[position] == '\r' )
                        ++position;
                    if ( position < text.size() && text[position] == '\n' )
                        ++position;
                }
                span._insertAt = position;
                position       = skipSpace( text, position );
                if ( startsPI( text, position, kOpening ) )
                {
                    const size_t headerEnd = text.find( kEndPI, position );
                    if ( headerEnd != string_view::npos )
                    {
                        span._headerBegin = position;
                        span._headerEnd   = headerEnd + kEndPI.size();
                    }
                }
                return span;
            }

            /** @brief 처리 지시 `<?asset guid="…"?>` 의 GUID 입니다. 다른 꼴(칸이 더 있거나 · 따옴표가 틀리거나)이면 없음입니다. */
            static optional<AssetGUID> parseHeader( string_view header )
            {
                string_view body     = header.substr( kOpening.size(), header.size() - kOpening.size() - kEndPI.size() );
                size_t      position = skipSpace( body, 0 );
                if ( body.substr( position, kGUIDKey.size() ) != kGUIDKey )
                    return nullopt;
                position += kGUIDKey.size();
                const size_t quote = body.find( '"', position );
                if ( quote == string_view::npos || skipSpace( body, quote + 1 ) != body.size() )
                    return nullopt;
                return AssetGUID::tryParse( body.substr( position, quote - position ) );
            }
        };
    } // namespace

    AssetGUID AssetGUID::fromName( string_view name )
    {
        // 두 반쪽은 첫 상태가 다른 FNV-1a 64 를 섞은 값이다. 같은 이름이면 같고, 다른 이름이 128 비트 모두 겹칠 일은 없다(색인이 겹친 GUID 를 결함으로 잡는다).
        using Internal = AssetGUIDInternal;
        return fromNameHash( Internal::foldName( Hash::kSeed64, name ), Internal::foldName( Internal::kLowHalfState, name ) );
    }

    AssetGUID AssetGUID::fromName( const AssetGUID& nameSpace, string_view name )
    {
        // 이름공간 글 표기 뒤에 이름을 이어 섞는다 — 이은 글 하나의 해시와 같은 값이다(글을 잇지 않는다).
        using Internal     = AssetGUIDInternal;
        const string space = nameSpace.toString();
        return fromNameHash( Internal::foldName( Internal::foldName( Hash::kSeed64, space ), name ),
                             Internal::foldName( Internal::foldName( Internal::kLowHalfState, space ), name ) );
    }

    AssetGUID AssetGUID::fromNameHash( uint64 highHash, uint64 lowHash )
    {
        const GUID guid{ RandomMix::mix64( highHash ), RandomMix::mix64( lowHash ) };
        return guid.isValid() ? AssetGUID{
                                    guid
        }
                              : AssetGUID{ GUID{ 0, RandomMix::kGoldenRatio64 } };
    }

    optional<AssetGUID> AssetGUID::tryParse( string_view text )
    {
        const optional<GUID> guid = GUID::tryParse( text );
        if ( guid.has_value() == false || guid->isValid() == false )
            return nullopt;
        return AssetGUID{ *guid };
    }

    AssetGUIDHeader AssetGUIDHeader::read( string_view xmlText )
    {
        const AssetGUIDInternal::HeadSpan span = AssetGUIDInternal::findHead( xmlText );
        AssetGUIDHeader                   result{};
        if ( span._bBrokenDeclaration )
        {
            result._state = AssetGUIDHeaderState::Invalid;
            return result;
        }
        // 머리는 맨 앞 자리의 것 하나다 — 그 뒤의 글(주석이 머리 모양을 적어도)은 보지 않는다. 파서는 처리 지시를 문서에 올리지 않으므로 뒤의 것은 아무 뜻이 없다.
        if ( span._headerBegin == string_view::npos )
        {
            result._state = AssetGUIDHeaderState::Missing;
            return result;
        }
        result._guid  = AssetGUIDInternal::parseHeader( xmlText.substr( span._headerBegin, span._headerEnd - span._headerBegin ) );
        result._state = result._guid.has_value() ? AssetGUIDHeaderState::Found : AssetGUIDHeaderState::Invalid;
        if ( result._state == AssetGUIDHeaderState::Invalid )
            result._guid = nullopt;
        return result;
    }

    string AssetGUIDHeader::write( string_view xmlText, const AssetGUID& guid )
    {
        const AssetGUIDInternal::HeadSpan        span    = AssetGUIDInternal::findHead( xmlText );
        const string_view                        newLine = xmlText.find( "\r\n" ) != string_view::npos ? string_view{ "\r\n" } : string_view{ "\n" };
        StringBuilder<constant::buffer::kMax128> header;
        header.appendFormat( "%# guid=\"%#\"?>", AssetGUIDInternal::kOpening, guid.toString() );
        string out;
        out.reserve( xmlText.size() + header.view().size() + newLine.size() );
        if ( span._headerBegin != string_view::npos )
        {
            out.append( xmlText.substr( 0, span._headerBegin ) );
            out.append( header.view() );
            out.append( xmlText.substr( span._headerEnd ) );
            return out;
        }
        out.append( xmlText.substr( 0, span._insertAt ) );
        out.append( header.view() );
        out.append( newLine );
        out.append( xmlText.substr( span._insertAt ) );
        return out;
    }

    string AssetGUIDHeader::carryOver( string_view previousText, string_view newText )
    {
        const AssetGUIDHeader previous = read( previousText );
        if ( previous._state != AssetGUIDHeaderState::Found || read( newText )._state != AssetGUIDHeaderState::Missing )
            return string( newText );
        return write( newText, *previous._guid );
    }

    string AssetGUIDHeader::remove( string_view xmlText )
    {
        const AssetGUIDInternal::HeadSpan span = AssetGUIDInternal::findHead( xmlText );
        if ( span._headerBegin == string_view::npos )
            return string( xmlText );
        size_t end = span._headerEnd;
        if ( end < xmlText.size() && xmlText[end] == '\r' )
            ++end;
        if ( end < xmlText.size() && xmlText[end] == '\n' )
            ++end;
        string out( xmlText.substr( 0, span._headerBegin ) );
        out.append( xmlText.substr( end ) );
        return out;
    }

    bool AssetGUIDHeader::isSameAfterCarryOver( string_view previousText, string_view newText )
    {
        return string_view{ carryOver( previousText, newText ) } == previousText;
    }
} // namespace sw
