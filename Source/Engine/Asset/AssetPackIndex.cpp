#include "pch.h"

#include "Engine/Asset/AssetPackIndex.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIDKey.h"
#include "Engine/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw
{
    namespace
    {
        struct AssetPackIndexInternal
        {
            static constexpr const utf8* kRootName      = "AssetIndex";
            static constexpr const utf8* kEntryName     = "Asset";
            static constexpr const utf8* kGUIDAttribute = "guid";
            static constexpr const utf8* kPathAttribute = "path";
            static constexpr const utf8* kRedirectName  = "IdentityRedirect";
            static constexpr const utf8* kFromAttribute = "from";
            static constexpr const utf8* kToAttribute   = "to";

            /** @brief 줄들에 겹친 GUID · 경로(대소문자 무시)가 없으면 빈 결과, 있으면 그 까닭입니다. 정렬된 목록을 받는다. */
            [[nodiscard]] static expected<void> validateUnique( const vector<AssetPackIndexEntry>& listSorted )
            {
                unordered_set<AssetIDKey> setPath;
                for ( size_t index = 0; index < listSorted.size(); ++index )
                {
                    if ( index > 0 && listSorted[index]._guid == listSorted[index - 1]._guid )
                        return unexpected( Error{ ErrorKind::AlreadyExists, "two files of one pack carry the same asset GUID", listSorted[index]._path } );
                    if ( listSorted[index]._path.empty() || setPath.insert( AssetIDKey( listSorted[index]._path ) ).second == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "an asset index line has an empty or repeated path", listSorted[index]._path } );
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
            const XMLNode line = root.appendChild( Internal::kEntryName );
            line.appendAttribute( Internal::kGUIDAttribute, string_view{ entry._guid.toString() } );
            line.appendAttribute( Internal::kPathAttribute, string_view{ entry._path } );
        }
        for ( const AssetIdentityRedirect& redirect : _listRedirect ) // 표의 글 순서다 — 같은 입력은 같은 바이트
        {
            const XMLNode line = root.appendChild( Internal::kRedirectName );
            line.appendAttribute( Internal::kFromAttribute, string_view{ redirect._from.toString() } );
            line.appendAttribute( Internal::kToAttribute, string_view{ redirect._to.toString() } );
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
        for ( XMLNode line = root.findChild(); line.isValid(); line = line.findNextSibling() )
        {
            if ( line.isNamed( Internal::kRedirectName ) )
            {
                const optional<AssetGUID> from = AssetGUID::tryParse( line.getAttributeText( Internal::kFromAttribute ) );
                const optional<AssetGUID> to   = AssetGUID::tryParse( line.getAttributeText( Internal::kToAttribute ) );
                if ( from.has_value() == false || to.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "an asset index line is not <IdentityRedirect from to>", sourceName } );
                index._listRedirect.push_back( AssetIdentityRedirect{ *from, *to } );
                continue;
            }
            const optional<AssetGUID> guid = AssetGUID::tryParse( line.getAttributeText( Internal::kGUIDAttribute ) );
            if ( line.isNamed( Internal::kEntryName ) == false || guid.has_value() == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "an asset index line is not <Asset guid path>", sourceName } );
            index._listEntry.push_back( AssetPackIndexEntry{ *guid, string{ line.getAttributeText( Internal::kPathAttribute ) } } );
        }
        vector<AssetPackIndexEntry> listSorted = index._listEntry;
        Internal::sortByGUID( listSorted );
        const expected<void> unique = Internal::validateUnique( listSorted );
        if ( unique.has_value() == false )
            return unexpected( unique.error() );
        return index;
    }
} // namespace sw
