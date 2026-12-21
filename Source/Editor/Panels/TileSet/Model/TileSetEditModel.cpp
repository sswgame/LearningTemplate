#include "pch.h"

#include "Editor/Panels/TileSet/Model/TileSetEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Common/Asset/Texture/TextureImporter.h"
#include "Editor/Common/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Common/Workspace/EditorNaming.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <utility>

namespace sw::editor
{
    namespace
    {
        struct TileSetEditModelInternal
        {
            /** @brief 프레임을 덧붙여 애니메이션이 될 때 fps 가 0 이면 둘 값입니다(읽기는 fps 없는 애니메이션을 거절한다). */
            static constexpr float32 kDefaultFramesPerSecond = 4.0f;
            /** @brief 이동 비용의 범위입니다(`TileBrushParams::_navCost`, 255 는 막힘). */
            static constexpr int32 kMinNavCost = 1;
            static constexpr int32 kMaxNavCost = 255;

            static TileVisual makeCellVisual( int32 cell )
            {
                TileVisual visual{};
                visual._listFrameCell.push_back( cell );
                return visual;
            }
        };
    } // namespace

    TileSetEditModel::TileSetEditModel()
        : _content{}
        , _brushSelection{}
        , _ruleSelection{}
        , _bIssuesStale{ SW_TRUE }
    {
    }

    template <typename TMutate>
    bool TileSetEditModel::editContent( string_view label, TMutate&& mutate )
    {
        const bool bChanged = getEditRecorder().edit( label, std::forward<TMutate>( mutate ) );
        if ( bChanged )
            _bIssuesStale = SW_TRUE;
        return bChanged;
    }

    ToolAssetLoadResult TileSetEditModel::readDocument( string_view path, TileSetContent& outStaged, string& outStatus ) const
    {
        const ToolAssetLoadResult result = EditorToolAssetCommands::loadToolDocument( outStaged, path, &outStatus );
        if ( result == ToolAssetLoadResult::Missing )
            outStaged = TileSetContent{}; // 새 타일셋
        return result;
    }

    void TileSetEditModel::applyDocument( string_view /*path*/, TileSetContent&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _content      = std::move( staged );
        _bIssuesStale = SW_TRUE;
        _brushSelection.select( _content._listBrush.empty() ? ListSelection::kNone : 0 );
        _ruleSelection.clear();
    }

    bool TileSetEditModel::saveDocument( AssetWriter& writer, string_view path )
    {
        ValidationContext issues;
        validate( issues );
        if ( issues.getIssues().empty() == false )
        {
            _status = SW_LOCKEYFORMAT( "EdStatus", "NotSavedIssue", TextArgumentList().addText( "reason", issues.getIssues().front()._message ) );
            return false;
        }
        const bool bSaved = EditorToolAssetCommands::saveToolDocument( writer, _content, path );
        _status           = EditorToolAssetCommands::describeSaveResult( bSaved, path );
        return bSaved;
    }

    bool TileSetEditModel::applyText( string_view text )
    {
        TileSetContent restored;
        if ( text.empty() == false && TileSetAsset::parseContent( text, "(tile set undo)", restored ) == false )
        {
            SW_LOG_WARNING_ID( "TileSetEditModel.UndoSnapshot", "Tile set undo snapshot could not be read - the tile set is left as it was" );
            return false;
        }
        _content      = std::move( restored );
        _bIssuesStale = SW_TRUE;
        clampSelection();
        return true;
    }

    void TileSetEditModel::validate( ValidationContext& context ) const
    {
        context.clear();
        _content.validate( context );
    }

    uint32 TileSetEditModel::refreshIssues()
    {
        if ( _bIssuesStale == SW_TRUE )
        {
            validate( _issues );
            _bIssuesStale = SW_FALSE;
        }
        return getIssueCount();
    }

