#include "pch.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"

namespace sw
{
    namespace
    {
        struct LocalizedTextInternal
        {
            // 화면에 나오지 않는 제어 문자다. 메시지는 겹칠 수 있어(인자가 메시지) 여는 · 닫는 문자를 따로 둔다.
            static constexpr utf8 kBegin           = 0x02;
            static constexpr utf8 kEnd             = 0x03;
            static constexpr utf8 kSeparator       = 0x1F;
            static constexpr utf8 kTypeMessage     = 'M';
            static constexpr utf8 kTypeList        = 'L';
            static constexpr utf8 kTypeLiteral     = 'T';
            static constexpr utf8 kArgumentText    = 't';
            static constexpr utf8 kArgumentKey     = 'k';
            static constexpr utf8 kArgumentInteger = 'i';
            static constexpr utf8 kArgumentDecimal = 'd';
            /** @brief 메시지 중첩 상한입니다. 플레이어가 넣은 글이 섞여 들어와도 재귀가 스택을 다 쓰지 않게 한다. */
            static constexpr ReadLimits kMessageLimits = ReadLimits::depthOnly( 16 );

            /** @brief 구분 문자를 뺀 글을 잇습니다. */
            static void appendPlain( string& inoutText, string_view value )
            {
                for ( const utf8 character : value )
                {
                    const bool bMarker = character == kBegin || character == kEnd || character == kSeparator;
                    if ( bMarker == false )
                        inoutText.push_back( character );
                }
            }

            /** @brief 다른 메시지 안에 넣을 글입니다 — 메시지면 그대로, 아니면 구분 문자를 뺀다. */
            static string makeNested( string_view text )
            {
                if ( LocalizedMessage::isMessage( text ) )
                    return string( text );
                string plain;
                appendPlain( plain, text );
                return plain;
            }

            /** @brief 겹친 메시지를 건너뛰며 구분 문자로 나눕니다. */
            static void split( string_view body, vector<string_view>& outListField )
            {
                uint32 depth = 0;
                size_t start = 0;
                for ( size_t index = 0; index < body.size(); ++index )
                {
                    const utf8 character = body[index];
                    if ( character == kBegin )
                    {
                        ++depth;
                    }
                    else if ( character == kEnd && depth > 0 )
                    {
                        --depth;
                    }
                    else if ( character == kSeparator && depth == 0 )
                    {
                        outListField.push_back( body.substr( start, index - start ) );
                        start = index + 1;
                    }
                }
                outListField.push_back( body.substr( start ) );
            }

            static string resolveText( const LocalizationSubsystem* pLocalization, string_view text, uint32 depth )
            {
                if ( LocalizedMessage::isMessage( text ) )
                {
                    if ( kMessageLimits.allowsDepth( depth ) )
                        return resolveMessage( pLocalization, text, depth );
                    SW_LOG_WARNING_ID( "LocalizedText.MessageTooDeep", "현지화 메시지가 %# 단을 넘게 겹쳐 안쪽 메시지를 버립니다", kMessageLimits._maxDepth );
                    return {};
                }
                const utf8* pFound = pLocalization != nullptr && text.empty() == false ? pLocalization->findStringByText( text ) : nullptr;
                return pFound != nullptr ? string( pFound ) : string( text ); // 표에 없으면 글 그대로다(키가 아닌 글일 수 있다)
            }

            static void addArgument( const LocalizationSubsystem* pLocalization, TextArgumentList& inoutArguments, string_view name, string_view value, uint32 depth )
            {
                if ( value.empty() )
                    return;
                const utf8        type = value.front();
                const string_view body = value.substr( 1 );
                if ( type == kArgumentInteger )
                {
                    int64 number = 0;
                    if ( StringUtil::parseInt64( body, number ) )
                        inoutArguments.addInteger( name, number );
                    return;
                }
                if ( type == kArgumentDecimal )
                {
                    const size_t colon  = body.find( ':' );
                    int32        digits = 0;
                    float64      number = 0.0;
                    if ( colon == string_view::npos || StringUtil::parseDouble( body.substr( colon + 1 ), number ) == false )
                        return;
                    if ( colon > 0 && StringUtil::parseInt( body.substr( 0, colon ), digits ) )
                        inoutArguments.addDecimal( name, number, static_cast<uint32>( digits ) );
                    else
                        inoutArguments.addDecimal( name, number );
                    return;
                }
                inoutArguments.addText( name, type == kArgumentKey ? resolveText( pLocalization, body, depth + 1 ) : string( body ) );
            }

