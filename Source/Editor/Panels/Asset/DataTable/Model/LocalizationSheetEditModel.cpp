#include "pch.h"

#include "Editor/Panels/Asset/DataTable/Model/LocalizationSheetEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Asset/EditorLocalizationCommands.h"
#include "Editor/Base/Job/EditorExternalToolJob.h"
#include "Editor/Base/Localization/LocalizationTools.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/UndoRecorder.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

namespace sw::editor
{
    LocalizationSheetEditModel::LocalizationSheetEditModel( CommandStack& stack, Delegate<EditInteraction()> readInteraction )
        : _pHistory{ make_unique<UndoRecorder>( stack ) }
        , _pToolJob{ make_unique<EditorExternalToolJob>() }
        , _pendingRecord{}
        , _pendingRecordLabel{}
        , _readInteraction{ std::move( readInteraction ) }
        , _toolStatus{}
        , _sheet{}
        , _listProject{}
        , _sheetJob{}
        , _selectedProjectIndex{}
        , _requestedProjectIndex{ 0 }
        , _sheetRevision{ 1 }
        , _runningTool{ LocalizationTool::CheckText }
        , _bLoaded{ SW_FALSE }
        , _bDirty{ SW_FALSE }
    {
        SW_ASSERT( _readInteraction.isBound() );
        _selectedProjectIndex.select( 0 ); // 프로젝트 목록이 오기 전에도 첫 항목이다
    }

    LocalizationSheetEditModel::~LocalizationSheetEditModel() = default;

    void LocalizationSheetEditModel::beginRecordEdit( const LocalizationRecord& record )
    {
        // 칸 A 를 고치다 바로 칸 B 를 누르면 같은 프레임에 B 가 활성이라 `flushRecordEdit` 가 A 를 올리지 못한다. 새 칸을 쥐기 전에 A 를 올린다.
        commitPendingRecordEdit();
        _pendingRecord = record;
        _pendingRecordLabel.clear();
    }

    void LocalizationSheetEditModel::flushRecordEdit()
    {
        if ( _pendingRecord.has_value() == false || _readInteraction() == EditInteraction::Continuous )
            return;
        commitPendingRecordEdit();
    }

    void LocalizationSheetEditModel::commitPendingRecordEdit()
    {
        if ( _pendingRecord.has_value() == false )
            return;
        const optional<size_t> recordIndex = findRecordIndex( _pendingRecord->_key );
        if ( _pendingRecordLabel.empty() == false && recordIndex.has_value() )
            pushRecordStep( _pendingRecordLabel, _pendingRecord, _sheet._listRecord[*recordIndex], *recordIndex );
        _pendingRecord = nullopt;
        _pendingRecordLabel.clear();
    }

    optional<size_t> LocalizationSheetEditModel::findRecordIndex( string_view key ) const
    {
        for ( size_t index = 0; index < _sheet._listRecord.size(); ++index )
        {
            if ( string_view{ _sheet._listRecord[index]._key } == key )
                return index;
        }
        return nullopt;
    }

