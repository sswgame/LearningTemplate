#include "pch.h"

#include "Editor/Panels/Config/Modules/Model/ModulesViewModel.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Diagnostics/EditorModuleDetail.h"
#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/System/Config/GameSelection.h"

#include "sw/config/ConfigConstants.h"

namespace sw::editor
{
    namespace
    {
        struct ModulesViewModelInternal
        {
            /**
             * @brief 돌고 있는 게임의 프로젝트 매니페스트 소스 경로입니다(게임 이름이 `Source/Game/Samples/` 의 폴더 이름이다). 프로젝트 루트 아래로 푼다.
             * @return 게임 이름이 경로로 풀리지 않으면 빈 값입니다.
             */
            static optional<AbsolutePath> getProjectManifestPath()
            {
                const string                             gameName = GameSelection::getName();
                StringBuilder<constant::buffer::kMax512> manifestPath; // 게임 이름은 실행 인자라 길이를 모른다. 잘린 경로를 읽지 않게 힙으로 늘린다
                manifestPath.appendFormat( "Source/Game/Samples/%#/%#%#", gameName, config::kTargetGameModule, ".module.json" );
                return AbsolutePath::tryResolve( manifestPath.view(), ProcessRoots::get()._project );
            }

            /**
             * @brief 표의 `resolve` 명령에 `--preview <모듈>=on|off` 를 붙여 생성기를 돌리고, 바꾼 뒤의 `module` 줄을 @p outTable 에 모읍니다.
             * @return 띄우지 못했거나 해석이 실패하면(순환 · 꺼진 의존) 생성기의 출력을 담은 오류입니다.
             */
            static expected<void> runPreview( const vector<string>& listCommand, const string& moduleName, bool bEnabled, string& outTable )
            {
                if ( listCommand.empty() )
                    return unexpected( Error{ Error::Type::NotFound, "the module table has no resolve command", moduleName } );
                const optional<AbsolutePath> program = AbsolutePath::tryResolve( listCommand[0], ProcessRoots::get()._project );
                if ( program.has_value() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the resolve command has a bad program path", listCommand[0] } );
                vector<string> listArgument( listCommand.begin() + 1, listCommand.end() );
                listArgument.push_back( "--preview" );
                string toggle = moduleName;
                toggle += bEnabled ? "=on" : "=off";
                listArgument.push_back( std::move( toggle ) );

                Process::Params params;
                params._workingFolder = ProcessRoots::get()._project.str();
                string     output;
                const auto collectLine = [&outTable, &output]( string_view line )
                {
                    string& target = StringUtil::startsWith( line, "module\t" ) ? outTable : output;
                    target += line;
                    target += '\n';
                };
                const expected<int32> exitCode = Process::execute( Process::Command::at( *program, std::move( listArgument ) ), params, SW_DELEGATE_LAMBDA( Process::OutputDelegate, collectLine ) );
                if ( exitCode.has_value() == false )
                    return unexpected( exitCode.error() );
                if ( *exitCode != 0 )
                    return unexpected( Error{ Error::Type::ExternalFailure, "the toggle does not resolve", output } );
                return {};
            }
        };
    } // namespace

    ModulesViewModel::ModulesViewModel()
        : _catalog{}
        , _resolution{}
        , _listRow{}
        , _arrShownRow{}
        , _shownFilterText{}
        , _shownStateFilter{ ModuleStateFilter::All }
        , _shownRebuildCount{ 0 }
        , _loadError{}
        , _selectedModule{}
        , _pendingModule{}
        , _typeFilter{ constant::InvalidIndex::kInt32 }
        , _stateFilter{ ModuleStateFilter::All }
        , _bPendingEnabled{ SW_FALSE }
        , _bChangedSinceStart{ SW_FALSE }
        , _bLoaded{ SW_FALSE }
        , _bShownStale{ SW_TRUE }
        , _listNewlyInactive{}
        , _listNewlyActive{}
    {
    }

    void ModulesViewModel::applyModuleTable( string_view tableText )
    {
        _catalog    = ModuleCatalog{};
        _resolution = ModuleResolution{};
        _loadError.clear();
        const expected<void> loaded = _catalog.parseTable( tableText, "the build's module table" );
        if ( loaded.has_value() )
        {
            _catalog.select( ModuleCatalog::getBuildTargetMask(), _resolution );
        }
        else
        {
            _catalog   = ModuleCatalog{}; // 앞 줄만 읽힌 카탈로그를 남기지 않는다
            _loadError = StringUtil::toString( loaded.error() );
            SW_LOG_WARNING_ID( "ModulesPanel.ModulesCatalogCouldNot", "Modules: the module table could not be read - %#", _loadError.c_str() );
        }
        _bLoaded     = SW_TRUE;
        _bShownStale = SW_TRUE; // 거른 줄은 `_listRow` 를 가리킨다
        _listRow.clear();
        _listRow.reserve( _catalog.getManifests().size() );
        for ( const ModuleManifest& manifest : _catalog.getManifests() )
        {
            ModuleRow& row      = _listRow.emplace_back();
            row._pManifest      = &manifest;
            row._version        = manifest._version.toString();
            row._bActive        = _resolution.isActive( manifest._name );
            row._inactiveReason = row._bActive ? string{} : findInactiveReason( manifest._name );
        }
    }

    string ModulesViewModel::findInactiveReason( const string& name ) const
    {
        for ( const ModuleInactiveEntry& entry : _resolution._listInactive )
        {
            if ( entry._name == name )
                return entry._reason;
        }
        return {};
    }

