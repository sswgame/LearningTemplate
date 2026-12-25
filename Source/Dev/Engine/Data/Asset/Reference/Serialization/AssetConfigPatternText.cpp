#include "pch.h"

#include "Dev/Engine/Data/Asset/Reference/Serialization/AssetConfigPatternText.h"

#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

namespace sw
{
    namespace
    {
        struct AssetConfigPatternTextInternal
        {
            /** @brief @p value 에서 키 길 @p listKey(@p keyIndex 부터)를 따라 내려간 객체들을 모읍니다. 가는 길의 배열은 원소마다 내려간다. */
            static void collectObjects( const JSONValue& value, const vector<string_view>& listKey, size_t keyIndex, vector<JSONValue>& outListObject )
            {
                if ( value.isArray() )
                {
                    for ( size_t index = 0; index < value.size(); ++index )
                    {
                        collectObjects( value.at( index ), listKey, keyIndex, outListObject );
                    }
                    return;
                }
                if ( value.isObject() == false )
                    return;
                if ( keyIndex == listKey.size() )
                {
                    outListObject.push_back( value );
                    return;
                }
                const JSONValue child = value.get( listKey[keyIndex] );
                if ( child.isValid() )
                    collectObjects( child, listKey, keyIndex + 1, outListObject );
            }

            /** @brief 칸 값의 글(글 하나 · 글 배열의 원소)을 돌려줍니다. */
            static vector<string> readTexts( const JSONValue& value )
            {
                vector<string> listText;
                const auto     append = [&listText]( const JSONValue& element )
                {
                    if ( element.isString() )
                        listText.push_back( element.asString() );
                };
                if ( value.isArray() )
                {
                    for ( size_t index = 0; index < value.size(); ++index )
                    {
                        append( value.at( index ) );
                    }
                }
                else
                {
                    append( value );
                }
                return listText;
            }
        };
    } // namespace

    AssetConfigPatternText::AssetConfigPatternText( unique_ptr<JSONDocument> document )
        : _document{ std::move( document ) }
    {
    }

    AssetConfigPatternText::~AssetConfigPatternText()                                              = default;
    AssetConfigPatternText::AssetConfigPatternText( AssetConfigPatternText&& ) noexcept            = default;
    AssetConfigPatternText& AssetConfigPatternText::operator=( AssetConfigPatternText&& ) noexcept = default;

    optional<AssetConfigPatternText> AssetConfigPatternText::parse( string_view text )
    {
        unique_ptr<JSONDocument> document = make_unique<JSONDocument>();
        if ( document->parse( text ) == false )
            return nullopt;
        return AssetConfigPatternText{ std::move( document ) };
    }

    vector<AssetConfigPatternValues> AssetConfigPatternText::collectPatterns( string_view keyPath, string_view withinKey ) const
    {
        using Internal = AssetConfigPatternTextInternal;
        vector<AssetConfigPatternValues> listValues;
        vector<string_view>              listKey = StringUtil::split( keyPath, ".", StringUtil::kSplitDropEmpty );
        if ( listKey.empty() )
            return listValues; // 빈 키 길은 규칙 읽기의 검사(`AssetReferenceFieldsConfig::validate`)가 거절했다
        const string_view key = listKey.back();
        listKey.pop_back();
        vector<JSONValue> listObject;
        Internal::collectObjects( _document->getRoot(), listKey, 0, listObject );
        for ( const JSONValue& object : listObject )
        {
            AssetConfigPatternValues& values = listValues.emplace_back();
            values._listPattern              = Internal::readTexts( object.get( key ) );
            if ( withinKey.empty() == false )
                values._listWithin = Internal::readTexts( object.get( withinKey ) );
        }
        return listValues;
    }
} // namespace sw
