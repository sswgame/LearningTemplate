#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    namespace
    {
        struct VoxelBlockCatalogInternal
        {
            /** @brief 블록 번호의 상한입니다(`VoxelBlockIndex` 가 uint8). */
            static constexpr size_t kMaxBlockCount = 255;
        };
    } // namespace

    VoxelCoord VoxelCoord::getFaceOffset( VoxelFace face )
    {
        constexpr int32 kBack = -1; // 음의 축 쪽으로 한 칸
        switch ( face )
        {
            case VoxelFace::PositiveX:
                return VoxelCoord{ 1, 0, 0 };
            case VoxelFace::NegativeX:
                return VoxelCoord{ kBack, 0, 0 };
            case VoxelFace::PositiveY:
                return VoxelCoord{ 0, 1, 0 };
            case VoxelFace::NegativeY:
                return VoxelCoord{ 0, kBack, 0 };
            case VoxelFace::PositiveZ:
                return VoxelCoord{ 0, 0, 1 };
            case VoxelFace::NegativeZ:
                return VoxelCoord{ 0, 0, kBack };
        }
        return VoxelCoord{};
    }

    VoxelBlockCatalog::VoxelBlockCatalog()
        : _catalog{}
        , _rootDef{}
    {
    }

    expected<VoxelBlockIndex> VoxelBlockCatalog::addBlock( const VoxelBlockDef& block )
    {
        // 블록 번호는 인덱스 + 1 이다. 저장된 월드가 이 번호를 쓰므로 겹친 id 는 카탈로그가 거절한다(앞 블록의 번호와 값을 지킨다).
        if ( _catalog.getCount() >= VoxelBlockCatalogInternal::kMaxBlockCount )
            return unexpected( Error{ ErrorType::InvalidArgument, "the block catalog already holds 255 blocks", block._id.c_str() } );
        VoxelBlockDef stored        = block;
        stored._index               = static_cast<VoxelBlockIndex>( _catalog.getCount() + 1 );
        const expected<int32> added = _catalog.tryAdd( stored );
        if ( added.has_value() == false )
            return unexpected( added.error() );
        return stored._index;
    }

    const VoxelBlockDef* VoxelBlockCatalog::findBlock( VoxelBlockIndex index ) const
    {
        if ( index == kVoxelAirBlock || index > _catalog.getCount() )
            return nullptr;
        return &_catalog.getAt( static_cast<size_t>( index - 1 ) );
    }

    const utf8* VoxelBlockCatalog::getBlockLogName( VoxelBlockIndex index ) const
    {
        const VoxelBlockDef* pBlock = findBlock( index );
        return pBlock != nullptr ? pBlock->_name.c_str() : "empty";
    }

    optional<VoxelBlockIndex> VoxelBlockCatalog::findBlockIndex( const hashed_string& blockID ) const
    {
        return _catalog.findIndex( blockID ).transform( []( int32 index )
        { return static_cast<VoxelBlockIndex>( index + 1 ); } );
    }

    bool VoxelBlockCatalog::isSolid( VoxelBlockIndex index ) const
    {
        const VoxelBlockDef* pBlock = findBlock( index );
        return pBlock != nullptr && pBlock->_bSolid != SW_FALSE;
    }

    bool VoxelBlockCatalog::isOpaque( VoxelBlockIndex index ) const
    {
        const VoxelBlockDef* pBlock = findBlock( index );
        return pBlock != nullptr && pBlock->_bOpaque != SW_FALSE;
    }

    bool VoxelBlockCatalog::validateAtlasGrid( const float4& atlasGrid, string_view materialName ) const
    {
        const bool bSame = atlasGrid._x == static_cast<float32>( _rootDef._atlasColumns ) && atlasGrid._y == static_cast<float32>( _rootDef._atlasRows ) &&
                           atlasGrid._z == static_cast<float32>( _rootDef._tileTexels );
        if ( bSame == false )
        {
            SW_LOG_ERROR_ID( "VoxelBlockCatalog.AtlasGridMismatch", "VoxelBlockCatalog: material '%#' _atlasGrid (%#, %#, %#) differs from the catalog atlas %# x %# with %# texel tiles",
                             materialName, atlasGrid._x, atlasGrid._y, atlasGrid._z, _rootDef._atlasColumns, _rootDef._atlasRows, _rootDef._tileTexels );
        }
        return bSame;
    }

    bool VoxelAtlasGridValidation::update( const VoxelBlockCatalog& catalog, bool bMaterialsReady, const float4* pOpaqueGrid, const float4* pWaterGrid, string_view materialName )
    {
        if ( _state == State::Pending && bMaterialsReady )
        {
            const bool bSame = catalog.validateAtlasGrid( pOpaqueGrid != nullptr ? *pOpaqueGrid : float4{}, materialName ) &&
                               catalog.validateAtlasGrid( pWaterGrid != nullptr ? *pWaterGrid : float4{}, materialName );
            _state           = bSame ? State::Matches : State::Differs;
        }
        return canDraw();
    }

    XMLElementReadResult VoxelBlockCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<VoxelBlockCatalogRootDef>( context );
        if ( bRootDefRead == false )
            return XMLElementReadResult::makeFailed();
        _rootDef                               = rootDef;
        using Element                          = XMLCatalogElement<VoxelBlockCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&VoxelBlockCatalog::loadBlock>( "Block" ),
        };
        // 얻는 블록(`drop`)이 같은 카탈로그의 블록인지는 참조 표(`data_catalog_references.xml`)가 본다 — 틀리면 카탈로그 읽기와 쿠킹이 실패한다.
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool VoxelBlockCatalog::loadBlock( const XMLNode& node, ValidationContext& context )
    {
        auto [block, bValid] = XMLFields::readProperties<VoxelBlockDef>( node, context );
        // 면은 `tile` 하나 또는 `top` · `bottom` · `side` 셋이다. 빠진 면을 다른 면 값으로 채우지 않는다.
        int32      top       = 0;
        int32      bottom    = 0;
        int32      side      = 0;
        const bool bAnyFace  = block._top.has_value() || block._bottom.has_value() || block._side.has_value();
        const bool bAllFaces = block._top.has_value() && block._bottom.has_value() && block._side.has_value();
        if ( block._tile.has_value() && bAnyFace == false )
        {
            top    = *block._tile;
            bottom = *block._tile;
            side   = *block._tile;
        }
        else if ( block._tile.has_value() == false && bAllFaces )
        {
            top    = *block._top;
            bottom = *block._bottom;
            side   = *block._side;
        }
        else
        {
            context.addError( "VoxelBlockCatalog.BlockNeedsEitherTile", "block '%#' needs either tile=\"...\" alone or all of top, bottom and side", block._id.c_str() );
            bValid = false;
        }
        const int32 tileCount = _rootDef._atlasColumns * _rootDef._atlasRows;
        for ( const int32 faceTile : { top, bottom, side } )
        {
            if ( faceTile >= tileCount )
            {
                context.addError( "VoxelBlockCatalog.BlockUsesTileOutside", "block '%#' uses tile %# outside the %#x%# atlas", block._id.c_str(), faceTile, _rootDef._atlasColumns, _rootDef._atlasRows );
                bValid = false;
            }
        }
        block._arrFaceTile[static_cast<int32>( VoxelFace::PositiveX )] = side;
        block._arrFaceTile[static_cast<int32>( VoxelFace::NegativeX )] = side;
        block._arrFaceTile[static_cast<int32>( VoxelFace::PositiveZ )] = side;
        block._arrFaceTile[static_cast<int32>( VoxelFace::NegativeZ )] = side;
        block._arrFaceTile[static_cast<int32>( VoxelFace::PositiveY )] = top;
        block._arrFaceTile[static_cast<int32>( VoxelFace::NegativeY )] = bottom;
        if ( bValid == false )
            return false;
        const expected<VoxelBlockIndex> added = addBlock( block );
        if ( added.has_value() == false )
            context.addError( "VoxelBlockCatalog.BlockNotAdded", "block '%#' was not added: %#", block._id.c_str(), added.error() );
        return added.has_value();
    }

    /** @brief `VoxelBlockCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( VoxelBlocks, VoxelBlockCatalog, SW_KIT_API, VoxelBlockCatalog::kAssetType.withLoader( AssetTypeLoader::of<VoxelBlockCatalog>( MemoryTag::Game ) ) );
} // namespace sw
