#include "pch.h"

#include "Editor/Panels/Asset/DataTable/Model/DataTableViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/Asset/EditorLocalizationCommands.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Job/EditorExternalToolJob.h"
#include "Editor/Common/Localization/LocalizationTools.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Common/Workspace/Undo/EditorStateTextHistory.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    DataTableViewModel::DataTableViewModel( const DocumentEditRecorder& recorder, CommandStack& stack, Delegate<EditInteraction()> readInteraction )
        // 현지화 레코드는 끝난 편집을 `pushStep` 으로만 올린다(상태 글 알림을 쓰지 않는다). 같은 읽기 함수를 건다.
        : _pLocalizationHistory{ make_unique<EditorStateTextHistory>( stack, readInteraction ) }
        , _pLocalizationToolJob{ make_unique<EditorExternalToolJob>() }
        , _pendingRecord{}
        , _pendingRecordLabel{}
        , _readInteraction{ std::move( readInteraction ) }
        , _localizationToolStatus{}
        , _runningTool{ LocalizationTool::CheckText }
        , _pRecorder{ &recorder }
        , _localizationSheet{}
        , _listLocalizationProject{}
        , _listGameDataFile{}
        , _gameDataPath{}
        , _selectedGameDataRawText{}
        , _savedGameDataRawText{}
        , _pGameDataDraftStack{ make_unique<CommandStack>( UndoBufferLimit::makeDraft() ) }
        , _inheritanceSource{}
        , _gameDataDocument{ *_pGameDataDraftStack }
        , _localizationJob{}
        , _gameDataJob{}
        , _selectedProjectIndex{}
        , _requestedProjectIndex{ 0 }
        , _gameDataLoadCount{ 0 }
        , _sheetRevision{ 1 }
        , _bLocalizationLoaded{ SW_FALSE }
        , _bGameDataLoaded{ SW_FALSE }
        , _bLocalizationDirty{ SW_FALSE }
        , _bGameDataDirty{ SW_FALSE }
    {
        SW_ASSERT( _readInteraction.isBound() );
        _gameDataDocument.setInheritanceSource( &_inheritanceSource ); // 없으면 `_base` 행의 상속값이 안 보인다
        _selectedProjectIndex.select( 0 );                             // 프로젝트 목록이 오기 전에도 첫 항목이다
    }

    DataTableViewModel::~DataTableViewModel() = default;

    void DataTableViewModel::beginRecordEdit( const LocalizationRecord& record )
    {
        // 칸 A 를 고치다 바로 칸 B 를 누르면 같은 프레임에 B 가 활성이라 `flushRecordEdit` 가 A 를 올리지 못한다. 새 칸을 쥐기 전에 A 를 올린다.
        commitPendingRecordEdit();
        _pendingRecord = record;
        _pendingRecordLabel.clear();
    }

    void DataTableViewModel::flushRecordEdit()
    {
        if ( _pendingRecord.has_value() == false || _readInteraction() == EditInteraction::Continuous )
            return;
        commitPendingRecordEdit();
    }

    void DataTableViewModel::commitPendingRecordEdit()
    {
        if ( _pendingRecord.has_value() == false )
            return;
        const optional<size_t> recordIndex = findRecordIndex( _pendingRecord->_key );
        if ( _pendingRecordLabel.empty() == false && recordIndex.has_value() )
            pushRecordStep( _pendingRecordLabel, _pendingRecord, _localizationSheet._listRecord[*recordIndex], *recordIndex );
        _pendingRecord = nullopt;
        _pendingRecordLabel.clear();
    }

    optional<size_t> DataTableViewModel::findRecordIndex( string_view key ) const
    {
        for ( size_t index = 0; index < _localizationSheet._listRecord.size(); ++index )
        {
            if ( string_view{ _localizationSheet._listRecord[index]._key } == key )
                return index;
        }
        return nullopt;
    }

    void DataTableViewModel::pushRecordStep( string_view label, const optional<LocalizationRecord>& before, const optional<LocalizationRecord>& after, size_t recordIndex )
    {
        const auto share = []( const optional<LocalizationRecord>& record )
        { return record.has_value() ? sw::make_shared<const LocalizationRecord>( *record ) : shared_ptr<const LocalizationRecord>{}; };
        const shared_ptr<const LocalizationRecord> pBefore = share( before );
        const shared_ptr<const LocalizationRecord> pAfter  = share( after );
        const string                               key     = before.has_value() ? before->_key : after->_key;
        uint64                                     bytes   = 0;
        for ( const LocalizationRecord* pRecord : { pBefore.get(), pAfter.get() } )
        {
            if ( pRecord == nullptr )
                continue;
            bytes += pRecord->_source.size();
            for ( const string& translation : pRecord->_listTranslation )
            {
                bytes += translation.size();
            }
        }
        // 두 단계가 한 상태를 함께 쥔다(키 글은 델리게이트 인라인 버퍼 40 B 에 들지 않는다).
        struct RecordStep
        {
            string                               _key;
            shared_ptr<const LocalizationRecord> _pBefore;
            shared_ptr<const LocalizationRecord> _pAfter;
            size_t                               _recordIndex;
        };
        const shared_ptr<const RecordStep> pStep = sw::make_shared<const RecordStep>( RecordStep{ key, pBefore, pAfter, recordIndex } );
        // 레코드는 값을 그대로 넣는 것이라 지지 않는다.
        _pLocalizationHistory->pushStep( label, SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
        {
            applyRecord( pStep->_key, pStep->_pBefore, pStep->_recordIndex );
            return true;
        } ),
                                         SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
        {
            applyRecord( pStep->_key, pStep->_pAfter, pStep->_recordIndex );
            return true;
        } ),
                                         bytes );
    }

    void DataTableViewModel::applyRecord( const string& key, const shared_ptr<const LocalizationRecord>& pRecord, size_t recordIndex )
    {
        vector<LocalizationRecord>& listRecord = _localizationSheet._listRecord;
        const optional<size_t>      existing   = findRecordIndex( key );
        _bLocalizationDirty                    = SW_TRUE;
        markSheetChanged();
        if ( pRecord == nullptr )
        {
            if ( existing.has_value() == false )
                return;
            _localizationSheet._listRemovedKey.push_back( key );
            VectorUtil::removeAt( listRecord, *existing );
            return;
        }
        (void)VectorUtil::removeIf( _localizationSheet._listRemovedKey, [&key]( const string& removed )
        { return removed == key; } );
        LocalizationRecord restored = *pRecord;
        restored._bModified         = true; // 되돌린 값도 저장이 써야 한다 — 편집한 값이 이미 저장됐을 수 있다
        if ( existing.has_value() )
            listRecord[*existing] = std::move( restored );
        else
            listRecord.insert( listRecord.begin() + static_cast<ptrdiff_t>( MathUtil::min( recordIndex, listRecord.size() ) ), std::move( restored ) );
    }

    void DataTableViewModel::clearLocalizationHistory()
    {
        _pendingRecord = nullopt;
        _pendingRecordLabel.clear();
        _pLocalizationHistory->clear();
    }

    void DataTableViewModel::collectCultureProgress( vector<LocalizationCultureProgress>& outListProgress ) const
    {
        const size_t cultureCount = _localizationSheet._listCulture.size();
        outListProgress.assign( cultureCount, LocalizationCultureProgress{} );
        for ( const LocalizationRecord& record : _localizationSheet._listRecord )
        {
            for ( size_t cultureIndex = 0; cultureIndex < cultureCount; ++cultureIndex )
            {
                LocalizationCultureProgress& progress = outListProgress[cultureIndex];
                switch ( record._listState[cultureIndex] )
                {
                    case TranslationState::Current:
                        ++progress._currentCount;
                        break;
                    case TranslationState::Stale:
                        ++progress._staleCount;
                        break;
                    case TranslationState::Review:
                        ++progress._reviewCount;
                        break;
                    case TranslationState::Missing:
                        ++progress._missingCount;
                        break;
                    case TranslationState::Orphan: // 원문이 없는 번역은 이 표의 줄이 아니다
                        break;
                }
            }
        }
    }

    bool DataTableViewModel::isLocalizationToolRunning() const
    {
        return _pLocalizationToolJob->isPending();
    }

    bool DataTableViewModel::canStartLocalizationTool() const
    {
        return isLocalizationToolRunning() == false && _bLocalizationDirty == SW_FALSE && _bLocalizationLoaded == SW_TRUE && _localizationSheet._projectPath.empty() == false;
    }

    bool DataTableViewModel::startLocalizationTool( LocalizationTool tool, size_t cultureIndex )
    {
        if ( canStartLocalizationTool() == false )
            return false;
        vector<string> listArgument;
        switch ( tool )
        {
            case LocalizationTool::GatherText:
            {
                listArgument.push_back( "--gather-text" );
                break;
            }
            case LocalizationTool::CheckText:
            {
                listArgument.push_back( "--check-text" );
                break;
            }
            case LocalizationTool::ExportPo:
            {
                listArgument.push_back( "--export-po" );
                break;
            }
            case LocalizationTool::ImportPo:
            {
                if ( cultureIndex >= _localizationSheet._listCulture.size() )
                    return false;
                // 내보내기가 쓰는 자리다(`LocalizationTools::exportProjectPo` — 프로젝트 곁의 `po/<문화권>.po`)
                StringBuilder<constant::buffer::kMax1024> argument;
                argument.appendFormat( "--import-po=%#/po/%#.po", _localizationSheet._projectPath.getParent().str(), _localizationSheet._listCulture[cultureIndex] );
                listArgument.push_back( argument.toString() );
                break;
            }
        }
        StringBuilder<constant::buffer::kMax1024> project;
        project.appendFormat( "-loc-project=%#", _localizationSheet._projectPath.str() );
        listArgument.push_back( project.toString() );
        ProcessCommand command = ProcessCommand::forEngineChild( editor::getSubsystem<CommandLine>(), FileUtil::getExecutablePath(), std::move( listArgument ) );
        if ( _pLocalizationToolJob->request( std::move( command ), ProcessRoots::get()._project.str() ) == false )
            return false;
        _runningTool            = tool;
        _localizationToolStatus = "Running...";
        return true;
    }

    void DataTableViewModel::collectLocalizationToolResult()
    {
        EditorExternalToolResult result{};
        if ( _pLocalizationToolJob->take( result ) != EditorJobPoll::Ready )
            return;
        const bool bSucceeded = result._exitCode.has_value() && *result._exitCode == 0;
        string     lastLine;
        for ( const string& line : result._listLine )
        {
            if ( StringUtil::trim( line ).empty() == false )
                lastLine = line;
        }
        StringBuilder<constant::buffer::kMax1024> status;
        status.appendFormat( "%# - %#", bSucceeded ? "Done" : "Failed", lastLine );
        _localizationToolStatus = status.toString();
        if ( bSucceeded )
            SW_LOG_INFO_ID( "DataTablePanel.LocalizationToolDone", "Localization tool finished: %#", _localizationToolStatus );
        else
            SW_LOG_WARNING_ID( "DataTablePanel.LocalizationToolFailed", "Localization tool failed: %#", _localizationToolStatus );
        switch ( computeReloadResult( _runningTool, _bLocalizationDirty != SW_FALSE ) )
        {
            case LocalizationReloadResult::Keep:
            {
                break;
            }
            case LocalizationReloadResult::Reload:
            {
                reloadLocalization();
                break;
            }
            case LocalizationReloadResult::Conflict:
            {
                // 그대로 두면 다음 저장이 도구 결과를 덮고, 다시 읽으면 편집을 잃는다 — 고르는 것은 사용자다(언리얼 · 유니티의 "디스크에서 바뀜" 알림과 같다).
                SW_LOG_WARNING_ID( "DataTablePanel.LocalizationToolConflict", "Localization tool rewrote the tables while the table had unsaved edits - Revert loads the tool's result, Save overwrites it" );
                _localizationToolStatus = "Conflict - the tool rewrote the tables; Revert to load them or Save to overwrite them";
                break;
            }
        }
    }

    DataTableViewModel::LocalizationReloadResult DataTableViewModel::computeReloadResult( LocalizationTool tool, bool bDirty )
    {
        const bool bWritesTables = tool == LocalizationTool::GatherText || tool == LocalizationTool::ImportPo;
        if ( bWritesTables == false )
            return LocalizationReloadResult::Keep;
        return bDirty ? LocalizationReloadResult::Conflict : LocalizationReloadResult::Reload;
    }

    void DataTableViewModel::pollBackgroundJobs( AssetWriter& writer )
    {
        collectLocalizationToolResult();
        LocalizationSheet   loadedSheet;
        const EditorJobPoll localizationPoll = _localizationJob.take( loadedSheet );
        if ( localizationPoll == EditorJobPoll::Ready )
        {
            (void)acceptLoadedSheet( _requestedProjectIndex, std::move( loadedSheet ) ); // 버렸으면 아직 읽지 않은 상태라 다음 그리기가 고른 프로젝트를 다시 읽는다
        }
        else if ( _bLocalizationLoaded == false && localizationPoll == EditorJobPoll::Idle )
        {
            vector<string> listProject;
            LocalizationTools::collectProjectPaths( listProject ); // 현지화 도구와 같은 목록(엔진 · 에디터 UI · 활성 게임)
            setLocalizationProjects( std::move( listProject ) );
            if ( _listLocalizationProject.empty() )
            {
                _bLocalizationLoaded = SW_TRUE; // 프로젝트가 없다 — 빈 안내를 보인다
            }
            else
            {
                _requestedProjectIndex    = _selectedProjectIndex.get();
                const string& projectPath = _listLocalizationProject[static_cast<size_t>( _selectedProjectIndex.get() )];
                EditorLocalizationCommands::captureLocalizationBaseline( writer, projectPath ); // 워커가 읽기 바로 앞이다
                _localizationJob.start<&EditorLocalizationCommands::loadLocalizationJob>( "EditorLocalizationLoad", projectPath );
            }
        }

        vector<GameDataFileEntry> listGameData;
        const EditorJobPoll       gameDataPoll = _gameDataJob.take( listGameData );
        if ( gameDataPoll == EditorJobPoll::Ready )
            setGameDataFiles( std::move( listGameData ) );
        else if ( _bGameDataLoaded == false && gameDataPoll == EditorJobPoll::Idle )
            reloadGameDataFiles();
    }

    bool DataTableViewModel::saveDocument( AssetWriter& writer )
    {
        saveLocalization( writer ); // 고친 것이 있을 때만 쓴다
        const bool bGameDataSaved = _gameDataPath.empty() || saveGameDataFile( writer );
        return bGameDataSaved && isAnyDirty() == false;
    }

    void DataTableViewModel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        if ( _bLocalizationDirty )
            EditorLocalizationCommands::collectLocalizationFiles( _localizationSheet, outListPath );
        if ( _gameDataPath.empty() == false )
            outListPath.push_back( _gameDataPath );
    }

    void DataTableViewModel::revertLocalization( AssetWriter& writer )
    {
        if ( _bLocalizationDirty == false )
            return;
        clearLocalizationHistory();
        EditorLocalizationCommands::captureLocalizationBaseline( writer, _localizationSheet._projectPath.str() );
        // 읽지 못한 테이블은 비어 보이고, 저장은 그 파일을 덮지 않는다(`saveLocalization`).
        if ( EditorLocalizationCommands::loadLocalizationProject( _localizationSheet._projectPath.str(), _localizationSheet ) == false )
            SW_LOG_WARNING_ID( "DataTablePanel.SomeLocalizationFilesCould", "Some localization files could not be read - see the warnings above" );
        _bLocalizationLoaded = SW_TRUE;
        _bLocalizationDirty  = SW_FALSE;
        markSheetChanged();
    }

    void DataTableViewModel::setLocalizationProjects( vector<string> listProject )
    {
        _listLocalizationProject = std::move( listProject );
        if ( _selectedProjectIndex.isActiveInRange( _listLocalizationProject.size() ) == false )
            _selectedProjectIndex.select( 0 );
    }

    void DataTableViewModel::selectProject( size_t projectIndex )
    {
        if ( projectIndex >= _listLocalizationProject.size() || _bLocalizationDirty )
            return;
        _selectedProjectIndex.select( static_cast<int32>( projectIndex ) );
        reloadLocalization();
    }

    bool DataTableViewModel::acceptLoadedSheet( int32 requestedProjectIndex, LocalizationSheet&& sheet )
    {
        if ( _bLocalizationDirty || requestedProjectIndex != _selectedProjectIndex.get() )
            return false;
        _localizationSheet   = std::move( sheet );
        _bLocalizationLoaded = SW_TRUE;
        markSheetChanged();
        return true;
    }

    void DataTableViewModel::markSourceEdited( LocalizationRecord& record )
    {
        // 검토 표시는 원문과 상관없이 남는다(`TranslationTable::computeState` 가 검토를 먼저 본다).
        for ( TranslationState& state : record._listState )
        {
            if ( state == TranslationState::Current )
                state = TranslationState::Stale;
        }
        record._bModified   = true;
        _bLocalizationDirty = SW_TRUE;
        _pendingRecordLabel = "Edit Source Text";
        markSheetChanged();
    }

    void DataTableViewModel::markTranslationEdited( LocalizationRecord& record, size_t cultureIndex )
    {
        record._listState[cultureIndex] = record._listTranslation[cultureIndex].empty() ? TranslationState::Missing : TranslationState::Current;
        record._bModified               = true;
        _bLocalizationDirty             = SW_TRUE;
        _pendingRecordLabel             = "Edit Translation";
        markSheetChanged();
    }

    void DataTableViewModel::confirmTranslation( LocalizationRecord& record, size_t cultureIndex )
    {
        const TranslationState state = record._listState[cultureIndex];
        if ( state != TranslationState::Stale && state != TranslationState::Review )
            return;
        const LocalizationRecord before = record;
        record._listState[cultureIndex] = TranslationState::Current;
        record._bModified               = true;
        _bLocalizationDirty             = SW_TRUE;
        markSheetChanged();
        pushRecordStep( "Confirm Translation", before, record, findRecordIndex( record._key ).value_or( 0 ) );
    }

    bool DataTableViewModel::addKey( string_view key )
    {
        const bool bCanAdd = key.empty() == false && _localizationSheet._listTablePath.empty() == false && isLocalizationToolRunning() == false;
        if ( bCanAdd == false || findRecordIndex( key ).has_value() )
            return false;
        LocalizationRecord newRecord{};
        newRecord._key       = key;
        newRecord._bModified = true;
        newRecord._listTranslation.resize( _localizationSheet._listCulture.size() );
        newRecord._listState.resize( _localizationSheet._listCulture.size(), TranslationState::Missing );
        _localizationSheet._listRecord.push_back( std::move( newRecord ) );
        _bLocalizationDirty = SW_TRUE;
        markSheetChanged();
        pushRecordStep( "Add Key", nullopt, _localizationSheet._listRecord.back(), _localizationSheet._listRecord.size() - 1 );
        return true;
    }

    void DataTableViewModel::deleteRecord( size_t recordIndex )
    {
        if ( recordIndex >= _localizationSheet._listRecord.size() || isLocalizationToolRunning() )
            return;
        pushRecordStep( "Delete Key", _localizationSheet._listRecord[recordIndex], nullopt, recordIndex );
        _localizationSheet._listRemovedKey.push_back( _localizationSheet._listRecord[recordIndex]._key );
        VectorUtil::removeAt( _localizationSheet._listRecord, recordIndex );
        _bLocalizationDirty = SW_TRUE;
        markSheetChanged();
    }

    void DataTableViewModel::collectVisibleRecords( const EditorListFilter& filter, vector<size_t>& outListVisibleIndex, LocalizationRowFilter rowFilter ) const
    {
        // 호출한 쪽이 멤버 버퍼를 다시 쓴다 — 지역 `vector` 면 프레임마다 할당하고 해제한다.
        outListVisibleIndex.clear();
        outListVisibleIndex.reserve( _localizationSheet._listRecord.size() );
        for ( size_t recordIndex = 0; recordIndex < _localizationSheet._listRecord.size(); ++recordIndex )
        {
            const LocalizationRecord& record = _localizationSheet._listRecord[recordIndex];
            // 치는 중인 줄은 조건을 벗어나도 남긴다 — 첫 글자에 "번역됨" 이 되어 줄이 빠지면 입력칸을 잃는다
            if ( _pendingRecord.has_value() && _pendingRecord->_key == record._key )
            {
                outListVisibleIndex.push_back( recordIndex );
                continue;
            }
            if ( rowFilter == LocalizationRowFilter::NeedsWork && record.needsWork() == false )
                continue;
            bool bMatches = filter.matchesAny( { record._key, record._source } );
            for ( const string& translation : record._listTranslation )
            {
                bMatches = bMatches || filter.matchesAny( { translation } );
            }
            if ( bMatches )
                outListVisibleIndex.push_back( recordIndex );
        }
    }

    void DataTableViewModel::reloadLocalization()
    {
        clearLocalizationHistory();                 // 단계가 가리키던 표가 사라진다
        _localizationSheet   = LocalizationSheet{}; // 읽는 동안 앞 표에 키를 더하면 dirty 가 되어 읽은 결과를 영영 받지 못한다
        _bLocalizationDirty  = SW_FALSE;
        _bLocalizationLoaded = SW_FALSE;
        markSheetChanged();
    }

    void DataTableViewModel::saveLocalization( AssetWriter& writer )
    {
        // 고친 것이 없으면 쓰지 않는다 — 읽는 중의 빈 표나 그대로인 표로 파일을 다시 쓰고 실행 중인 게임을 다시 읽게 할 까닭이 없다.
        if ( _bLocalizationDirty == false )
            return;
        if ( isLocalizationToolRunning() )
        {
            SW_LOG_WARNING_ID( "DataTablePanel.SaveWhileToolRunning", "Localization tables not saved: a localization tool is writing them - save again when it finishes" );
            return;
        }
        // 하나라도 쓰지 못했으면 dirty 를 지우지 않는다 — 저장 확인이 다시 묻는다.
        if ( EditorLocalizationCommands::saveLocalizationProject( writer, _localizationSheet ) == false )
            return;
        _bLocalizationDirty = SW_FALSE;
        markSheetChanged(); // 저장이 레코드의 수정 표시를 걷는다
    }

    void DataTableViewModel::setGameDataFiles( vector<GameDataFileEntry> listFile )
    {
        _listGameDataFile = std::move( listFile );
        _bGameDataLoaded  = SW_TRUE;
    }

    string DataTableViewModel::makeGameDataAssetID( const DiskPath& absolutePath )
    {
        return editor::getSubsystem<AssetPaths>().toAssetID( absolutePath );
    }

    ToolAssetLoadResult DataTableViewModel::readDocument( string_view path, DataTableGameDataFile& outStaged, string& outStatus ) const
    {
        const optional<DiskPath> diskPath = EditorPaths::resolveWritePath( path );
        if ( diskPath.has_value() == false || FileUtil::readTextFile( *diskPath, outStaged._text ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "DataTablePanel.CouldNotReadGame", "Could not read game data table '%#' - it is not opened", path );
            outStatus = SW_LOCKEY( "EdStatus", "GameDataTableReadFailed" );
            return ToolAssetLoadResult::Malformed;
        }
        outStaged._diskPath = *diskPath;
        return ToolAssetLoadResult::Loaded;
    }

    void DataTableViewModel::applyDocument( string_view /*path*/, DataTableGameDataFile&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        // 경로와 글을 함께 넘겨받아 저장이 다른 파일에 쓰지 않는다
        _gameDataPath = std::move( staged._diskPath );
        openGameDataText( std::move( staged._text ) );
    }

    void DataTableViewModel::openGameDataText( string&& text )
    {
        _selectedGameDataRawText = std::move( text );
        _savedGameDataRawText    = _selectedGameDataRawText;
        (void)_gameDataDocument.load( _selectedGameDataRawText ); // 깨진 원문도 글 상자로 고치게 열린다
        ++_gameDataLoadCount;
        _bGameDataDirty = SW_FALSE;
    }

    bool DataTableViewModel::saveGameDataFile( AssetWriter& writer )
    {
        if ( _gameDataPath.empty() )
            return false;
        // 로그는 전체 경로로 적는다 — 팩마다 같은 이름의 표(*.flags.xml · *.quests.xml)가 있다.
        if ( _gameDataDocument.isParsed() == false )
        {
            SW_LOG_ERROR_ID( "DataTablePanel.GameDataNotValidXML", "Game data table '%#' is not saved - the text is not valid XML: %#", _gameDataPath.c_str(), _gameDataDocument.getError().c_str() );
            return false;
        }
        const AssetWriteResult written = writer.writeText( _gameDataPath, _selectedGameDataRawText );
        if ( written == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "DataTablePanel.CouldNotWriteGame", "Could not write game data table '%#'", _gameDataPath.c_str() );
            return false;
        }
        _savedGameDataRawText = _selectedGameDataRawText;
        _gameDataDocument.markSaved();
        _bGameDataDirty = SW_FALSE;
        SW_LOG_INFO_ID( "DataTablePanel.SavedGameDataTable", "Saved game data table %#", _gameDataPath.c_str() );
        return true;
    }

    void DataTableViewModel::reloadGameDataFiles()
    {
        _bGameDataLoaded = SW_FALSE;
        // data 폴더(활성 게임이 싣는 팩마다)는 여기(에디터 스레드)서 찾아 넘긴다 — 에디터 상태는 워커가 읽지 않는다.
        _gameDataJob.start<&EditorLocalizationCommands::collectGameDataJob>( "EditorGameDataScan", EditorLocalizationCommands::collectGameDataFolders() );
    }

    void DataTableViewModel::replaceGameDataRawText( string_view text )
    {
        _selectedGameDataRawText = text;
        commitGameDataRawEdit();
    }

    void DataTableViewModel::commitGameDataRawEdit()
    {
        _gameDataDocument.replaceText( _selectedGameDataRawText );
        _bGameDataDirty = SW_TRUE;
        _pRecorder->notifyEdited( "Edit Game Data Text" ); // 글 상자를 치는 동안은 상호작용 구간 하나다
    }

    void DataTableViewModel::commitGameDataTableEdit()
    {
        _selectedGameDataRawText = _gameDataDocument.getText();
        _bGameDataDirty          = SW_TRUE;
        _pRecorder->notifyEdited( "Edit Game Data Table" );
    }

    bool DataTableViewModel::applyGameDataText( string_view text )
    {
        _selectedGameDataRawText = text;
        _gameDataDocument.replaceText( _selectedGameDataRawText ); // 깨진 원문도 글 상자로 고치게 둔다
        _bGameDataDirty = _selectedGameDataRawText != _savedGameDataRawText ? SW_TRUE : SW_FALSE;
        ++_gameDataLoadCount;
        return true; // 원문을 그대로 받으므로 지지 않는다
    }
} // namespace sw::editor
