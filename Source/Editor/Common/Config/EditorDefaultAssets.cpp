#include "pch.h"

#include "Editor/Common/Config/EditorDefaultAssets.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/System/Config/DefaultAssetTable.h"

namespace sw::editor
{
    bool EditorDefaultAssets::load( EditorDefaultAssets& outAssets )
    {
        return DefaultAssetTable::load( AssetID{ kAsset }, outAssets );
    }
} // namespace sw::editor
