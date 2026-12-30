#include "pch.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"

#include "Core/Algorithm/ContainerUtil.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

namespace sw::editor
{
    /** @brief 명령 표시 파일 한 벌(`*.commands.xml`)입니다. */
    REFLECT()
    struct EditorCommandInfoTable
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Commands of the module" )
        vector<EditorCommandInfo> _listCommand;
        PROPERTY( Tooltip = "Names of the menus this file's rows open (a module that only adds items to an existing menu has none)" )
        vector<EditorMenuText> _listMenu;
    };

    EditorCommandInfoSet EditorCommandInfoSet::loadRegistered()
    {
        EditorCommandInfoSet set;
        using TextRegistry = NamedEntryRegistry<EditorCommandInfoRegistration>;
        for ( uint32 index = 0; index < TextRegistry::getCount(); ++index )
        {
            const EditorCommandInfoRegistration& registration = TextRegistry::getAt( index );
            EditorCommandInfoTable               table;
            if ( ReflectedXMLFile::loadDesc( AssetID{ registration._pAssetPath }, table ) == false )
            {
                SW_LOG_ERROR_ID( "EditorCommand.TextCannotRead", "Editor command text '%#' could not be read strictly - its commands are not registered", registration._pAssetPath );
                continue;
            }
            for ( EditorCommandInfo& row : table._listCommand )
            {
                if ( set._mapRowIndex.emplace( row._id, static_cast<uint32>( set._listRow.size() ) ).second == false )
                {
                    SW_LOG_ERROR_ID( "EditorCommand.TextDuplicate", "Editor command '%#' has a second text row in '%#'", row._id.c_str(), registration._pAssetPath );
                    continue;
                }
                set._listRow.push_back( std::move( row ) );
            }
            for ( EditorMenuText& menu : table._listMenu )
            {
                if ( set._mapMenuIndex.emplace( menu._path, static_cast<uint32>( set._listMenu.size() ) ).second == false )
                {
                    SW_LOG_ERROR_ID( "EditorCommand.MenuTextDuplicate", "Editor menu '%#' has a second name row in '%#'", menu._path.c_str(), registration._pAssetPath );
                    continue;
                }
                set._listMenu.push_back( std::move( menu ) );
            }
        }
        set._listUsed.assign( set._listRow.size(), SW_FALSE );
        return set;
    }

    bool EditorCommandInfoSet::apply( EditorCommandDesc& inoutDesc )
    {
        const auto itRow = _mapRowIndex.find( inoutDesc._id );
        if ( itRow == _mapRowIndex.end() )
        {
            SW_LOG_ERROR_ID( "EditorCommand.NoText", "Editor command '%#' has no row in any registered *.commands.xml - it is not registered", inoutDesc._id.c_str() );
            return false;
        }
        const EditorCommandInfo* const pRow = &_listRow[itRow->second];
        _listUsed[itRow->second]            = SW_TRUE;
        // 명령 글은 데이터라 컴파일이 아이콘 이름을 보지 못한다 — 명령 목록을 짓는 기동에서 알린다(그리기 전).
        const EditorIconGlyphTable* pIconTable   = editor::EditorSubsystem::findSubsystem<EditorIconGlyphTable>(); // 선택: 에디터 범위 없이 명령 글만 읽는 테스트에는 없다
        const bool                  bIconChecked = pRow->_icon.empty() == false && pIconTable != nullptr;
        if ( bIconChecked && pIconTable->findGlyph( hashed_string{ string_view{ pRow->_icon } } ) == nullptr )
            SW_LOG_ERROR_ID( "EditorCommand.UnknownIcon", "Editor command '%#' names icon '%#' which the icon table does not have", inoutDesc._id.c_str(), pRow->_icon.c_str() );

        static_cast<EditorCommandInfo&>( inoutDesc ) = *pRow;
        // 보이는 글은 지금 언어로 바꿔 든다(줄의 글은 영어 원문 — 번역 열쇠다).
        inoutDesc._label   = EditorDataLocalization::localize( pRow->_label );
        inoutDesc._tooltip = EditorDataLocalization::localize( pRow->_tooltip );
        inoutDesc._detail  = EditorDataLocalization::localize( pRow->_detail );
        return true;
    }

    bool EditorCommandInfoSet::tryGetMenuLabel( string_view menuPath, string& outLabel ) const
    {
        const auto itMenu = ContainerUtil::find( _mapMenuIndex, menuPath );
        if ( itMenu == _mapMenuIndex.end() )
            return false;
        outLabel = EditorDataLocalization::localize( _listMenu[itMenu->second]._label );
        return true;
    }

    void EditorCommandInfoSet::reportUnused() const
    {
        for ( size_t index = 0; index < _listRow.size(); ++index )
        {
            if ( _listUsed[index] == SW_FALSE )
                SW_LOG_ERROR_ID( "EditorCommand.TextUnused", "Editor command text row '%#' matches no command the code registers", _listRow[index]._id.c_str() );
        }
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorCommandInfoRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor

#include "EditorCommandInfo.cpp.gen.inl"
