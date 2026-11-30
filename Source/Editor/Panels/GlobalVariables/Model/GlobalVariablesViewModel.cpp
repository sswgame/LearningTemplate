#include "pch.h"

#include "Editor/Panels/GlobalVariables/Model/GlobalVariablesViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/Diagnostics/EditorGlobalVariableCommands.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/EditorStateTextHistory.h"

#include "Engine/Reflection/EnumInfo.h"
#include "Engine/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct GlobalVariablesViewModelInternal
        {
            /// @brief 프리셋 파일의 접미사입니다.
            static constexpr string_view kPresetSuffix = ".gvpreset.xml";
            /// @brief 프리셋 이름에 쓸 수 없는 경로 글자입니다(폴더 구분자와 Windows 드라이브 · 스트림 구분자).
            static constexpr string_view kPresetNamePathChars = "/\\:";

            static bool compareVariableInfo( const GlobalVariableInfo* pLeft, const GlobalVariableInfo* pRight )
            {
                if ( pLeft->_moduleName != pRight->_moduleName )
                    return pLeft->_moduleName < pRight->_moduleName;
                return pLeft->_name < pRight->_name;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    GlobalVariablesViewModel::GlobalVariablesViewModel( CommandStack& stack )
        : _pHistory{ make_unique<EditorStateTextHistory>( stack ) }
        , _editName{}
        , _uniquePinnedVar{}
        , _pendingPinToggle{}
        , _presetJob{}
        , _listPresetFile{}
        , _listFilteredVariable{}
        , _listFilterText{}
        , _listGeneration{ 0 }
        , _totalVariableCount{ 0 }
        , _listRebuildCount{ 0 }
        , _bPresetListDirty{ SW_TRUE }
        , _bUndoMoved{ SW_FALSE }
    {
    }

    GlobalVariablesViewModel::~GlobalVariablesViewModel() = default;

    const vector<GlobalVariableInfo*>& GlobalVariablesViewModel::refreshVariableList( const GlobalVariableManager& gvm, string_view filterText )
    {
        if ( _pendingPinToggle.empty() == false )
        {
            if ( isPinned( _pendingPinToggle ) )
                _uniquePinnedVar.erase( _pendingPinToggle );
            else
                _uniquePinnedVar.insert( _pendingPinToggle );
            _pendingPinToggle.clear();
        }

        const bool bListStale = _listGeneration != gvm.getRegistrationGeneration() || string_view{ _listFilterText } != filterText;
        if ( bListStale == false )
            return _listFilteredVariable;

        // 세대를 먼저 읽는다 — 채우는 사이에 등록이 바뀌면 다음 프레임에 다시 짓는다.
        _listGeneration = gvm.getRegistrationGeneration();
        _listFilterText = filterText;
        ++_listRebuildCount;

        const EditorListFilter       filter{ _listFilterText.c_str() };
        vector<GlobalVariableInfo*>& listAll = _listFilteredVariable;
        gvm.collectVariables( listAll );
        _totalVariableCount = 0;
        // 테스트용(`SW_TEST_GLOBAL_VARIABLE`)은 벤치와 자동화 스위치이므로 여기 두지 않는다. 실행 인자로만 준다. 개수에서도 뺀다.
        (void)VectorUtil::removeIf( listAll, [this, &filter]( const GlobalVariableInfo* pInfo ) // 지운 수는 쓰지 않는다 — 남은 목록이 결과다
        {
            if ( pInfo->_bTestOnly )
                return true;
            ++_totalVariableCount;
            return filter.matchesAny( { pInfo->_name, pInfo->_description, pInfo->_moduleName } ) == false;
        } );

        // 포인터를 담은 컨테이너를 정렬하지만 비교는 포인터 값이 아니라 (모듈, 이름) 으로 한다.
        // 전역 변수 이름은 GlobalVariableManager 의 키이므로 유일하고, 순서가 매번 같다.
        // NOLINTNEXTLINE(bugprone-nondeterministic-pointer-iteration-order)
        VectorUtil::sort( listAll, GlobalVariablesViewModelInternal::compareVariableInfo );
        return _listFilteredVariable;
    }

    bool GlobalVariablesViewModel::savePreset( string_view presetName )
    {
        if ( presetName.empty() )
            return false;
        // 이름은 프리셋 폴더 안의 파일 이름이다 — 경로 글자를 받으면 "../x" 가 폴더 밖에 쓴다.
        if ( presetName.find_first_of( GlobalVariablesViewModelInternal::kPresetNamePathChars ) != string_view::npos )
        {
            SW_LOG_WARNING_ID( "GlobalVariablesPanel.PresetNameHasPathCharacter", "Preset name '%#' must not contain a path character", string( presetName ).c_str() );
            return false;
        }
        const string                            name{ presetName };
        fixed_string<constant::buffer::kMax256> fileName;
        formatstring( fileName.data(), fileName.capacity(), "%#%#", name, GlobalVariablesViewModelInternal::kPresetSuffix );
        const AbsolutePath presetPath = EditorGlobalVariableCommands::getPresetFolderPath().join( fileName );
        // 이름 붙인 프리셋 저장은 세션 문서의 저장이 아니다. 세션의 dirty 는 건드리지 않는다.
        AssetWriter            writer; // 이름 붙인 프리셋은 연 문서가 아니다 — 읽기 전용만 본다
        const AssetWriteResult saved = EditorGlobalVariableCommands::savePreset( writer, presetPath, name.c_str() );
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "GlobalVariablesPanel.CouldNotSavePreset", "Could not save preset '%#'", presetPath.c_str() );
            return false;
        }
        markPresetListStale();
        return true;
    }

    bool GlobalVariablesViewModel::loadPreset( const DiskPath& presetFile )
    {
        // 읽은 프리셋이 현재 값이 된다. 저장된 세션과 다르므로 dirty 다(패널이 둔다). 읽지 못하면 값이 그대로다.
        selectEdit( EditorGlobalVariableCommands::collectPresetVariables( presetFile ) );
        if ( EditorGlobalVariableCommands::loadPreset( presetFile ) == false )
        {
            SW_LOG_ERROR_ID( "GlobalVariablesPanel.CouldNotLoadPreset", "Could not load preset '%#'", presetFile.c_str() );
            return false;
        }
        _pHistory->notifyEdited( "Load Preset", EditInteraction::Commit );
        return true;
    }

    bool GlobalVariablesViewModel::pollPresetFiles()
    {
        return pollPresetFilesIn( EditorGlobalVariableCommands::getPresetFolderPath() );
    }

    bool GlobalVariablesViewModel::pollPresetFilesIn( const DiskPath& presetFolder )
    {
        vector<DiskPath>    listNewPresetFile;
        const EditorJobPoll presetPoll = _presetJob.take( listNewPresetFile );
        if ( presetPoll == EditorJobPoll::Ready )
            _listPresetFile = std::move( listNewPresetFile );

        bool bPresetScanning = presetPoll == EditorJobPoll::Running;
        if ( _bPresetListDirty && presetPoll != EditorJobPoll::Running )
        {
            // 깃발은 훑기를 거는 때 내린다 — 결과를 받을 때 내리면 훑는 사이에 저장한 프리셋이 목록에서 빠진 채 남는다.
            _bPresetListDirty = SW_FALSE;
            _presetJob.request( presetFolder, GlobalVariablesViewModelInternal::kPresetSuffix, ScanDepth::TopOnly );
            bPresetScanning = true;
        }
        return bPresetScanning;
    }

    string GlobalVariablesViewModel::makePresetDisplayName( string_view presetFile )
    {
        string displayName = PathText::getFileNamePart( presetFile );
        if ( StringUtil::endsWith( displayName, GlobalVariablesViewModelInternal::kPresetSuffix, TextCase::IgnoreCase ) )
            displayName = displayName.substr( 0, displayName.size() - GlobalVariablesViewModelInternal::kPresetSuffix.size() );
        return displayName;
    }

    GlobalVariableManager& GlobalVariablesViewModel::getVariableManager()
    {
        return editor::getSubsystem<GlobalVariableManager>();
    }

    void GlobalVariablesViewModel::resetAllToDefault()
    {
        vector<GlobalVariableInfo*> listVariable;
        getVariableManager().collectVariables( listVariable );
        // 테스트용(실행 스위치)은 이 창에 없다 — 보이지 않는 값을 바꾸지 않는다.
        (void)VectorUtil::removeIf( listVariable, []( const GlobalVariableInfo* pInfo )
        { return pInfo->_pData == nullptr || pInfo->_bTestOnly || pInfo->isAtDefault(); } );
        vector<string> listName;
        for ( const GlobalVariableInfo* pInfo : listVariable )
        {
            listName.push_back( pInfo->_name );
        }
        selectEdit( listName );
        for ( GlobalVariableInfo* pInfo : listVariable )
        {
            pInfo->resetToDefault();
        }
        _pHistory->notifyEdited( "Reset All Variables", EditInteraction::Commit );
    }

    void GlobalVariablesViewModel::revertToDefault()
    {
        _editName.clear();
        resetAllToDefault();
        _pHistory->clear();
    }

    void GlobalVariablesViewModel::beginEdit( const string& name )
    {
        if ( _editName == name )
            return; // 끄는 동안 이어지는 같은 편집이다 — 처음 값이 되돌릴 값이다
        selectEdit( { name } );
        _editName = name;
    }

    void GlobalVariablesViewModel::recordEdited( EditInteraction interaction )
    {
        fixed_string<constant::buffer::kMax256> label;
        formatstring( label.data(), label.capacity(), "Edit %#", _editName );
        _pHistory->notifyEdited( label.c_str(), interaction );
        if ( interaction == EditInteraction::Commit )
            _editName.clear();
    }

    void GlobalVariablesViewModel::flushEdit( EditInteraction interaction )
    {
        if ( interaction == EditInteraction::Continuous )
            return;
        _pHistory->flush( EditInteraction::Commit );
        _editName.clear(); // 다음 편집은 그때의 값부터다 — 그 사이 콘솔이 고쳤을 수 있다
    }

    CommandStack& GlobalVariablesViewModel::getCommandStack()
    {
        return _pHistory->getStack();
    }

    bool GlobalVariablesViewModel::takeUndoMoved()
    {
        const bool bMoved = _bUndoMoved == SW_TRUE;
        _bUndoMoved       = SW_FALSE;
        return bMoved;
    }

    void GlobalVariablesViewModel::selectEdit( const vector<string>& listName )
    {
        EditorStateTextSource source;
        source._capture = SW_DELEGATE_LAMBDA( Delegate<string()>, [listName]()
        { return EditorGlobalVariableCommands::captureValues( listName ); } );
        source._restore = SW_DELEGATE_LAMBDA( Delegate<void( string_view )>, [this]( string_view text )
        {
            EditorGlobalVariableCommands::restoreValues( text );
            _editName.clear();
            _bUndoMoved = SW_TRUE;
        } );
        _pHistory->selectSource( source );
        _editName.clear();
    }

    GlobalVariableInfo* GlobalVariablesViewModel::findVariable( string_view name )
    {
        return getVariableManager().findVariable( name );
    }

    const vector<GlobalVariableInfo*>& GlobalVariablesViewModel::refreshVariableList( string_view filterText )
    {
        return refreshVariableList( getVariableManager(), filterText );
    }

    bool GlobalVariablesViewModel::saveSessionPreset( AssetWriter& writer )
    {
        return EditorGlobalVariableCommands::saveSessionPreset( writer ) == AssetWriteResult::Written; // 문서 패널 저장 길이라 거절은 패널이 먼저 본다
    }

    void GlobalVariablesViewModel::collectFilesToSave( vector<DiskPath>& outListPath )
    {
        outListPath.push_back( EditorGlobalVariableCommands::getSessionPresetPath() );
    }

    bool GlobalVariablesViewModel::isSessionFile( const DiskPath& absolutePath )
    {
        return PathText::isSameDiskPath( EditorGlobalVariableCommands::getSessionPresetPath().str(), absolutePath.str() );
    }

    string GlobalVariablesViewModel::makeSessionText()
    {
        return EditorGlobalVariableCommands::makeSessionPresetText();
    }

    bool GlobalVariablesViewModel::applySessionText( string_view text )
    {
        if ( EditorGlobalVariableCommands::applyPresetText( text ) == false )
            return false;
        _editName.clear();
        _pHistory->clear();
        return true;
    }

    const EnumInfo* GlobalVariablesViewModel::findEnumInfo( const string& enumType )
    {
        return enumType.empty() == false ? editor::getSubsystem<TypeRegistry>().findEnum( hashed_string( enumType.c_str() ) ) : nullptr;
    }

    const utf8* GlobalVariablesViewModel::findEnumName( const string& enumType, int32 value )
    {
        return editor::getSubsystem<TypeRegistry>().enumToString( hashed_string( enumType.c_str() ), value );
    }
} // namespace sw::editor
