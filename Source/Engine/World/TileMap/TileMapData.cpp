#include "pch.h"

#include "Engine/World/TileMap/TileMapData.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementValueRead.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/TileMap/TileSetAsset.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @brief 맵 머리(`<TileMap name width height scene>` 루트 속성)의 칸입니다. 크기가 1 이상이고 지원 범위 안인지는 읽기가 본다(빠지면 0 이라 같은 오류다).
     * @details 속성 칸이라 이 선언이 정본이다(Tiled TMX `<map width height>` 와 같은 모양).
     */
    REFLECT()
    struct TileMapHeaderParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY( Required )
        int32 _width{ 0 };
        PROPERTY( Required )
        int32 _height{ 0 };
        PROPERTY()
        AssetRef<SceneDocument> _scene;

        TileMapHeaderParams();
    };

    /** @brief 스폰(`<spawn x y/>`)의 칸입니다. 맵 안의 자리인지는 크기를 아는 읽기가 본다. */
    REFLECT()
    struct TileSpawnParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _x{ 0 };
        PROPERTY( Min = 0 )
        int32 _y{ 0 };
    };

    /** @brief 타일 레이어(`<tileLayer tileSet>`)의 칸입니다. 팔레트 · 셀은 자식 원소다. */
    REFLECT()
    struct TileLayerParams
    {
        REFLECT_BODY();

        PROPERTY()
        AssetRef<TileSetAsset> _tileSet;

        TileLayerParams();
    };

    /** @brief 팔레트 줄(`<palette><b name/>`)의 칸입니다. */
    REFLECT()
    struct TilePaletteEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
    };

    /** @brief 타일 레이어의 셀 목록(`<cells>팔레트 번호…</cells>`)입니다. 본문이 셀마다 팔레트 번호 + 1 이다(행 우선). */
    REFLECT()
    struct TileCellListParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Text )
        vector<int32> _listValue{};
    };

    /** @brief 데이터 레이어(`<dataLayers><layer name default>값…</layer>`)의 칸입니다. 본문이 셀마다 값이다(행 우선). 쓰는 쪽은 행마다 줄을 나눈 본문을 직접 적고 이 목록을 비워 둔다. */
    REFLECT()
    struct TileDataLayerParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY( Required )
        int32 _default{ 0 };
        PROPERTY( XMLForm = Text )
        vector<int32> _listValue{};
    };

    /** @brief `<t>` 에 적은 플래그 레이어 속성 하나입니다. 이름은 레이어 값(`TileFlagLayerInfo`)의 속성 이름이고, 값은 0 이 아니면 켜짐이다. */
    REFLECT()
    struct TileFlagValue
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY()
        int32 _value{ 0 };
    };

    /**
     * @brief 셀 하나(`<t h atlas tr tg tb [레이어 속성]>본문</t>`)의 칸입니다. 읽기만 쓴다 — 쓰기는 속성 차례와 생략 규칙이 파일 형식이라 `toXML` 이 직접 적는다.
     * @details 높이 · 틴트는 적었는지가 뜻이라(적지 않으면 레이어 값에서 정한다) 읽는 쪽이 적힌 칸 표(`PropertyWrittenSet`)로 본다. 0~255 밖은 자르지 않고 오류다.
     *          플래그 레이어 속성은 이름을 레이어 표가 정해 열린 이름 목록이 받고, 본문은 본문 레이어의 값이다("0" 으로 시작하면 꺼짐).
     */
    REFLECT()
    struct TileCellParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "h", Min = 0, Max = 255 )
        int32 _height{ 0 };
        PROPERTY( Name = "atlas", Min = 0, Max = 255 )
        int32 _atlasID{ 0 };
        PROPERTY( Name = "tr", Min = 0, Max = 255 )
        int32 _tintR{ 0 };
        PROPERTY( Name = "tg", Min = 0, Max = 255 )
        int32 _tintG{ 0 };
        PROPERTY( Name = "tb", Min = 0, Max = 255 )
        int32 _tintB{ 0 };
        PROPERTY()
        ExtraAttributeList<TileFlagValue> _listFlag{};
        PROPERTY( XMLForm = Text )
        string _text{};
    };

    namespace
    {
        struct TileMapDataInternal
        {
            static constexpr uint8 kArrEncounterTint[3]   = { 120, 190, 90 }; ///< 틴트를 적지 않은 타일의 종류별 색(R · G · B) — 조우 · 막힌 · 아래에서 지나는 타일
            static constexpr uint8 kArrBlockedTint[3]     = { 80, 80, 90 };
            static constexpr uint8 kArrPassThroughTint[3] = { 160, 170, 200 };

            // `<t>` 는 `TileCellParams` 로 읽는다. 철자가 틀린 이름(`atlass`)이 조용히 기본값이 되지 않게 칸도 레이어 표의 이름도 아닌 속성은 읽기 오류다.
            static constexpr const utf8* kArrKnownTileLayerChild[] = { "palette", "cells" };
            // 목록 원소가 담는 줄 이름이다. 이름으로 골라 읽으므로(`children( "t" )`) 다른 이름은 여기서 알린다.
            static constexpr const utf8* kArrTilesChild[]      = { "t" };
            static constexpr const utf8* kArrWarpsChild[]      = { "warp" };
            static constexpr const utf8* kArrPaletteChild[]    = { "b" };
            static constexpr const utf8* kArrDataLayersChild[] = { "layer" };

            /**
             * @brief `<t>` 하나의 레이어 값을 @p data 의 셀 @p elementIndex 에 채웁니다. 본문 레이어는 "0" 으로 시작하면 0 이고, 적지 않은 레이어는 레이어 표의 기본값입니다.
             * @return 레이어 표에 없는 속성 이름이 있으면(오류를 적고) false 입니다.
             */
            [[nodiscard]] static bool readFlags( const TileCellParams& cell, TileMapData& data, size_t elementIndex, ValidationContext& context )
            {
                for ( const TileFlagLayer layer : EnumRange<TileFlagLayer>{} )
                {
                    const TileFlagLayerInfo& info = EnumNameCache::getEnumData<TileFlagLayerInfo>( layer );
                    uint8&                   flag = data.getFlagLayer( layer )[elementIndex];
                    flag                          = info._defaultValue;
                    if ( info._pXMLAttribute == nullptr && cell._text.empty() == false )
                        flag = cell._text[0] != '0' ? 1 : 0;
                }
                bool bKnown = true;
                for ( const TileFlagValue& value : cell._listFlag )
                {
                    // 속성 이름은 레이어 표 하나가 정본이다(이름을 따로 적지 않는다).
                    TileFlagLayer found = TileFlagLayer::Count;
                    for ( const TileFlagLayer layer : EnumRange<TileFlagLayer>{} )
                    {
                        if ( XMLNode::isSameName( value._name.c_str(), EnumNameCache::getEnumData<TileFlagLayerInfo>( layer )._pXMLAttribute ) )
                            found = layer;
                    }
                    if ( found == TileFlagLayer::Count )
                    {
                        context.addError( "Xml.UnknownAttribute", "<t> has unknown attribute '%#'", value._name );
                        bKnown = false;
                        continue;
                    }
                    data.getFlagLayer( found )[elementIndex] = value._value != 0 ? 1 : 0;
                }
                return bKnown;
            }

            // ------------------------------------------------------------------------------
            // 읽기 단계 — `loadFromDetachedText` 이 위에서 아래로 부른다. false 를 돌려주는 단계는 읽기 오류(로그를 남겼다)라 호출한 쪽이 읽던 새 맵을 버린다.
            // 깨진 속성값은 읽기를 이어 가며 @p inoutValid 만 내린다(한 번에 모든 오류를 로그로 보인다).
            // ------------------------------------------------------------------------------

            /**
             * @brief 이름 · 크기 · 장면 · 역할(루트 속성 — `TileMapHeaderParams`) · 시작 위치를 읽습니다.
             * @details 크기는 필수이고 1 이상이다 — 빠지거나 깨진 크기를 다른 크기로 바꿔 읽지 않는다. 크기는 지원 범위(`isSizeSupported`) 안이어야 한다:
             *          파일이 말한 크기를 그대로 잡지 않는다 — 바로 뒤에서 `_width x _height` 셀짜리 배열 넷을 잡으므로, 손상되거나 손으로 잘못 적은 맵 하나가 수십억 셀 요청이 된다.
             */
            [[nodiscard]] static bool readHeader( const XMLNode& root, TileMapData& data, bool& inoutbValid, ValidationContext& context )
            {
                auto [header, bHeaderRead] = XMLFields::readProperties<TileMapHeaderParams>( root, context, nullptr, &XMLFields::isChildReadByCaller );
                if ( header._width <= 0 || header._height <= 0 )
                {
                    context.addError( "TileMap.InvalidSize", "<TileMap> needs width and height of at least 1" );
                    return false;
                }
                if ( bHeaderRead == false )
                    return false;
                data._name          = std::move( header._name );
                data._width         = header._width;
                data._height        = header._height;
                data._scenePath     = header._scene.path();
                const XMLNode spawn = root.findChild( "spawn" );
                if ( spawn.isValid() )
                {
                    TileSpawnParams params{ data._spawnX, data._spawnY };
                    inoutbValid = XMLFields::overlayProperties( spawn, params, context ) && inoutbValid; // 적지 않은 축은 지금 스폰 자리다
                    // 맵 안의 자리인지는 크기를 아는 여기서 본다(스키마 범위는 상수다).
                    const bool bInside = params._x < data._width && params._y < data._height;
                    if ( bInside == false )
                        context.addError( "TileMap.SpawnOutside", "<spawn x=\"%#\" y=\"%#\"> is outside the %#x%# map", params._x, params._y, data._width, data._height );
                    inoutbValid  = bInside && inoutbValid;
                    data._spawnX = bInside ? params._x : data._spawnX;
                    data._spawnY = bInside ? params._y : data._spawnY;
                }
                if ( TileMapData::isSizeSupported( data._width, data._height ) == false )
                {
                    context.addError( "TileMap.InvalidSize", "size %#x%# is beyond the supported tile count (%#)", data._width, data._height, TileMapData::kMaxTileCount );
                    return false;
                }
                return true;
            }

            /**
             * @brief 읽은 `<t>` 하나(@p cell)로 타일 비주얼(높이 · 아틀라스 · 틴트)을 만듭니다. 높이와 틴트를 적지 않은 타일은 레이어 값으로 비주얼을 만든다(그 타일의 데이터에서 온 값).
             * @details 0~255 밖 값은 칸 읽기가 이미 오류로 알렸다(읽기가 지므로 여기서 좁힌 값은 쓰이지 않는다).
             */
            static void makeTileVisual( const TileCellParams& cell, const PropertyWrittenSet& written, int32 index, bool bEncounter, bool bWalkable, bool bPassThrough, ValidationContext& context,
                                        TileMapData::Visual& outVisual, bool& inoutbValid )
            {
                outVisual._height = bEncounter ? 2 : ( bWalkable ? 1 : 0 );
                if ( written.isWritten( cell, cell._height ) )
                    outVisual._height = static_cast<uint8>( cell._height );
                outVisual._atlasID = static_cast<uint8>( cell._atlasID );

                const bool  bRedWritten   = written.isWritten( cell, cell._tintR );
                const bool  bGreenWritten = written.isWritten( cell, cell._tintG );
                const bool  bBlueWritten  = written.isWritten( cell, cell._tintB );
                const int32 tintCount     = static_cast<int32>( bRedWritten ) + static_cast<int32>( bGreenWritten ) + static_cast<int32>( bBlueWritten );
                if ( tintCount > 0 )
                {
                    // 틴트는 세 성분을 함께 적는다 — 빠진 성분을 어떤 값으로도 메우지 않는다.
                    if ( tintCount < 3 )
                    {
                        context.addError( "TileMap.InvalidAttributes", "tile %# needs all of tr, tg and tb", index );
                        inoutbValid = false;
                    }
                    outVisual._tintR = bRedWritten ? static_cast<uint8>( cell._tintR ) : outVisual._tintR;
                    outVisual._tintG = bGreenWritten ? static_cast<uint8>( cell._tintG ) : outVisual._tintG;
                    outVisual._tintB = bBlueWritten ? static_cast<uint8>( cell._tintB ) : outVisual._tintB;
                }
                else if ( bEncounter )
                {
                    outVisual._tintR = kArrEncounterTint[0];
                    outVisual._tintG = kArrEncounterTint[1];
                    outVisual._tintB = kArrEncounterTint[2];
                }
                else if ( bWalkable == false )
                {
                    outVisual._tintR = kArrBlockedTint[0];
                    outVisual._tintG = kArrBlockedTint[1];
                    outVisual._tintB = kArrBlockedTint[2];
                }
                else if ( bPassThrough )
                {
                    outVisual._tintR = kArrPassThroughTint[0];
                    outVisual._tintG = kArrPassThroughTint[1];
                    outVisual._tintB = kArrPassThroughTint[2];
                }
            }

            /** @brief `<tiles>` 의 `<t>` 를 읽어 플래그 레이어와 비주얼을 채웁니다. 셀 수(@p count)보다 많으면 오류이고 넘친 줄은 읽지 않습니다. 적지 않은 셀은 기본값입니다. */
            static void readTiles( const XMLNode& tiles, TileMapData& data, size_t count, bool& inoutbValid, ValidationContext& context )
            {
                inoutbValid = tiles.reportUnknownChildren( kArrTilesChild, context ) && inoutbValid;
                int32 index{ 0 };
                for ( const XMLNode tileNode : tiles.children( "t" ) )
                {
                    if ( index >= static_cast<int32>( count ) )
                    {
                        context.addError( "TileMap.TooManyTiles", "<tiles> has more <t> than the map's %# cells", static_cast<uint32>( count ) );
                        inoutbValid = false;
                        break;
                    }
                    const size_t       elementIndex = static_cast<size_t>( index );
                    PropertyWrittenSet written; // 높이 · 틴트는 적었는지가 뜻이다
                    const auto [cell, bCellRead] = XMLFields::readProperties<TileCellParams>( tileNode, context, written );
                    inoutbValid                  = bCellRead && inoutbValid;
                    inoutbValid                  = readFlags( cell, data, elementIndex, context ) && inoutbValid;
                    const bool bEncounter        = data.getFlagLayer( TileFlagLayer::Encounter )[elementIndex] != 0;
                    const bool bWalkable         = data.getFlagLayer( TileFlagLayer::Walkable )[elementIndex] != 0;
                    const bool bPassThrough      = data.getFlagLayer( TileFlagLayer::PassThrough )[elementIndex] != 0;

                    TileMapData::Visual tileVisual{};
                    makeTileVisual( cell, written, index, bEncounter, bWalkable, bPassThrough, context, tileVisual, inoutbValid );
                    data._listVisual[elementIndex] = tileVisual;
                    ++index;
                }
            }

            /** @brief `<warps>` 의 `<warp>` 를 읽습니다. 워프의 자리와 도착 자리는 필수다 — 빠진 좌표를 (0, 0) 으로 두지 않고 그 워프를 건너뛴 채 @p inoutbValid 를 내린다. */
            static void readWarps( const XMLNode& warps, TileMapData& data, bool& inoutbValid, ValidationContext& context )
            {
                inoutbValid = warps.reportUnknownChildren( kArrWarpsChild, context ) && inoutbValid;
                for ( const XMLNode warpNode : warps.children( "warp" ) )
                {
                    auto [params, bParamsRead] = XMLFields::readProperties<TileWarpParams>( warpNode, context );
                    if ( bParamsRead == false )
                    {
                        inoutbValid = false;
                        continue;
                    }
                    // 도착 맵은 글 칸이라 GUID 참조를 여기서 경로로 푼다 — 오버월드가 읽은 맵의 경로(`_sourcePath`)와 견준다
                    expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( params._targetMap );
                    if ( target.has_value() == false )
                    {
                        context.addError( "TileMap.UnknownWarpMap", "<warp map=\"%#\">: %#", target.error().detail(), target.error().message() );
                        inoutbValid = false;
                        continue;
                    }
                    params._targetMap = std::move( target->_path );
                    data._listWarp.push_back( std::move( params ) );
                }
            }

            /** @brief `<cells>` 의 팔레트 번호 목록 @p listValue 를 @p data 의 타일 셀에 채웁니다. 팔레트 밖 번호나 셀 수가 안 맞는 목록은 false 입니다. */
            [[nodiscard]] static bool fillTileCells( const vector<int32>& listValue, TileMapData& data, size_t count, ValidationContext& context )
            {
                data._listTileCell.reserve( count );
                for ( const int32 value : listValue )
                {
                    const bool bInvalidPaletteIndex = value < 0 || static_cast<size_t>( value ) > data._listPaletteName.size();
                    if ( bInvalidPaletteIndex )
                    {
                        context.addError( "TileMap.InvalidTileLayer", "tile cell %# is outside the palette (%# names)", value, static_cast<uint32>( data._listPaletteName.size() ) );
                        return false;
                    }
                    data._listTileCell.push_back( static_cast<uint16>( value ) );
                }
                if ( data._listTileCell.size() != count )
                {
                    context.addError( "TileMap.InvalidTileLayer", "<cells> has %# values, the map has %# cells", static_cast<uint32>( data._listTileCell.size() ), static_cast<uint32>( count ) );
                    return false;
                }
                return true;
            }

            /** @brief `<tileLayer>` 의 타일셋 경로 · 팔레트(브러시 이름) · 셀마다 팔레트 번호를 읽습니다. 셀 수가 맞지 않거나 팔레트 밖 번호는 읽기 오류(false)입니다. */
            [[nodiscard]] static bool readTileLayer( const XMLNode& tileLayer, TileMapData& data, size_t count, ValidationContext& context )
            {
                auto [layerParams, bKnownAttributes] = XMLFields::readProperties<TileLayerParams>( tileLayer, context, nullptr, &XMLFields::isChildReadByCaller );
                const bool bKnownChildren            = tileLayer.reportUnknownChildren( kArrKnownTileLayerChild, context );
                const bool bChildrenOnce             = tileLayer.reportRepeatedChild( "palette", context ) && tileLayer.reportRepeatedChild( "cells", context );
                const bool bChildrenValid            = bKnownChildren && bChildrenOnce;
                if ( ( bChildrenValid && bKnownAttributes ) == false )
                    return false;
                data._tileSetPath     = layerParams._tileSet.path();
                const XMLNode palette = tileLayer.findChild( "palette" );
                if ( palette.reportUnknownChildren( kArrPaletteChild, context ) == false )
                    return false;
                for ( const XMLNode entry : palette.children( "b" ) )
                {
                    auto [entryParams, bEntryParamsRead] = XMLFields::readProperties<TilePaletteEntryParams>( entry, context );
                    if ( bEntryParamsRead == false )
                        return false;
                    data._listPaletteName.push_back( std::move( entryParams._name ) );
                }
                // 셀 목록은 `<cells>` 의 본문 칸이다(데이터 레이어와 같은 정수 목록). 원소가 없으면 빈 목록이라 셀 수 판정이 알린다.
                TileCellListParams cells;
                const XMLNode      cellsNode = tileLayer.findChild( "cells" );
                if ( cellsNode.isValid() && XMLFields::overlayProperties( cellsNode, cells, context ) == false )
                {
                    context.addError( "TileMap.InvalidTileLayer", "<cells> holds something that is not a number" );
                    return false;
                }
                return fillTileCells( cells._listValue, data, count, context );
            }

            /** @brief `<dataLayers>` 의 `<layer>` 를 읽습니다. 이름 · 기본값 필수, 이름은 겹치지 않고, 값 수 = 셀 수. 하나라도 어긋나면 false 입니다(모자란 칸을 기본값으로 메우지 않는다). */
            [[nodiscard]] static bool readDataLayers( const XMLNode& dataLayers, TileMapData& data, size_t count, ValidationContext& context )
            {
                if ( dataLayers.reportUnknownChildren( kArrDataLayersChild, context ) == false )
                    return false;
                for ( const XMLNode layerNode : dataLayers.children( "layer" ) )
                {
                    auto [params, bPropertiesRead] = XMLFields::readProperties<TileDataLayerParams>( layerNode, context ); // 이름 · 기본값 필수와 값 목록(본문)은 PROPERTY
                    const bool bUniqueName         = params._name.empty() == false && data.findDataLayer( params._name ).has_value() == false;
                    if ( ( bPropertiesRead && bUniqueName ) == false )
                    {
                        context.addError( "TileMap.InvalidDataLayer", "<dataLayers><layer> needs a unique non-empty name, a default and integer values (name '%#')", params._name );
                        return false;
                    }
                    if ( params._listValue.size() != count )
                    {
                        context.addError( "TileMap.InvalidDataLayer", "data layer '%#' needs %# integer values (one per cell)", params._name, static_cast<uint32>( count ) );
                        return false;
                    }
                    TileMapData::DataLayer layer;
                    layer._name         = std::move( params._name );
                    layer._defaultValue = params._default;
                    layer._listValue    = std::move( params._listValue );
                    data._listDataLayer.push_back( std::move( layer ) );
                }
                return true;
            }

            /** @brief 루트의 자식 원소(`<spawn>` 은 머리가 읽었다)를 원소 이름 표로 읽는 문맥입니다. */
            struct RootReader
            {
                TileMapData& _data;
                size_t       _count;
                bool         _bValid; ///< 속성 값이 틀렸다 — 읽기는 이어 가고 끝에 한 번 알린다

                [[nodiscard]] bool readTilesElement( const XMLNode& node, ValidationContext& context )
                {
                    readTiles( node, _data, _count, _bValid, context );
                    return true;
                }
                [[nodiscard]] bool readWarpsElement( const XMLNode& node, ValidationContext& context )
                {
                    readWarps( node, _data, _bValid, context );
                    return true;
                }
                [[nodiscard]] bool readTileLayerElement( const XMLNode& node, ValidationContext& context ) { return readTileLayer( node, _data, _count, context ); }
                [[nodiscard]] bool readDataLayersElement( const XMLNode& node, ValidationContext& context ) { return readDataLayers( node, _data, _count, context ); }
            };

            // ------------------------------------------------------------------------------
            // 쓰기 단계 — `toXML` 이 위에서 아래로 부른다.
            // ------------------------------------------------------------------------------

            /**
             * @brief `<tiles>` 아래에 셀마다 `<t>` 를 씁니다.
             * @details 네 배열이 `_width × _height` 와 같다는 보장은 이 구조체에 없다. 필드가 모두 공개라 크기만 바꾸고 셀을 늘리지 않은 채로 저장할 수 있고, 그러면 여기서 남의 메모리를 읽어 파일에
             *          적는다(Debug 는 vector assert 에서 죽고, 배포본은 조용히 쓰레기 값을 쓴다). 모자란 셀은 읽기 쪽 기본값으로 적는다. `loadFromDetachedText` 이 `<t>` 가 없을 때 넣는 값과 같아서
             *          왕복이 어긋나지 않는다(통행 가능, 조우 없음, 기본 틴트).
             */
            static void appendTiles( const XMLNode& tiles, const TileMapData& data, AssetFieldWrite fieldWrite )
            {
                const size_t count     = static_cast<size_t>( data._width ) * static_cast<size_t>( data._height );
                size_t       tileCount = MathUtil::min( count, data._listVisual.size() );
                for ( const vector<uint8>& listFlag : data._arrFlagLayer )
                {
                    tileCount = MathUtil::min( tileCount, listFlag.size() );
                }
                if ( tileCount < count )
                    SW_LOG_WARNING_ID( "TileMap.ShortTileArray", "The tile array is shorter than %#x%# (%# cells) - missing cells are written as defaults.", data._width, data._height, static_cast<uint32>( tileCount ) );

                const TileMapData::Visual defaultVisual{};
                for ( size_t tileIndex = 0; tileIndex < count; ++tileIndex )
                {
                    const bool                 bHasTile   = tileIndex < tileCount;
                    const XMLNode              tileNode   = tiles.appendChild( "t" );
                    const TileMapData::Visual& tileVisual = bHasTile ? data._listVisual[tileIndex] : defaultVisual;
                    tileNode.setAttribute( "h", static_cast<int32>( tileVisual._height ) );
                    // 레이어는 열거자 순서로 적는다. 속성은 기본값과 다를 때만 적고, 본문 레이어는 맨 끝 본문이 된다.
                    const utf8* pTextFlag = nullptr;
                    for ( const TileFlagLayer layer : EnumRange<TileFlagLayer>{} )
                    {
                        const TileFlagLayerInfo& info  = EnumNameCache::getEnumData<TileFlagLayerInfo>( layer );
                        const uint8              value = bHasTile ? data.getFlagLayer( layer )[tileIndex] : info._defaultValue;
                        if ( info._pXMLAttribute == nullptr )
                            pTextFlag = value != 0 ? "1" : "0";
                        else if ( ( value != 0 ) != ( info._defaultValue != 0 ) || fieldWrite == AssetFieldWrite::WriteAll )
                            tileNode.setAttribute( info._pXMLAttribute, value != 0 ? 1 : 0 );
                    }
                    if ( tileVisual._atlasID != 0 || fieldWrite == AssetFieldWrite::WriteAll )
                        tileNode.setAttribute( "atlas", static_cast<int32>( tileVisual._atlasID ) );
                    tileNode.setAttribute( "tr", static_cast<int32>( tileVisual._tintR ) );
                    tileNode.setAttribute( "tg", static_cast<int32>( tileVisual._tintG ) );
                    tileNode.setAttribute( "tb", static_cast<int32>( tileVisual._tintB ) );
                    if ( pTextFlag != nullptr )
                        tileNode.setValue( pTextFlag );
                }
            }

            /** @brief `<warps>` 를 씁니다. */
            static void appendWarps( const XMLNode& root, const TileMapData& data )
            {
                const XMLNode warps = root.appendChild( "warps" );
                for ( const TileMapData::Warp& warp : data._listWarp )
                {
                    TileMapData::Warp written = warp;
                    written._targetMap        = AssetIndex::makeIndexedReferenceText( warp._targetMap );
                    XMLFields::writeProperties( warps.appendChild( "warp" ), written );
                }
            }

            /** @brief 타일 레이어를 씁니다. 타일셋이 있을 때만 쓴다(없는 맵은 이전과 바이트까지 같다). 셀은 한 행씩 줄을 바꿔 적는다(사람이 읽고 비교할 수 있게 하려는 것이다). */
            static void appendTileLayer( const XMLNode& root, const TileMapData& data )
            {
                if ( data._tileSetPath.empty() )
                    return;
                const XMLNode   tileLayer = root.appendChild( "tileLayer" );
                TileLayerParams layerParams;
                layerParams._tileSet = data._tileSetPath;
                XMLFields::writeProperties( tileLayer, layerParams );
                const XMLNode palette = tileLayer.appendChild( "palette" );
                for ( const string& name : data._listPaletteName )
                {
                    XMLFields::writeProperties( palette.appendChild( "b" ), TilePaletteEntryParams{ name } );
                }
                StringBuilder<constant::buffer::kMax4096> cells;
                cells.append( '\n' );
                const GridTopology grid = data.getTopology();
                for ( int32 y = 0; y < data._height; ++y )
                {
                    for ( int32 x = 0; x < data._width; ++x )
                    {
                        const size_t cellIndex     = grid.toOffset( x, y );
                        const uint16 paletteNumber = ( cellIndex < data._listTileCell.size() ) ? data._listTileCell[cellIndex] : 0;
                        cells.appendFormat( "%#", static_cast<uint32>( paletteNumber ) );
                        cells.append( ( x + 1 < data._width ) ? ' ' : '\n' );
                    }
                }
                tileLayer.appendChild( "cells", cells.view() );
            }

            /** @brief 데이터 레이어를 씁니다. 있을 때만 쓴다(없는 맵은 이전과 바이트까지 같다). 값은 한 행씩 줄을 바꿔 적고, 배열이 짧으면 모자란 칸은 그 레이어의 기본값이다(`appendTiles` 와 같은 규칙). */
            static void appendDataLayers( const XMLNode& root, const TileMapData& data )
            {
                if ( data._listDataLayer.empty() )
                    return;
                const XMLNode      dataLayers = root.appendChild( "dataLayers" );
                const GridTopology grid       = data.getTopology();
                for ( const TileMapData::DataLayer& layer : data._listDataLayer )
                {
                    StringBuilder<constant::buffer::kMax4096> values;
                    values.append( '\n' );
                    for ( int32 y = 0; y < data._height; ++y )
                    {
                        for ( int32 x = 0; x < data._width; ++x )
                        {
                            const size_t cellIndex = grid.toOffset( x, y );
                            values.appendFormat( "%#", cellIndex < layer._listValue.size() ? layer._listValue[cellIndex] : layer._defaultValue );
                            values.append( ( x + 1 < data._width ) ? ' ' : '\n' );
                        }
                    }
                    const XMLNode layerNode = dataLayers.appendChild( "layer", values.view() );
                    XMLFields::writeProperties( layerNode, TileDataLayerParams{ layer._name, layer._defaultValue } );
                }
            }

            /** @brief 공유 캐시의 로더입니다. */
            [[nodiscard]] static bool loadShared( const AssetID& assetID, TileMapData& outData ) { return outData.load( assetID ); }
        };
    } // namespace

    bool TileMapData::load( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        if ( path.empty() )
            return false;

        string text;
        if ( AssetIO::readTextAssetOrLog( assetID, "타일맵", text ) == false ) // 낱개 파일 허용 정책은 AssetIO 한 곳이 본다
            return false;
        // 에셋 id 를 실어 읽는다 — 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조가 타일맵도 본다(글 입구로 넘기면 조용히 빠졌다).
        XMLDocument doc;
        if ( DataDocumentUtil::parseAssetText( doc, text, assetID ) == false || loadFromDocument( doc ) == false )
            return false;
        _sourcePath = path;
        return true;
    }

    bool TileMapData::loadFromFile( const DiskPath& diskPath )
    {
        if ( diskPath.empty() )
            return false;

        string text;
        if ( AssetIO::readTextFile( diskPath, text ) == false )
        {
            SW_LOG_ERROR_ID( "TileMap.FileNotFound", "TileMap file not found: %#", diskPath.str() );
            return false;
        }

        if ( loadFromDetachedText( text ) == false )
            return false;
        _sourcePath = diskPath.str();
        return true;
    }

    bool TileMapData::loadFromDetachedText( string_view xml )
    {
        XMLDocument doc;
        if ( doc.parse( xml ) == false )
            return false;
        return loadFromDocument( doc );
    }

    bool TileMapData::loadFromDocument( const XMLDocument& doc )
    {
        // 문서 하나의 판정은 문맥 하나에 적고, 어느 자리에서 멈추든 끝에서 한 번 낸다.
        ValidationContext context; // 출처 이름은 머리를 읽은 뒤 맵 이름으로 정한다
        // 새 맵에 읽고 다 읽었을 때만 옮긴다. 진 다시 읽기(에디터 되돌리기 · 핫 리로드)가 쓰던 맵을 지우지 않는다.
        const bool bRead = StagedRead::into( *this, [&]( TileMapData& staged )
        {
            const XMLNode root = doc.getRoot( "TileMap" );
            if ( root.isValid() == false )
            {
                context.addError( "TileMap.MissingRoot", "Missing <TileMap>" );
                return false;
            }

            bool bValid = true;
            if ( TileMapDataInternal::readHeader( root, staged, bValid, context ) == false )
                return false;
            context.setSource( 0, staged._name ); // 머리를 읽은 뒤의 결과는 맵 이름을 단다

            (void)staged.resetTiles( staged._width, staged._height ); // 크기는 위에서 확인했다
            const size_t count = static_cast<size_t>( staged._width ) * static_cast<size_t>( staged._height );

            // 모르는 이름(`atlass` 같은 철자 오류)이 조용히 빠지지 않게 표에 없는 원소는 읽기 오류다(MaterialXML 과 같은 규칙).
            using Reader                   = TileMapDataInternal::RootReader;
            using Row                      = XMLElementRow<Reader>;
            static constexpr Row kArrRow[] = {
                Row::known( "spawn" ).once(),
                Row::of<&Reader::readTilesElement>( "tiles" ).once(),
                Row::of<&Reader::readWarpsElement>( "warps" ).once(),
                Row::of<&Reader::readTileLayerElement>( "tileLayer" ).once(),
                Row::of<&Reader::readDataLayersElement>( "dataLayers" ).once(),
            };
            Reader reader{ staged, count, bValid };
            if ( XMLElementReadResult::readChildren( reader, root, context, kArrRow, XMLSourceText::make( doc ) ).isClean() == false )
                return false;
            bValid = reader._bValid;
            if ( bValid == false )
            {
                context.addError( "TileMap.InvalidAttributes", "'%#' has invalid attribute values (listed above)", staged._name );
                return false;
            }
            SW_LOG_INFO_ID( "TileMapXML.LoadedScene", "Loaded '%#' (%#×%#) scene=%#", staged._name, staged._width, staged._height, staged._scenePath );
            return true;
        } );
        (void)context.report();
        return bRead;
    }

    bool TileMapData::resetTiles( int32 width, int32 height )
    {
        if ( isSizeSupported( width, height ) == false )
            return false;

        _width             = width;
        _height            = height;
        const size_t count = static_cast<size_t>( width ) * static_cast<size_t>( height );
        for ( const TileFlagLayer layer : EnumRange<TileFlagLayer>{} )
        {
            getFlagLayer( layer ).assign( count, EnumNameCache::getEnumData<TileFlagLayerInfo>( layer )._defaultValue );
        }
        _listVisual.assign( count, Visual{} );
        for ( DataLayer& layer : _listDataLayer )
        {
            layer._listValue.assign( count, layer._defaultValue );
        }
        _listWarp.clear();
        if ( _tileSetPath.empty() == false || _listTileCell.empty() == false )
            _listTileCell.assign( count, 0 );
        return true;
    }

    optional<uint32> TileMapData::findDataLayer( string_view name ) const
    {
        return VectorUtil::findIndexBy<&DataLayer::_name, uint32>( _listDataLayer, name );
    }

    bool TileMapData::addDataLayer( string_view name, int32 defaultValue )
    {
        if ( name.empty() || findDataLayer( name ).has_value() )
            return false;
        DataLayer layer;
        layer._name         = string( name );
        layer._defaultValue = defaultValue;
        layer._listValue.assign( static_cast<size_t>( MathUtil::max( _width, 0 ) ) * static_cast<size_t>( MathUtil::max( _height, 0 ) ), defaultValue );
        _listDataLayer.push_back( std::move( layer ) );
        return true;
    }

    GridTopology TileMapData::getTopology() const
    {
        return GridTopology( _width, _height );
    }

    bool TileMapData::tryGetCellData( int32 layerIndex, int32 x, int32 y, int32& outValue ) const
    {
        const optional<size_t> cellIndex = getTopology().findOffset( x, y );
        const bool             bOutside  = layerIndex < 0 || static_cast<size_t>( layerIndex ) >= _listDataLayer.size() || cellIndex.has_value() == false;
        if ( bOutside )
            return false;
        const vector<int32>& listValue = _listDataLayer[static_cast<size_t>( layerIndex )]._listValue;
        if ( *cellIndex >= listValue.size() )
            return false;
        outValue = listValue[*cellIndex];
        return true;
    }

    bool TileMapData::setCellData( int32 layerIndex, int32 x, int32 y, int32 value )
    {
        const optional<size_t> cellIndex = getTopology().findOffset( x, y );
        const bool             bOutside  = layerIndex < 0 || static_cast<size_t>( layerIndex ) >= _listDataLayer.size() || cellIndex.has_value() == false;
        if ( bOutside )
            return false;
        vector<int32>& listValue = _listDataLayer[static_cast<size_t>( layerIndex )]._listValue;
        if ( *cellIndex >= listValue.size() )
            return false;
        listValue[*cellIndex] = value;
        return true;
    }

    string_view TileMapData::getTileBrushName( int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = getTopology().findOffset( x, y );
        if ( cellIndex.has_value() == false || *cellIndex >= _listTileCell.size() )
            return {};
        const uint16 paletteNumber = _listTileCell[*cellIndex];
        if ( paletteNumber == 0 || paletteNumber > _listPaletteName.size() )
            return {};
        return _listPaletteName[paletteNumber - 1u];
    }

    bool TileMapData::mapTileCells( const TileSetAsset& tileSet, vector<uint16>& outListBrushIndex ) const
    {
        vector<optional<uint32>> listPaletteToBrush( _listPaletteName.size() );
        bool                     bAllKnown = true;
        for ( size_t paletteIndex = 0; paletteIndex < _listPaletteName.size(); ++paletteIndex )
        {
            listPaletteToBrush[paletteIndex] = tileSet.findBrush( hashed_string( string_view( _listPaletteName[paletteIndex] ) ) );
            bAllKnown                        = bAllKnown && listPaletteToBrush[paletteIndex].has_value();
        }
        const size_t count = static_cast<size_t>( _width ) * static_cast<size_t>( _height );
        outListBrushIndex.assign( count, 0 );
        for ( size_t cellIndex = 0; cellIndex < count && cellIndex < _listTileCell.size(); ++cellIndex )
        {
            const uint16 paletteValue = _listTileCell[cellIndex];
            if ( paletteValue == 0 || paletteValue > listPaletteToBrush.size() )
                continue;
            const optional<uint32> brush = listPaletteToBrush[paletteValue - 1u];
            if ( brush.has_value() )
                outListBrushIndex[cellIndex] = static_cast<uint16>( *brush + 1u );
        }
        return bAllKnown;
    }

    bool TileMapData::setTileBrush( int32 x, int32 y, string_view brushName )
    {
        const GridTopology     grid      = getTopology();
        const optional<size_t> cellIndex = grid.findOffset( x, y );
        if ( cellIndex.has_value() == false )
            return false;
        const size_t count = static_cast<size_t>( grid.getCellCount() );
        if ( _listTileCell.size() != count )
            _listTileCell.assign( count, 0 );
        uint16 value = 0;
        if ( brushName.empty() == false )
        {
            const optional<size_t> found        = VectorUtil::findIndex( _listPaletteName, brushName );
            const size_t           paletteIndex = found.has_value() ? *found : _listPaletteName.size();
            if ( found.has_value() == false )
                _listPaletteName.push_back( string( brushName ) );
            value = static_cast<uint16>( paletteIndex + 1 );
        }
        _listTileCell[*cellIndex] = value;
        return true;
    }

    bool TileMapData::save( const AbsolutePath& absPath ) const
    {

        const string xml = toXML();
        if ( xml.empty() )
            return false;
        const string completeXML = toXML( AssetFieldWrite::WriteAll );
        const bool   bOk         = AssetSaveUtil::saveText( absPath, AssetSaveUtil::SaveText::makeWithComplete( xml, completeXML ) );
        if ( bOk )
            SW_LOG_INFO_ID( "TileMapXML.Saved", "Saved '%#' -> %#", _name, absPath.str() );
        return bOk;
    }

    TileWarpParams::TileWarpParams() = default;

    TileMapHeaderParams::TileMapHeaderParams() = default;

    TileLayerParams::TileLayerParams() = default;

    string TileMapData::toXML() const
    {
        return toXML( AssetFieldWrite::OmitDefaults );
    }

    string TileMapData::toXML( AssetFieldWrite fieldWrite ) const
    {
        XMLDocument         doc;
        const XMLNode       root = doc.appendRoot( "TileMap" );
        TileMapHeaderParams header;
        header._name   = _name.empty() ? string( "Untitled" ) : _name;
        header._width  = _width;
        header._height = _height;
        header._scene  = _scenePath;
        XMLFields::writeProperties( root, header );

        XMLFields::writeEveryField( root.appendChild( "spawn" ), TileSpawnParams{ _spawnX, _spawnY } );

        TileMapDataInternal::appendTiles( root.appendChild( "tiles" ), *this, fieldWrite );
        TileMapDataInternal::appendWarps( root, *this );
        TileMapDataInternal::appendTileLayer( root, *this );
        TileMapDataInternal::appendDataLayers( root, *this );

        return doc.saveToString();
    }

    /** 공유 캐시로 찾는 종류다(접미사 `.tilemap.xml`). */
    SW_SHARED_ASSET_CACHE( TileMapData, TileMapData, TileMapData::kAssetType.withLoader( AssetTypeLoader::with<TileMapData, &TileMapDataInternal::loadShared>( MemoryTag::Asset ) ) );
} // namespace sw

#include "TileMapData.cpp.gen.inl"
