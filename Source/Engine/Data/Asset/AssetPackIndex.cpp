#include "pch.h"

#include "Engine/Data/Asset/AssetPackIndex.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetPaths.h"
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
        };
    } // namespace

    expected<string> AssetPackIndex::makeText( string_view domain ) const
    {
        using Internal                     = AssetPackIndexInternal;
        vector<AssetIndexEntry> listSorted = _listEntry;
        VectorUtil::sort( listSorted, []( const AssetIndexEntry& left, const AssetIndexEntry& right )
        { return left._guid < right._guid; } );
        const expected<void> unique = AssetIndexLayer::validateLines( listSorted, _listRedirect );
        if ( unique.has_value() == false )
            return unexpected( unique.error() );
        XMLDocument   document;
        const XMLNode root = document.appendRoot( Internal::kRootName );
        AssetXMLFormat::writeXMLVersion( root, kFormatVersion );
        for ( const AssetIndexEntry& entry : listSorted )
        {
            const string_view packPath = domain.empty() ? string_view{ entry._assetID } : AssetPaths::findUnderDomain( entry._assetID, domain );
            if ( packPath.empty() )
                return unexpected( Error{ Error::Type::InvalidArgument, "an asset index line is outside the domain of its pack", entry._assetID } );
            AssetPackIndexEntryDef def;
            def._guid = entry._guid.toString();
            def._path = string{ packPath };
            XMLFields::writeProperties( root.appendChild( Internal::kEntryName ), def );
        }
        for ( const AssetIdentityRedirect& redirect : _listRedirect ) // 표의 글 순서다 — 같은 입력은 같은 바이트
        {
            XMLFields::writeProperties( root.appendChild( AssetRedirect::kIdentityRedirectElement ), AssetIdentityRedirectDef::make( redirect ) );
        }
        return document.saveToString();
    }

    expected<AssetPackIndex> AssetPackIndex::parseText( string_view text, string_view sourceName, string_view domain )
    {
        using Internal = AssetPackIndexInternal;
        XMLDocument document;
        if ( document.parse( text, sourceName ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the asset index is not XML", sourceName } );
        const XMLNode root = document.getRoot( Internal::kRootName );
        if ( root.isValid() == false || AssetXMLFormat::readXMLVersion( root ) != kFormatVersion )
            return unexpected( Error{ Error::Type::Unsupported, "the asset index root or formatVersion is not this build's", sourceName } );
        AssetPackIndex index;
        for ( const XMLNode line : root.children() )
        {
            if ( line.isNamed( AssetRedirect::kIdentityRedirectElement ) )
            {
                const auto                            def      = XMLFields::readPropertiesAndReport<AssetIdentityRedirectDef>( line, sourceName );
                const optional<AssetIdentityRedirect> redirect = def._bValid ? def._value.parse() : nullopt;
                if ( redirect.has_value() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "an asset index line is not <IdentityRedirect from to>", sourceName } );
                index._listRedirect.push_back( *redirect );
                continue;
            }
            if ( line.isNamed( Internal::kEntryName ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "an asset index line is not <Asset guid path>", sourceName } );
            auto [entry, bEntryRead]       = XMLFields::readPropertiesAndReport<AssetPackIndexEntryDef>( line, sourceName );
            const optional<AssetGUID> guid = AssetGUID::tryParse( entry._guid );
            if ( bEntryRead == false || guid.has_value() == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "an asset index line is not <Asset guid path>", sourceName } );
            index._listEntry.push_back( AssetIndexEntry{ *guid, domain.empty() ? std::move( entry._path ) : AssetPaths::makeAssetID( domain, entry._path ) } );
        }
        const expected<void> unique = AssetIndexLayer::validateLines( index._listEntry, index._listRedirect );
        if ( unique.has_value() == false )
            return unexpected( unique.error() );
        return index;
    }
} // namespace sw

#include "AssetPackIndex.cpp.gen.inl"
