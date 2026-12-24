#include "pch.h"

#include "Engine/World/TileMap/TileSetAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementRow.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/World/TileMap/TileGridUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct TileSetAssetInternal
        {
            /** @brief 패턴 글자 아홉 칸 중 이웃 여덟의 자리입니다(가운데 다섯째는 보지 않는다). */
            static constexpr uint32 kArrCellOfNeighbor[8] = { 0, 1, 2, 3, 5, 6, 7, 8 };

            /** @brief 아홉 글자 패턴(공백은 건너뜀)을 이웃 여덟 셀의 조건으로 읽습니다. 가운데(다섯째) 글자는 보지 않습니다. */
            [[nodiscard]] static bool parsePattern( string_view text, TileNeighborRule ( &outArrNeighbor )[8] )
            {
                TileNeighborRule arrCell[9]{};
                uint32           count = 0;
                for ( const utf8 character : text )
                {
                    const bool bWhitespaceCharacter = character == ' ' || character == '\t' || character == '\n' || character == '\r';
                    if ( bWhitespaceCharacter )
                        continue;
                    if ( count >= 9 )
                        return false;
                    switch ( character )
                    {
                        case '.':
                        {
                            arrCell[count] = TileNeighborRule::Any;
                            break;
                        }
                        case 'o':
                        {
                            arrCell[count] = TileNeighborRule::Same;
                            break;
                        }
                        case 'x':
                        {
                            arrCell[count] = TileNeighborRule::Other;
                            break;
                        }
                        default:
                        {
                            return false;
                        }
                    }
                    ++count;
                }
                if ( count != 9 )
                    return false;
                for ( uint32 neighbor = 0; neighbor < 8; ++neighbor )
                {
                    outArrNeighbor[neighbor] = arrCell[kArrCellOfNeighbor[neighbor]];
                }
                return true;
            }

            /** @brief 이웃 여덟 조건을 세 줄 아홉 글자 패턴(`".x. xoo .o."`)으로 씁니다. 가운데는 '.' 입니다. */
            static string makePattern( const TileNeighborRule ( &arrNeighbor )[8] )
            {
                utf8 arrCell[9];
                arrCell[4] = '.';
                for ( uint32 neighbor = 0; neighbor < 8; ++neighbor )
                {
                    arrCell[kArrCellOfNeighbor[neighbor]] = TileRule::getPatternCharacter( arrNeighbor[neighbor] );
                }
                const utf8 arrText[11] = { arrCell[0], arrCell[1], arrCell[2], ' ', arrCell[3], arrCell[4], arrCell[5], ' ', arrCell[6], arrCell[7], arrCell[8] };
                return string( arrText, 11 );
            }

            /** @brief 모습 하나를 노드 속성으로 씁니다 — 셀 하나는 `cell`, 둘 이상은 `frames` + `fps` 입니다(`parseVisual` 의 짝). */
            static void writeVisual( const XMLNode& node, const TileVisual& visual )
            {
                const TileVisualParams shape{};
                if ( visual._listFrameCell.size() == 1 )
                {
                    node.setAttribute( XMLFields::getFieldAttributeName( shape, shape._cell ).c_str(), visual._listFrameCell[0] );
                    return;
                }
                StringBuilder<constant::buffer::kMax256> frames;
                for ( const int32 cell : visual._listFrameCell )
                {
                    if ( frames.size() != 0 )
                        frames.append( ' ' );
                    frames.appendFormat( "%#", cell );
                }
                XMLFields::writeFieldText( node, shape, shape._frames, frames.view() );
                node.setAttribute( XMLFields::getFieldAttributeName( shape, shape._fps ).c_str(), visual._framesPerSecond );
            }

            /** @brief 규칙 위반 하나를 그 자리(브러시 · 규칙) 경로와 함께 적습니다. */
            static void addIssue( ValidationContext& context, const optional<int32>& brushIndex, const optional<int32>& ruleIndex, const string_view message )
            {
                context.setScope( hashed_string( "TileSetContent" ), hashed_string( TileSetContent::makeIssuePath( brushIndex, ruleIndex ) ) );
                context.addError( "TileSet.Invalid", "%#", message );
            }

            /** @brief 모습 하나의 규칙 위반을 적습니다(셀 없음 · 아틀라스 밖 셀 · fps 없는 애니메이션). */
            static void validateVisual( const TileSetContent& content, const TileVisual& visual, int32 brushIndex, optional<int32> ruleIndex, ValidationContext& context )
            {
                const string_view                        brushName = content._listBrush[static_cast<size_t>( brushIndex )]._name.view();
                StringBuilder<constant::buffer::kMax256> ownerBuilder;
                if ( ruleIndex.has_value() == false )
                    ownerBuilder.appendFormat( "brush '%#'", brushName );
                else
                    ownerBuilder.appendFormat( "rule %# of '%#'", *ruleIndex, brushName );
                const string_view owner = ownerBuilder.view();
                if ( visual._listFrameCell.empty() )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "%# has no cell", owner );
                    addIssue( context, brushIndex, ruleIndex, textBuilder.view() );
                }
                const int32 cellCount = content.getCellCount();
                for ( const int32 cell : visual._listFrameCell )
                {
                    if ( cell < 0 || cell >= cellCount )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder;
                        textBuilder.appendFormat( "%# cell %# is outside the %#x%# atlas", owner, cell, content._columnCount, content._rowCount );
                        addIssue( context, brushIndex, ruleIndex, textBuilder.view() );
                    }
                }
                if ( visual._listFrameCell.size() > 1 && visual._framesPerSecond <= 0.0f )
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "%# has frames but no positive fps", owner );
                    addIssue( context, brushIndex, ruleIndex, textBuilder.view() );
                }
            }

            /** @brief 노드의 `cell` 또는 `frames` 와 `fps` 를 읽습니다. 둘 다 없으면 오류입니다. 값의 규칙(셀 범위 · fps)은 `validate` 가 본다. */
            static bool parseVisual( const XMLNode& node, ValidationContext& context, TileVisual& outVisual )
            {
                outVisual = TileVisual{};
                // 셀 · 프레임은 적었는지가 뜻이라 이름만 칸(`TileVisualParams`)에서 얻는다
                const TileVisualParams shape{};
                const string           framesName = XMLFields::getFieldAttributeName( shape, shape._frames );
                const string           cellName   = XMLFields::getFieldAttributeName( shape, shape._cell );
                if ( node.findAttribute( framesName.c_str() ) != nullptr )
                {
                    if ( StringUtil::parseIntList( node.getAttributeText( framesName.c_str() ), XMLReadUtil::kListSeparators, outVisual._listFrameCell ) == false ||
                         outVisual._listFrameCell.empty() )
                    {
                        context.addError( "TileSet.Invalid", "<%#> frames must be cell numbers", node.getName() );
                        return false;
                    }
                    return node.readAttributeInRange( XMLFields::getFieldAttributeName( shape, shape._fps ).c_str(), Requirement::Optional, 0.0f, TileVisual::kMaxFramesPerSecond,
                                                      outVisual._framesPerSecond, context );
                }
                if ( node.findAttribute( cellName.c_str() ) != nullptr )
                {
                    optional<int32> cell;
                    if ( node.readAttribute( cellName.c_str(), Requirement::Required, cell, context ) == false )
                        return false;
                    outVisual._listFrameCell.push_back( *cell );
                    return true;
                }
                context.addError( "TileSet.Invalid", "<%#> needs cell=\"n\" or frames=\"a b c\"", node.getName() );
                return false;
            }

            /** @brief `<RuleTile>` 안의 `<Rule>` 하나를 읽어 @p inoutBrush 에 더합니다. */
            static bool readRule( TileBrush& inoutBrush, const XMLNode& ruleNode, ValidationContext& context )
            {
                auto [ruleProperties, bRulePropertiesRead] = XMLFields::readProperties<TileRuleParams>( ruleNode, context );
                if ( bRulePropertiesRead == false )
                    return false;
                TileRule rule{};
                if ( parsePattern( ruleProperties._pattern, rule._arrNeighbor ) == false )
                {
                    context.addError( "TileSet.Invalid", "rule pattern '%#' of '%#' must be nine of . o x", ruleProperties._pattern.c_str(), inoutBrush._name.view() );
                    return false;
                }
                if ( parseVisual( ruleNode, context, rule._visual ) == false )
                    return false;
                inoutBrush._listRule.push_back( rule );
                return true;
            }

            /** @brief `<Tile>`(@p bRuleTile 이 false) 또는 `<RuleTile>` 하나를 읽습니다(형식만 — 이름 겹침 · 셀 범위는 `validate`). 잘못되었으면 @p context 에 오류를 적고 false 입니다. */
            static bool parseBrush( const XMLNode& node, bool bRuleTile, const XMLSourceText& source, ValidationContext& context, TileBrush& outBrush )
            {
                auto [params, bParamsRead] = XMLFields::readProperties<TileBrushParams>( node, context );
                if ( bParamsRead == false || params._name.empty() )
                    return false;
                TileBrush&        brush = outBrush;
                const string_view name  = params._name.view();
                brush._name             = params._name;
                if ( TileSetAssetInternal::parseVisual( node, context, brush._defaultVisual ) == false )
                    return false;
                brush._bSolid                         = params._bSolid ? SW_TRUE : SW_FALSE;
                brush._navCost                        = static_cast<uint8>( params._navCost );
                const string_view outside             = params._outside;
                const bool        bInvalidOutsideMode = outside.empty() == false && StringUtil::equals( outside, "same" ) == false && StringUtil::equals( outside, "empty" ) == false;
                if ( bInvalidOutsideMode )
                {
                    context.addError( "TileSet.Invalid", "outside=\"%#\" must be 'same' or 'empty'", outside );
                    return false;
                }
                brush._bOutsideIsSame = StringUtil::equals( outside, "same" ) ? SW_TRUE : SW_FALSE;

                if ( bRuleTile == false )
                    return node.reportUnknownChildren( nullptr, 0, context ); // `<Tile>` 은 자식이 없다
                using Row                      = XMLElementRow<TileBrush>;
                static constexpr Row kArrRow[] = { Row::of<&readRule>( "Rule" ) };
                if ( XMLElementReadResult::readChildren( brush, node, context, kArrRow, source ).isClean() == false )
                    return false;
                // 규칙 없는 규칙 타일은 형식 오류다 — 내용(`TileSetContent`)에는 "규칙 타일" 표시가 따로 없어 규칙이 비면 그냥 타일이 된다.
                if ( brush._listRule.empty() )
                {
                    context.addError( "TileSet.Invalid", "rule tile '%#' has no <Rule>", name );
                    return false;
                }
                return true;
            }

            /** @brief 루트 표의 읽는 쪽입니다. 규칙 타일 아래 표가 같은 원문으로 줄을 세도록 원문을 함께 든다. */
            struct ContentReader
            {
                TileSetContent& _content;
                XMLSourceText   _source;
            };

            /** @brief 루트의 `<Tile>`(@p bRuleTile 이 false) 또는 `<RuleTile>` 하나를 내용에 더합니다. */
            template <bool bRuleTile>
            static bool readBrush( ContentReader& reader, const XMLNode& node, ValidationContext& context )
            {
                TileBrush brush{};
                if ( parseBrush( node, bRuleTile, reader._source, context, brush ) == false )
                    return false;
                reader._content._listBrush.push_back( std::move( brush ) );
                return true;
            }
        };
    } // namespace

    utf8 TileRule::getPatternCharacter( TileNeighborRule rule )
    {
        switch ( rule ) // `parsePattern` 의 짝
        {
            case TileNeighborRule::Any:
                return '.';
            case TileNeighborRule::Same:
                return 'o';
            case TileNeighborRule::Other:
                return 'x';
        }
        return '.';
    }

    optional<int32> TileVisual::computeCellAt( Duration elapsed ) const
    {
        if ( _listFrameCell.empty() )
            return nullopt;
        if ( isAnimated() == false )
            return _listFrameCell[0];
        // 읽기가 fps 를 상한 안으로 거르지만 코드로 채운 모습도 지나므로 여기서도 자른다. int64 나노초 끝 × 120 도 uint64 안이다.
        const float64 framesPerSecond = MathUtil::min( static_cast<float64>( _framesPerSecond ), static_cast<float64>( kMaxFramesPerSecond ) );
        const float64 frame           = MathUtil::floor( MathUtil::max( elapsed.toSeconds(), 0.0 ) * framesPerSecond );
        const uint64  index           = static_cast<uint64>( frame ) % static_cast<uint64>( _listFrameCell.size() );
        return _listFrameCell[static_cast<size_t>( index )];
    }
} // namespace sw

