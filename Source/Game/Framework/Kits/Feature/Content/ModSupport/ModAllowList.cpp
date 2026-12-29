#include "pch.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModAllowList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct ModAllowEntryDef @brief `<Mod>` 한 줄의 스키마입니다. */
    REFLECT()
    struct ModAllowEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _id;
        PROPERTY( Required )
        string _version; ///< `major.minor.patch`
        PROPERTY( Required )
        string _contentHash; ///< 팩 내용 요약(SHA-256, 16 진수 64 자리)
    };

    bool ModAllowList::parseXMLText( string_view text, string_view sourceName, ModAllowList& outList )
    {
        // 목록 하나의 판정은 문맥 하나에 적고 읽기를 끝낸 자리에서 낸다.
        ValidationContext context( sourceName );
        XMLDocument       doc;
        if ( doc.parse( text, sourceName ) == false )
        {
            context.addError( "ModAllowList.NotXML", "the mod allow list could not be parsed: %#", doc.getLastError() );
            return context.report();
        }
        const XMLNode root = doc.getRoot( kRootElement );
        if ( root.isValid() == false )
        {
            context.addError( "ModAllowList.WrongRoot", "the mod allow list has no <%#> root", kRootElement );
            return context.report();
        }
        ModAllowList list;
        using Element                          = XMLCatalogElement<ModAllowList>;
        static constexpr Element kArrElement[] = {
            Element::of<&ModAllowList::readMod>( "Mod" ).uncounted(), // 빈 목록은 모드를 하나도 허락하지 않는 맞는 목록이다
        };
        const bool bClean = XMLCatalogLoader::readInDocumentOrder( list, XMLCatalogRoot{ doc, root }, context, kArrElement ).isClean();
        (void)context.report();
        if ( bClean == false )
            return false;
        outList = std::move( list );
        return true;
    }

    bool ModAllowList::loadFile( const AbsolutePath& path, ModAllowList& outList )
    {
        string           text;
        const ReadResult read = FileUtil::readOptionalTextFile( path, text );
        if ( read == ReadResult::Missing )
        {
            SW_LOG_ERROR_ID( "ModAllowList.Missing", "A dedicated server mounts mods only from its allow list, and '%#' is missing", path.str() );
            return false;
        }
        if ( read == ReadResult::Invalid )
            return false; // 읽기가 이유를 남겼다
        return parseXMLText( text, path.str(), outList );
    }

    bool ModAllowList::readMod( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<ModAllowEntryDef>( node, context );
        if ( bDefRead == false )
            return false;
        ModDigestEntry entry;
        if ( ModSetDigest::readEntry( def._id, def._version, def._contentHash, entry ) == false )
        {
            context.addError( "ModAllowList.BadEntry", "<Mod> needs id (a-z, 0-9, _), version (major.minor.patch) and contentHash (64 hex digits, SHA-256)" );
            return false;
        }
        if ( VectorUtil::findBy<&ModDigestEntry::_id>( _listEntry, entry._id ) != nullptr )
        {
            context.addError( "ModAllowList.DuplicateID", "mod '%#' is listed twice", entry._id );
            return false;
        }
        _listEntry.push_back( std::move( entry ) );
        return true;
    }

    bool ModAllowList::validateDigest( const ModSetDigest& digest ) const
    {
        for ( const ModDigestEntry& active : digest._listEntry )
        {
            const ModDigestEntry* pAllowed = VectorUtil::findBy<&ModDigestEntry::_id>( _listEntry, active._id ); // 같은 id 는 읽기가 거절했다
            if ( pAllowed == nullptr )
            {
                SW_LOG_ERROR_ID( "ModAllowList.NotAllowed", "Mod '%#' is not on the server's allow list", active._id );
                return false;
            }
            if ( pAllowed->_version != active._version || pAllowed->_contentHash != active._contentHash )
            {
                SW_LOG_ERROR_ID( "ModAllowList.Mismatch", "Mod '%#' %# is allowed only as %# with its listed content hash - this copy differs", active._id, active._version.toString(),
                                 pAllowed->_version.toString() );
                return false;
            }
        }
        return true;
    }
} // namespace sw

#include "ModAllowList.cpp.gen.inl"