            static string resolveMessage( const LocalizationSubsystem* pLocalization, string_view text, uint32 depth )
            {
                const utf8          type = text[1];
                vector<string_view> listField;
                split( text.substr( 2, text.size() - 3 ), listField );
                if ( type == kTypeLiteral )
                    return string( listField[0] );
                if ( type == kTypeList )
                {
                    string joined;
                    StringUtil::appendJoined( joined, span<const string_view>( listField ).subspan( 1 ), listField[0], [pLocalization, depth]( string_view field )
                    { return resolveText( pLocalization, field, depth + 1 ); } );
                    return joined;
                }
                TextArgumentList arguments;
                for ( size_t index = 1; index + 1 < listField.size(); index += 2 )
                {
                    addArgument( pLocalization, arguments, listField[index], listField[index + 1], depth );
                }
                const string_view key = listField[0];
                if ( pLocalization == nullptr )
                {
                    string formatted;
                    (void)TextFormatter::format( key, arguments, CultureInfo{}, formatted ); // 표가 없다 — 키를 보인다
                    return formatted;
                }
                const utf8* pPattern = pLocalization->findStringByText( key );
                if ( pPattern == nullptr )
                    pLocalization->reportMissingKey( key );
                if ( listField.size() == 1 )
                    return pPattern != nullptr ? string( pPattern ) : string( key ); // 인자가 없으면 패턴이 아니라 글이다(중괄호 · 따옴표가 그대로 보인다)
                return pLocalization->formatText( pPattern != nullptr ? string_view( pPattern ) : key, arguments );
            }
        };
    } // namespace

    const utf8* LocalizedText::find( string_view fullKey, const utf8* pSourceText )
    {
        const LocalizationSubsystem* const pLocalization = engine::findSubsystem<const LocalizationSubsystem>();
        if ( pLocalization == nullptr )
            return pSourceText;
        const utf8* pFound = pLocalization->findStringByText( fullKey );
        if ( pFound != nullptr )
            return pFound;
        pLocalization->reportMissingKey( fullKey );
        return pSourceText;
    }

    string LocalizedText::format( string_view fullKey, const utf8* pSourceText, const TextArgumentList& arguments )
    {
        const utf8* const                  pPattern      = find( fullKey, pSourceText );
        const string_view                  pattern       = pPattern != nullptr ? string_view( pPattern ) : string_view{};
        const LocalizationSubsystem* const pLocalization = engine::findSubsystem<const LocalizationSubsystem>();
        if ( pLocalization == nullptr )
        {
            string text;
            (void)TextFormatter::format( pattern, arguments, CultureInfo{}, text );
            return text;
        }
        return pLocalization->formatText( pattern, arguments );
    }

    string LocalizedText::resolve( const LocalizationSubsystem* pLocalization, string_view text )
    {
        return LocalizedTextInternal::resolveText( pLocalization, text, 0 );
    }

    string LocalizedText::resolveNow( string_view text )
    {
        return resolve( engine::findSubsystem<const LocalizationSubsystem>(), text );
    }

    string LocalizedText::makeEnumKey( string_view enumName, string_view enumeratorName )
    {
        StringBuilder<constant::buffer::kMax256> key;
        key.appendFormat( "%#.%#.%#", kEnumNamespace, enumName, enumeratorName );
        return key.toString();
    }

    string LocalizedText::makeEnumKey( const EnumInfo* pInfo, int64 value )
    {
        const utf8* pName = pInfo != nullptr ? pInfo->getCStringByValue( value ) : nullptr;
        // 범위 밖 값은 열거형마다 글을 두지 않고 공통 키 하나로 간다. 원문은 아래 `findEnum` 의 SW_LOCTEXT 가 수집기에 준다(그 줄이 없으면 이 참조가 수집 오류다).
        return pName != nullptr ? makeEnumKey( pInfo->_name.toString(), pName ) : string( SW_LOCKEYREF( "Enum", "Unknown" ) );
    }

    const utf8* LocalizedText::findEnum( const EnumInfo* pInfo, int64 value )
    {
        const utf8* pName = pInfo != nullptr ? pInfo->getCStringByValue( value ) : nullptr;
        if ( pName == nullptr )
            return SW_LOCTEXT( "Enum", "Unknown", "unknown" );
        const string& displayName = EnumNameCache::findEnumValueEditorMetadata( pInfo, value )._displayName;
        return find( makeEnumKey( pInfo->_name.toString(), pName ), displayName.empty() ? pName : displayName.c_str() );
    }

