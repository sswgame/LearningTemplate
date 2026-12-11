#include "pch.h"

#include "Engine/Asset/Cook/AssetCompanionRule.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AssetCompanionRule::getEntries, const AssetCompanionRule, "AssetCompanionRule", RegistrationOrder::Insertion, true )

    void AssetCompanionRule::appendCompanionPaths( string_view assetID, vector<string>& outListPath )
    {
        for ( const AssetCompanionRule* pRule : getEntries().getItems() )
        {
            string path = pRule->_pMakePath( assetID );
            if ( path.empty() == false && string_view( path ) != assetID )
                outListPath.push_back( std::move( path ) );
        }
    }
} // namespace sw