namespace sw
{
    optional<uint32> TileSetContent::findBrush( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&TileBrush::_name, uint32>( _listBrush, name );
    }

    string TileSetContent::makeIssuePath( const optional<int32>& brushIndex, const optional<int32>& ruleIndex )
    {
        StringBuilder<constant::buffer::kMax64> builder;
        if ( brushIndex.has_value() )
            builder.appendFormat( "_listBrush[%#]", *brushIndex );
        if ( brushIndex.has_value() && ruleIndex.has_value() )
            builder.appendFormat( "._listRule[%#]", *ruleIndex );
        return builder.toString();
    }

    void TileSetContent::validate( ValidationContext& context ) const
    {
        using Internal = TileSetAssetInternal;
        if ( _columnCount < 1 || _rowCount < 1 )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "the atlas grid %#x%# needs at least one column and one row", _columnCount, _rowCount );
            Internal::addIssue( context, nullopt, nullopt, textBuilder.view() );
        }
        if ( _tileSize <= 0.0f )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "tileSize %# must be positive", _tileSize );
            Internal::addIssue( context, nullopt, nullopt, textBuilder.view() );
        }
        for ( size_t brushIndex = 0; brushIndex < _listBrush.size(); ++brushIndex )
        {
            const TileBrush& brush = _listBrush[brushIndex];
            const int32      index = static_cast<int32>( brushIndex );
            if ( brush._name.empty() )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "brush %# has no name", index );
                Internal::addIssue( context, index, nullopt, textBuilder.view() );
            }
            else if ( findBrush( brush._name ) != static_cast<uint32>( brushIndex ) )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "brush '%#' is listed twice", brush._name.view() );
                Internal::addIssue( context, index, nullopt, textBuilder.view() );
            }
            if ( brush._navCost < 1 )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "brush '%#' navCost must be 1 to 255", brush._name.view() );
                Internal::addIssue( context, index, nullopt, textBuilder.view() );
            }
            Internal::validateVisual( *this, brush._defaultVisual, index, nullopt, context );
            for ( size_t ruleIndex = 0; ruleIndex < brush._listRule.size(); ++ruleIndex )
            {
                Internal::validateVisual( *this, brush._listRule[ruleIndex]._visual, index, static_cast<int32>( ruleIndex ), context );
            }
        }
    }

    TileSetRootParams::TileSetRootParams() = default;

    string TileSetContent::saveToString() const
    {
        using Internal = TileSetAssetInternal;
        // 칸 이름 · 기본값 생략은 읽기와 같은 스키마(`TileSetRootParams` · `TileBrushParams` · `TileRuleParams`)가 정한다. 그림 칸은 손 읽기라 손으로 쓴다.
        XMLDocument       doc;
        const XMLNode     root = doc.appendRoot( "TileSet" );
        TileSetRootParams rootParams;
        rootParams._name = _name;
        if ( _atlasPath.empty() == false )
            rootParams._atlas = _atlasPath;
        if ( _normalAtlasPath.empty() == false )
            rootParams._normalAtlas = _normalAtlasPath;
        rootParams._columns  = _columnCount;
        rootParams._rows     = _rowCount;
        rootParams._tileSize = _tileSize;
        XMLFields::writeProperties( root, rootParams );
        for ( const TileBrush& brush : _listBrush )
        {
            // 규칙 타일인지는 규칙이 있는지다(`TileBrush::isRuleTile`) — 규칙이 하나도 없는 규칙 타일은 `validate` 가 내지 못하므로 그냥 타일로 쓴다.
            const XMLNode   node = root.appendChild( brush.isRuleTile() ? "RuleTile" : "Tile" );
            TileBrushParams brushParams;
            brushParams._name    = brush._name;
            brushParams._bSolid  = brush._bSolid == SW_TRUE;
            brushParams._navCost = brush._navCost;
            brushParams._outside = brush._bOutsideIsSame == SW_TRUE ? "same" : "";
            XMLFields::writeProperties( node, brushParams );
            Internal::writeVisual( node, brush._defaultVisual );
            for ( const TileRule& rule : brush._listRule )
            {
                const XMLNode  ruleNode = node.appendChild( "Rule" );
                TileRuleParams ruleParams;
                ruleParams._pattern = Internal::makePattern( rule._arrNeighbor );
                XMLFields::writeProperties( ruleNode, ruleParams );
                Internal::writeVisual( ruleNode, rule._visual );
            }
        }
        return doc.saveToString();
    }
} // namespace sw

