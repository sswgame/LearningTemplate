// EXPECT-ERROR: PROPERTY( WriteTarget ) '_output'
#pragma once
#include "Engine/Data/Asset/AssetRef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    /** @brief 쓰는 자리 대상 종류입니다. */
    struct WriteTargetAsset
    {
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".writetarget.xml", AssetSuffixRole::Plain }
        };
        static constexpr AssetTypeDesc kAssetType{ "WriteTargetAsset", kArrAssetSuffix, 1, 0, {}, {} };
    };

    /** @brief `AssetRef<T>` 는 있는 에셋을 가리키므로 쓰는 자리가 될 수 없다. `WriteTarget` 은 `DataPath` 칸에만 붙는다. */
    REFLECT()
    struct WriteTargetOnAssetRefType
    {
        REFLECT_BODY();
        PROPERTY( WriteTarget )
        AssetRef<WriteTargetAsset> _output;
    };
} // namespace sw::fixture
