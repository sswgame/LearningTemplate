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

namespace sw
{
    namespace
    {
        struct AssetPackIndexInternal
        {
            static constexpr const utf8* kRootName  = "AssetIndex";
            static constexpr const utf8* kEntryName = "Asset";

            /** @brief 줄들에 겹친 GUID · 경로(대소문자 무시)가 없으면 빈 결과, 있으면 그 까닭입니다. 정렬된 목록을 받는다. */
            [[nodiscard]] static expected<void> validateUnique( const vector<AssetPackIndexEntry>& sortedList )
            {
                unordered_set<AssetIDKey> pathSet;
                for ( size_t index = 0; index < sortedList.size(); ++index )
                {
                    if ( index > 0 && sortedList[index]._guid == sortedList[index - 1]._guid )
                        return unexpected( Error{ ErrorKind::AlreadyExists, "two files of one pack carry the same asset GUID", sortedList[index]._path } );
                    if ( sortedList[index]._path.empty() || pathSet.insert( AssetIDKey( sortedList[index]._path ) ).second == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "an asset index line has an empty or repeated path", sortedList[index]._path } );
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
        vector<AssetPackIndexEntry> sortedList = _entryList;
        Internal::sortByGUID( sortedList );
        const expected<void> unique = Internal::validateUnique( sortedList );
        if ( unique.has_value() == false )
            return unexpected( unique.error() );
        XMLDocument   document;
        const XMLNode root = document.appendRoot( Internal::kRootName );
        AssetXMLFormat::writeXMLVersion( root, kFormatVersion );
        for ( const AssetPackIndexEntry& entry : sortedList )
        {
            AssetPackIndexEntryDef def;
            def._guid = entry._guid.toString();
            def._path = entry._path;
            XMLFields::writeProperties( root.appendChild( Internal::kEntryName ), def );
        }
        for ( const AssetIdentityRedirect& redirect : _redirects ) // 표의 글 순서다 — 같은 입력은 같은 바이트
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
            return unexpected( Error{ ErrorKind::InvalidArgument, "the asset index is not XML", sourceName } );
        const XMLNode root = document.getRoot( Internal::kRootName );
        if ( root.isValid() == false || AssetXMLFormat::readXMLVersion( root ) != kFormatVersion )
            return unexpected( Error{ ErrorKind::Unsupported, "the asset index root or formatVersion is not this build's", sourceName } );
        AssetPackIndex index;
        for ( const XMLNode line : root.children() )
        {
            if ( line.isNamed( AssetRedirect::kIdentityRedirectElement ) )
            {
                const auto                            def      = XMLFields::readPropertiesAndReport<AssetIdentityRedirectDef>( line, sourceName );
                const optional<AssetIdentityRedirect> redirect = def._bValid ? def._value.parse() : nullopt;
                if ( redirect.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "an asset index line is not <IdentityRedirect from to>", sourceName } );
                index._redirects.push_back( *redirect );
                continue;
            }
            if ( line.isNamed( Internal::kEntryName ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "an asset index line is not <Asset guid path>", sourceName } );
            auto [entry, bEntryRead]       = XMLFields::readPropertiesAndReport<AssetPackIndexEntryDef>( line, sourceName );
            const optional<AssetGUID> guid = AssetGUID::tryParse( entry._guid );
            if ( bEntryRead == false || guid.has_value() == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "an asset index line is not <Asset guid path>", sourceName } );
            index._entryList.push_back( AssetPackIndexEntry{ *guid, std::move( entry._path ) } );
        }
        vector<AssetPackIndexEntry> sortedList = index._entryList;
        Internal::sortByGUID( sortedList );
        const expected<void> unique = Internal::validateUnique( sortedList );
        if ( unique.has_value() == false )
            return unexpected( unique.error() );
        return index;
    }
} // namespace sw
