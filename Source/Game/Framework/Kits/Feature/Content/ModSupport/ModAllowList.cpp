#include "pch.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModAllowList.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

namespace sw
{
    namespace
    {
        struct ModAllowListInternal
        {
            static constexpr size_t kHashTextLength = 16;
        };
    } // namespace
} // namespace sw

namespace sw
{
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
        const bool bClean = XMLCatalogReadResult::readInDocumentOrder( list, XMLCatalogRoot{ root }, context, kArrElement ).isClean();
        (void)context.report();
        if ( bClean == false )
            return false;
        outList = std::move( list );
        return true;
    }

    bool ModAllowList::readMod( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<ModAllowEntryDef>( node, context );
        if ( bDefRead == false )
            return false;
        ModDigestEntry entry;
        const bool     bRead = ModManifest::isValidID( def._id ) && ModVersion::parse( def._version, entry._version ) && def._contentHash.size() == ModAllowListInternal::kHashTextLength &&
                           StringUtil::parseUint64( def._contentHash, entry._contentHash, 16 );
        if ( bRead == false )
        {
            context.addError( "ModAllowList.BadEntry", "<Mod> needs id (a-z, 0-9, _), version (major.minor.patch) and contentHash (16 hex digits)" );
            return false;
        }
        entry._id = std::move( def._id );
        for ( const ModDigestEntry& listed : _listEntry )
        {
            if ( listed._id == entry._id )
            {
                context.addError( "ModAllowList.DuplicateID", "mod '%#' is listed twice", entry._id );
                return false;
            }
        }
        _listEntry.push_back( std::move( entry ) );
        return true;
    }

    bool ModAllowList::validateDigest( const ModSetDigest& digest ) const
    {
        for ( const ModDigestEntry& active : digest._listEntry )
        {
            const ModDigestEntry* pAllowed = nullptr;
            for ( const ModDigestEntry& entry : _listEntry )
            {
                if ( entry._id == active._id )
                    pAllowed = &entry;
            }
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
