/**
 * @file ScopedAssetIndex.h
 * @brief 케이스 동안 에셋 색인(`AssetIndex`)을 바꿔 걸고 사라질 때 앞 색인을 되돌리는 테스트 픽스처입니다.
 * @details 손으로 `install( previous )` 를 케이스 끝에 두면 그 사이 REQUIRE 로 케이스가 멈출 때 바꾼 색인이 다음 케이스로 남는다. 되돌리기를 소멸자에 둔다.
 */
#pragma once
#include "Engine/Data/Content/AssetIndex.h"

#include "Unit/Engine/Data/Content/AssetIndexTestAccess.h"

namespace sw::test
{
    /**
     * @class ScopedAssetIndex
     * @brief 만들 때 색인을 걸고 사라질 때 앞 색인을 되돌립니다.
     */
    class ScopedAssetIndex
    {
    public:
        /** @brief 지금 색인의 사본을 겁니다. 케이스가 적은 줄(`AssetIndex::record`)은 사본에만 남는다. */
        ScopedAssetIndex()
            : _previous{ sw::AssetIndexTestAccess::install( AssetIndex{} ) }
        {
            (void)sw::AssetIndexTestAccess::install( _previous );
        }
        /** @brief @p index 를 겁니다. */
        explicit ScopedAssetIndex( AssetIndex index )
            : _previous{ sw::AssetIndexTestAccess::install( std::move( index ) ) }
        {
        }
        ~ScopedAssetIndex() { (void)sw::AssetIndexTestAccess::install( std::move( _previous ) ); }
        ScopedAssetIndex( const ScopedAssetIndex& )            = delete;
        ScopedAssetIndex& operator=( const ScopedAssetIndex& ) = delete;

    private:
        AssetIndex _previous;
    };
} // namespace sw::test
