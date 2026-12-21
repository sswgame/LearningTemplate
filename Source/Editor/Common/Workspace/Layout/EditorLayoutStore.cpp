#include "pch.h"

#include "Editor/Common/Workspace/Layout/EditorLayoutStore.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Workspace/Layout/EditorPanelVisibility.h"

namespace sw::editor
{
    namespace
    {
        bool isAllowedChar( utf8 ch )
        {
            return ( 'a' <= ch && ch <= 'z' ) || ( 'A' <= ch && ch <= 'Z' ) || ( '0' <= ch && ch <= '9' ) || ch == ' ' || ch == '_' || ch == '-';
        }

        // 이름 길이는 부르는 쪽이 지킨다(`sanitizeName`) — 지키지 않은 이름도 잘린 파일에 쓰지 않게 힙으로 늘린다
        AbsolutePath joinFileName( const AbsolutePath& folder, string_view name, string_view suffix )
        {
            StringBuilder<constant::buffer::kMax256> fileName;
            fileName.appendFormat( "%#%#", name, suffix );
            return folder.join( fileName.view() );
        }
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    bool EditorLayoutStore::sanitizeName( string_view name, string& outName )
    {
        const string_view trimmed = StringUtil::trim( name );
        if ( trimmed.empty() || trimmed.size() > kMaxNameLength )
            return false;
        for ( const utf8 ch : trimmed )
        {
            if ( isAllowedChar( ch ) == false )
                return false;
        }
        outName = string( trimmed );
        return true;
    }

    AbsolutePath EditorLayoutStore::getDefaultFolder()
    {
        const AbsolutePath stateFolder = EditorPaths::getEditorStateFolder();
        if ( stateFolder.empty() )
            return {};
        return stateFolder.join( kFolderName );
    }

    AbsolutePath EditorLayoutStore::makeImguiINIPath( const AbsolutePath& folder, string_view name )
    {
        return joinFileName( folder, name, kImguiSuffix );
    }

    AbsolutePath EditorLayoutStore::makeVisibilityPath( const AbsolutePath& folder, string_view name )
    {
        return joinFileName( folder, name, kVisibilitySuffix );
    }

    void EditorLayoutStore::collectNames( const AbsolutePath& folder, vector<string>& outListName )
    {
        outListName.clear();
        vector<AbsolutePath> listFile;
        if ( FileUtil::isFolder( folder ) == false || FileUtil::collectFiles( folder, ".ini", listFile, ScanDepth::TopOnly ) == false )
            return;
        const string_view suffix{ kImguiSuffix };
        for ( const AbsolutePath& filePath : listFile )
        {
            const string fileName{ PathText::getFileNamePart( filePath.str() ) };
            if ( fileName.size() <= suffix.size() || StringUtil::endsWith( fileName, suffix ) == false )
                continue;
            outListName.push_back( fileName.substr( 0, fileName.size() - suffix.size() ) );
        }
        VectorUtil::sort( outListName );
    }

    bool EditorLayoutStore::save( const AbsolutePath& folder, string_view name, string_view imguiINIText, const EditorPanelVisibility& panelVisibility )
    {
        if ( FileUtil::writeFile( makeImguiINIPath( folder, name ), string( imguiINIText ) ).has_value() == false )
            return false;
        return panelVisibility.saveToFile( makeVisibilityPath( folder, name ) );
    }

    bool EditorLayoutStore::load( const AbsolutePath& folder, string_view name, string& outImguiINIText, EditorPanelVisibility& outPanelVisibility )
    {
        outPanelVisibility._mapOpen.clear();
        const AbsolutePath imguiPath = makeImguiINIPath( folder, name );
        if ( FileUtil::readOptionalTextFile( imguiPath, outImguiINIText ) != ReadResult::Read )
            return false;
        const AbsolutePath visibilityPath = makeVisibilityPath( folder, name );
        if ( outPanelVisibility.loadFromFile( visibilityPath ) == ReadResult::Invalid )
        {
            outPanelVisibility._mapOpen.clear();
            SW_LOG_WARNING_ID( "EditorLayoutStore.LayoutCouldNotRead", "Layout '%#': could not read %# - panel visibility is left as it is", string( name ).c_str(), visibilityPath.c_str() );
        }
        return true;
    }

    bool EditorLayoutStore::remove( const AbsolutePath& folder, string_view name )
    {
        const bool bImguiRemoved      = FileUtil::removeFile( makeImguiINIPath( folder, name ) ).has_value();
        const bool bVisibilityRemoved = FileUtil::removeFile( makeVisibilityPath( folder, name ) ).has_value();
        return bImguiRemoved && bVisibilityRemoved;
    }
} // namespace sw::editor