    const utf8* LocalizedText::findEnumTooltip( const EnumInfo* pInfo, int64 value )
    {
        const utf8*   pName   = pInfo != nullptr ? pInfo->getCStringByValue( value ) : nullptr;
        const string& tooltip = EnumNameCache::findEnumValueEditorMetadata( pInfo, value )._tooltip;
        if ( pName == nullptr || tooltip.empty() )
            return "";
        StringBuilder<constant::buffer::kMax256> key;
        key.appendFormat( "%#.%#", makeEnumKey( pInfo->_name.toString(), pName ), kEnumTooltipSuffix );
        return find( key.view(), tooltip.c_str() );
    }

    LocalizedMessage::LocalizedMessage( string_view fullKey )
        : _body{}
    {
        _body.push_back( LocalizedTextInternal::kBegin );
        _body.push_back( LocalizedTextInternal::kTypeMessage );
        LocalizedTextInternal::appendPlain( _body, fullKey );
    }

    LocalizedMessage& LocalizedMessage::addText( string_view name, string_view value )
    {
        string plain;
        LocalizedTextInternal::appendPlain( plain, value );
        return addValue( name, LocalizedTextInternal::kArgumentText, plain );
    }

    LocalizedMessage& LocalizedMessage::addKey( string_view name, string_view keyOrText )
    {
        return addValue( name, LocalizedTextInternal::kArgumentKey, LocalizedTextInternal::makeNested( keyOrText ) );
    }

    LocalizedMessage& LocalizedMessage::addInteger( string_view name, int64 value )
    {
        return addValue( name, LocalizedTextInternal::kArgumentInteger, to_string( value ) );
    }

    LocalizedMessage& LocalizedMessage::addDecimal( string_view name, float64 value, uint32 fractionDigits )
    {
        StringBuilder<constant::buffer::kMax64> number;
        number.appendFormat( "%#:%#", fractionDigits, Fmt( value, Format().precision( 9 ) ) );
        return addValue( name, LocalizedTextInternal::kArgumentDecimal, number.view() );
    }

    LocalizedMessage& LocalizedMessage::addDecimal( string_view name, float64 value )
    {
        StringBuilder<constant::buffer::kMax64> number;
        number.appendFormat( ":%#", Fmt( value, Format().precision( 9 ) ) );
        return addValue( name, LocalizedTextInternal::kArgumentDecimal, number.view() );
    }

    LocalizedMessage& LocalizedMessage::addValue( string_view name, utf8 type, string_view value )
    {
        _body.push_back( LocalizedTextInternal::kSeparator );
        LocalizedTextInternal::appendPlain( _body, name );
        _body.push_back( LocalizedTextInternal::kSeparator );
        _body.push_back( type );
        _body.append( value.data(), value.size() );
        return *this;
    }

    string LocalizedMessage::str() const
    {
        string text = _body;
        text.push_back( LocalizedTextInternal::kEnd );
        return text;
    }

    string LocalizedMessage::join( string_view separator, const vector<string>& listText )
    {
        string text;
        text.push_back( LocalizedTextInternal::kBegin );
        text.push_back( LocalizedTextInternal::kTypeList );
        LocalizedTextInternal::appendPlain( text, separator );
        size_t        partCount = 0;
        const string* pLast     = nullptr;
        for ( const string& part : listText )
        {
            if ( part.empty() )
                continue;
            ++partCount;
            pLast = &part;
            text.push_back( LocalizedTextInternal::kSeparator );
            text.append( LocalizedTextInternal::makeNested( part ) );
        }
        if ( partCount <= 1 )
            return pLast != nullptr ? *pLast : string{};
        text.push_back( LocalizedTextInternal::kEnd );
        return text;
    }

    string LocalizedMessage::literal( string_view text )
    {
        string result;
        result.push_back( LocalizedTextInternal::kBegin );
        result.push_back( LocalizedTextInternal::kTypeLiteral );
        LocalizedTextInternal::appendPlain( result, text );
        result.push_back( LocalizedTextInternal::kEnd );
        return result;
    }

    bool LocalizedMessage::isMessage( string_view text )
    {
        return text.size() >= 3 && text.front() == LocalizedTextInternal::kBegin && text.back() == LocalizedTextInternal::kEnd;
    }
} // namespace sw
