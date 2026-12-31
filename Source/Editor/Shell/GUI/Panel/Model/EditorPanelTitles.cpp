#include "pch.h"

#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 패널 관리자가 든 캐시에서 @p pTitle 의 글을 찾습니다. */
        const EditorPanelTitleCache::ShownTitle* findShownTitle( const utf8* pTitle )
        {
            return EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getTitleCache().loadRow( pTitle );
        }
    } // namespace

    const EditorPanelTitleCache::ShownTitle* EditorPanelTitleCache::loadRow( const utf8* pTitle )
    {
        using PanelRegistry         = NamedEntryRegistry<EditorPanelRegistration>;
        const uint32 generation     = PanelRegistry::getList().getGeneration();
        const uint32 localeRevision = EditorDataLocalization::getRevision();
        if ( _generation != generation || _localeRevision != localeRevision )
        {
            _generation     = generation;
            _localeRevision = localeRevision;
            _listRow.clear();
            for ( uint32 index = 0; index < PanelRegistry::getCount(); ++index )
            {
                const EditorPanelRegistration& registration = PanelRegistry::getAt( index );
                ShownTitle&                    row          = _listRow.emplace_back();
                row._title                                  = registration._pTitle;
                row._tooltip                                = EditorDataLocalization::localize( registration._pTooltip );
                const utf8* const pGlyph                    = EditorIconGlyphTable::findGlyphByName( registration._info._icon );
                EditorWindowName  shownLabel;
                if ( pGlyph != nullptr )
                {
                    row._iconGlyph = pGlyph;
                    shownLabel.appendFormat( "%#  ", pGlyph );
                }
                shownLabel.append( EditorDataLocalization::localize( registration._pTitle ).c_str() );
                row._shownLabel = shownLabel.toString();
            }
            // 패널마다 프레임마다 찾는다(패널 수 × 줄 수) — 이름 순으로 두고 반으로 나눠 찾는다.
            VectorUtil::sort( _listRow, []( const ShownTitle& lhs, const ShownTitle& rhs )
            { return string_view( lhs._title ) < string_view( rhs._title ); } );
        }
        return VectorUtil::findSortedBy<&ShownTitle::_title>( _listRow, string_view( pTitle ) );
    }

    EditorWindowName EditorPanelTitles::makeWindowName( const utf8* pTitle )
    {
        const EditorPanelTitleCache::ShownTitle* pRow = findShownTitle( pTitle );
        EditorWindowName                         name;
        name.append( pRow != nullptr ? pRow->_shownLabel.c_str() : pTitle );
        name.append( "###" );
        name.append( pTitle );
        return name;
    }

    EditorWindowName EditorPanelTitles::makeWindowID( const utf8* pTitle )
    {
        EditorWindowName name;
        name.append( "###" );
        name.append( pTitle );
        return name;
    }

    const utf8* EditorPanelTitles::getTooltip( const utf8* pTitle )
    {
        const EditorPanelTitleCache::ShownTitle* pRow = findShownTitle( pTitle );
        return pRow != nullptr ? pRow->_tooltip.c_str() : "";
    }

    const utf8* EditorPanelTitles::findIcon( const utf8* pTitle )
    {
        const EditorPanelTitleCache::ShownTitle* pRow     = findShownTitle( pTitle );
        const bool                               bHasIcon = pRow != nullptr && pRow->_iconGlyph.empty() == false;
        return bHasIcon ? pRow->_iconGlyph.c_str() : nullptr;
    }
} // namespace sw::editor