    bool TileSetEditModel::hasBrushIssue( const int32 brushIndex ) const
    {
        if ( _issues.getIssues().empty() )
            return false; // 대부분의 프레임은 위반이 없다 — 브러시마다 경로 글을 짓지 않는다
        if ( _issues.getIssues().empty() )
            return false; // 위반이 없는 평소에는 브러시마다 경로 글을 짓지 않는다
        const string brushPath = TileSetContent::makeIssuePath( brushIndex, nullopt );
        for ( const ValidationIssue& issue : _issues.getIssues() )
        {
            // 브러시 자신이거나 그 규칙의 결과다(`_listBrush[1]` 은 `_listBrush[10]` 의 앞부분이라 뒤 글자까지 본다).
            const string_view path        = issue._propertyName.view();
            const bool        bBrushIssue = StringUtil::startsWith( path, brushPath ) && ( path.size() == brushPath.size() || path[brushPath.size()] == '.' );
            if ( bBrushIssue )
                return true;
        }
        return false;
    }

    void TileSetEditModel::collectIssueMessages( const optional<int32>& brushIndex, const optional<int32>& ruleIndex, vector<string>& outListMessage ) const
    {
        if ( _issues.getIssues().empty() )
            return; // 대부분의 프레임은 위반이 없다 — 규칙마다 경로 글을 짓지 않는다
        if ( _issues.getIssues().empty() )
            return; // 규칙마다 프레임마다 부르는 길이다 — 위반이 없으면 경로 글을 짓지 않는다
        const string path = TileSetContent::makeIssuePath( brushIndex, ruleIndex );
        for ( const ValidationIssue& issue : _issues.getIssues() )
        {
            if ( issue._propertyName.view() == string_view( path ) )
                outListMessage.push_back( issue._message );
        }
    }

    // 편집 연산 — 본체가 바꿨으면 모델이 정한 되돌리기 이름으로 알린다(`DocumentEditRecorder::edit`, 감사 E-16). View 는 연산만 부른다.
    bool TileSetEditModel::setAtlasPath( string_view path )
    {
        return editContent( "Edit Tile Set Atlas", [&]()
        {
            // 파일의 칸이 쿠킹본만 받는다 — 원본 이미지는 쿠킹본으로 풀고, 종류가 다른 글은 넣지 않는다(칸이 이유를 남긴다). 넣으면 저장한 파일이 다시 읽히지 않는다.
            AssetRef<Texture2D> atlas;
            if ( atlas.assign( TextureImporter::resolveTextureAsset( path ) ) == false || atlas == _content._atlasPath )
                return false;
            _content._atlasPath = atlas.path();
            return true;
        } );
    }

    bool TileSetEditModel::setAtlasGrid( int32 columnCount, int32 rowCount )
    {
        return editContent( "Edit Tile Set Grid", [&]()
        {
            const int32 columns = MathUtil::max( columnCount, 1 );
            const int32 rows    = MathUtil::max( rowCount, 1 );
            if ( columns == _content._columnCount && rows == _content._rowCount )
                return false;
            _content._columnCount = columns;
            _content._rowCount    = rows;
            return true;
        } );
    }

    bool TileSetEditModel::setTileSize( float32 tileSize )
    {
        return editContent( "Edit Tile Set Tile Size", [&]()
        {
            if ( tileSize <= 0.0f || tileSize == _content._tileSize )
                return false;
            _content._tileSize = tileSize;
            return true;
        } );
    }

    void TileSetEditModel::selectBrush( int32 brushIndex )
    {
        _brushSelection.select( brushIndex );
        _ruleSelection.clear();
        clampSelection();
    }

    const TileBrush* TileSetEditModel::findSelectedBrush() const
    {
        return _brushSelection.isActiveInRange( _content._listBrush.size() ) ? &_content._listBrush[static_cast<size_t>( _brushSelection.get() )] : nullptr;
    }

    TileBrush* TileSetEditModel::editSelectedBrush()
    {
        return const_cast<TileBrush*>( findSelectedBrush() );
    }

    void TileSetEditModel::addBrush( bool bRuleTile )
    {
        TileBrush brush{};
        brush._name          = EditorNaming::makeUniqueInterned( bRuleTile ? "rule" : "tile", "", [this]( const hashed_string& candidate )
        { return _content.findBrush( candidate ).has_value(); } );
        brush._defaultVisual = TileSetEditModelInternal::makeCellVisual( 0 );
        if ( bRuleTile )
        {
            TileRule rule{};
            rule._visual = brush._defaultVisual;
            brush._listRule.push_back( rule );
        }
        _content._listBrush.push_back( brush );
        _bIssuesStale = SW_TRUE;
        _brushSelection.select( static_cast<int32>( _content._listBrush.size() ) - 1 );
        _ruleSelection.clear();
        getEditRecorder().notifyEdited( bRuleTile ? "Add Rule Tile Brush" : "Add Tile Brush" );
    }

