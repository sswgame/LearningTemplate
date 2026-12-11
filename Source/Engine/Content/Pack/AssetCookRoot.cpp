#include "pch.h"

#include "Engine/Content/Pack/AssetCookRoot.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AssetCookRoot::getEntries, const AssetCookRoot, "AssetCookRoot", RegistrationOrder::Insertion, true )

    void AssetCookRoot::appendRoots( vector<string>& outListAssetID )
    {
        for ( const AssetCookRoot* pRoot : getEntries().getItems() )
        {
            outListAssetID.emplace_back( pRoot->_assetID );
        }
    }
} // namespace sw