namespace sw
{
    bool TileSetAsset::loadFromAsset( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        string            text;
        if ( AssetIO::readTextAsset( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "TileSet.TileSetNotFound", "Tile set '%#' not found", path );
            return false;
        }
        // 에셋 id 로 합친다 — 조건 · 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조를 받는다(글 입구 `loadFromDetachedText` 는 id 가 없다).
        XMLDocument doc;
        if ( doc.parseAssetText( text, assetID ) == false )
        {
            SW_LOG_ERROR_ID( "TileSet.ParseFailed", "%#", doc.getLastError() );
            return false;
        }
        TileSetContent loaded;
        if ( parseDocument( doc, path, loaded ) == false )
            return false;
        return applyContent( std::move( loaded ), path );
    }

    bool TileSetAsset::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        TileSetContent loaded;
        if ( parseContent( xmlText, sourceName, loaded ) == false )
            return false;
        return applyContent( std::move( loaded ), sourceName );
    }

    bool TileSetAsset::applyContent( TileSetContent&& loaded, string_view sourceName )
    {
        // 형식 뒤의 규칙은 한 곳(`validate`)이 판정한다 — 에디터가 브러시 옆에 보이는 문제와 같은 목록이다.
        if ( ValidationContext::validateAndReport( loaded, sourceName ) == false )
            return false;
        _content = std::move( loaded );
        return true;
    }

    bool TileSetAsset::parseContent( string_view xmlText, string_view sourceName, TileSetContent& outContent )
    {
        // 데이터 문서 길로 읽는다 — 조건(`_when`)을 푼다.
        XMLDocument doc;
        if ( doc.parseData( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "TileSet.ParseFailed", "%#", doc.getLastError() );
            return false;
        }
        return parseDocument( doc, sourceName, outContent );
    }

    bool TileSetAsset::parseDocument( const XMLDocument& doc, string_view sourceName, TileSetContent& outContent )
    {
        // 형식 판정은 문맥 하나에 적고 읽기를 멈추는 자리에서 낸다.
        ValidationContext context( sourceName );
        const XMLNode     root = doc.getRoot( "TileSet" );
        if ( root.isValid() == false )
        {
            context.addError( "TileSet.Invalid", "the root element must be <TileSet>" );
            return context.report();
        }
        // 칸 · 범위는 스키마(`TileSetRootParams`)가 정본이다. 깨진 값 · 범위 밖 값은 읽기 실패다.
        auto [rootParams, bRootParamsRead] = XMLFields::readProperties<TileSetRootParams>( root, context );
        if ( bRootParamsRead == false )
            return context.report();
        TileSetContent loaded;
        loaded._name            = rootParams._name;
        loaded._atlasPath       = rootParams._atlas.path();
        loaded._normalAtlasPath = rootParams._normalAtlas.path();
        loaded._columnCount     = rootParams._columns;
        loaded._rowCount        = rootParams._rows;
        loaded._tileSize        = rootParams._tileSize;

        using Reader                   = TileSetAssetInternal::ContentReader;
        using Row                      = XMLElementRow<Reader>;
        static constexpr Row kArrRow[] = {
            Row::of<&TileSetAssetInternal::readBrush<false>>( "Tile" ),
            Row::of<&TileSetAssetInternal::readBrush<true>>( "RuleTile" ),
        };
        Reader reader{ loaded, XMLSourceText::of( doc ) };
        if ( XMLElementReadResult::readChildren( reader, root, context, kArrRow, reader._source ).isClean() == false )
        {
            (void)context.report();
            return false;
        }
        outContent = std::move( loaded );
        return true;
    }

    float4 TileSetAsset::computeCellUVRect( const TileSetContent& content, int32 cell )
    {
        return TileGridUtil::computeCellUVRect( cell, content._columnCount, content._rowCount );
    }

    const TileVisual* TileSetAsset::resolveVisual( const vector<uint16>& listBrushIndex, int32 width, int32 height, int32 x, int32 y ) const
    {
        const vector<TileBrush>& listBrush = _content._listBrush;
        const GridTopology       grid( width, height );
        const optional<size_t>   cellIndex = grid.findOffset( x, y );
        if ( cellIndex.has_value() == false || listBrushIndex.size() < static_cast<size_t>( grid.getCellCount() ) )
            return nullptr;
        const uint16 brushValue = listBrushIndex[*cellIndex];
        if ( brushValue == 0 || brushValue > listBrush.size() )
            return nullptr;
        const TileBrush& brush = listBrush[brushValue - 1u];
        if ( brush.isRuleTile() == false )
            return &brush._defaultVisual;

        // 이웃마다 "같은 브러시인가"를 한 번 측정하고, 규칙을 앞에서부터 맞춘다(첫 규칙이 이긴다. 유니티 RuleTile 과 같다).
        bool arrSame[8]{};
        for ( uint32 neighbor = 0; neighbor < 8; ++neighbor )
        {
            const optional<size_t> neighborIndex = grid.findOffset( x + kNeighborOffset[neighbor][0], y + kNeighborOffset[neighbor][1] );
            arrSame[neighbor]                    = neighborIndex.has_value() ? listBrushIndex[*neighborIndex] == brushValue : brush._bOutsideIsSame != SW_FALSE;
        }
        for ( const TileRule& rule : brush._listRule )
        {
            bool bMatch = true;
            for ( uint32 neighbor = 0; neighbor < 8 && bMatch; ++neighbor )
            {
                const TileNeighborRule condition = rule._arrNeighbor[neighbor];
                if ( condition == TileNeighborRule::Same && arrSame[neighbor] == false )
                    bMatch = false;
                else if ( condition == TileNeighborRule::Other && arrSame[neighbor] )
                    bMatch = false;
            }
            if ( bMatch )
                return &rule._visual;
        }
        return &brush._defaultVisual;
    }
} // namespace sw

namespace sw
{
    /** 공유 캐시로 찾는 종류다(접미사 `.tileset.xml` — 에디터의 타일셋 편집 창이 이 종류로 문서를 받는다). 칸마다 지은 브러시 번호를 지키려 다시 읽기는 떼어 낸다(`Detach`). */
    SW_SHARED_ASSET_CACHE( TileSetAsset, TileSetAsset, TileSetAsset::kAssetType.withLoader( AssetTypeLoader::of<TileSetAsset>( MemoryTag::Asset ) ) );
} // namespace sw