    bool TileSetEditModel::removeSelectedBrush()
    {
        return editContent( "Remove Tile Brush", [&]()
        {
            if ( _brushSelection.removeActiveFrom( _content._listBrush ) == false )
                return false;
            _ruleSelection.clear(); // 규칙 번호는 지운 브러시의 것이다 — 남기면 다음 브러시의 같은 번호 규칙을 고친다
            clampSelection();
            return true;
        } );
    }

    bool TileSetEditModel::renameSelectedBrush( string_view name )
    {
        return editContent( "Rename Tile Brush", [&]()
        {
            TileBrush* pBrush = editSelectedBrush();
            if ( pBrush == nullptr )
                return false;
            const hashed_string newName( name );
            const bool          bNameTaken = newName != pBrush->_name && _content.findBrush( newName ).has_value();
            if ( name.empty() || bNameTaken )
            {
                _status = SW_LOCKEYFORMAT( "EdStatus", "BrushNameRejected", TextArgumentList().addText( "name", name ).addText( "current", pBrush->_name.view() ) );
                return false;
            }
            if ( newName == pBrush->_name )
                return false;
            pBrush->_name = newName;
            return true;
        } );
    }

    bool TileSetEditModel::setSelectedSolid( bool bSolid )
    {
        return setSelectedBrushField( &TileBrush::_bSolid, bSolid ? SW_TRUE : SW_FALSE );
    }

    bool TileSetEditModel::setSelectedNavCost( int32 navCost )
    {
        using Internal = TileSetEditModelInternal;
        return setSelectedBrushField( &TileBrush::_navCost, static_cast<uint8>( MathUtil::clamp( navCost, Internal::kMinNavCost, Internal::kMaxNavCost ) ) );
    }

    bool TileSetEditModel::setSelectedOutsideSame( bool bOutsideIsSame )
    {
        return setSelectedBrushField( &TileBrush::_bOutsideIsSame, bOutsideIsSame ? SW_TRUE : SW_FALSE );
    }

    bool TileSetEditModel::setSelectedBrushField( uint8 TileBrush::* pField, uint8 value )
    {
        return editContent( "Edit Tile Brush", [&]()
        {
            TileBrush* pBrush = editSelectedBrush();
            if ( pBrush == nullptr || pBrush->*pField == value )
                return false;
            pBrush->*pField = value;
            return true;
        } );
    }

    void TileSetEditModel::selectRule( optional<int32> ruleIndex )
    {
        _ruleSelection.select( ruleIndex.value_or( ListSelection::kNone ) );
        clampSelection();
    }

    bool TileSetEditModel::addRule()
    {
        return editContent( "Add Tile Rule", [&]()
        {
            TileBrush* pBrush = editSelectedBrush();
            if ( pBrush == nullptr )
                return false;
            TileRule rule{};
            rule._visual = pBrush->_defaultVisual;
            pBrush->_listRule.push_back( rule );
            _ruleSelection.select( static_cast<int32>( pBrush->_listRule.size() ) - 1 );
            return true;
        } );
    }

    bool TileSetEditModel::removeSelectedRule()
    {
        return editContent( "Remove Tile Rule", [&]()
        {
            TileBrush* pBrush = editSelectedBrush();
            if ( pBrush == nullptr || _ruleSelection.isActiveInRange( pBrush->_listRule.size() ) == false )
                return false;
            if ( pBrush->_listRule.size() <= 1 )
            {
                _status = SW_LOCKEY( "EdStatus", "RuleTileKeepsOneRule" );
                return false;
            }
            return _ruleSelection.removeActiveFrom( pBrush->_listRule );
        } );
    }

    bool TileSetEditModel::moveSelectedRule( int32 delta )
    {
        return editContent( "Reorder Tile Rules", [&]()
        {
            TileBrush* pBrush = editSelectedBrush();
            if ( pBrush == nullptr || _ruleSelection.isSet() == false )
                return false;
            const int32 target = _ruleSelection.get() + delta;
            if ( VectorUtil::isValidIndex( pBrush->_listRule, target ) == false )
                return false;
            std::swap( pBrush->_listRule[static_cast<size_t>( _ruleSelection.get() )], pBrush->_listRule[static_cast<size_t>( target )] );
            _ruleSelection.select( target );
            return true;
        } );
    }

