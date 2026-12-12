#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Catalog/VoxelBlockCatalog.h"

#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    namespace
    {
        struct VoxelBlockInternal
        {
            /** @brief 블록 번호의 상한입니다(`VoxelBlockIndex` 가 uint8). */
            static constexpr size_t kMaxBlockCount = 255;

            /** @brief 면 칸 속성 @p pName 을 정수로 읽어 @p outTile 에 넣습니다. 적었으면 true, 없으면 false 이고, 정수가 아니면 오류를 남기고 @p inoutbValid 를 false 로 바꿉니다. */
            [[nodiscard]] static bool readTile( const XMLNode& node, const utf8* pName, ValidationContext& context, int32& outTile, bool& inoutbValid )
            {
                optional<int32> tile;
                inoutbValid = node.readAttribute( pName, Requirement::Optional, tile, context ) && inoutbValid;
                if ( tile.has_value() )
                    outTile = *tile;
                return tile.has_value();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    VoxelCoord getVoxelFaceOffset( VoxelFace face )
    {
        switch ( face )
        {
            case VoxelFace::PositiveX:
                return VoxelCoord{ 1, 0, 0 };
            case VoxelFace::NegativeX:
                return VoxelCoord{ -1, 0, 0 };
            case VoxelFace::PositiveY:
                return VoxelCoord{ 0, 1, 0 };
            case VoxelFace::NegativeY:
                return VoxelCoord{ 0, -1, 0 };
            case VoxelFace::PositiveZ:
                return VoxelCoord{ 0, 0, 1 };
            case VoxelFace::NegativeZ:
                return VoxelCoord{ 0, 0, -1 };
        }
        return VoxelCoord{};
    }

    VoxelBlockCatalog::VoxelBlockCatalog()
        : _catalog{}
        , _atlasColumns{ VoxelBlockCatalogRootDef{}._atlasColumns }
        , _atlasRows{ VoxelBlockCatalogRootDef{}._atlasRows }
        , _tileTexels{ VoxelBlockCatalogRootDef{}._tileTexels }
    {
    }

    expected<VoxelBlockIndex> VoxelBlockCatalog::addBlock( const VoxelBlockDef& block )
    {
        // 블록 번호는 인덱스 + 1 이다. 저장된 월드가 이 번호를 쓰므로 겹친 id 는 카탈로그가 거절한다(앞 블록의 번호와 값을 지킨다).
        if ( _catalog.getCount() >= VoxelBlockInternal::kMaxBlockCount )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the block catalog already holds 255 blocks", block._id.c_str() } );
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
        const bool bSame = atlasGrid._x == static_cast<float32>( _atlasColumns ) && atlasGrid._y == static_cast<float32>( _atlasRows ) &&
                           atlasGrid._z == static_cast<float32>( _tileTexels );
        if ( bSame == false )
        {
            SW_LOG_ERROR_ID( "VoxelBlockCatalog.AtlasGridMismatch", "VoxelBlockCatalog: material '%#' _atlasGrid (%#, %#, %#) differs from the catalog atlas %# x %# with %# texel tiles",
                             materialName, atlasGrid._x, atlasGrid._y, atlasGrid._z, _atlasColumns, _atlasRows, _tileTexels );
        }
        return bSame;
    }

    bool VoxelAtlasGridGate::update( const VoxelBlockCatalog& catalog, bool bMaterialsReady, const float4* pOpaqueGrid, const float4* pWaterGrid, string_view materialName )
    {
        if ( _state == State::Pending && bMaterialsReady )
        {
            const bool bSame = catalog.validateAtlasGrid( pOpaqueGrid != nullptr ? *pOpaqueGrid : float4{}, materialName ) &&
                               catalog.validateAtlasGrid( pWaterGrid != nullptr ? *pWaterGrid : float4{}, materialName );
            _state = bSame ? State::Matches : State::Differs;
        }
        return canDraw();
    }

    XMLElementReadResult VoxelBlockCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<VoxelBlockCatalogRootDef>( context );
        if ( bRootDefRead == false )
            return XMLElementReadResult::makeFailed();
        _atlasColumns                          = rootDef._atlasColumns;
        _atlasRows                             = rootDef._atlasRows;
        _tileTexels                            = rootDef._tileTexels;
        using Element                          = XMLCatalogElement<VoxelBlockCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&VoxelBlockCatalog::loadBlock>( "Block" ),
        };
        // 얻는 블록(`drop`)이 같은 카탈로그의 블록인지는 참조 표(`datacatalogreferences.xml`)가 본다 — 틀리면 카탈로그 읽기와 쿠킹이 실패한다.
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool VoxelBlockCatalog::loadBlock( const XMLNode& node, ValidationContext& context )
    {
        using Internal       = VoxelBlockInternal;
        auto [block, bValid] = XMLFields::readProperties<VoxelBlockDef>( node, context, { "tile", "top", "bottom", "side" } );
        // 면은 `tile` 하나 또는 `top` · `bottom` · `side` 셋이다. 빠진 면을 다른 면 값으로 채우지 않는다.
        int32      tile      = 0;
        int32      top       = 0;
        int32      bottom    = 0;
        int32      side      = 0;
        const bool bTile     = Internal::readTile( node, "tile", context, tile, bValid );
        const bool bTop      = Internal::readTile( node, "top", context, top, bValid );
        const bool bBottom   = Internal::readTile( node, "bottom", context, bottom, bValid );
        const bool bSide     = Internal::readTile( node, "side", context, side, bValid );
        const bool bAnyFace  = bTop || bBottom || bSide;
        const bool bAllFaces = bTop && bBottom && bSide;
        if ( bTile && bAnyFace == false )
        {
            top    = tile;
            bottom = tile;
            side   = tile;
        }
        else if ( bTile || bAllFaces == false )
        {
            context.addError( "VoxelBlockCatalog.BlockNeedsEitherTile", "block '%#' needs either tile=\"...\" alone or all of top, bottom and side", block._id.c_str() );
            bValid = false;
        }
        const int32 tileCount = _atlasColumns * _atlasRows;
        for ( const int32 faceTile : { top, bottom, side } )
        {
            if ( faceTile < 0 || faceTile >= tileCount )
            {
                context.addError( "VoxelBlockCatalog.BlockUsesTileOutside", "block '%#' uses tile %# outside the %#x%# atlas", block._id.c_str(), faceTile, _atlasColumns, _atlasRows );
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
            context.addError( "VoxelBlockCatalog.BlockNotAdded", "block '%#' was not added: %# (%#)", block._id.c_str(), added.error().message(), added.error().detail() );
        return added.has_value();
    }
} // namespace sw

namespace sw
{
    /** @brief `VoxelBlockCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( VoxelBlocks, VoxelBlockCatalog, SW_KIT_API, VoxelBlockCatalog::kAssetType.withLoader( AssetTypeLoader::of<VoxelBlockCatalog>( MemoryTag::Game ) ) );
} // namespace sw
