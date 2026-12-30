#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/Color.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Panels/Asset/Audio/Model/AudioEventEditModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"

#include "Engine/Audio/Asset/AudioEventLibrary.h"
#include "Engine/Audio/AudioPublishedState.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>

namespace sw
{
    struct PropertyInfo;
} // namespace sw

namespace sw::editor
{
    namespace
    {
        constexpr float32 kFieldColumnWidth = 140.0f; ///< 논리 px
        constexpr float32 kEventListColumns = 29.0f;  ///< 글자 칸 수
    } // namespace

    /**
     * @class AudioEventBrowserPanel
     * @brief 언리얼 Sound Cue 에디터의 속성 보기 · 오디오 디버거, FMOD Studio 이벤트 속성 · 프로파일러에 해당합니다.
     * @details 이벤트 속성은 기본이 읽기 보기다. "고치기" 를 누르면 그 이벤트가 있는 라이브러리 파일을 사본(`AudioEventEditModel`)으로 다시 읽어 속성 그리드로 고치고
     *          (이벤트 복제 · 지우기, 라이브러리의 파라미터 · 감쇠 프리셋 포함 — FMOD Studio 의 이벤트 · 파라미터 편집에 해당),
     *          "저장" 은 검사를 통과할 때만 파일에 쓴다(`AudioEventEditModel::saveDocument`). 엔진에 올라간 라이브러리는 저장한 파일을 에셋 핫 리로드
     *          (`AudioSubsystem` 의 라이브러리 다시 읽기)가 바꾼다 — 창은 엔진 사본을 직접 고치지 않는다(오디오 스레드가 설명자를 참조한다).
     *          재생 중 인스턴스와 보이스 수는 오디오 스레드가 블록마다 게시한 사본이다.
     *          고치는 라이브러리 파일이 이 창의 문서다(`EditorDocumentPanel`, Data 종류 가운데 `*.audioevents.xml`) — "고치기" · 콘텐츠 브라우저 · `asset.openScratch` 가 모두 워크스페이스 포커스로 연다.
     *          예전에는 "고치기" 만 여는 자체 길이라 시나리오가 사본(`scratch/…`)을 가리킬 수 없었다.
     */
    class AudioEventBrowserPanel final : public EditorDocumentPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 109.0f, 27.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        /** @brief 사용률 막대 하나를 그립니다. 상한에 닿으면 경고색입니다. */
        static void drawUsageBar( const utf8* pLabel, uint32 count, uint32 limit, float32 usage, bool bLimitReached )
        {
            ImGui::TextUnformatted( pLabel );
            constexpr float32 kLabelColumns = 23.0f; ///< 이름표 열의 글자 칸 수
            ImGui::SameLine( EditorChrome::measureColumns( kLabelColumns ) );
            fixed_string<constant::buffer::kMax64> overlay;
            if ( limit == 0 )
                formatstring( overlay, "%# / -", count );
            else
                formatstring( overlay, "%# / %#", count, limit );
            const ScopedEditorStyle colors{
                { ImGuiCol_PlotHistogram, bLimitReached ? SW_THEME_COLOR( "Signal", "Warning" ) : SW_THEME_COLOR( "Signal", "Success" ) }
            };
            EditorWidgets::progressBar( usage, EditorSize{ EditorWidth::fill(), EditorHeight::inherit() }, overlay.c_str() );
        }