    void LocalizationSheetEditModel::pushRecordStep( string_view label, const optional<LocalizationRecord>& before, const optional<LocalizationRecord>& after, size_t recordIndex )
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
        _pHistory->push( label, SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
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

    void LocalizationSheetEditModel::applyRecord( const string& key, const shared_ptr<const LocalizationRecord>& pRecord, size_t recordIndex )
    {
        vector<LocalizationRecord>& listRecord = _sheet._listRecord;
        const optional<size_t>      existing   = findRecordIndex( key );
        _bDirty                                = SW_TRUE;
        markSheetChanged();
        if ( pRecord == nullptr )
        {
            if ( existing.has_value() == false )
                return;
            _sheet._listRemovedKey.push_back( key );
            VectorUtil::removeAt( listRecord, *existing );
            return;
        }
        (void)VectorUtil::removeIf( _sheet._listRemovedKey, [&key]( const string& removed )
        { return removed == key; } );
        LocalizationRecord restored = *pRecord;
        restored._bModified         = true; // 되돌린 값도 저장이 써야 한다 — 편집한 값이 이미 저장됐을 수 있다
        if ( existing.has_value() )
            listRecord[*existing] = std::move( restored );
        else
            listRecord.insert( listRecord.begin() + static_cast<ptrdiff_t>( MathUtil::min( recordIndex, listRecord.size() ) ), std::move( restored ) );
    }

    void LocalizationSheetEditModel::clearHistory()
    {
        _pendingRecord = nullopt;
        _pendingRecordLabel.clear();
        _pHistory->clear();
    }

    void LocalizationSheetEditModel::collectCultureProgress( vector<LocalizationCultureProgress>& outListProgress ) const
    {
        const size_t cultureCount = _sheet._listCulture.size();
        outListProgress.assign( cultureCount, LocalizationCultureProgress{} );
        for ( const LocalizationRecord& record : _sheet._listRecord )
        {
            for ( size_t cultureIndex = 0; cultureIndex < cultureCount; ++cultureIndex )
            {
                ++outListProgress[cultureIndex]._arrStateCount[record._listState[cultureIndex]];
            }
        }
    }

    bool LocalizationSheetEditModel::isToolRunning() const
    {
        return _pToolJob->isPending();
    }

    bool LocalizationSheetEditModel::canStartTool() const
    {
        return isToolRunning() == false && _bDirty == SW_FALSE && _bLoaded == SW_TRUE && _sheet._projectPath.empty() == false;
    }

    bool LocalizationSheetEditModel::startTool( LocalizationTool tool, size_t cultureIndex )
    {
        if ( canStartTool() == false )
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
                if ( cultureIndex >= _sheet._listCulture.size() )
                    return false;
                // 내보내기가 쓰는 자리다
                StringBuilder<constant::buffer::kMax1024> argument;
                argument.appendFormat( "--import-po=%#", LocalizationTools::makePortableObjectPath( _sheet._projectPath, _sheet._listCulture[cultureIndex] ).str() );
                listArgument.push_back( argument.toString() );
                break;
            }
        }
        StringBuilder<constant::buffer::kMax1024> project;
        project.appendFormat( "-loc-project=%#", _sheet._projectPath.str() );
        listArgument.push_back( project.toString() );
        Process::Command command = Process::Command::forEngineChild( editor::EditorSubsystem::getSubsystem<CommandLine>(), FileUtil::getExecutablePath(), std::move( listArgument ) );
        if ( _pToolJob->request( std::move( command ), ProcessRoots::get()._project.str() ) == false )
            return false;
        _runningTool = tool;
        _toolStatus  = "Running...";
        return true;
    }

    void LocalizationSheetEditModel::collectToolResult()
    {
        EditorExternalToolResult result{};
        if ( _pToolJob->take( result ) != AsyncLoadState::Ready )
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
        _toolStatus = status.toString();
        if ( bSucceeded )
            SW_LOG_INFO_ID( "DataTablePanel.LocalizationToolDone", "Localization tool finished: %#", _toolStatus );
        else
            SW_LOG_WARNING_ID( "DataTablePanel.LocalizationToolFailed", "Localization tool failed: %#", _toolStatus );
        switch ( computeReloadResult( _runningTool, _bDirty != SW_FALSE ) )
        {
            case LocalizationReloadResult::Keep:
            {
                break;
            }
            case LocalizationReloadResult::Reload:
            {
                reload();
                break;
            }
            case LocalizationReloadResult::Conflict:
            {
                // 그대로 두면 다음 저장이 도구 결과를 덮고, 다시 읽으면 편집을 잃는다 — 고르는 것은 사용자다(언리얼 · 유니티의 "디스크에서 바뀜" 알림과 같다).
                SW_LOG_WARNING_ID( "DataTablePanel.LocalizationToolConflict", "Localization tool rewrote the tables while the table had unsaved edits - Revert loads the tool's result, Save overwrites it" );
                _toolStatus = "Conflict - the tool rewrote the tables; Revert to load them or Save to overwrite them";
                break;
            }
        }
    }

    LocalizationSheetEditModel::LocalizationReloadResult LocalizationSheetEditModel::computeReloadResult( LocalizationTool tool, bool bDirty )
    {
        const bool bWritesTables = tool == LocalizationTool::GatherText || tool == LocalizationTool::ImportPo;
        if ( bWritesTables == false )
            return LocalizationReloadResult::Keep;
        return bDirty ? LocalizationReloadResult::Conflict : LocalizationReloadResult::Reload;
    }

    void LocalizationSheetEditModel::pollBackgroundJobs( AssetWriter& writer )
    {
        collectToolResult();
        LocalizationSheet    loadedSheet;
        const AsyncLoadState localizationPoll = _sheetJob.take( loadedSheet );
        if ( localizationPoll == AsyncLoadState::Ready )
        {
            (void)acceptLoadedSheet( _requestedProjectIndex, std::move( loadedSheet ) ); // 버렸으면 아직 읽지 않은 상태라 다음 그리기가 고른 프로젝트를 다시 읽는다
        }
        else if ( _bLoaded == false && localizationPoll == AsyncLoadState::Idle )
        {
            vector<string> listProject;
            LocalizationTools::collectProjectPaths( listProject ); // 현지화 도구와 같은 목록(엔진 · 에디터 UI · 활성 게임)
            setProjects( std::move( listProject ) );
            if ( _listProject.empty() )
            {
                _bLoaded = SW_TRUE; // 프로젝트가 없다 — 빈 안내를 보인다
            }
            else
            {
                _requestedProjectIndex    = _selectedProjectIndex.get();
                const string& projectPath = _listProject[static_cast<size_t>( _selectedProjectIndex.get() )];
                EditorLocalizationCommands::captureLocalizationBaseline( writer, projectPath ); // 워커가 읽기 바로 앞이다
                _sheetJob.start<&EditorLocalizationCommands::loadLocalizationJob>( "EditorLocalizationLoad", projectPath );
            }
        }
    }

    void LocalizationSheetEditModel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        if ( _bDirty )
            EditorLocalizationCommands::collectLocalizationFiles( _sheet, outListPath );
    }

    void LocalizationSheetEditModel::revert( AssetWriter& writer )
    {
        if ( _bDirty == false )
            return;
        clearHistory();
        EditorLocalizationCommands::captureLocalizationBaseline( writer, _sheet._projectPath.str() );
        // 읽지 못한 테이블은 비어 보이고, 저장은 그 파일을 덮지 않는다(`save`).
        if ( EditorLocalizationCommands::loadLocalizationProject( _sheet._projectPath.str(), _sheet ) == false )
            SW_LOG_WARNING_ID( "DataTablePanel.SomeLocalizationFilesCould", "Some localization files could not be read - see the warnings above" );
        _bLoaded = SW_TRUE;
        _bDirty  = SW_FALSE;
        markSheetChanged();
    }

    void LocalizationSheetEditModel::setProjects( vector<string> listProject )
    {
        _listProject = std::move( listProject );
        if ( _selectedProjectIndex.isActiveInRange( _listProject.size() ) == false )
            _selectedProjectIndex.select( 0 );
    }

    void LocalizationSheetEditModel::selectProject( size_t projectIndex )
    {
        if ( projectIndex >= _listProject.size() || _bDirty )
            return;
        _selectedProjectIndex.select( static_cast<int32>( projectIndex ) );
        reload();
    }

    bool LocalizationSheetEditModel::acceptLoadedSheet( int32 requestedProjectIndex, LocalizationSheet&& sheet )
    {
        if ( _bDirty || requestedProjectIndex != _selectedProjectIndex.get() )
            return false;
        _sheet   = std::move( sheet );
        _bLoaded = SW_TRUE;
        markSheetChanged();
        return true;
    }

    void LocalizationSheetEditModel::markSourceEdited( LocalizationRecord& record )
    {
        // 검토 표시는 원문과 상관없이 남는다(`TranslationTable::computeState` 가 검토를 먼저 본다).
        for ( TranslationState& state : record._listState )
        {
            if ( state == TranslationState::Current )
                state = TranslationState::Stale;
        }
        record._bModified   = true;
        _bDirty             = SW_TRUE;
        _pendingRecordLabel = "Edit Source Text";
        markSheetChanged();
    }

    void LocalizationSheetEditModel::markTranslationEdited( LocalizationRecord& record, size_t cultureIndex )
    {
        record._listState[cultureIndex] = record._listTranslation[cultureIndex].empty() ? TranslationState::Missing : TranslationState::Current;
        record._bModified               = true;
        _bDirty                         = SW_TRUE;
        _pendingRecordLabel             = "Edit Translation";
        markSheetChanged();
    }

    void LocalizationSheetEditModel::confirmTranslation( LocalizationRecord& record, size_t cultureIndex )
    {
        const TranslationState state = record._listState[cultureIndex];
        if ( LocalizationTools::needsConfirmation( state ) == false )
            return;
        const LocalizationRecord before = record;
        record._listState[cultureIndex] = TranslationState::Current;
        record._bModified               = true;
        _bDirty                         = SW_TRUE;
        markSheetChanged();
        pushRecordStep( "Confirm Translation", before, record, findRecordIndex( record._key ).value_or( 0 ) );
    }

    bool LocalizationSheetEditModel::addKey( string_view key )
    {
        const bool bCanAdd = key.empty() == false && _sheet._listTablePath.empty() == false && isToolRunning() == false;
        if ( bCanAdd == false || findRecordIndex( key ).has_value() )
            return false;
        LocalizationRecord newRecord{};
        newRecord._key       = key;
        newRecord._bModified = true;
        newRecord._listTranslation.resize( _sheet._listCulture.size() );
        newRecord._listState.resize( _sheet._listCulture.size(), TranslationState::Missing );
        _sheet._listRecord.push_back( std::move( newRecord ) );
        _bDirty = SW_TRUE;
        markSheetChanged();
        pushRecordStep( "Add Key", nullopt, _sheet._listRecord.back(), _sheet._listRecord.size() - 1 );
        return true;
    }

    void LocalizationSheetEditModel::deleteRecord( size_t recordIndex )
    {
        if ( recordIndex >= _sheet._listRecord.size() || isToolRunning() )
            return;
        pushRecordStep( "Delete Key", _sheet._listRecord[recordIndex], nullopt, recordIndex );
        _sheet._listRemovedKey.push_back( _sheet._listRecord[recordIndex]._key );
        VectorUtil::removeAt( _sheet._listRecord, recordIndex );
        _bDirty = SW_TRUE;
        markSheetChanged();
    }

    void LocalizationSheetEditModel::collectVisibleRecords( const EditorListFilter& filter, vector<size_t>& outListVisibleIndex, LocalizationRowFilter rowFilter ) const
    {
        // 호출한 쪽이 멤버 버퍼를 다시 쓴다 — 지역 `vector` 면 프레임마다 할당하고 해제한다.
        outListVisibleIndex.clear();
        outListVisibleIndex.reserve( _sheet._listRecord.size() );
        for ( size_t recordIndex = 0; recordIndex < _sheet._listRecord.size(); ++recordIndex )
        {
            const LocalizationRecord& record = _sheet._listRecord[recordIndex];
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

    void LocalizationSheetEditModel::reload()
    {
        clearHistory();                 // 단계가 가리키던 표가 사라진다
        _sheet   = LocalizationSheet{}; // 읽는 동안 앞 표에 키를 더하면 dirty 가 되어 읽은 결과를 영영 받지 못한다
        _bDirty  = SW_FALSE;
        _bLoaded = SW_FALSE;
        markSheetChanged();
    }

    void LocalizationSheetEditModel::save( AssetWriter& writer )
    {
        // 고친 것이 없으면 쓰지 않는다 — 읽는 중의 빈 표나 그대로인 표로 파일을 다시 쓰고 실행 중인 게임을 다시 읽게 할 까닭이 없다.
        if ( _bDirty == false )
            return;
        if ( isToolRunning() )
        {
            SW_LOG_WARNING_ID( "DataTablePanel.SaveWhileToolRunning", "Localization tables not saved: a localization tool is writing them - save again when it finishes" );
            return;
        }
        // 하나라도 쓰지 못했으면 dirty 를 지우지 않는다 — 저장 확인이 다시 묻는다.
        if ( EditorLocalizationCommands::saveLocalizationProject( writer, _sheet ) == false )
            return;
        _bDirty = SW_FALSE;
        markSheetChanged(); // 저장이 레코드의 수정 표시를 걷는다
    }
} // namespace sw::editor
