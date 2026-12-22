#include "pch.h"

#include "Dev/Engine/System/Console/SceneTreeRow.h"

#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct SceneTreeRowInternal
        {
            static constexpr string_view kHeadPrefix = "objects ";
            static constexpr string_view kLimitLine  = "... (limit reached)";
            static constexpr utf8        kSeparator  = '\t';
            static constexpr size_t      kFieldCount = 5; ///< id · 이름 · 부모 · 켜짐 · 컴포넌트
            static constexpr utf8        kEscapeMark = '\\';
            static constexpr string_view kSeparators = "\t";

            /** @brief 글 칸 하나를 붙입니다. 칸을 가르는 글자(탭 · 줄바꿈)와 역슬래시를 두 글자로 적는다. */
            static void appendEscaped( string& inoutText, string_view value )
            {
                for ( const utf8 ch : value )
                {
                    const utf8 code = ch == kEscapeMark ? kEscapeMark : ch == '\t' ? 't'
                                                                  : ch == '\n'     ? 'n'
                                                                  : ch == '\r'     ? 'r'
                                                                                   : '\0';
                    if ( code != '\0' )
                    {
                        inoutText += kEscapeMark;
                        inoutText += code;
                    }
                    else
                    {
                        inoutText += ch;
                    }
                }
            }

            /** @brief `appendEscaped` 의 짝입니다. 모르는 두 글자 · 끝에 홀로 남은 역슬래시는 형식이 틀린 것이라 없음입니다. */
            [[nodiscard]] static optional<string> unescape( string_view field )
            {
                string value;
                value.reserve( field.size() );
                for ( size_t index = 0; index < field.size(); ++index )
                {
                    if ( field[index] != kEscapeMark )
                    {
                        value += field[index];
                        continue;
                    }
                    if ( index + 1 >= field.size() )
                        return nullopt;
                    const utf8 code = field[++index];
                    const utf8 ch   = code == kEscapeMark ? kEscapeMark : code == 't' ? '\t'
                                                                    : code == 'n'     ? '\n'
                                                                    : code == 'r'     ? '\r'
                                                                                      : '\0';
                    if ( ch == '\0' )
                        return nullopt;
                    value += ch;
                }
                return value;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void SceneTreeRow::appendHead( string& inoutText, size_t objectCount )
    {
        inoutText += SceneTreeRowInternal::kHeadPrefix;
        StringUtil::appendNumber( inoutText, objectCount );
        inoutText += '\n';
    }

    void SceneTreeRow::appendLimitReached( string& inoutText )
    {
        inoutText += SceneTreeRowInternal::kLimitLine;
        inoutText += '\n';
    }

    void SceneTreeRow::appendLine( string& inoutText ) const
    {
        using Internal = SceneTreeRowInternal;
        StringUtil::appendNumber( inoutText, _objectID );
        inoutText += Internal::kSeparator;
        Internal::appendEscaped( inoutText, _name );
        inoutText += Internal::kSeparator;
        Internal::appendEscaped( inoutText, _parentName );
        inoutText += Internal::kSeparator;
        inoutText += _bActive ? '1' : '0';
        inoutText += Internal::kSeparator;
        Internal::appendEscaped( inoutText, _components );
        inoutText += '\n';
    }

    optional<SceneTreeRow> SceneTreeRow::tryParseLine( string_view line )
    {
        using Internal = SceneTreeRowInternal;
        string_view arrField[Internal::kFieldCount]{};
        size_t      fieldCount = 0;
        size_t      cursor     = 0;
        string_view field;
        while ( StringUtil::takeToken( line, cursor, Internal::kSeparators, {}, field ) )
        {
            if ( fieldCount == Internal::kFieldCount )
                return nullopt; // 칸이 남는다
            arrField[fieldCount++] = field;
        }
        if ( fieldCount != Internal::kFieldCount )
            return nullopt;
        SceneTreeRow row;
        if ( StringUtil::parseUint64( arrField[0], row._objectID ) == false )
            return nullopt;
        const bool bActiveKnown = arrField[3] == "0" || arrField[3] == "1";
        if ( bActiveKnown == false )
            return nullopt;
        row._bActive                         = arrField[3] == "1";
        const optional<string> name          = Internal::unescape( arrField[1] );
        const optional<string> parentName    = Internal::unescape( arrField[2] );
        const optional<string> components    = Internal::unescape( arrField[4] );
        const bool             bTextsDecoded = name.has_value() && parentName.has_value() && components.has_value();
        if ( bTextsDecoded == false )
            return nullopt;
        row._name       = *name;
        row._parentName = *parentName;
        row._components = *components;
        return row;
    }

    optional<vector<SceneTreeRow>> SceneTreeRow::tryParseReply( string_view replyText )
    {
        vector<SceneTreeRow> listRow;
        size_t               cursor = 0;
        string_view          line;
        while ( StringUtil::takeLine( replyText, cursor, line ) )
        {
            const bool bFrameLine = StringUtil::startsWith( line, SceneTreeRowInternal::kHeadPrefix ) || line == SceneTreeRowInternal::kLimitLine;
            if ( line.empty() || bFrameLine )
                continue;
            optional<SceneTreeRow> row = tryParseLine( line );
            if ( row.has_value() == false )
                return nullopt;
            listRow.push_back( std::move( *row ) );
        }
        return listRow;
    }
} // namespace sw
