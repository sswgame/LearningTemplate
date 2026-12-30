#include "pch.h"

#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Base/Config/EditorDefaultAssets.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

namespace sw::editor
{
    const EditorPanelTitleCache::ShownTitle* EditorPanelTitleCache::loadRow( const utf8* pTitle )
    {
        const uint32 revision = EditorDataLocalization::getRevision();
        if ( _bLoaded == false || _revision != revision )
        {
            EditorPanelTitleTable table;
            const string&         tablePath = editor::EditorSubsystem::getSubsystem<const EditorDefaultAssets>()._panelNames.get();
            _listRow.clear();
            if ( ReflectedXMLFile::loadDesc( AssetID{ tablePath }, table ) == false ) // 실패하면 표는 빈 채다 — 앞 줄만 읽힌 표로 이름을 풀지 않는다
                SW_LOG_ERROR_ID( "EditorPanel.TextCannotRead", "Editor panel names '%#' could not be read strictly - tabs show their titles", tablePath );
            for ( EditorPanelTitles& row : table._listPanel )
            {
                ShownTitle shown;
                // 표에 없는 아이콘 이름은 Missing 그림과 오류다(`findGlyphByName` — 이름마다 한 번). 빈 이름이면 그림 없이 이름만 보인다.
                const utf8* const pGlyph = EditorIconGlyphTable::findGlyphByName( row._icon.c_str() );
                EditorWindowName  shownLabel;
                if ( pGlyph != nullptr )
                {
                    shown._iconGlyph = pGlyph;
                    shownLabel.appendFormat( "%#  ", pGlyph );
                }
                row._label = EditorDataLocalization::localize( row._label );
                shownLabel.append( row._label.c_str() );
                shown._shownLabel = shownLabel.toString();
                shown._title      = std::move( row._title );
                _listRow.push_back( std::move( shown ) );
            }
            // 패널마다 프레임마다 찾는다(패널 수 × 줄 수) — 제목 순으로 두고 반으로 나눠 찾는다.
            VectorUtil::sort( _listRow, []( const ShownTitle& lhs, const ShownTitle& rhs )
            { return string_view( lhs._title ) < string_view( rhs._title ); } );
            _revision = revision;
            _bLoaded  = true;
        }
        const string_view title = pTitle;
        const ShownTitle* pRow  = VectorUtil::findSortedBy<&ShownTitle::_title>( _listRow, title );
        if ( pRow == nullptr && VectorUtil::addUnique( _listReported, title ) )
            SW_LOG_ERROR_ID( "EditorPanel.NoName", "Panel '%#' has no row in %# - its tab shows the title", pTitle, editor::EditorSubsystem::getSubsystem<const EditorDefaultAssets>()._panelNames.get() );
        return pRow;
    }

    EditorWindowName EditorPanelTitles::makeWindowName( const utf8* pTitle )
    {
        const EditorPanelTitleCache::ShownTitle* pRow = EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getTitleCache().loadRow( pTitle );
        EditorWindowName                         name;
        name.append( pRow != nullptr ? pRow->_shownLabel.c_str() : pTitle );
        name.append( "###" );
        name.append( pTitle );
        return name;
    }

    const utf8* EditorPanelTitles::findIcon( const utf8* pTitle )
    {
        const EditorPanelTitleCache::ShownTitle* pRow     = EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getTitleCache().loadRow( pTitle );
        const bool                               bHasIcon = pRow != nullptr && pRow->_iconGlyph.empty() == false;
        return bHasIcon ? pRow->_iconGlyph.c_str() : nullptr;
    }

    EditorWindowName EditorPanelTitles::makeWindowID( const utf8* pTitle )
    {
        EditorWindowName name;
        name.append( "###" );
        name.append( pTitle );
        return name;
    }
} // namespace sw::editor
