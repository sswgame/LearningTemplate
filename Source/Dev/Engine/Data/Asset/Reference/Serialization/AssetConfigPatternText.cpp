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
            /** @brief @p value 에서 키 길 @p keys(@p keyIndex 부터)를 따라 내려간 객체들을 모읍니다. 가는 길의 배열은 원소마다 내려간다. */
            static void collectObjects( const JSONValue& value, const vector<string_view>& keys, size_t keyIndex, vector<JSONValue>& outObjects )
            {
                if ( value.isArray() )
                {
                    for ( size_t index = 0; index < value.size(); ++index )
                    {
                        collectObjects( value.at( index ), keys, keyIndex, outObjects );
                    }
                    return;
                }
                if ( value.isObject() == false )
                    return;
                if ( keyIndex == keys.size() )
                {
                    outObjects.push_back( value );
                    return;
                }
                const JSONValue child = value.get( keys[keyIndex] );
                if ( child.isValid() )
                    collectObjects( child, keys, keyIndex + 1, outObjects );
            }

            /** @brief 칸 값의 글(글 하나 · 글 배열의 원소)을 돌려줍니다. */
            static vector<string> readTexts( const JSONValue& value )
            {
                vector<string> texts;
                const auto     append = [&texts]( const JSONValue& element )
                {
                    if ( element.isString() )
                        texts.push_back( element.asString() );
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
                return texts;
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
        vector<AssetConfigPatternValues> valuesList;
        vector<string_view>              keys = StringUtil::split( keyPath, ".", StringUtil::kSplitDropEmpty );
        if ( keys.empty() )
            return valuesList; // 빈 키 길은 규칙 읽기의 검사(`AssetReferenceFieldsConfig::validate`)가 거절했다
        const string_view key = keys.back();
        keys.pop_back();
        vector<JSONValue> objects;
        Internal::collectObjects( _document->getRoot(), keys, 0, objects );
        for ( const JSONValue& object : objects )
        {
            AssetConfigPatternValues& values = valuesList.emplace_back();
            values._patterns                 = Internal::readTexts( object.get( key ) );
            if ( withinKey.empty() == false )
                values._withinList = Internal::readTexts( object.get( withinKey ) );
        }
        return valuesList;
    }
} // namespace sw