    bool TileSetEditModel::cycleNeighbor( int32 neighbor )
    {
        return editContent( "Edit Tile Rule Pattern", [&]()
        {
            TileBrush* pBrush           = editSelectedBrush();
            const bool bRuleInRange     = _ruleSelection.isActiveInRange( pBrush != nullptr ? pBrush->_listRule.size() : 0 );
            const bool bRuleSelected    = pBrush != nullptr && bRuleInRange;
            const bool bNeighborInRange = 0 <= neighbor && neighbor < 8;
            if ( bRuleSelected == false || bNeighborInRange == false )
                return false;
            TileNeighborRule& condition = pBrush->_listRule[static_cast<size_t>( _ruleSelection.get() )]._arrNeighbor[neighbor];
            switch ( condition )
            {
                case TileNeighborRule::Any:
                {
                    condition = TileNeighborRule::Same;
                    break;
                }
                case TileNeighborRule::Same:
                {
                    condition = TileNeighborRule::Other;
                    break;
                }
                case TileNeighborRule::Other:
                {
                    condition = TileNeighborRule::Any;
                    break;
                }
            }
            return true;
        } );
    }

    const TileVisual* TileSetEditModel::findSelectedVisual() const
    {
        const TileBrush* pBrush = findSelectedBrush();
        if ( pBrush == nullptr )
            return nullptr;
        if ( _ruleSelection.isSet() == false )
            return &pBrush->_defaultVisual;
        return _ruleSelection.isActiveInRange( pBrush->_listRule.size() ) ? &pBrush->_listRule[static_cast<size_t>( _ruleSelection.get() )]._visual : nullptr;
    }

    TileVisual* TileSetEditModel::editSelectedVisual()
    {
        return const_cast<TileVisual*>( findSelectedVisual() );
    }

    bool TileSetEditModel::pickCell( int32 cell, bool bAppendFrame )
    {
        return editContent( bAppendFrame ? "Add Tile Frame" : "Pick Tile Cell", [&]()
        {
            TileVisual* pVisual      = editSelectedVisual();
            const bool  bCellInRange = 0 <= cell && cell < _content.getCellCount();
            if ( pVisual == nullptr || bCellInRange == false )
                return false;
            if ( bAppendFrame )
            {
                pVisual->_listFrameCell.push_back( cell );
                if ( pVisual->_framesPerSecond <= 0.0f )
                    pVisual->_framesPerSecond = TileSetEditModelInternal::kDefaultFramesPerSecond;
                return true;
            }
            const bool bSame = pVisual->_listFrameCell.size() == 1 && pVisual->_listFrameCell[0] == cell;
            if ( bSame )
                return false;
            pVisual->_listFrameCell.assign( 1, cell );
            pVisual->_framesPerSecond = 0.0f;
            return true;
        } );
    }

    bool TileSetEditModel::removeLastFrame()
    {
        return editContent( "Remove Tile Frame", [&]()
        {
            TileVisual* pVisual = editSelectedVisual();
            if ( pVisual == nullptr || pVisual->_listFrameCell.size() <= 1 )
                return false;
            pVisual->_listFrameCell.pop_back();
            return true;
        } );
    }

    bool TileSetEditModel::setFramesPerSecond( float32 framesPerSecond )
    {
        return editContent( "Edit Tile Frames", [&]()
        {
            TileVisual*   pVisual = editSelectedVisual();
            const float32 value   = MathUtil::max( framesPerSecond, 0.0f );
            if ( pVisual == nullptr || pVisual->_framesPerSecond == value )
                return false;
            pVisual->_framesPerSecond = value;
            return true;
        } );
    }

    void TileSetEditModel::clampSelection()
    {
        _brushSelection.clamp( _content._listBrush.size() );
        if ( _brushSelection.isSet() == false && _content._listBrush.empty() == false )
            _brushSelection.select( 0 );
        const TileBrush* pBrush = findSelectedBrush();
        _ruleSelection.clamp( pBrush != nullptr ? pBrush->_listRule.size() : 0 );
    }
} // namespace sw::editor
