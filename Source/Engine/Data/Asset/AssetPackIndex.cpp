#include "pch.h"

#include "Engine/Data/Asset/AssetPackIndex.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIDKey.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 색인 한 줄(`<Asset guid path>`)의 속성 스키마입니다. */
    REFLECT()
    struct AssetPackIndexEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _guid; ///< `AssetGUID` 글 표기
        PROPERTY( Required )
        string _path;
    };

    namespace
    {
        struct AssetPackIndexInternal
        {
            static constexpr const utf8* kRootName  = "AssetIndex";
            static constexpr const utf8* kEntryName = "Asset";

            /** @brief 줄들에 겹친 GUID · 경로(대소문자 무시)가 없으면 빈 결과, 있으면 그 까닭입니다. 정렬된 목록을 받는다. */
            [[nodiscard]] static expected<void> validateUnique( const vector<AssetPackIndexEntry>& listSorted )
            {
                unordered_set<AssetIDKey> uniquePath;
                for ( size_t index = 0; index < listSorted.size(); ++index )
                {
                    if ( index > 0 && listSorted[index]._guid == listSorted[index - 1]._guid )
                        return unexpected( Error{ ErrorType::AlreadyExists, "two files of one pack carry the same asset GUID", listSorted[index]._path } );
                    if ( listSorted[index]._path.empty() || uniquePath.insert( AssetIDKey( listSorted[index]._path ) ).second == false )
                        return unexpected( Error{ ErrorType::InvalidArgument, "an asset index line has an empty or repeated path", listSorted[index]._path } );
                }
                return {};
            }

            static void sortByGUID( vector<AssetPackIndexEntry>& inoutList )
            {
                VectorUtil::sort( inoutList, []( const AssetPackIndexEntry& left, const AssetPackIndexEntry& right )
                { return left._guid < right._guid; } );
            }
        };
    } // namespace

    expected<string> AssetPackIndex::makeText() const
    {
        using Internal                         = AssetPackIndexInternal;
        vector<AssetPackIndexEntry> listSorted = _listEntry;
        Internal::sortByGUID( listSorted );
        const expected<void> unique = Internal::validateUnique( listSorted );
        if ( unique.has_value() == false )
            return unexpected( unique.error() );
        XMLDocument   document;
        const XMLNode root = document.appendRoot( Internal::kRootName );
        AssetXMLFormat::writeXMLVersion( root, kFormatVersion );
        for ( const AssetPackIndexEntry& entry : listSorted )
        {
            AssetPackIndexEntryDef def;
            def._guid = entry._guid.toString();
            def._path = entry._path;
            XMLFields::writeProperties( root.appendChild( Internal::kEntryName ), def );
        }
        for ( const AssetIdentityRedirect& redirect : _listRedirect ) // 표의 글 순서다 — 같은 입력은 같은 바이트
        {
            XMLFields::writeProperties( root.appendChild( AssetRedirect::kIdentityRedirectElement ), AssetIdentityRedirectDef::make( redirect ) );
        }
        return document.saveToString();
    }

    expected<AssetPackIndex> AssetPackIndex::parseText( string_view text, string_view sourceName )
    {
        using Internal = AssetPackIndexInternal;
        XMLDocument document;
        if ( document.parse( text, sourceName ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the asset index is not XML", sourceName } );
        const XMLNode root = document.getRoot( Internal::kRootName );
        if ( root.isValid() == false || AssetXMLFormat::readXMLVersion( root ) != kFormatVersion )
            return unexpected( Error{ ErrorType::Unsupported, "the asset index root or formatVersion is not this build's", sourceName } );
        AssetPackIndex index;
        for ( const XMLNode line : root.children() )
        {
            if ( line.isNamed( AssetRedirect::kIdentityRedirectElement ) )
            {
                const auto                            def      = XMLFields::readPropertiesAndReport<AssetIdentityRedirectDef>( line, sourceName );
                const optional<AssetIdentityRedirect> redirect = def._bValid ? def._value.parse() : nullopt;
                if ( redirect.has_value() == false )
                    return unexpected( Error{ ErrorType::InvalidArgument, "an asset index line is not <IdentityRedirect from to>", sourceName } );
                index._listRedirect.push_back( *redirect );
                continue;
            }
            if ( line.isNamed( Internal::kEntryName ) == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "an asset index line is not <Asset guid path>", sourceName } );
            auto [entry, bEntryRead]       = XMLFields::readPropertiesAndReport<AssetPackIndexEntryDef>( line, sourceName );
            const optional<AssetGUID> guid = AssetGUID::tryParse( entry._guid );
            if ( bEntryRead == false || guid.has_value() == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "an asset index line is not <Asset guid path>", sourceName } );
            index._listEntry.push_back( AssetPackIndexEntry{ *guid, std::move( entry._path ) } );
        }
        vector<AssetPackIndexEntry> listSorted = index._listEntry;
        Internal::sortByGUID( listSorted );
        const expected<void> unique = Internal::validateUnique( listSorted );
        if ( unique.has_value() == false )
            return unexpected( unique.error() );
        return index;
    }
} // namespace sw

#include "AssetPackIndex.cpp.gen.inl"