    bool ModulesViewModel::matchesStateFilter( bool bActive ) const
    {
        switch ( _stateFilter )
        {
            case ModuleStateFilter::On:
                return bActive;
            case ModuleStateFilter::Off:
                return bActive == false;
            case ModuleStateFilter::All:
            case ModuleStateFilter::Count:
                break;
        }
        return true;
    }

    const vector<const ModulesViewModel::ModuleRow*>& ModulesViewModel::syncShownRows( uint32 typeIndex, string_view filterText )
    {
        const bool bStale = _bShownStale == SW_TRUE || _shownStateFilter != _stateFilter || string_view{ _shownFilterText } != filterText;
        if ( bStale )
        {
            _bShownStale      = SW_FALSE;
            _shownStateFilter = _stateFilter;
            _shownFilterText  = string{ filterText };
            ++_shownRebuildCount;
            const EditorListFilter filter{ _shownFilterText.c_str() };
            for ( uint32 index = 0; index < SW_COUNT_OF( kArrTypeOrder ); ++index )
            {
                _arrShownRow[index].clear();
                for ( const ModuleRow& row : _listRow )
                {
                    const ModuleManifest& manifest = *row._pManifest;
                    const bool            bListed  = manifest._type == kArrTypeOrder[index] && filter.matchesAny( { manifest._name, manifest._description } ) && matchesStateFilter( row._bActive );
                    if ( bListed )
                        _arrShownRow[index].push_back( &row );
                }
            }
        }
        return _arrShownRow[typeIndex];
    }

    bool ModulesViewModel::tryMakeSelectedDetail( EditorModuleDetail& outDetail )
    {
        if ( _selectedModule.empty() )
            return false;
        if ( EditorModuleDetail::tryMakeDetail( _catalog, _selectedModule, outDetail ) == false )
        {
            _selectedModule.clear(); // 새로 고침으로 사라진 모듈
            return false;
        }
        return true;
    }

    bool ModulesViewModel::requestToggle( const string& moduleName, bool bEnabled )
    {
        // shortcut: 생성기를 이 스레드에서 기다린다(누를 때 한 번), 창이 눈에 띄게 멈추면 `EditorBackgroundJob` 으로 옮긴다
        string         table;
        expected<void> preview = ModulesViewModelInternal::runPreview( _catalog.getPreviewCommand(), moduleName, bEnabled, table );
        ModuleCatalog  after;
        if ( preview.has_value() )
            preview = after.parseTable( table, {} );
        if ( preview.has_value() == false )
        {
            SW_LOG_WARNING_ID( "ModulesPanel.ModulesTurningBreaksModule", "Modules: turning %# %# breaks the module graph - %#", moduleName.c_str(), bEnabled ? "on" : "off", preview.error() );
            _pendingModule.clear();
            return false;
        }
        showPreview( moduleName, bEnabled, after );
        return true;
    }

    void ModulesViewModel::showPreview( const string& moduleName, bool bEnabled, const ModuleCatalog& after )
    {
        _pendingModule   = moduleName;
        _bPendingEnabled = bEnabled;
        ModuleResolution afterResolution;
        after.select( ModuleCatalog::getBuildTargetMask(), afterResolution );
        EditorModuleDetail::diffResolution( _resolution, afterResolution, _listNewlyInactive, _listNewlyActive );
    }

    void ModulesViewModel::applyPending()
    {
        const optional<AbsolutePath> manifestPath = ModulesViewModelInternal::getProjectManifestPath();
        if ( manifestPath.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModulesPanel.ModulesRunningGameDoes", "Modules: the running game '%#' does not name a project manifest path", GameSelection::getName().c_str() );
            _pendingModule.clear();
            return;
        }
        applyPendingTo( *manifestPath );
    }

    void ModulesViewModel::applyPendingTo( const AbsolutePath& path )
    {
        if ( writeProjectOverride( path ) )
            _bChangedSinceStart = SW_TRUE;
        _pendingModule.clear();
    }

    bool ModulesViewModel::writeProjectOverride( const AbsolutePath& path )
    {
        const ModuleManifest* pManifest = _catalog.findManifest( _pendingModule );
        string                text;
        string                rewritten;
        AssetWriter           writer{ AssetWriteBaseline::Captured };
        if ( pManifest == nullptr || writer.readText( path, text ) == false )
        {
            SW_LOG_WARNING_ID( "ModulesPanel.ModulesProjectManifestCould", "Modules: the project manifest %# could not be read", path.c_str() );
            return false;
        }
        const AssetWriteResult written = EditorModuleDetail::setOverride( text, _pendingModule, _bPendingEnabled, pManifest->_bEnabledByDefault, rewritten )
                                           ? writer.writeText( path, rewritten )
                                           : AssetWriteResult::Failed;
        if ( written == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_WARNING_ID( "ModulesPanel.ModulesProjectManifestCould2", "Modules: the project manifest %# could not be rewritten", path.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "ModulesPanel.ModulesTurnedBuildRestart", "Modules: %# turned %# in %# - build and restart to apply", _pendingModule.c_str(), _bPendingEnabled ? "on" : "off", path.c_str() );
        return true;
    }

    bool ModulesViewModel::requestBuildAll()
    {
        return editor::EditorSubsystem::getSubsystem<EditorCommandSubsystem>().execute( EditorCommandIDs::kBuildCompileAll, EditorCommandTarget::none() );
    }
} // namespace sw::editor
