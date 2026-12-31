#include "pch.h"

#include "Editor/Panels/Config/InputMap/Model/InputMapViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Duration.h"

#include "Dev/Tools/World/ReplayRawInputTrack.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"
#include "Editor/Viewport/Model/ViewportInputOverlayState.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputMapSourceList.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    InputMapViewModel::InputMapViewModel()
        : _pInputMap{ make_unique<InputMap>() }
        , _documentPath{}
        , _pReplay{ make_unique<ReplayRawInputTrack>() }
        , _replayPlayback{}
        , _listConflict{}
        , _replayFilePath{ editor::EditorSubsystem::getSubsystem<EditorToolDefaults>()._inputReplayFile } // 처음 가리키는 파일 — 원본은 EditorToolDefaults.json
        , _selectedAction{ "" }
        , _newBindingLayer{}
        , _plot{}
        , _recordedBeginFrameCount{ 0 }
        , _capturingBindIndex{ 0 }
        , _conflictRevision{ 0 }
        , _mapActionGlyph{}
        , _readJob{}
        , _glyphRevision{ 0 }
        , _pendingCaptureModifier{ Key::Unknown }
        , _bCapturingKey{ SW_FALSE }
        , _bCaptureNewBinding{ SW_FALSE }
        , _bPlotPaused{ SW_FALSE }
        , _bConflictsFresh{ SW_FALSE }
        , _reserved{ 0 }
    {
        _plot.initialize( kPlotSampleCount );
    }

    InputMapViewModel::~InputMapViewModel() = default; // 재생 붙임(`_replayPlayback`)이 트랙보다 먼저 풀린다 — 선언 차례

    void InputMapViewModel::stopRecording()
    {
        _pReplay->stopRecording();
    }

    InputMapViewModel::ReplayView InputMapViewModel::gatherReplayView() const
    {
        ReplayView view;
        view._frameCount     = _pReplay->getFrameCount();
        view._totalDuration  = _pReplay->getTotalDuration();
        view._bRecording     = _pReplay->isRecording();
        const uint32 current = getReplayCurrentFrame();
        if ( current < view._frameCount )
        {
            const ReplayRawInputFrame& frame = _pReplay->getFrames()[current];
            view._bHasCurrentFrame           = true;
            view._currentDeltaTime           = frame._deltaTime;
            view._currentEventCount          = static_cast<int32>( frame._listRawEvent.size() );
        }
        return view;
    }

    void InputMapViewModel::update( float32 deltaTime )
    {
        InputSubsystem& input = getInputSubsystem();
        if ( _pInputMap->getInputSubsystem() != &input )
            _pInputMap->setInputSubsystem( &input );
        _pInputMap->update( deltaTime );

        if ( _bPlotPaused == SW_FALSE )
            sampleInput( input );

        // 입력 녹화는 입력 프레임마다 한 번, 그 프레임에 장치에 적용된 이벤트를 기록한다.
        const bool bNewRecordingFrame = _pReplay->isRecording() && input.getBeginFrameCount() != _recordedBeginFrameCount;
        if ( bNewRecordingFrame )
        {
            _recordedBeginFrameCount = input.getBeginFrameCount();
            _pReplay->recordFrame( RealSeconds{ deltaTime }, input.getLastFrameEvents() ); // ImGui 프레임 시간은 실제 경과다
        }
        // 재생(가상 입력으로 붙인 리플레이)이 끝나면 해제한다.
        const bool bReplayFinished = input.findTopVirtualInput() == _pReplay.get() && _pReplay->isFinished( input.getVirtualFrameIndex( *_pReplay ) );
        if ( bReplayFinished )
            _replayPlayback.reset();
    }

    void InputMapViewModel::releaseInput()
    {
        _pReplay->stopRecording();
        cancelKeyCapture();
        _replayPlayback.reset();
    }

    void InputMapViewModel::sampleInput( InputSubsystem& input )
    {
        // 실시간 시계열 샘플링
        float32        leftStickX   = 0.0f;
        float32        leftStickY   = 0.0f;
        float32        leftTrigger  = 0.0f;
        float32        rightTrigger = 0.0f;
        GamepadDevice* pGamepad     = input.getGamepad( 0 );
        if ( pGamepad != nullptr && pGamepad->isConnected() )
        {
            const float2 vectorLeftStick1 = pGamepad->getLeftStick();
            leftStickX                    = vectorLeftStick1._x;
            leftStickY                    = vectorLeftStick1._y;
            leftTrigger                   = pGamepad->getLeftTrigger();
            rightTrigger                  = pGamepad->getRightTrigger();
        }

        const int2 vectorMouseDelta1 = input.getMouseDelta();

        PlotSample sample;
        sample._leftStickX  = leftStickX;
        sample._leftStickY  = leftStickY;
        sample._mouseDeltaX = static_cast<float32>( vectorMouseDelta1._x );
        sample._mouseDeltaY = static_cast<float32>( vectorMouseDelta1._y );
        sample._triggerL    = leftTrigger;
        sample._triggerR    = rightTrigger;
        _plot.push( sample );
    }

    bool InputMapViewModel::isDocumentPath( string_view assetPath )
    {
        return InputMap::kAssetType.findSuffix( assetPath ) != nullptr || InputMapSourceList::isSettingsFile( assetPath );
    }

    string InputMapViewModel::getDefaultDocument()
    {
        return EditorSubsystem::getSubsystem<const EngineDefaultAssets>()._debugKeyInputMap.get(); // 경로의 원본은 *.defaultassets.xml
    }

    bool InputMapViewModel::prepareRead( string_view path, EditorDocumentPreparedRead& outPrepared )
    {
        if ( path.empty() || isSourceListPath( path ) )
            return true;
        const PreparedRead* const pRead = _readJob.prepare<&InputMapViewModel::readInBackground>( "Editor.InputMap.Read", ReadRequest{ string{ path }, EditorPaths::resolveWritePath( path ) } );
        if ( pRead == nullptr )
            return false;
        outPrepared._baseline = pRead->_baseline;
        if ( pRead->_pInputMap != nullptr )
            outPrepared._text = pRead->_text;
        return true;
    }

    optional<InputMapViewModel::PreparedRead> InputMapViewModel::readInBackground( const ReadRequest& request, const StopToken& /*stopToken*/ )
    {
        PreparedRead read{};
        read._path = request._path;
        if ( request._diskPath.has_value() )
            read._baseline.emplace( *request._diskPath ); // 읽기 앞에 잰다(`AssetReadBaseline`)
        unique_ptr<InputMap> inputMap = make_unique<InputMap>();
        if ( inputMap->loadFromAsset( AssetID{ request._path } ) == false )
            return read;
        if ( inputMap->getDef().saveToString( read._text ) == false )
            read._text.clear(); // `captureText` 와 같다
        read._pInputMap = std::move( inputMap );
        return read;
    }

    expected<ReadResult, string> InputMapViewModel::readDocument( string_view path, unique_ptr<InputMap>& outStaged, string& /*outStatus*/ ) const
    {
        const string  pathText{ path };
        const AssetID assetID{ pathText };
        bool          bLoaded = false;
        // 워커가 읽어 둔 것이 있으면(`prepareRead`) 그것이 그 파일이다.
        optional<PreparedRead> prepared = _readJob.take( path );
        if ( prepared.has_value() )
        {
            bLoaded   = prepared->_pInputMap != nullptr;
            outStaged = std::move( prepared->_pInputMap );
        }
        else
        {
            outStaged = make_unique<InputMap>();
            bLoaded   = isSourceListPath( path ) ? InputMapSourceList::validateSettings( assetID ) && InputMapSourceList::loadFromSettings( *outStaged, assetID )
                                                 : outStaged->loadFromAsset( assetID );
        }
        if ( bLoaded == false )
        {
            SW_LOG_ERROR_ID( "InputMapViewModel.CouldNotReloadInputMap", "Could not reload InputMap from %# - keeping the edited bindings", pathText.c_str() );
            return ReadResult::Invalid;
        }
        SW_LOG_INFO_ID( "InputMapViewModel.ReloadedInputMap", "Reloaded InputMap from %#", pathText.c_str() );
        return ReadResult::Read;
    }

    void InputMapViewModel::applyDocument( string_view path, unique_ptr<InputMap>&& staged, ReadResult /*result*/ ) noexcept
    {
        _pInputMap       = std::move( staged ); // 입력 매니저는 다음 `update` 가 붙인다
        _documentPath    = path;
        _bConflictsFresh = SW_FALSE; // 새 맵의 번호는 옛 맵과 우연히 같을 수 있다
        _mapActionGlyph.clear();
        cancelKeyCapture();
        // 새 맵에 없는 액션을 든 채면 오른쪽 칸이 없는 액션의 "바인딩 없음" 을 보여 준다.
        if ( _pInputMap->getDef().hasAction( hashed_string( _selectedAction.c_str() ) ) == false )
            _selectedAction.clear();
    }

    ReadResult InputMapViewModel::openDocument( AssetWriter& writer, string_view path )
    {
        // 묶음의 원본은 문서 패널이 모르는 파일이라 기준을 여기서 뜬다. 읽기 바로 앞이라 읽는 사이에 바뀐 것은 첫 저장이 거절한다.
        vector<AssetID> listAsset;
        if ( isSourceListPath( path ) && InputMapSourceList::collectAssets( AssetID{ string{ path } }, listAsset ) )
        {
            for ( const AssetID& asset : listAsset )
            {
                const optional<DiskPath> filePath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( asset.view() );
                if ( filePath.has_value() )
                    writer.acceptRead( AssetReadBaseline{ *filePath } );
            }
        }
        return loadDocument( path );
    }

    bool InputMapViewModel::saveDocument( AssetWriter& writer )
    {
        // 패널은 에셋의 기본 바인딩(`<InputMap>`)을 편집한다. 읽기(`loadDocument`)와 같은 형식, 같은 위치에 쓴다.
        // 플레이어 리매핑은 UserSettings 의 `keyBinding` 설정이 사용자 파일에 보관한다.
        const bool       bSourceList = isSourceListPath( _documentPath );
        AssetWriteResult saved       = AssetWriteResult::Failed;
        if ( bSourceList )
        {
            saved = saveSources( writer );
        }
        else
        {
            const optional<DiskPath> inputMapFile = _documentPath.empty() ? optional<DiskPath>{} : editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( _documentPath );
            if ( inputMapFile.has_value() )
            {
                saved = writer.save( *inputMapFile, [this]( const AbsolutePath& writable )
                { return _pInputMap->getDef().saveToAsset( writable ); } );
            }
        }
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_WARNING_ID( "InputMapViewModel.FailedSaveInputMap", "Failed to save InputMap to %#", _documentPath );
            return false;
        }
        if ( bSourceList == false ) // 묶음은 쓴 파일마다 알렸다
            SW_LOG_INFO_ID( "InputMapViewModel.SavedInputMap", "Saved InputMap to %#", _documentPath );
        return true;
    }

    bool InputMapViewModel::isSourceListPath( string_view path )
    {
        return InputMapSourceList::isSettingsFile( path );
    }

    AssetWriteResult InputMapViewModel::saveSources( AssetWriter& writer ) const
    {
        // 파일마다 원래 몫을 돌려보낸다. 편집이 건드리지 않은 파일은 쓰지 않는다 — 미니게임이 함께 쓰는 공통 맵의 주석과 차례를 지키고, 말없이 바꾸지 않는다.
        vector<AssetID>  listAsset;
        InputMap         onDisk;
        const InputMap&  inputMap = *_pInputMap;
        const bool       bHasDisk = InputMapSourceList::collectAssets( AssetID{ _documentPath }, listAsset ) && onDisk.loadSources( listAsset ) && onDisk.getDef().getSourceCount() == inputMap.getDef().getSourceCount();
        vector<uint32>   listSourceIndex;
        vector<DiskPath> listFile;
        for ( uint32 sourceIndex = 0; sourceIndex < _pInputMap->getDef().getSourceCount(); ++sourceIndex )
        {
            string editedText;
            string diskText;
            if ( _pInputMap->getDef().writeSourceText( sourceIndex, editedText ) == false )
                return AssetWriteResult::Failed;
            const bool bSameAsDisk = bHasDisk && onDisk.getDef().writeSourceText( sourceIndex, diskText ) && editedText == diskText;
            if ( bSameAsDisk )
                continue;
            const optional<DiskPath> filePath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( _pInputMap->getDef().getSourceAssetPath( sourceIndex ) );
            if ( filePath.has_value() == false )
                return AssetWriteResult::Failed;
            listSourceIndex.push_back( sourceIndex );
            listFile.push_back( *filePath );
        }
        // 쓰기 전에 모두 본다 — 뒤 파일이 거절될 때 앞 파일만 저장된 묶음이 남지 않는다.
        if ( writer.validateSave( listFile ) == false )
            return AssetWriteResult::Refused;
        for ( size_t writeIndex = 0; writeIndex < listFile.size(); ++writeIndex )
        {
            const uint32           sourceIndex = listSourceIndex[writeIndex];
            const AssetWriteResult written     = writer.save( listFile[writeIndex], [this, sourceIndex]( const AbsolutePath& writable )
            { return _pInputMap->getDef().saveSourceToAsset( sourceIndex, writable ); } );
            if ( written != AssetWriteResult::Written )
                return written;
            SW_LOG_INFO_ID( "InputMapViewModel.SavedInputMap", "Saved InputMap to %#", _pInputMap->getDef().getSourceAssetPath( sourceIndex ).c_str() );
        }
        return AssetWriteResult::Written;
    }

    string InputMapViewModel::describeActionSource( const hashed_string& action ) const
    {
        const optional<uint32> sourceIndex = _pInputMap->getDef().findActionSourceIndex( action );
        if ( sourceIndex.has_value() == false || _pInputMap->getDef().getSourceCount() == 0 )
            return {};
        return _pInputMap->getDef().getSourceAssetPath( *sourceIndex );
    }

    bool InputMapViewModel::recordEdit( bool bChanged )
    {
        if ( bChanged == false )
            return false;
        getEditRecorder().notifyEdited( "Edit Input Map" );
        return true;
    }

    void InputMapViewModel::resetAllBindingsToDefault()
    {
        _pInputMap->editDef()->resetAllBindingsToDefault();
        (void)recordEdit( true );
    }

    string InputMapViewModel::captureText() const
    {
        string text;
        if ( isSourceListPath( _documentPath ) == false )
        {
            if ( _pInputMap->getDef().saveToString( text ) == false )
                text.clear();
            return text;
        }
        // 묶음은 파일마다 몫을 이어 쓴다 — 파일마다 "에셋 id \n 바이트 수 \n 글". 저장(`saveSources`)과 같은 글이라 되돌린 뒤 저장도 같은 파일로 간다.
        for ( uint32 sourceIndex = 0; sourceIndex < _pInputMap->getDef().getSourceCount(); ++sourceIndex )
        {
            string sourceText;
            if ( _pInputMap->getDef().writeSourceText( sourceIndex, sourceText ) == false )
            {
                text.clear();
                return text;
            }
            text += _pInputMap->getDef().getSourceAssetPath( sourceIndex );
            text += '\n';
            StringUtil::appendNumber( text, static_cast<uint64>( sourceText.size() ) );
            text += '\n';
            text += sourceText;
        }
        return text;
    }

    bool InputMapViewModel::parseSourceListText( string_view text, vector<InputMapSourceText>& outListSource )
    {
        while ( text.empty() == false )
        {
            const size_t pathEnd  = text.find( '\n' );
            const size_t countEnd = pathEnd == string_view::npos ? string_view::npos : text.find( '\n', pathEnd + 1 );
            uint64       byteCount{ 0 };
            const bool   bCountRead = countEnd != string_view::npos && StringUtil::parseUint64( text.substr( pathEnd + 1, countEnd - pathEnd - 1 ), byteCount );
            if ( bCountRead == false || byteCount > text.size() - countEnd - 1 )
                return false;
            InputMapSourceText& source = outListSource.emplace_back();
            source._assetPath          = text.substr( 0, pathEnd );
            source._text               = text.substr( countEnd + 1, static_cast<size_t>( byteCount ) );
            text.remove_prefix( countEnd + 1 + static_cast<size_t>( byteCount ) );
        }
        return outListSource.empty() == false;
    }

    bool InputMapViewModel::applyText( string_view text )
    {
        const auto load = [this]( string_view loadedText )
        {
            if ( isSourceListPath( _documentPath ) == false )
                return _pInputMap->loadFromDetachedText( loadedText, _documentPath.c_str() );
            vector<InputMapSourceText> listSource;
            return parseSourceListText( loadedText, listSource ) && _pInputMap->loadSourceTexts( listSource );
        };
        // 맵 읽기는 일부만 읽힌 채 질 수 있어 전 글을 잡아 둔다. 실패한 되돌리기는 문서를 그대로 둬야 스택이 위치를 지킨다(`CommandStack::undo`).
        const string before = captureText();
        if ( load( text ) == false )
        {
            // 스스로 만든 글이라 드물다(이유는 읽기가 남겼다). 전 글도 읽지 못하면 일부만 읽힌 맵을 두지 않고 파일에서 다시 읽는다.
            if ( before.empty() || load( before ) == false )
                (void)loadDocument( string{ _documentPath } ); // 다시 읽기가 져도 이 적용은 이미 실패다(아래 false)
            return false;
        }
        cancelKeyCapture();
        if ( _pInputMap->getDef().hasAction( hashed_string( _selectedAction.c_str() ) ) == false )
            _selectedAction.clear();
        return true;
    }

    bool InputMapViewModel::resetActionToDefault( const hashed_string& action )
    {
        return recordEdit( _pInputMap->editDef()->resetActionToDefault( action ) );
    }

    bool InputMapViewModel::setLayerEnabled( const hashed_string& layer, bool bEnabled )
    {
        if ( _pInputMap->getDef().hasLayer( layer ) == false || _pInputMap->isLayerEnabled( layer ) == bEnabled )
            return false;
        _pInputMap->editDef()->setLayerEnabled( layer, bEnabled );
        return recordEdit( true );
    }

    bool InputMapViewModel::canSaveTriggerProperties( BindingType type )
    {
        return type == BindingType::SingleSlot || type == BindingType::Shortcut || type == BindingType::Axis1DComposite || type == BindingType::Chord;
    }

    bool InputMapViewModel::canEditTriggerProperties( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionBinding* pBinding = _pInputMap->getDef().getBinding( action, bindIndex );
        return pBinding != nullptr && canSaveTriggerProperties( pBinding->_type );
    }

    bool InputMapViewModel::setBindingTrigger( const hashed_string& action, uint32 bindIndex, ActionTrigger trigger )
    {
        return canEditTriggerProperties( action, bindIndex ) && recordEdit( _pInputMap->editDef()->setBindingTrigger( action, bindIndex, trigger ) );
    }

    bool InputMapViewModel::setBindingTriggerTime( const hashed_string& action, uint32 bindIndex, Duration time )
    {
        return canEditTriggerProperties( action, bindIndex ) && recordEdit( _pInputMap->editDef()->setBindingTriggerTime( action, bindIndex, time ) );
    }

    bool InputMapViewModel::setBindingNegate( const hashed_string& action, uint32 bindIndex, bool bNegate )
    {
        return canEditTriggerProperties( action, bindIndex ) && recordEdit( _pInputMap->editDef()->setBindingNegate( action, bindIndex, bNegate ) );
    }

    bool InputMapViewModel::setBindingTapCount( const hashed_string& action, uint32 bindIndex, uint8 tapCount )
    {
        return canEditTriggerProperties( action, bindIndex ) && recordEdit( _pInputMap->editDef()->setBindingTapCount( action, bindIndex, tapCount ) );
    }

    bool InputMapViewModel::setBindingName( const hashed_string& action, uint32 bindIndex, string_view name )
    {
        const ActionBinding* pBinding = _pInputMap->getDef().getBinding( action, bindIndex );
        if ( pBinding == nullptr || canSaveTriggerProperties( pBinding->_type ) == false )
            return false;
        const hashed_string newName( StringUtil::trim( name ) );
        if ( newName == pBinding->_name )
            return false;
        // 설정의 키 바인딩이 이름으로 가리킨다. 비우거나 겹치면 가리킬 바인딩이 없어진다(언리얼 Player Mappable Key 의 Name 검사).
        if ( newName.empty() )
        {
            SW_LOG_WARNING_ID( "InputMapViewModel.BindingNameEmpty", "'%#' 의 바인딩 %# 이름을 비울 수 없다 — 설정의 키 바인딩이 이 이름으로 가리킨다", action.c_str(), bindIndex );
            return false;
        }
        if ( _pInputMap->editDef()->setBindingName( action, bindIndex, newName ) == false )
        {
            SW_LOG_WARNING_ID( "InputMapViewModel.BindingNameRepeated", "'%#' 의 다른 바인딩이 이름 '%#' 을 쓴다 — 한 액션 안에서 겹칠 수 없다", action.c_str(), newName.c_str() );
            return false;
        }
        return recordEdit( true );
    }

    bool InputMapViewModel::setBindingLayer( const hashed_string& action, uint32 bindIndex, const hashed_string& layer )
    {
        return recordEdit( _pInputMap->editDef()->setBindingLayer( action, bindIndex, layer ) );
    }

    bool InputMapViewModel::removeBinding( const hashed_string& action, uint32 bindIndex )
    {
        return recordEdit( _pInputMap->editDef()->removeBinding( action, bindIndex ) );
    }

    bool InputMapViewModel::canCreateAction( string_view name ) const
    {
        return name.empty() == false && _pInputMap->getDef().hasAction( hashed_string( name ) ) == false;
    }

    bool InputMapViewModel::createAction( string_view name, InputActionValueType valueType )
    {
        // 있는 이름을 다시 만들면 엔진은 그 액션을 돌려준다. 그대로 두면 아무것도 만들지 않고 "만들었다" 고 입력칸을 비운다.
        if ( canCreateAction( name ) == false )
            return false;
        _pInputMap->editDef()->createAction( hashed_string( name ), valueType );
        _selectedAction = name; // 만들자마자 바인딩을 더할 수 있게 고른다
        return recordEdit( true );
    }

    bool InputMapViewModel::deleteAction( const hashed_string& action )
    {
        if ( _pInputMap->editDef()->removeAction( action ) == false )
            return false;
        if ( _selectedAction == action.view() )
            _selectedAction.clear();
        return recordEdit( true );
    }

    bool InputMapViewModel::canCreateLayer( string_view name ) const
    {
        return name.empty() == false && _pInputMap->getDef().hasLayer( hashed_string( name ) ) == false;
    }

    bool InputMapViewModel::createLayer( string_view name, int32 priority )
    {
        if ( canCreateLayer( name ) == false )
            return false;
        _pInputMap->editDef()->registerLayer( hashed_string( name ), priority );
        return recordEdit( true );
    }

    void InputMapViewModel::collectVisibleActions( const EditorListFilter& filter, vector<hashed_string>& outListVisibleAction )
    {
        // 호출한 쪽이 멤버 버퍼를 다시 쓴다. 키 표기로도 찾는다 — "Space 에 뭐가 묶였나" 를 묻는 일이 많다(Godot 입력 맵의 이벤트 검색).
        outListVisibleAction.clear();
        for ( const hashed_string& action : _pInputMap->getDef().getActionNames() )
        {
            // 검색 중에는 프레임마다 도니 표기는 만들어 둔 글을 쓴다
            if ( filter.isActive() == false || filter.matchesAny( { action.view(), string_view{ getOrCreateActionGlyph( action, getActiveGlyphStyle() ) } } ) )
                outListVisibleAction.push_back( action );
        }
    }

    const utf8* InputMapViewModel::describeActionState( const hashed_string& action ) const
    {
        if ( _pInputMap->wasActionTriggered( action ) )
            return "triggered";
        if ( _pInputMap->isActionDown( action ) )
            return "down";
        return _pInputMap->getActionPhase( action ) != ActionPhase::None ? "ongoing" : "idle";
    }

    string InputMapViewModel::describeBinding( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionBinding* pBinding = _pInputMap->getDef().getBinding( action, bindIndex );
        if ( pBinding == nullptr )
            return string{};
        // 슬롯 하나만 보이면 Ctrl+S 가 S 로 읽혀, 다른 액션의 S 와 부딪히는 것처럼 보인다.
        const InputGlyphStyle style = InputGlyphStyle::KeyboardMouse;
        if ( pBinding->_type == BindingType::Shortcut )
        {
            StringBuilder<constant::buffer::kMax128> labelBuilder;
            labelBuilder.appendFormat( "%# + %#", InputRemapSerializer::formatModifierNames( pBinding->_modifierMask ), InputGlyphResolver::makeSlotGlyph( pBinding->_arrSlot[0], style ) );
            return labelBuilder.toString();
        }
        if ( pBinding->_type == BindingType::Chord )
        {
            StringBuilder<constant::buffer::kMax128> labelBuilder;
            labelBuilder.appendFormat( "%# + %#", InputGlyphResolver::makeSlotGlyph( pBinding->_arrSlot[0], style ), InputGlyphResolver::makeSlotGlyph( pBinding->_arrSlot[1], style ) );
            return labelBuilder.toString();
        }
        if ( pBinding->_type == BindingType::SingleSlot )
            return InputGlyphResolver::makeSlotGlyph( pBinding->_arrSlot[0], style );
        return string{ BindingTypes::toName( pBinding->_type ) };
    }

    void InputMapViewModel::beginKeyCapture( uint32 bindIndex )
    {
        _capturingBindIndex     = bindIndex;
        _pendingCaptureModifier = Key::Unknown;
        _bCaptureNewBinding     = SW_FALSE;
        _bCapturingKey          = SW_TRUE;
    }

    void InputMapViewModel::beginNewBindingCapture()
    {
        const hashed_string action( _selectedAction.c_str() );
        if ( _pInputMap->getDef().hasAction( action ) == false || findNewBindingLayer( action ).empty() )
            return;
        beginKeyCapture( 0 );
        _bCaptureNewBinding = SW_TRUE;
    }

    void InputMapViewModel::cancelKeyCapture()
    {
        _bCapturingKey          = SW_FALSE;
        _bCaptureNewBinding     = SW_FALSE;
        _pendingCaptureModifier = Key::Unknown;
    }

    void InputMapViewModel::advanceKeyCapture( const CaptureFrame& frame )
    {
        if ( _bCapturingKey == SW_FALSE )
            return;
        // Esc 는 그만두기다(언리얼 키 선택기와 같다). Esc 를 묶으려면 버튼 격자에서 고른다.
        if ( frame._chordKey == Key::Escape && frame._modifierMask == ModifierKey::None )
        {
            cancelKeyCapture();
            return;
        }
        if ( frame._chordKey != Key::Unknown )
        {
            (void)finishKeyCapture( frame._chordKey, frame._modifierMask );
            return;
        }
        // 수식 키는 눌린 순간 알 수 없다 — 뒤이어 다른 키가 오면 조합이고, 그냥 떼면 그 키 자신(달리기의 Shift)이다.
        if ( frame._pressedKey != Key::Unknown )
            _pendingCaptureModifier = frame._pressedKey;
        else if ( _pendingCaptureModifier != Key::Unknown && frame._bPendingModifierDown == false )
            (void)finishKeyCapture( _pendingCaptureModifier, ModifierKey::None );
    }

    bool InputMapViewModel::bindCapturedKey( const hashed_string& action, Key key, ModifierKey modifierMask, uint32& outBindIndex )
    {
        const uint32        countBefore = _pInputMap->getDef().getBindingCount( action );
        const hashed_string layer       = findNewBindingLayer( action );
        if ( modifierMask == ModifierKey::None )
            _pInputMap->editDef()->bind( action, key, ActionTrigger::Pressed, layer );
        else
            _pInputMap->editDef()->bindShortcut( action, key, modifierMask, ActionTrigger::Pressed, layer );
        outBindIndex = countBefore;
        return _pInputMap->getDef().getBindingCount( action ) > countBefore; // 키가 없으면 엔진이 묶지 않는다
    }

    bool InputMapViewModel::rebindCapturedKey( const hashed_string& action, uint32 bindIndex, Key key, ModifierKey modifierMask )
    {
        const ActionBinding* pBinding = _pInputMap->getDef().getBinding( action, bindIndex );
        if ( pBinding == nullptr )
            return false;
        const bool bKeyOrShortcut = pBinding->_type == BindingType::SingleSlot || pBinding->_type == BindingType::Shortcut;
        const bool bKeyboardSlot  = pBinding->_arrSlot[0]._deviceType == InputDeviceType::Keyboard;
        if ( bKeyOrShortcut && bKeyboardSlot )
            return _pInputMap->editDef()->rebindKeyShortcut( action, bindIndex, key, modifierMask );
        // 패드 · 마우스 단일 바인딩은 먼저 키보드 슬롯으로 바꾼 뒤 수식 키를 얹는다. Chord 의 방아쇠와 키 하나로 못 바꾸는 종류는 엔진의 규칙(`rebindSlot`)을 따른다.
        if ( _pInputMap->rebindSlot( action, InputKey::fromKey( key ), bindIndex ) == false )
            return false;
        return modifierMask == ModifierKey::None || bKeyOrShortcut == false || _pInputMap->editDef()->rebindKeyShortcut( action, bindIndex, key, modifierMask );
    }

    hashed_string InputMapViewModel::findNewBindingLayer( const hashed_string& action ) const
    {
        const uint32 bindingCount = _pInputMap->getDef().getBindingCount( action );
        if ( bindingCount > 0 )
            return _pInputMap->getDef().findBindingLayer( action, bindingCount - 1 );
        return _pInputMap->getDef().hasLayer( _newBindingLayer ) ? _newBindingLayer : hashed_string{};
    }

    bool InputMapViewModel::recordCapturedBinding( const hashed_string& action, uint32 bindIndex )
    {
        // 겹침 규칙은 충돌 칸과 한 벌이다. 그대로 두는 것은 덮어쓰기를 원할 수 있어서이고, 충돌 칸이 다시 잡기 · 지우기를 준다.
        refreshConflicts();
        if ( Conflict::hasConflict( _listConflict, action, bindIndex ) )
            SW_LOG_WARNING_ID( "InputMapViewModel.BindingConflictsSameLayer", "Binding %# of '%#' now fires together with another action on the same layer - see Conflicts", bindIndex, action.c_str() );
        return recordEdit( true );
    }

    bool InputMapViewModel::finishKeyCapture( Key newKey, ModifierKey modifierMask )
    {
        if ( _bCapturingKey == SW_FALSE )
            return false;
        const bool          bNewBinding = _bCaptureNewBinding == SW_TRUE;
        uint32              bindIndex   = _capturingBindIndex;
        const hashed_string action( _selectedAction.c_str() );
        cancelKeyCapture();
        // 키 하나로 바꿀 수 없는 바인딩(합성 축, 스틱)이면 바뀌지 않는다. 경고는 InputMap 이 남긴다. 이때는 문서를 dirty 로 표시하지 않는다.
        const bool bChanged = bNewBinding ? bindCapturedKey( action, newKey, modifierMask, bindIndex ) : rebindCapturedKey( action, bindIndex, newKey, modifierMask );
        return bChanged && recordCapturedBinding( action, bindIndex );
    }

    bool InputMapViewModel::canCaptureSlot() const
    {
        if ( _bCapturingKey == SW_FALSE )
            return false;
        if ( _bCaptureNewBinding == SW_TRUE )
            return true;
        // Shortcut · Chord 는 키보드 조합이다. 패드 버튼을 넣으면 파일이 이름 붙이지 못한다.
        const ActionBinding* pBinding = _pInputMap->getDef().getBinding( hashed_string( _selectedAction.c_str() ), _capturingBindIndex );
        return pBinding != nullptr && pBinding->_type == BindingType::SingleSlot;
    }

    bool InputMapViewModel::finishSlotCapture( const InputKey& slot )
    {
        if ( canCaptureSlot() == false )
            return false;
        const bool          bNewBinding = _bCaptureNewBinding == SW_TRUE;
        uint32              bindIndex   = _capturingBindIndex;
        const hashed_string action( _selectedAction.c_str() );
        cancelKeyCapture();
        if ( bNewBinding )
        {
            bindIndex = _pInputMap->getDef().getBindingCount( action );
            _pInputMap->editDef()->bind( action, slot, ActionTrigger::Pressed, findNewBindingLayer( action ) );
            // 다시 묶기가 맵 읽기와 같은 검사(가상 커서가 마우스로 바꾸는 버튼)를 한다. 묶지 못할 버튼이면 파일이 다음 읽기에서 거절되므로 지운다.
            if ( _pInputMap->rebindSlot( action, slot, bindIndex ) == false )
            {
                (void)_pInputMap->editDef()->removeBinding( action, bindIndex );
                return false;
            }
        }
        else if ( _pInputMap->rebindSlot( action, slot, bindIndex ) == false )
        {
            return false;
        }
        return recordCapturedBinding( action, bindIndex );
    }

    void InputMapViewModel::pollGamepadCapture()
    {
        GamepadDevice* pGamepad   = getInputSubsystem().getGamepad( 0 );
        const bool     bConnected = pGamepad != nullptr && pGamepad->isConnected();
        if ( canCaptureSlot() == false || bConnected == false )
            return;
        for ( const GamepadButton button : EnumRange<GamepadButton>{} )
        {
            if ( pGamepad->wasButtonPressed( button ) )
            {
                (void)finishSlotCapture( InputKey::fromGamepadButton( button, 0 ) );
                return;
            }
        }
    }

    InputGlyphStyle InputMapViewModel::getActiveGlyphStyle() const
    {
        const InputSubsystem* pInput = _pInputMap->getInputSubsystem();
        return pInput != nullptr ? pInput->getActiveGlyphStyle() : InputGlyphStyle::KeyboardMouse;
    }

    const string& InputMapViewModel::getOrCreateActionGlyph( const hashed_string& action, InputGlyphStyle style )
    {
        const uint32 revision = _pInputMap->getBindingRevision();
        if ( _glyphRevision != revision )
        {
            _mapActionGlyph.clear();
            _glyphRevision = revision;
        }
        string& glyph = _mapActionGlyph[action][static_cast<size_t>( style )];
        if ( glyph.empty() )
            glyph = InputGlyphResolver::findActionGlyph( *_pInputMap, action, style );
        return glyph;
    }

    void InputMapViewModel::refreshConflicts()
    {
        // 충돌 찾기는 바인딩 쌍 전체를 도는 O(B²)다. 바인딩이 안 바뀐 프레임은 지난 결과를 쓴다.
        const uint32 revision = _pInputMap->getBindingRevision();
        if ( _bConflictsFresh == SW_TRUE && _conflictRevision == revision )
            return;
        Conflict::collect( _pInputMap->getDef(), _listConflict );
        _conflictRevision = revision;
        _bConflictsFresh  = SW_TRUE;
    }

    bool InputMapViewModel::tryGetSelectedBindingCount( uint32& outCount ) const
    {
        if ( _selectedAction.empty() )
            return false;
        outCount = _pInputMap->getDef().getBindingCount( hashed_string( _selectedAction.c_str() ) );
        return true;
    }

    bool InputMapViewModel::tryGetSelectedTrigger( uint32& outTrigger ) const
    {
        if ( _selectedAction.empty() || _pInputMap->getDef().getBindingCount( hashed_string( _selectedAction.c_str() ) ) == 0 )
            return false;
        outTrigger = static_cast<uint32>( _pInputMap->getDef().getBindingTrigger( hashed_string( _selectedAction.c_str() ), 0 ) );
        return true;
    }

    bool InputMapViewModel::isReplayPlaying() const
    {
        return _replayPlayback.isActive();
    }

    uint32 InputMapViewModel::getReplayCurrentFrame() const
    {
        return _pReplay->getStartFrameIndex() + getInputSubsystem().getVirtualFrameIndex( *_pReplay );
    }

    void InputMapViewModel::startRecording()
    {
        _pReplay->startRecording( ReplayRawInputTrack::kMaxFrameCount );
        _recordedBeginFrameCount = getInputSubsystem().getBeginFrameCount();
    }

    void InputMapViewModel::playReplay()
    {
        if ( isReplayPlaying() )
            return;
        if ( getReplayCurrentFrame() >= _pReplay->getFrameCount() )
            seekReplay( 0 );
        _replayPlayback = getInputSubsystem().attachVirtualInput( *_pReplay, VirtualInputMode::Exclusive, false );
    }

    void InputMapViewModel::seekReplay( uint32 frame )
    {
        _replayPlayback.reset();
        _pReplay->seekTo( getInputSubsystem(), frame );
    }

    void InputMapViewModel::saveReplay() const
    {
        const optional<DiskPath> diskPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( _replayFilePath.get() );
        AssetWriter              writer{ AssetWriteBaseline::None };
        const AssetWriteResult   written = diskPath.has_value() ? writer.saveAsset( *diskPath, *_pReplay ) : AssetWriteResult::Failed;
        if ( written == AssetWriteResult::Failed ) // 거절은 문이 이미 알렸다
            SW_LOG_ERROR_ID( "InputMapViewModel.CouldNotSaveInput", "Could not save input replay '%#'", _replayFilePath.c_str() );
    }

    void InputMapViewModel::loadReplay()
    {
        _replayPlayback.reset();
        _pReplay->stopRecording(); // 녹화 중이면 읽은 프레임 뒤에 이어 적는다
        const optional<DiskPath> diskPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().findLooseFile( _replayFilePath.get() );
        if ( diskPath.has_value() == false )
            SW_LOG_ERROR_ID( "InputMapViewModel.CouldNotLoadInput", "Could not load input replay '%#': no such file on disk", _replayFilePath.c_str() );
        else if ( _pReplay->loadFromFile( *diskPath ) == false )
            SW_LOG_ERROR_ID( "InputMapViewModel.CouldNotLoadInput2", "Could not load input replay '%#' from '%#'", _replayFilePath.c_str(), diskPath->c_str() );
    }

    InputSubsystem& InputMapViewModel::getInputSubsystem()
    {
        return editor::EditorSubsystem::getSubsystem<InputSubsystem>();
    }

    float32 InputMapViewModel::getEffectiveTriggerTime( const ActionBinding& binding )
    {
        return getInputSubsystem().getTriggerRules().getEffectiveTriggerTime( binding );
    }

    void InputMapViewModel::gatherDeviceState( InputMapDeviceState& outState )
    {
        gatherDeviceStateFrom( getInputSubsystem(), outState );
    }

    void InputMapViewModel::gatherDeviceStateFrom( const InputSubsystem& input, InputMapDeviceState& outState )
    {
        outState._pActiveDeviceName = LocalizedText::findEnum( input.getActiveGlyphStyle() );
        outState._listHeldKey.clear();
        for ( int32 keyIndex = 1; keyIndex < static_cast<int32>( Key::Count ); ++keyIndex )
        {
            const Key key = static_cast<Key>( keyIndex );
            if ( input.isKeyDown( key ) )
                outState._listHeldKey.push_back( key );
        }
        const MouseDevice* pMouse   = input.getMouse();
        outState._mousePosition     = input.getMousePosition();
        outState._mouseDelta        = input.getMouseDelta();
        outState._mouseSmoothDelta  = pMouse != nullptr ? pMouse->getSmoothDelta() : float2{};
        outState._mouseWheel        = input.getMouseWheel();
        outState._bMouseLeftDown    = input.isMouseButtonDown( MouseButton::Left );
        outState._bMouseRightDown   = input.isMouseButtonDown( MouseButton::Right );
        outState._bMouseMiddleDown  = input.isMouseButtonDown( MouseButton::Middle );
        const GamepadDevice* pPad   = input.getGamepad( 0 );
        outState._bGamepadConnected = pPad != nullptr && pPad->isConnected();
        outState._pBatteryName      = outState._bGamepadConnected ? LocalizedText::findEnum( pPad->getBatteryInfo()._level ) : "";
        outState._leftStick         = outState._bGamepadConnected ? pPad->getLeftStick() : float2{};
        outState._rightStick        = outState._bGamepadConnected ? pPad->getRightStick() : float2{};
        outState._leftTrigger       = outState._bGamepadConnected ? pPad->getLeftTrigger() : 0.0f;
        outState._rightTrigger      = outState._bGamepadConnected ? pPad->getRightTrigger() : 0.0f;
        outState._stickDeadzone     = input.getTriggerRules().getSettings()._stickDeadzone;
    }

    void InputMapViewModel::postKey( Key key, bool bDown )
    {
        const RawInputEvent event = bDown ? RawInputEvent::makeKeyDown( key ) : RawInputEvent::makeKeyUp( key );
        if ( getInputSubsystem().postRawEvent( event ) == false )
            SW_LOG_WARNING_ID( "InputMapViewModel.InjectQueueFull", "Input Map: the input queue is full - the injected key %# was dropped", EnumNameCache::getEnumName( key ) );
    }

    void InputMapViewModel::setVirtualStick( float2 stick )
    {
        GamepadDevice* pGamepad = getInputSubsystem().getGamepad( 0 );
        if ( pGamepad == nullptr )
            return;
        pGamepad->setAxis( GamepadDevice::Axis::LeftX, stick._x );
        pGamepad->setAxis( GamepadDevice::Axis::LeftY, stick._y );
    }

    void InputMapViewModel::playGamepadVibration( float32 leftMotor, float32 rightMotor, Duration length )
    {
        GamepadDevice* pGamepad = getInputSubsystem().getGamepad( 0 );
        if ( pGamepad == nullptr )
            return;
        if ( length <= Duration::zero() )
            pGamepad->stopVibration();
        else
            pGamepad->playHaptic( HapticEffectDef::createConstant( leftMotor, rightMotor, length ) );
    }

    void InputMapViewModel::stopGamepadVibration()
    {
        GamepadDevice* pGamepad = getInputSubsystem().getGamepad( 0 );
        if ( pGamepad != nullptr )
            pGamepad->stopVibration();
    }

    ViewportInputOverlayConfig& InputMapViewModel::editViewportOverlay()
    {
        return editor::EditorSubsystem::getSubsystem<ViewportInputOverlaySubsystem>()._config;
    }

    namespace
    {
        struct InputMapViewModelInternal
        {
            /** @brief 키가 비어 있는 슬롯이면 true 입니다. 빈 슬롯 둘은 같은 값이지만 같은 입력이 아니다. */
            static bool isEmptySlot( const InputKey& slot )
            {
                return slot == InputKey::fromKey( Key::Unknown );
            }

            /**
             * @brief 두 바인딩이 같은 입력에 발화하는지입니다. Chord(수식 키 + 방아쇠)와 Shortcut(수식 키 마스크 + 키)은 조합 전체와 발화 규칙이 같아야 한다 —
             *        Ctrl+F7 과 Ctrl+F8 은 수식 키 슬롯이 같아도 겹치지 않는다. 단일 키끼리는 슬롯과 발화 규칙이 같아야 하고, 합성 축은 누르는 동안 값을 읽으므로 슬롯 하나만 같아도 겹친다.
             * @param pOutSlot 겹친 슬롯(조합이면 방아쇠)
             */
            static bool overlaps( const ActionBinding& left, const ActionBinding& right, InputKey* pOutSlot )
            {
                const bool bLeftCombo  = left._type == BindingType::Chord || left._type == BindingType::Shortcut;
                const bool bRightCombo = right._type == BindingType::Chord || right._type == BindingType::Shortcut;
                if ( bLeftCombo || bRightCombo )
                {
                    if ( left._type != right._type || left._trigger != right._trigger )
                        return false;
                    const bool bSame = left._type == BindingType::Chord ? ( left._arrSlot[0] == right._arrSlot[0] && left._arrSlot[1] == right._arrSlot[1] )
                                                                        : ( left._modifierMask == right._modifierMask && left._arrSlot[0] == right._arrSlot[0] );
                    if ( bSame )
                        *pOutSlot = left._type == BindingType::Chord ? left._arrSlot[1] : left._arrSlot[0];
                    return bSame;
                }
                const bool bBothSingleSlot = left._type == BindingType::SingleSlot && right._type == BindingType::SingleSlot;
                if ( bBothSingleSlot && left._trigger != right._trigger )
                    return false;
                const uint32 leftCount  = BindingTypes::getConflictSlotCount( left._type );
                const uint32 rightCount = BindingTypes::getConflictSlotCount( right._type );
                for ( uint32 leftSlot = 0; leftSlot < leftCount; ++leftSlot )
                {
                    for ( uint32 rightSlot = 0; rightSlot < rightCount; ++rightSlot )
                    {
                        if ( left._arrSlot[leftSlot] == right._arrSlot[rightSlot] && isEmptySlot( left._arrSlot[leftSlot] ) == false )
                        {
                            *pOutSlot = left._arrSlot[leftSlot];
                            return true;
                        }
                    }
                }
                return false;
            }
        };
    } // namespace

    void InputMapViewModel::Conflict::collect( const InputMapDef& def, vector<Conflict>& outListConflict )
    {
        outListConflict.clear();
        const vector<hashed_string>& listAction = def.getActionNames();
        for ( size_t indexA = 0; indexA < listAction.size(); ++indexA )
        {
            const hashed_string& actionA = listAction[indexA];
            for ( uint32 bindA = 0; bindA < def.getBindingCount( actionA ); ++bindA )
            {
                const ActionBinding* pBindingA = def.getBinding( actionA, bindA );
                if ( pBindingA == nullptr )
                    continue;
                const hashed_string layerA = def.findBindingLayer( actionA, bindA );
                for ( size_t indexB = indexA + 1; indexB < listAction.size(); ++indexB )
                {
                    const hashed_string& actionB = listAction[indexB];
                    for ( uint32 bindB = 0; bindB < def.getBindingCount( actionB ); ++bindB )
                    {
                        const ActionBinding* pBindingB = def.getBinding( actionB, bindB );
                        InputKey             slot{};
                        const bool           bNoBindingOverlap = pBindingB == nullptr || def.findBindingLayer( actionB, bindB ) != layerA ||
                                                                 InputMapViewModelInternal::overlaps( *pBindingA, *pBindingB, &slot ) == false;
                        if ( bNoBindingOverlap )
                            continue;
                        Conflict conflict;
                        conflict._actionA    = actionA;
                        conflict._actionB    = actionB;
                        conflict._layer      = layerA;
                        conflict._slot       = slot;
                        conflict._bindIndexA = bindA;
                        conflict._bindIndexB = bindB;
                        outListConflict.push_back( conflict );
                    }
                }
            }
        }
    }

    bool InputMapViewModel::Conflict::hasConflict( const vector<Conflict>& listConflict, const hashed_string& action )
    {
        return ContainerUtil::containsIf( listConflict, [&]( const Conflict& conflict )
        { return conflict._actionA == action || conflict._actionB == action; } );
    }

    bool InputMapViewModel::Conflict::hasConflict( const vector<Conflict>& listConflict, const hashed_string& action, uint32 bindIndex )
    {
        return ContainerUtil::containsIf( listConflict, [&]( const Conflict& conflict )
        { return ( conflict._actionA == action && conflict._bindIndexA == bindIndex ) || ( conflict._actionB == action && conflict._bindIndexB == bindIndex ); } );
    }

    void InputMapViewModel::Conflict::collectForAction( const vector<Conflict>& listConflict, const hashed_string& action, vector<InputMapConflictView>& outListView )
    {
        outListView.clear();
        for ( const Conflict& conflict : listConflict )
        {
            const bool bIsA = conflict._actionA == action;
            if ( bIsA == false && conflict._actionB != action )
                continue;
            InputMapConflictView view;
            view._otherAction    = bIsA ? conflict._actionB : conflict._actionA;
            view._layer          = conflict._layer;
            view._slot           = conflict._slot;
            view._bindIndex      = bIsA ? conflict._bindIndexA : conflict._bindIndexB;
            view._otherBindIndex = bIsA ? conflict._bindIndexB : conflict._bindIndexA;
            outListView.push_back( view );
        }
    }
} // namespace sw::editor
