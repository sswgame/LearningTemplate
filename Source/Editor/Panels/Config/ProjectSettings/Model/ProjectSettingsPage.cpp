#include "pch.h"

#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsPage.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/AssetReload/ConfigHotReloadSubsystem.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        /** @struct ProjectSettingsPageInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct ProjectSettingsPageInternal
        {
            /**
             * @brief @p configManager 가 파일에서 읽은 설정 중 고칠 수 있는 것을 모읍니다(먼저 비운다). 순서는 페이지 이름 사전순입니다.
             * @details 언리얼 · 유니티의 Project Settings 처럼 설정 종류마다 페이지를 두고, 목록의 정본은 로드된 설정이다. 고르는 규칙: @p projectRoot 아래 `Config/` 나 `Content/` 의 `.json` 이다. 모듈 매니페스트(`Source/`)와 XML 설정은 뺀다 —
             *          매니페스트는 Modules 창이, XML 은 손으로 쓴 주석이 있어 다시 쓰면 잃기 때문이다.
             *          게임별 프리셋 폴더(`config::kDirRuntimeGamePreset` · `kDirRuntimeServerPreset`)의 파일은 `_gameName` 에 게임 이름을 적는다(게임은 하나다).
             */
            static void collectLoaded( const ConfigSubsystem& configManager, const DiskPath& projectRoot, vector<ProjectSettingsEntry>& outListEntry )
            {
                outListEntry.clear();
                configManager.forEachFileSource( [projectRoot, &outListEntry]( const hashed_string& typeName, string_view resolvedPath )
                {
                    string relativePath;
                    if ( FileUtil::tryMakeRelativePath( projectRoot, FileUtil::toDiskPath( resolvedPath ), relativePath ) == false )
                        return;
                    relativePath = PathUtil::normalizeSeparators( relativePath );
                    if ( isEditableLocation( relativePath ) == false )
                        return;
                    ProjectSettingsEntry entry{};
                    entry._page     = string( typeName.c_str() );
                    entry._typeName = entry._page;
                    // 게임별 프리셋(`Config/Game` · `Config/Server` 의 `<게임>.json`)은 목록 이름에 게임을 붙인다 — 게임은 하나라 폴더마다 이 파일 하나다.
                    const string folder = PathUtil::normalizeSeparators( PathUtil::getFolderPart( relativePath ) );
                    if ( folder == PathUtil::normalizeSeparators( config::kDirRuntimeGamePreset ) || folder == PathUtil::normalizeSeparators( config::kDirRuntimeServerPreset ) )
                        entry._gameName = PathUtil::removeExtension( PathUtil::getFileNamePart( relativePath ) );
                    entry._relativePath = std::move( relativePath );
                    entry._absolutePath = FileUtil::toDiskPath( PathUtil::normalizeSeparators( resolvedPath ) );
                    outListEntry.push_back( std::move( entry ) );
                } );
                VectorUtil::sort( outListEntry, []( const ProjectSettingsEntry& lhs, const ProjectSettingsEntry& rhs )
                { return lhs._page < rhs._page; } );
            }

            /** @brief 경로가 `Config/` 나 `Content/` 아래의 JSON 이면 true 입니다. */
            static bool isEditableLocation( string_view relativePath )
            {
                const bool bUnderConfig  = StringUtil::startsWith( relativePath, "Config/" );
                const bool bUnderContent = StringUtil::startsWith( relativePath, "Content/" );
                return ( bUnderConfig || bUnderContent ) && StringUtil::endsWith( relativePath, ".json" );
            }
        };
    } // namespace

    bool ProjectSettingsEntry::collectTables( const DiskPath& projectRoot, const vector<ProjectSettingsEntry>& listTyped, vector<ProjectSettingsEntry>& outListTable )
    {
        outListTable.clear();
        const DiskPath   configFolder = projectRoot.join( kTableFolder );
        vector<DiskPath> listPath;
        if ( FileUtil::collectFiles( configFolder, ".json", listPath, ScanDepth::Recursive ) == false )
        {
            SW_LOG_ERROR_ID( "ProjectSettingsPanel.TableFolderUnreadable", "Project settings: %# could not be listed - the table pages are missing", configFolder.str() );
            return false;
        }
        unordered_set<string> uniqueTypedPath; // 이 OS 의 경로 비교 규칙으로 접은 글(`DiskPath::isSamePath` 와 같은 판정)
        for ( const ProjectSettingsEntry& typed : listTyped )
        {
            uniqueTypedPath.insert( PathUtil::makeComparableDiskPath( typed._absolutePath.str() ).str() );
        }
        for ( const DiskPath& absolutePath : listPath )
        {
            // 반사 형식 페이지가 있는 파일은 그 페이지가 고친다(형식 검사 · 기본값 차이 쓰기) — 같은 파일을 두 페이지가 들지 않는다.
            if ( uniqueTypedPath.count( PathUtil::makeComparableDiskPath( absolutePath.str() ).str() ) != 0 )
                continue;
            string relativePath;
            if ( FileUtil::tryMakeRelativePath( projectRoot, absolutePath, relativePath ) == false )
                continue;
            ProjectSettingsEntry entry{};
            entry._relativePath = PathUtil::normalizeSeparators( relativePath );
            entry._absolutePath = absolutePath;
            // 목록 이름은 `Config/` 아래 경로에서 `.json` 을 뗀 것이다(`Verify/ScenarioChains`) — 줄기 이름만이면 `Game/Hub` 와 `Server/Hub` 가 겹친다.
            entry._page = entry._relativePath.substr( string_view( kTableFolder ).size() + 1 );
            entry._page.resize( entry._page.size() - string_view( ".json" ).size() );
            outListTable.push_back( std::move( entry ) );
        }
        VectorUtil::sort( outListTable, []( const ProjectSettingsEntry& lhs, const ProjectSettingsEntry& rhs )
        { return lhs._page < rhs._page; } );
        return true;
    }

    void ProjectSettingsPage::open( AssetWriter& writer )
    {
        _bOpened = true;
        writer.acceptRead( AssetReadBaseline{ _entry._absolutePath } ); // 읽기 앞이다 — 읽지 못해도 저장은 문서(`_document` · `_tableDocument`)가 막는다
        if ( _entry.isTable() )
        {
            const expected<void> opened = _tableDocument.open( _entry._absolutePath );
            _bTypeFound                 = opened.has_value();
            if ( opened.has_value() == false )
                SW_LOG_WARNING_ID( "ProjectSettingsPanel.ProjectSettingsTableCouldNot", "Project settings: %# could not be opened - %#", _entry._absolutePath.c_str(), opened.error() );
            return;
        }
        const TypeInfo* pType = editor::EditorSubsystem::getSubsystem<TypeRegistry>().findType( hashed_string( _entry._typeName.c_str() ) );
        if ( pType == nullptr )
        {
            _bTypeFound = false;
            return;
        }
        if ( _document.open( *pType, _entry._absolutePath, _entry._elementName ) == ReadResult::Invalid )
            SW_LOG_WARNING_ID( "ProjectSettingsPanel.ProjectSettingsCouldNot", "Project settings: %# could not be opened - see the errors above", _entry._absolutePath.c_str() );
    }

    bool ProjectSettingsPage::saveDocument( AssetWriter& writer, bool& outbApplied )
    {
        outbApplied       = false;
        const bool bSaved = _entry.isTable() ? _tableDocument.saveDocument( writer ) : _document.saveDocument( writer );
        if ( bSaved == false )
            return false;
        // 호스트가 파일에서 읽은 설정(EngineConfig · GameConfig …)이면 제자리에서 다시 읽는다.
        // 방금 쓴 파일을 다시 읽지 못하면(Failed) 읽는 쪽이 오류를 남겼다 — 적용되지 않은 것이다.
        ConfigHotReloadSubsystem* pConfigReload = editor::EditorSubsystem::findSubsystem<ConfigHotReloadSubsystem>();
        outbApplied                             = pConfigReload != nullptr && pConfigReload->reloadChangedFile( _entry._absolutePath ) == ReloadResult::Reloaded;
        return true;
    }

    expected<string> ProjectSettingsPage::tryMakeText() const
    {
        if ( _entry.isTable() == false )
            return _document.tryMakeDifferenceText();
        string text = _tableDocument.makeText();
        if ( text.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "the table has no text (not open, or a value cannot be written)", _entry._absolutePath.c_str() } );
        return text;
    }

    bool ProjectSettingsPage::restoreText( AssetWriter& writer, string_view text )
    {
        if ( _bOpened == false )
            open( writer );
        return _entry.isTable() ? _tableDocument.restoreText( text ) : _document.restoreDifferenceText( text );
    }

    void ProjectSettingsPage::revert( AssetWriter& writer )
    {
        writer.acceptRead( AssetReadBaseline{ _entry._absolutePath } ); // 디스크에서 다시 읽기 앞이다
        if ( _entry.isTable() )
        {
            const expected<void> reverted = _tableDocument.revert();
            _bTypeFound                   = reverted.has_value(); // 디스크에서 깨졌으면 목록에서 고를 수 없게 한다 — 이유는 open 이 로그로 남긴다
        }
        else
        {
            (void)_document.revert(); // 결과는 창의 칩과 오류 줄이 보인다
        }
    }

    void ProjectSettingsPage::resetToDefault()
    {
        if ( _entry.isTable() )
            return; // 형식이 없어 기본값을 모른다
        _document.resetToDefault();
    }

    uint32 ProjectSettingsPage::countKeys() const
    {
        if ( _bOpened == false )
            return 0;
        return _entry.isTable() ? _tableDocument.countLeaves() : _document.countNonDefaultKeys();
    }

    bool ProjectSettingsPage::hasUnsaved( const vector<unique_ptr<ProjectSettingsPage>>& listPage )
    {
        for ( const unique_ptr<ProjectSettingsPage>& pPage : listPage )
        {
            if ( pPage->isUnsaved() )
                return true;
        }
        return false;
    }

    void ProjectSettingsPage::collectPages( CommandStack& stack, const ProjectSettingsDocument::InteractionDelegate& readInteraction, vector<unique_ptr<ProjectSettingsPage>>& outListPage )
    {
        outListPage.clear();
        const TypeRegistry& registry = editor::EditorSubsystem::getSubsystem<TypeRegistry>();

        // 활성 팩의 `<Engine>` 요소(창 제목 · 렌더 파이프라인 · 스키마 · UI 규칙) — 게임의 엔진 설정은 프리셋이 아니라 팩 *.gamesettings.xml 에 있다.
        // 유니티 · 언리얼의 Project Settings 처럼 열린 프로젝트(활성 게임) 하나만 고친다.
        // 설정 파일은 팩 매니페스트의 gamesettings 줄이 가리킨다(경로를 짓지 않는다). 못 찾았는데 빈 경로로 열면 작업 폴더의 파일을 열고 쓴다 — 페이지를 만들지 않고 알린다.
        const DataPath&          packRoot     = editor::EditorSubsystem::getSubsystem<const GameConfig>()._packRoot;
        const expected<string>   packFileID   = packRoot.isSet() ? ContentPackManifest::resolveType( packRoot.get(), constant::path::kGameSettingsType, {} ) : expected<string>{ string{} };
        const optional<DiskPath> packFilePath = packFileID.has_value() && packFileID->empty() == false ? editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( *packFileID ) : nullopt;
        if ( packRoot.isSet() && packFilePath.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ProjectSettingsPanel.ProjectSettingsActivePack", "Project settings: the settings file of the active pack '%#' was not found (%#) - its <Engine> settings page is not listed",
                             packRoot.get().c_str(), packFileID.has_value() ? string_view{ *packFileID } : packFileID.error().message() );
        }
        string packRelativePath;
        if ( packFilePath.has_value() && FileUtil::tryMakeRelativePath( ProcessRoots::get()._project, *packFilePath, packRelativePath ) )
        {
            unique_ptr<ProjectSettingsPage> pPackPage = make_unique<ProjectSettingsPage>( stack, readInteraction );
            pPackPage->_entry._page                   = string( PackEngineSettings::StaticType()->_name.c_str() );
            pPackPage->_entry._typeName               = pPackPage->_entry._page;
            pPackPage->_entry._elementName            = PackEngineSettings::kElementName;
            pPackPage->_entry._relativePath           = PathUtil::normalizeSeparators( packRelativePath );
            pPackPage->_entry._absolutePath           = *packFilePath;
            pPackPage->_bTypeFound                    = registry.findType( PackEngineSettings::StaticType()->_name ) != nullptr;
            outListPage.push_back( std::move( pPackPage ) );
        }

        const ConfigSubsystem* const pConfigManager = editor::EditorSubsystem::findSubsystem<ConfigSubsystem>();
        if ( pConfigManager == nullptr )
        {
            SW_LOG_ERROR_ID( "ProjectSettingsPanel.ProjectSettingsEditorServices", "Project settings: the editor services have no ConfigSubsystem - there is nothing to list" );
            return;
        }
        vector<ProjectSettingsEntry> listEntry;
        ProjectSettingsPageInternal::collectLoaded( *pConfigManager, ProcessRoots::get()._project, listEntry );
        vector<ProjectSettingsEntry> listTable;
        (void)ProjectSettingsEntry::collectTables( ProcessRoots::get()._project, listEntry, listTable ); // 못 훑으면 오류를 남겼다 — 형식 페이지는 그대로 보인다
        for ( ProjectSettingsEntry& table : listTable )
        {
            listEntry.push_back( std::move( table ) );
        }
        for ( ProjectSettingsEntry& entry : listEntry )
        {
            unique_ptr<ProjectSettingsPage> pPage = make_unique<ProjectSettingsPage>( stack, readInteraction );
            pPage->_entry                         = std::move( entry );
            pPage->_bTypeFound                    = pPage->_entry.isTable() || registry.findType( hashed_string( pPage->_entry._typeName.c_str() ) ) != nullptr;
            outListPage.push_back( std::move( pPage ) );
        }
    }
} // namespace sw::editor