    public:
        // 감시 값(`SW_AUTOMATION_WATCH`)은 이름 공간 범위에서 이 함수의 주소를 잡는다.
        /** @brief 오디오 스레드가 마지막으로 게시한 받아들인 이벤트 수입니다. 오디오 서비스가 없거나 시작하지 않았으면 값을 내지 않는다. */
        [[nodiscard]] static bool tryGetPlayedCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            AudioEngineStats stats;
            if ( AudioEventEditModel::tryGetStats( stats ) == false )
                return false;
            outValue = static_cast<float64>( stats._playedEventCount );
            return true;
        }

        /** @brief `Editor.AudioEventsPlayed` 의 활동 수 — 오디오 스레드가 지금까지 렌더한 프레임 수입니다(게시가 멈추면 값도 멈춘다). */
        [[nodiscard]] static uint64 getAudioActivity( const GameObjectManager* /*pManager*/ )
        {
            AudioEngineStats stats;
            return AudioEventEditModel::tryGetStats( stats ) ? stats._renderedFrameCount : 0u;
        }

        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "audioevents";

        AudioEventBrowserPanel();

        const utf8* getPanelTitle() const override { return "Audio Events"; }

        EditorDockSlot getDefaultDockSlot() const override { return EditorDockSlot::Floating; } // 도구 창 — 문서 기반의 기본(가운데 탭)이 아니라 옮기기 전처럼 떠 있는 창
        /** @brief 엔진에서 모은 이벤트 이름 수입니다(감시 값 `Editor.AudioEventCount`). */
        uint32 getEventCount() const { return static_cast<uint32>( _listEventName.size() ); }
        /** @brief 목록에서 이벤트를 골랐습니다(감시 값 `Editor.AudioEventSelected`). */
        bool hasSelectedEvent() const { return _selectedEvent.empty() == false; }
        /** @brief 고치는 라이브러리 사본의 이벤트 수입니다. 고치는 중이 아니면 0 입니다(감시 값 `Editor.AudioEventEditCount`). */
        uint32 getEditEventCount() const { return _edit.isEditingAny() ? static_cast<uint32>( _edit.getLibrary()._listEvent.size() ) : 0u; }

    protected:
        /** @brief 이벤트 라이브러리 파일(`*.audioevents.xml`)만 받습니다. */
        bool canAcceptDocumentPath( string_view assetPath ) const override;
        void drawDocumentContent() override;

        /** @brief 고치는 라이브러리 사본을 파일에 씁니다(닫기 · 종료 확인의 Save). 검사를 통과하지 못하면 쓰지 않고 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        /** @brief 읽은 라이브러리를 고치는 중일 때만 저장합니다("고치기 그만" 뒤에는 쓸 사본이 없다). */
        bool canSaveDocument() const override { return EditorDocumentPanel::canSaveDocument() && _edit.isEditingAny(); }

        /** @brief 사본 라이브러리의 저장 글입니다(문서 되돌리기 — 감사 E-13). */
        string captureDocumentText() const override;

        /** @brief 되돌리기가 준 글로 사본을 다시 읽습니다. */
        [[nodiscard]] bool applyDocumentText( string_view text ) override;

    private:
        void drawEventList();
        void drawEventDetail();
        /**
         * @brief 고치는 라이브러리 사본을 그립니다 — 저장 · 그만두기, 고칠 이벤트 고르기 · 복제 · 지우기, 이벤트 속성 그리드, 라이브러리의 파라미터 · 감쇠 프리셋 그리드.
         * @details 고칠 이벤트(`AudioEventEditModel::getEventName`)는 사본에서 고른다. 복제 · 지운 이벤트는 저장 뒤 핫 리로드가 엔진 목록에 올리기 전까지 사본에만 있다.
         */
        void drawLibraryEditor();
        /** @brief 사본과 되돌리기 기록을 버리고 고치기를 끝냅니다. */
        void stopEditing();
        /** @brief 저장하지 않은 사본에서 "고치기 그만" 을 누른 뒤의 Save / Don't Save / Cancel 확인입니다. 탭 · 고른 이벤트가 바뀌어도 남도록 창 맨 위에서 매 프레임 그린다. */
        void drawStopEditingConfirm();
        /** @brief 속성 그리드가 사본을 고쳤다는 알림입니다(이벤트 · 라이브러리 그리드 둘 다). 저장 전 상태로 표시합니다. */
        void onEventEdited( const PropertyInfo& prop );
        void drawPlayingInstances();
        void drawVoiceProfiler( const AudioEngineStats& stats );

    private:
        /** @brief 받아들인 라이브러리 파일을 사본으로 읽어 고치기를 시작합니다. 같은 라이브러리를 다시 읽으면 고치던 이벤트를 그대로 고릅니다. 읽지 못하면 `Invalid` 입니다. */
        ReadResult loadDocument( string_view path ) override;

    private:
        AudioEventEditModel                     _edit;             ///< 고치기 상태
        EditorPropertyGrid                      _grid;             ///< 사본 이벤트의 속성 그리드
        EditorPropertyGrid                      _libraryGrid;      ///< 사본 라이브러리의 파라미터 · 감쇠 프리셋 그리드
        vector<hashed_string>                   _listEventName;    ///< 엔진이 준 이벤트 이름(순서 없음)
        vector<hashed_string>                   _listVisibleEvent; ///< 필터를 거친 사전순 이름
        vector<AudioEventEditModel::FieldRow>   _listFieldRow;
        vector<AudioInstanceStatus>             _listInstanceStatus;
        vector<AudioInstanceStatus>             _listInstanceRow;
        hashed_string                           _selectedEvent;
        hashed_string                           _selectedLibrary; ///< 고른 이벤트가 들어 있는 라이브러리(에셋 경로)
        fixed_string<constant::buffer::kMax128> _filter;
        uint8                                   _bOnlySelectedEvent;      ///< 재생 중 목록을 고른 이벤트로 거른다
        uint8                                   _bVisibleEventStale  : 1; ///< 이름 목록이 바뀌어 다시 걸러야 한다
        uint8                                   _bConfirmStopEditing : 1; ///< 저장하지 않은 사본을 버릴지 묻는 중이다
        const void*                             _pEventNameEngine;        ///< `_listEventName` 을 모은 엔진의 표지(비교만 — 엔진이 새로 뜨면 세대가 다시 1 부터라 함께 본다)
        uint32                                  _eventNameGeneration;     ///< `_listEventName` 을 모은 때의 `AudioEngine::getEventLibraryGeneration`
        string                                  _visibleEventFilter;      ///< `_listVisibleEvent` 를 거른 검색 글
        hashed_string                           _detailEvent;             ///< `_detailDesc` 를 읽은 이벤트. 비면 다시 읽는다(고른 이벤트가 바뀌거나 라이브러리 세대가 바뀔 때 비운다)
        AudioEventDef                           _detailDesc;              ///< 고른 이벤트의 설명자 사본(클립 목록이 있어 프레임마다 복사하지 않는다)
        AudioAttenuationDef                     _detailAttenuation;
    };

    AudioEventBrowserPanel::AudioEventBrowserPanel()
        : EditorDocumentPanel( EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus, kInitialSize )
        , _edit{ getDocumentEditRecorder() }
        , _grid{}
        , _libraryGrid{}
        , _listEventName{}
        , _listVisibleEvent{}
        , _listFieldRow{}
        , _listInstanceStatus{}
        , _listInstanceRow{}
        , _selectedEvent{}
        , _selectedLibrary{}
        , _filter{}
        , _bOnlySelectedEvent{ SW_FALSE }
        , _bVisibleEventStale{ SW_TRUE }
        , _bConfirmStopEditing{ SW_FALSE }
        , _pEventNameEngine{ nullptr }
        , _eventNameGeneration{ 0 }
        , _visibleEventFilter{}
        , _detailEvent{}
        , _detailDesc{}
        , _detailAttenuation{}
    {
    }

    void AudioEventBrowserPanel::onEventEdited( const PropertyInfo& /*prop*/ )
    {
        _edit.markPropertyEdited();
    }

    string AudioEventBrowserPanel::captureDocumentText() const
    {
        return _edit.captureText();
    }

    bool AudioEventBrowserPanel::applyDocumentText( string_view text )
    {
        return _edit.applyText( text ); // 스스로 만든 글이다 — 읽지 못하면 사본은 그대로이고 읽기가 이유를 남겼다
    }

    bool AudioEventBrowserPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, AudioEventLibrary::kAssetType );
    }

    ReadResult AudioEventBrowserPanel::loadDocument( string_view path )
    {
        const string libraryPath{ path };
        if ( libraryPath.empty() )
            return ReadResult::Missing; // 아직 고치는 라이브러리가 없다
        const hashed_string library{ libraryPath.c_str() };
        const hashed_string eventName = _edit.isEditing( library ) ? _edit.getEventName() : _selectedEvent; // 다시 읽기는 고치던 이벤트를, 새로 열기는 목록에서 고른 이벤트를 고친다
        return _edit.begin( library, eventName ) ? ReadResult::Read : ReadResult::Invalid;
    }

    bool AudioEventBrowserPanel::saveDocument( AssetWriter& writer )
    {
        return _edit.saveDocument( writer );
    }

    void AudioEventBrowserPanel::drawLibraryEditor()
    {
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( isDocumentDirty() == false );
            // 실패는 saveToAsset 가 오류로 남기고 사본은 그대로다. 단추는 고치기 전 Edit 단추 자리(데이터 파일 열기 옆)에 선다
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "audioevents", SW_LOCKEY( "EditorAudioEvents", "SaveEditsTip" ) );
        }
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAudioEvents", "StopEditing" ) } ) )
        {
            // 저장하지 않은 사본은 버리기 전에 묻는다(패널 닫기 확인과 같은 Save / Don't Save / Cancel). 묻지 않으면 편집과 되돌리기 기록이 함께 사라진다.
            if ( isDocumentDirty() )
            {
                _bConfirmStopEditing = SW_TRUE;
            }
            else
            {
                stopEditing();
                return;
            }
        }
        EditorAutomationTags::record( "audioevents.stopEditing" );
        if ( isDocumentDirty() )
        {
            ImGui::SameLine();
            EditorThemeUtil::textMuted( SW_LOCKEY( "EditorAudioEvents", "Unsaved" ) );
        }

        // 고칠 이벤트 — 사본의 이벤트에서 고른다(복제한 새 이벤트는 저장 전에는 엔진 목록에 없다).
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( SW_LOCKEY( "EditorAudioEvents", "EditedEvent" ), _edit.getEventName().c_str() ) )
        {
            const vector<AudioEventDef>& listEvent = _edit.getLibrary()._listEvent;
            EditorVirtualList            virtualList( static_cast<int32>( listEvent.size() ) ); // 라이브러리 하나의 이벤트 수는 묶이지 않는다
            while ( virtualList.step() )
            {
                for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                {
                    const AudioEventDef& candidate = listEvent[static_cast<size_t>( rowIndex )];
                    if ( EditorWidgets::drawSelectable( { candidate._name.c_str(), candidate._name == _edit.getEventName() } ) )
                        _edit.selectEvent( candidate._name );
                }
            }
        }
        EditorAutomationTags::record( "audioevents.editedEvent" );
        AudioEventDef* pEvent = _edit.findEvent();
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( pEvent == nullptr );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAudioEvents", "DuplicateEvent" ) } ) )
            {
                _edit.duplicateEvent();
                pEvent = _edit.findEvent(); // 목록이 다시 잡혔을 수 있다
            }
            EditorAutomationTags::record( "audioevents.duplicate" );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAudioEvents", "DeleteEvent" ) } ) && _edit.removeEvent() )
                pEvent = _edit.findEvent();
            EditorAutomationTags::record( "audioevents.delete" );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAudioEvents", "DeleteEventTip" ) );

        const Delegate<void( const PropertyInfo& )> onEdited = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &AudioEventBrowserPanel::onEventEdited, this );
        if ( pEvent != nullptr )
        {
            EditorPropertyGridTarget target{};
            target._pInstance = pEvent;
            target._pType     = AudioEventDef::StaticType();
            target._onEdited  = onEdited;
            _grid.drawProperties( target, nullptr, {} );
        }

        // 라이브러리의 파라미터 · 감쇠 프리셋 — 이벤트 목록은 위에서 고르고 고치므로 `Inspector = Hidden` 이다.
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EditorAudioEvents", "LibrarySettings" ) } ) )
        {
            EditorPropertyGridTarget target{};
            target._pInstance = &_edit.editLibrary();
            target._pType     = AudioEventLibrary::StaticType();
            target._onEdited  = onEdited;
            const ScopedEditorID idScope( "##AudioLibraryGrid" );
            _libraryGrid.drawProperties( target, nullptr, {} );
        }
        EditorAutomationTags::record( "audioevents.librarySettings" );
    }

    void AudioEventBrowserPanel::stopEditing()
    {
        _edit.end();
        clearDocumentDirty();   // 사본을 버렸다 — 쓸 편집이 없다
        resetDocumentHistory(); // 남은 단계는 버린 사본의 글이다
    }

    void AudioEventBrowserPanel::drawStopEditingConfirm()
    {
        if ( _bConfirmStopEditing == SW_FALSE )
            return;
        const ScopedEditorID      idScope( this );
        const EditorUnsavedChoice choice = EditorWidgets::drawUnsavedChangesModal( "##AudioEventsStopEditing", SW_LOCKEY( "EditorAudioEvents", "StopEditingUnsaved" ) );
        if ( choice == EditorUnsavedChoice::None )
            return;
        _bConfirmStopEditing = SW_FALSE;
        // 저장이 거절되면 사본을 그대로 둔다. Don't Save 는 고치기를 끝내며 사본을 버린다(`stopEditing`).
        (void)EditorSessionPolicy::applyUnsavedChoice(
            choice, [this]
        { return saveDocumentAndClearDirty(); }, [] {}, [this]
        { stopEditing(); } );
    }

    void AudioEventBrowserPanel::drawEventList()
    {
        (void)EditorWidgets::drawSearchField( "##AudioEventFilter", _filter, nullptr, EditorWidth::fill(), true, "audioevents.filter" );
        // 이름 목록이나 검색 글이 바뀐 프레임에만 거르고 정렬한다.
        if ( _bVisibleEventStale || _visibleEventFilter != _filter.c_str() )
        {
            AudioEventEditModel::filterEventNames( _listEventName, string_view{ _filter.c_str() }, _listVisibleEvent );
            _visibleEventFilter = _filter.c_str();
            _bVisibleEventStale = SW_FALSE;
        }
        if ( _listEventName.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAudioEvents", "NoLibrary" ) );
            return;
        }
        if ( _listVisibleEvent.empty() )
        {
            EditorWidgets::drawNoSearchResultHint( string_view{ _filter.c_str() } );
            return;
        }
        // 모든 라이브러리의 이벤트라 길이가 묶이지 않는다. 보이는 줄만 그린다(시나리오는 검색 칸으로 거른 뒤 줄을 누른다).
        EditorVirtualList virtualList( static_cast<int32>( _listVisibleEvent.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
            {
                const hashed_string& name = _listVisibleEvent[static_cast<size_t>( rowIndex )];
                if ( EditorWidgets::drawSelectable( { name.c_str(), name == _selectedEvent } ) )
                    _selectedEvent = name;
                EditorAutomationTags::recordFormat( "audioevents.event.%#", name.c_str() ); // 시나리오가 이벤트를 고른다
            }
        }
        EditorAutomationTags::record( "audioevents.list" );
    }

    void AudioEventBrowserPanel::drawEventDetail()
    {
        if ( _selectedEvent.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAudioEvents", "SelectEvent" ) );
            return;
        }
        if ( _detailEvent != _selectedEvent )
        {
            if ( AudioEventEditModel::tryGetEventDesc( _selectedEvent, _detailDesc, _selectedLibrary, _detailAttenuation ) == false )
            {
                // 라이브러리가 언로드됐거나 다시 읽혀 이벤트가 사라졌다.
                _selectedEvent   = hashed_string{};
                _selectedLibrary = hashed_string{};
                return;
            }
            _detailEvent = _selectedEvent;
            AudioEventEditModel::makeEventFieldRows( _detailDesc, _detailAttenuation, _listFieldRow ); // 설명자와 같이 읽을 때만 글을 짓는다
        }
        const AudioEventDef& eventDesc = _detailDesc;

        ImGui::TextUnformatted( _selectedEvent.c_str() );
        ImGui::TextDisabled( "%s", _selectedLibrary.c_str() );

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Play" ), SW_LOCKEY( "EditorAudioEvents", "PostEvent" ) ) } ) )
            AudioEventEditModel::postEvent( _selectedEvent );
        EditorAutomationTags::record( "audioevents.postEvent" );
        // 데이터 파일을 직접 연다(고치기 창 밖의 편집 — 예: 새 클립 경로를 여러 개 붙여 넣기). 여는 도구가 없으면 경로를 클립보드에 둔다.
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAudioEvents", "OpenDataFile" ) } ) && AudioEventEditModel::openDataFile( _selectedLibrary.view() ) == false )
            ImGui::SetClipboardText( _selectedLibrary.c_str() );
        EditorAutomationTags::record( "audioevents.openDataFile" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAudioEvents", "OpenDataFileTip" ) );

        // 고치기 — 같은 파일의 사본이 있으면 그 사본을 고친다(고칠 이벤트는 사본에서 고른다).
        if ( _edit.isEditing( _selectedLibrary ) )
        {
            drawLibraryEditor();
            return;
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( isDocumentDirty() ); // 다른 파일을 고치는 중에 저장하지 않은 것이 있으면 바꾸지 않는다
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAudioEvents", "EditEvent" ) } ) )
            {
                // 콘텐츠 브라우저와 같은 문서 열기 길이다. "고치기 그만" 뒤의 같은 라이브러리는 이미 열린 문서라 포커스가 바뀌지 않으므로 다시 읽는다.
                if ( getLoadedAssetPath() == _selectedLibrary.view() )
                    reloadDocument();
                else
                    requestOpenDocument( _selectedLibrary.view() );
            }
        }
        EditorAutomationTags::record( "audioevents.edit" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAudioEvents", "EditEventTip" ) );

        if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##AudioEventParams",
                                                                        {
                                                                            EditorWidgets::TableColumn::fixed( SW_LOCKEY( "EditorAudioEvents", "ColumnField" ), EditorWidth::px( EditorPx{ kFieldColumnWidth }
                                                                                  ) ),
                                                                            { SW_LOCKEY( "EditorAudioEvents", "ColumnValue" ), ImGuiTableColumnFlags_WidthStretch }
        },
                                                                        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV ) )
        {
            for ( const AudioEventEditModel::FieldRow& row : _listFieldRow )
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                ImGui::TextUnformatted( row._pLabel );
                ImGui::TableSetColumnIndex( 1 );
                ImGui::TextUnformatted( row._value.c_str() );
            }
        }
        if ( eventDesc._listClip.empty() )
            return;
        if ( const ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Node, SW_LOCKEY( "EditorAudioEvents", "Clips" ) } ) )
        {
            for ( const AudioClipEntry& clip : eventDesc._listClip )
            {
                ImGui::BulletText( "%s  (w %.2f, %.1f dB)", clip._path.c_str(), static_cast<float64>( clip._weight ), static_cast<float64>( clip._volumeDb ) );
            }
        }
    }

    void AudioEventBrowserPanel::drawPlayingInstances()
    {
        (void)EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EditorAudioEvents", "OnlySelected" ) }, _bOnlySelectedEvent );
        AudioEventEditModel::collectInstanceStatuses( _listInstanceStatus ); // 이 탭이 열린 프레임에만 오디오 스레드의 게시 사본을 복사한다
        const hashed_string eventFilter = _bOnlySelectedEvent == SW_TRUE ? _selectedEvent : hashed_string{};
        AudioEventEditModel::makeInstanceRows( _listInstanceStatus, eventFilter, _listInstanceRow );
        if ( _listInstanceRow.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAudioEvents", "NothingPlaying" ) );
            return;
        }
        const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY;
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##AudioEventInstances",
                                                                              { { SW_LOCKEY( "EditorAudioEvents", "ColumnEvent" ) },
                                                                                { SW_LOCKEY( "EditorAudioEvents", "ColumnBus" ) },
                                                                                { SW_LOCKEY( "EditorAudioEvents", "ColumnElapsed" ) },
                                                                                { SW_LOCKEY( "EditorAudioEvents", "ColumnRemaining" ) },
                                                                                { SW_LOCKEY( "EditorAudioEvents", "ColumnVoices" ) } },
                                                                              flags ) )
        {
            EditorVirtualList virtualList( static_cast<int32>( _listInstanceRow.size() ) ); // 인스턴스 수는 보이스 한도까지 늘 수 있다 — 보이는 줄만 글을 짓는다
            while ( virtualList.step() )
            {
                for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                {
                    const AudioInstanceStatus& row = _listInstanceRow[static_cast<size_t>( rowIndex )];
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex( 0 );
                    if ( row._bStopping )
                        ImGui::TextDisabled( "%s", row._event.c_str() );
                    else
                        ImGui::TextUnformatted( row._event.c_str() );
                    ImGui::TableSetColumnIndex( 1 );
                    ImGui::TextUnformatted( row._bus.c_str() );
                    ImGui::TableSetColumnIndex( 2 );
                    ImGui::Text( "%.2f s", static_cast<float64>( row._elapsedSeconds ) );
                    ImGui::TableSetColumnIndex( 3 );
                    ImGui::TextUnformatted( AudioEventEditModel::formatRemainingSeconds( row._remainingSeconds ).c_str() );
                    ImGui::TableSetColumnIndex( 4 );
                    ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Virtual", TextArgumentList().addInteger( "voiceCount", static_cast<int64>( row._voiceCount ) ).addInteger( "virtualVoiceCount", static_cast<int64>( row._virtualVoiceCount ) ) ).c_str() );
                }
            }
        }
    }

    void AudioEventBrowserPanel::drawVoiceProfiler( const AudioEngineStats& stats )
    {
        const AudioEventEditModel::VoiceProfile profile = AudioEventEditModel::makeVoiceProfile( stats );
        drawUsageBar( SW_LOCKEY( "EditorAudioEvents", "RealVoices" ), profile._realVoiceCount, profile._maxRealVoiceCount, profile._realUsage, profile._bRealLimitReached );
        drawUsageBar( SW_LOCKEY( "EditorAudioEvents", "AllVoices" ), profile._voiceCount, profile._maxVoiceCount, profile._voiceUsage, profile._bVoiceLimitReached );
        ImGui::Text( "%s: %u", SW_LOCKEY( "EditorAudioEvents", "VirtualVoices" ), profile._virtualVoiceCount );
        ImGui::Text( "%s: %u", SW_LOCKEY( "EditorAudioEvents", "PeakRealVoices" ), profile._peakRealVoiceCount );
        ImGui::Text( "%s: %u", SW_LOCKEY( "EditorAudioEvents", "Instances" ), profile._instanceCount );
        ImGui::Text( "%s: %llu / %llu", SW_LOCKEY( "EditorAudioEvents", "PlayedDropped" ), static_cast<unsigned long long>( profile._playedEventCount ),
                     static_cast<unsigned long long>( profile._droppedEventCount ) ); // %llu 는 unsigned long long 이다 — uint64 는 Linux 에서 unsigned long 이다
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAudioEvents", "PlayedDroppedTip" ) );
        // 이 창이 읽는 사본(인스턴스 × 보이스)을 오디오 스레드가 블록마다 만드는 비용이다(측정 대상).
        const float64 nanosecondsPerMicrosecond = static_cast<float64>( constant::time::kNanosecondsPerMicrosecond );
        ImGui::Text( "%s: %.1f / %.1f us", SW_LOCKEY( "EditorAudioEvents", "PublishCost" ), static_cast<float64>( stats._publishNanoseconds ) / nanosecondsPerMicrosecond,
                     static_cast<float64>( stats._peakPublishNanoseconds ) / nanosecondsPerMicrosecond );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAudioEvents", "PublishCostTip" ) );
    }

    void AudioEventBrowserPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawStopEditingConfirm();
        // 서비스 · 엔진은 Model(`AudioEventEditModel`)이 찾는다 — 이 창은 값과 명령만 본다.
        // 오디오가 서지 않아도 고치던 라이브러리 사본은 파일에서 읽은 것이라 편집 · 저장할 수 있다. 엔진을 읽는 구역만 막는다.
        AudioEngineStats stats;
        const bool       bAudioRunning = AudioEventEditModel::tryGetStats( stats );
        if ( bAudioRunning && AudioEventEditModel::collectEventNamesIfChanged( _pEventNameEngine, _eventNameGeneration, _listEventName ) )
        {
            _bVisibleEventStale = SW_TRUE;
            _detailEvent        = hashed_string{}; // 라이브러리가 다시 읽혔다 — 고른 이벤트의 설명자도 다시 읽는다
        }

        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##AudioEventList", EditorSize{ EditorWidth::columns( kEventListColumns ), EditorHeight::inherit() }, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX );
            if ( bAudioRunning )
                drawEventList();
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAudioEvents", "NoService" ) );
        }
        ImGui::SameLine();
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##AudioEventRight", EditorSize::inherit() );
        if ( const EditorWidgets::ScopedTab tabBar = EditorWidgets::beginTabBar( "##AudioEventTabs" ) )
        {
            if ( const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EditorAudioEvents", "TabProperties" ) ) )
            {
                if ( bAudioRunning )
                    drawEventDetail();
                else if ( _edit.isEditingAny() )
                    drawLibraryEditor();
                else
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAudioEvents", "NoService" ) );
            }
            if ( const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EditorAudioEvents", "TabPlaying" ) ) )
            {
                if ( bAudioRunning )
                    drawPlayingInstances();
                else
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAudioEvents", "NoService" ) );
            }
            if ( const EditorWidgets::ScopedTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EditorAudioEvents", "TabVoices" ) ) )
            {
                if ( bAudioRunning )
                    drawVoiceProfiler( stats );
                else
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAudioEvents", "NoService" ) );
            }
        }
    }

    SW_EDITOR_PANEL( AudioEventBrowserPanel, AudioEventBrowserPanel::kPanelID, EditorPanelCategory::Tool, AudioEventBrowser );
    SW_AUTOMATION_PANEL_WATCH( editorAudioEventCount, "Editor.AudioEventCount", "Audio events the Audio Events window lists (fails while it is closed)",
                               AudioEventBrowserPanel, &AudioEventBrowserPanel::getEventCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorAudioEventSelected, "Editor.AudioEventSelected", "1 while the Audio Events window has an event picked",
                               AudioEventBrowserPanel, &AudioEventBrowserPanel::hasSelectedEvent, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorAudioEventEditCount, "Editor.AudioEventEditCount", "Events in the library copy the Audio Events window edits (0 while not editing)",
                               AudioEventBrowserPanel, &AudioEventBrowserPanel::getEditEventCount, Simulation );
    SW_AUTOMATION_WALL_WATCH( editorAudioEventsPlayed, "Editor.AudioEventsPlayed", "Audio events the audio thread admitted, as it last published (follows the audio thread)",
                              &AudioEventBrowserPanel::tryGetPlayedCount, &AudioEventBrowserPanel::getAudioActivity, Simulation );
    SW_EDITOR_REGISTER( EditorCommandRegistration, AudioEventBrowserOpen,
                        EditorCommandRegistration::makeWindowCommand<&EditorPanelCollectionSubsystem::runOpenCommand<AudioEventBrowserPanel>>( "window.audioEvents" ) );
} // namespace sw::editor
