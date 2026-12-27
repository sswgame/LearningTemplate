#include "pch.h"

#include "Engine/Data/Content/Pack/AssetCookRoot.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AssetCookRoot::getEntries, const AssetCookRoot, "AssetCookRoot", RegistrationOrder::Insertion )

    void AssetCookRoot::appendRoots( vector<string>& outAssetIDs )
    {
        for ( const AssetCookRoot* pRoot : getEntries().getItems() )
        {
            outAssetIDs.emplace_back( pRoot->_assetID );
        }
    }
} // namespace sw
