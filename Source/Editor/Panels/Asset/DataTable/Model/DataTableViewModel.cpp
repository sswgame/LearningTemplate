#include "pch.h"

#include "Editor/Panels/Asset/DataTable/Model/DataTableViewModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Asset/EditorLocalizationCommands.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    DataTableViewModel::DataTableViewModel( const DocumentEditRecorder& recorder, CommandStack& stack, Delegate<EditInteraction()> readInteraction )
        : _localization{ stack, std::move( readInteraction ) }
        , _pRecorder{ &recorder }
        , _listGameDataFile{}
        , _gameData{}
        , _gameDataJob{}
        , _bGameDataLoaded{ SW_FALSE }
    {
    }

    DataTableViewModel::~DataTableViewModel() = default;

    void DataTableViewModel::pollBackgroundJobs( AssetWriter& writer )
    {
        _localization.pollBackgroundJobs( writer );

        vector<GameDataFileEntry> listGameData;
        const AsyncLoadState      gameDataPoll = _gameDataJob.take( listGameData );
        if ( gameDataPoll == AsyncLoadState::Ready )
            setGameDataFiles( std::move( listGameData ) );
        else if ( _bGameDataLoaded == false && gameDataPoll == AsyncLoadState::Idle )
            reloadGameDataFiles();
    }

    bool DataTableViewModel::saveDocument( AssetWriter& writer )
    {
        _localization.save( writer ); // 고친 것이 있을 때만 쓴다
        const bool bGameDataSaved = _gameData.getPath().empty() || saveGameDataFile( writer );
        return bGameDataSaved && isAnyDirty() == false;
    }

    void DataTableViewModel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        _localization.collectFilesToSave( outListPath );
        if ( _gameData.getPath().empty() == false )
            outListPath.push_back( _gameData.getPath() );
    }

    void DataTableViewModel::setGameDataFiles( vector<GameDataFileEntry> listFile )
    {
        _listGameDataFile = std::move( listFile );
        _bGameDataLoaded  = SW_TRUE;
    }

    string DataTableViewModel::makeGameDataAssetID( const DiskPath& absolutePath )
    {
        return editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( absolutePath );
    }

    expected<ReadResult, string> DataTableViewModel::readDocument( string_view path, DataTableGameDataFile& outStaged, string& /*outStatus*/ ) const
    {
        const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( path );
        if ( diskPath.has_value() == false || FileUtil::readTextFile( *diskPath, outStaged._text ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "DataTablePanel.CouldNotReadGame", "Could not read game data table '%#' - it is not opened", path );
            return unexpected( SW_LOCKEY( "EdStatus", "GameDataTableReadFailed" ) );
        }
        outStaged._diskPath = *diskPath;
        return ReadResult::Read;
    }

    void DataTableViewModel::applyDocument( string_view /*path*/, DataTableGameDataFile&& staged, ReadResult /*result*/ ) noexcept
    {
        _gameData.open( std::move( staged ) );
    }

    bool DataTableViewModel::saveGameDataFile( AssetWriter& writer )
    {
        return _gameData.save( writer );
    }

    void DataTableViewModel::reloadGameDataFiles()
    {
        _bGameDataLoaded = SW_FALSE;
        // data 폴더(활성 게임이 싣는 팩마다)는 여기(에디터 스레드)서 찾아 넘긴다 — 에디터 상태는 워커가 읽지 않는다.
        _gameDataJob.start<&EditorLocalizationCommands::collectGameDataJob>( "EditorGameDataScan", EditorLocalizationCommands::collectGameDataFolders() );
    }

    void DataTableViewModel::commitGameDataRawEdit()
    {
        _gameData.syncTableFromRawText();
        _pRecorder->notifyEdited( "Edit Game Data Text" ); // 글 상자를 치는 동안은 상호작용 구간 하나다
    }

    void DataTableViewModel::commitGameDataTableEdit()
    {
        _gameData.syncRawTextFromTable();
        _pRecorder->notifyEdited( "Edit Game Data Table" );
    }

    bool DataTableViewModel::applyGameDataText( string_view text )
    {
        _gameData.restoreText( text );
        return true; // 원문을 그대로 받으므로 지지 않는다
    }

    // ------------------------------------------------------------------------------
    // GameDataFile
    // ------------------------------------------------------------------------------
    DataTableViewModel::GameDataFile::GameDataFile()
        : _path{}
        , _rawText{}
        , _savedRawText{}
        , _pDraftStack{ make_unique<CommandStack>( UndoBufferLimit::makeDraft() ) }
        , _inheritanceSource{}
        , _table{ *_pDraftStack }
        , _loadCount{ 0 }
        , _bDirty{ SW_FALSE }
    {
        _table.setInheritanceSource( &_inheritanceSource ); // 없으면 `_base` 행의 상속값이 안 보인다
    }

    DataTableViewModel::GameDataFile::~GameDataFile() = default;

    void DataTableViewModel::GameDataFile::open( DataTableGameDataFile&& file )
    {
        // 경로와 글을 함께 넘겨받아 저장이 다른 파일에 쓰지 않는다
        _path         = std::move( file._diskPath );
        _rawText      = std::move( file._text );
        _savedRawText = _rawText;
        (void)_table.load( _rawText ); // 깨진 원문도 글 상자로 고치게 열린다
        ++_loadCount;
        _bDirty = SW_FALSE;
    }

    bool DataTableViewModel::GameDataFile::save( AssetWriter& writer )
    {
        if ( _path.empty() )
            return false;
        // 로그는 전체 경로로 적는다 — 팩마다 같은 이름의 표(*.flags.xml · *.quests.xml)가 있다.
        if ( _table.isParsed() == false )
        {
            SW_LOG_ERROR_ID( "DataTablePanel.GameDataNotValidXML", "Game data table '%#' is not saved - the text is not valid XML: %#", _path.c_str(), _table.getError().c_str() );
            return false;
        }
        const AssetWriteResult written = writer.writeText( _path, _rawText );
        if ( written == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "DataTablePanel.CouldNotWriteGame", "Could not write game data table '%#'", _path.c_str() );
            return false;
        }
        _savedRawText = _rawText;
        _table.markSaved();
        _bDirty = SW_FALSE;
        SW_LOG_INFO_ID( "DataTablePanel.SavedGameDataTable", "Saved game data table %#", _path.c_str() );
        return true;
    }

    void DataTableViewModel::GameDataFile::syncTableFromRawText()
    {
        _table.replaceText( _rawText );
        _bDirty = SW_TRUE;
    }

    void DataTableViewModel::GameDataFile::syncRawTextFromTable()
    {
        _rawText = _table.getText();
        _bDirty  = SW_TRUE;
    }

    void DataTableViewModel::GameDataFile::restoreText( string_view text )
    {
        _rawText = text;
        _table.replaceText( _rawText ); // 깨진 원문도 글 상자로 고치게 둔다
        _bDirty = _rawText != _savedRawText ? SW_TRUE : SW_FALSE;
        ++_loadCount;
    }
} // namespace sw::editor
