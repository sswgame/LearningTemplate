#include "pch.h"

#include "Engine/System/Config/Serialization/ConfigText.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/System/Config/ConfigSubsystem.h"

namespace sw
{
    namespace
    {
        struct ConfigTextInternal
        {
            /** @brief @p fileObject 의 키마다 두 쪽 값이 같은 JSON 이면 경로를 담습니다. 파일 쪽이 객체면 안으로 들어간다(구조체 칸). */
            static void collectEqualMembers( const JSONValue& fileObject, const JSONValue& left, const JSONValue& right, const string& prefix,
                                             vector<string>& outListKey )
            {
                for ( const string& key : fileObject.getMemberNames() )
                {
                    StringBuilder<constant::buffer::kMax256> pathBuilder;
                    if ( prefix.empty() == false )
                        pathBuilder.appendFormat( "%#.", prefix );
                    pathBuilder.append( key );
                    const string    path       = pathBuilder.toString();
                    const JSONValue fileValue  = fileObject.get( key );
                    const JSONValue leftValue  = left.get( key );
                    const JSONValue rightValue = right.get( key );
                    if ( leftValue.isValid() == false || rightValue.isValid() == false )
                        continue;
                    const bool bRecurseIntoMembers = fileValue.isObject() && leftValue.isObject() && rightValue.isObject() && fileValue.getMemberNames().empty() == false;
                    if ( bRecurseIntoMembers )
                    {
                        collectEqualMembers( fileValue, leftValue, rightValue, path, outListKey );
                        continue;
                    }
                    // 글로 못 쓰는 값(잘못된 UTF-8)은 같다고 보지 않는다 - 같은 키로 모이면 파일에서 지워진다.
                    const expected<string> leftText  = leftValue.dump();
                    const expected<string> rightText = rightValue.dump();
                    const bool             bBothText = leftText.has_value() && rightText.has_value();
                    if ( bBothText && *leftText == *rightText )
                        outListKey.push_back( path );
                }
            }
        };
    } // namespace

    expected<string> ConfigText::extractSection( string_view jsonText, const utf8* pPathLabel, const utf8* pSection )
    {
        const string label = ConfigSubsystem::makeSourceLabel( pPathLabel, pSection );
        JSONDocument document;
        if ( document.parse( jsonText, pPathLabel ) == false || document.getRoot().isObject() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the config file is not a JSON object of sections", pPathLabel } );
        const JSONValue section = document.getRoot().get( pSection );
        if ( section.isValid() == false )
            return unexpected( Error{ ErrorKind::NotFound, "the config section is missing", label } );
        if ( section.isObject() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the config section is not a JSON object", label } );
        expected<string> sectionText = section.dump();
        if ( sectionText.has_value() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the config section could not be written back as JSON", label } );
        return sectionText;
    }

    optional<vector<string>> ConfigText::findEqualKeys( string_view fileJSON, string_view leftJSON, string_view rightJSON )
    {
        JSONDocument fileDocument;
        JSONDocument leftDocument;
        JSONDocument rightDocument;
        const bool   bParsed = fileDocument.parse( fileJSON ) && leftDocument.parse( leftJSON ) && rightDocument.parse( rightJSON );
        if ( bParsed == false )
            return nullopt;
        vector<string> listKey;
        ConfigTextInternal::collectEqualMembers( fileDocument.getRoot(), leftDocument.getRoot(), rightDocument.getRoot(), string(), listKey );
        return listKey;
    }
} // namespace sw
