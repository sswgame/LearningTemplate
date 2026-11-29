#include "pch.h"

#include "Editor/Panels/UIPreview/Model/UIPreviewViewModel.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Config/EditorToolDefaults.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"
#include "Editor/Common/Workspace/Undo/UndoStep.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Input/Key.h"
#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Reflection/HasStaticType.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/UI/Animation/UIAnimationPlayer.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Layout/GridPanel.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/Screen/UIOffscreenScreensSubsystem.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetNavigation.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include <utility>

namespace sw::editor
{
    /** @brief 되돌리기 항목이 모델을 가리키는 길입니다. 모델이 사라지면 `_pModel` 이 비어 항목은 아무것도 하지 않습니다. */
    struct UIPreviewViewModel::EditSession
    {
        UIPreviewViewModel* _pModel{ nullptr };

        void apply( uint32 generation, uint32 ordinal, const string& propertyName, const string& text ) const
        {
            if ( _pModel != nullptr )
                _pModel->applyEditedText( generation, ordinal, propertyName, text );
        }

        void insert( uint32 generation, const hashed_string& typeName, uint32 parentOrdinal, uint32 index ) const
        {
            if ( _pModel != nullptr )
                _pModel->applyInsert( generation, typeName, parentOrdinal, index );
        }

        void detach( uint32 generation, uint32 parentOrdinal, uint32 index, const shared_ptr<RemovedWidget>& pHolder ) const
        {
            if ( _pModel != nullptr )
                _pModel->applyDetach( generation, parentOrdinal, index, pHolder );
        }

        void reattach( uint32 generation, uint32 parentOrdinal, uint32 index, const shared_ptr<RemovedWidget>& pHolder ) const
        {
            if ( _pModel != nullptr )
                _pModel->applyReattach( generation, parentOrdinal, index, pHolder );
        }

        void move( uint32 generation, uint32 parentOrdinal, uint32 fromIndex, uint32 toIndex ) const
        {
            if ( _pModel != nullptr )
                _pModel->applyMove( generation, parentOrdinal, fromIndex, toIndex );
        }
    };

    /** @brief 지운 위젯을 되돌리기 항목 둘(지우기를 되돌리기 · 다시 하기)이 나눠 보관하고 있는 상자입니다. */
    struct UIPreviewViewModel::RemovedWidget
    {
        unique_ptr<Widget> _pWidget{};
    };

    const DataPath& UIPreviewViewModel::getDefaultDocument()
    {
        return getEditorToolDefaults()._uiPreviewDocument;
    }

    UIPreviewViewModel::UIPreviewViewModel( const DataPath& initialDocument, CommandStack& documentStack )
        : _pDocumentStack{ &documentStack }
        , _pUndoOwner{ make_unique<UndoStepOwner>() }
        , _onDirtyChanged{}
        , _onTargetReleasing{}
        , _listRow{}
        , _pRowTree{ nullptr }
        , _rowTreeGeneration{ 0 }
        , _listLanguage{}
        , _listBaseline{}
        , _pendingPropertyEdit{}
        , _listPaletteType{}
        , _paletteType{}
        , _documentPath{ initialDocument }
        , _openedDocument{}
        , _targetPath{}
        , _error{}
        , _language{}
        , _theme{}
        , _animation{}
        , _viewport{}
        , _pointer{}
        , _pointerTracker{}
        , _focus{}
        , _pLocalization{}
        , _pSession{ sw::make_shared<EditSession>() }
        , _watchValues{}
        , _screen{ kInvalidUIScreenHandle }
        , _selected{ kInvalidWidgetID }
        , _seenRootID{ kInvalidWidgetID }
        , _baselineWidget{ kInvalidWidgetID }
        , _selectedOrdinal{}
        , _generation{ 0 }
        , _gameTextRevision{ 0 }
        , _languageIndex{ 0 }
        , _paletteGeneration{ 0 }
        , _slotEditCount{ 0 }
        , _resolutionTable{}
        , _resolutionIndex{ 0 }
        , _bResolutionTableAttempted{ SW_FALSE }
        , _bInteract{ SW_FALSE }
        , _bNavigationMode{ SW_FALSE }
        , _bMutated{ SW_FALSE }
        , _bAnimationPaused{ SW_FALSE }
        , _bApplyLocalization{ SW_FALSE }
        , _bAwaitReload{ SW_FALSE }
        , _uiScale{ 1.0f }
        , _textScale{ 1.0f }
        , _safeZone{ 0.0f }
        , _bRotated{ false }
        , _animationScrub{ 0.0f }
        , _bAnimationLoop{ false }
        , _bReloadedAfterSave{ false }
    {
        _pSession->_pModel = this;
    }

    UIPreviewViewModel::~UIPreviewViewModel()
    {
        _pSession->_pModel = nullptr; // 쌓여 있는 되돌리기 항목이 사라진 모델을 부르지 않게 한다
    }

    void UIPreviewViewModel::setDirty( bool bDirty )
    {
        if ( _onDirtyChanged.isBound() )
            _onDirtyChanged( bDirty );
    }

    void UIPreviewViewModel::notifyTargetReleasing()
    {
        if ( _onTargetReleasing.isBound() )
            _onTargetReleasing();
    }

    void UIPreviewViewModel::openDocument( string_view assetPath )
    {
        // 에셋 id 가 아니면 commit 이 알리고 지금 문서를 그대로 둔다. 같은 경로면 commit 이 false 지만 다시 짓는다(다시 읽기).
        if ( assetPath.empty() == false )
            (void)_documentPath.commit( assetPath );
        closePreview();
        _error.clear();
    }

    const UIResolutionPreset* UIPreviewViewModel::findSelectedResolution()
    {
        if ( _bResolutionTableAttempted == false )
        {
            // 테이블 경로는 엔진 기본 에셋 테이블이 원본이다. 읽지 못하면(이유는 테이블이 알린다) 목록이 비어 미리보기를 세우지 않는다.
            _bResolutionTableAttempted                = SW_TRUE;
            const EngineDefaultAssets* pDefaultAssets = editor::findSubsystem<const EngineDefaultAssets>();
            if ( pDefaultAssets == nullptr )
            {
                SW_LOG_ERROR_ID( "UIPreviewViewModel.UIPreviewNeedsEngine", "UI preview needs the engine default assets for its resolution table - the preview stays empty" );
                return nullptr;
            }
            if ( _resolutionTable.loadFromAsset( AssetID{ pDefaultAssets->_uiResolutionPresets.get() } ) == false )
                return nullptr;
        }
        if ( _resolutionTable._listResolution.empty() )
            return nullptr;
        if ( _resolutionIndex >= _resolutionTable._listResolution.size() )
            _resolutionIndex = 0;
        return &_resolutionTable._listResolution[_resolutionIndex];
    }

    void UIPreviewViewModel::closePreview()
    {
        // 닫힐 때는 오프스크린 화면 서비스가 먼저 내려갔을 수 있다(소멸자 · 종료) — 풀 화면이 이미 사라진 것이라 오류가 아니다.
        UIOffscreenScreensSubsystem* pOffscreen = editor::findSubsystem<UIOffscreenScreensSubsystem>(); // 종료 순서에 따라 이미 없을 수 있다
        if ( pOffscreen != nullptr && _screen != kInvalidUIScreenHandle )
        {
            UIScreen* pScreen = pOffscreen->findScreen( _screen );
            if ( pScreen != nullptr )
            {
                _pointer.removeTree( pScreen->getTree() ); // 트리를 지우기 전에 호버와 포커스를 놓는다
                _focus.removeTree( pScreen->getTree() );
            }
            pOffscreen->remove( _screen );
        }
        _screen = kInvalidUIScreenHandle;
        _openedDocument.clear();
        _targetPath.clear();
        _selected           = kInvalidWidgetID;
        _selectedOrdinal    = nullopt;
        _seenRootID         = kInvalidWidgetID;
        _baselineWidget     = kInvalidWidgetID;
        _bMutated           = SW_FALSE;
        _bNavigationMode    = SW_FALSE;
        _bApplyLocalization = SW_TRUE;
        _bAwaitReload       = SW_FALSE; // 닫은 화면의 저장을 기다리지 않는다 - 새 화면의 핫 리로드를 "저장 뒤 다시 읽음" 으로 세지 않게
        _bAnimationPaused   = SW_FALSE; // 재생기는 화면과 함께 사라졌다 - 멈춤 표시만 남지 않게
        _animationScrub     = 0.0f;
        _pointerTracker.reset();
        // 새 화면의 트리가 같은 주소 · 같은 구조 세대로 올 수 있다(세대는 트리마다 1 부터다) — 주소로 비교하는 행 캐시가 옛 문서의 줄을 보이지 않게 비운다.
        _listRow.clear();
        _pRowTree          = nullptr;
        _rowTreeGeneration = 0;
        ++_generation;
        _listBaseline.clear();
        _pendingPropertyEdit = nullopt; // 닫은 화면의 구간이다 — 새 화면에 쓰지 않는다
        setDirty( false );
    }

    void UIPreviewViewModel::shutdown()
    {
        closePreview();
        _pLocalization.reset(); // 화면을 닫은 뒤에 놓는다(화면이 관리자를 가리킨다)
        _watchValues = UIPreviewWatchValues{};
    }

    bool UIPreviewViewModel::isUIRunning()
    {
        const UISubsystem* const pUI = findUISystem();
        return pUI != nullptr && pUI->isInitialized();
    }

    void UIPreviewViewModel::syncPreview( UIOffscreenScreensSubsystem& offscreen )
    {
        const UISubsystem* const pUI = findUISystem();
        if ( pUI == nullptr )
            return; // 창이 `isUIRunning` 을 먼저 본다
        const UISubsystem&        ui          = *pUI;
        const UIResolutionPreset* pResolution = findSelectedResolution();
        if ( pResolution == nullptr )
        {
            _error = "UI preview resolutions could not be read (EngineDefaultAssets _uiResolutionPresets - see the log)";
            return;
        }
        const UIResolutionPreset resolution = _bRotated ? UIPreviewLogic::rotatePreset( *pResolution ) : *pResolution;
        _viewport                           = UIPreviewLogic::makeViewport( ui.getScaleSettings(), resolution, _uiScale, _safeZone );
        const string targetPath             = UIPreviewLogic::makeTargetPath( _viewport );
        const bool   bReopen                = _screen == kInvalidUIScreenHandle || offscreen.findScreen( _screen ) == nullptr || _documentPath != _openedDocument;
        const bool   bPreviousOpenFailed    = bReopen && _error.empty() == false && _documentPath == _openedDocument;
        if ( bPreviousOpenFailed )
            return; // 같은 문서가 지난번에 만들지 못했다 — 고칠 때까지(경로를 바꾸거나 다시 열기) 프레임마다 다시 시도하지 않는다
        if ( bReopen )
        {
            const string documentPath = _documentPath.get(); // 확정 경로는 늘 값이 있다(EditableAssetPath)
            notifyTargetReleasing();                         // 크기가 바뀌면 렌더 텍스처도 새것이다
            closePreview();                                  // 포인터 · 포커스를 놓고 화면을 닫는다(되돌리기 세대도 올린다)
            _screen             = offscreen.open( documentPath, targetPath );
            _openedDocument     = documentPath;
            _targetPath         = targetPath;
            _error              = _screen == kInvalidUIScreenHandle ? SW_LOCKEY( "EditorUIPreview", "BuildFailed" ) : "";
            _bApplyLocalization = SW_TRUE;
        }
        else if ( _targetPath != targetPath )
        {
            // 해상도를 바꿔도 화면(트리, 고친 값)은 그대로 두고 그릴 렌더 텍스처만 새 크기의 것으로 옮긴다.
            notifyTargetReleasing();
            offscreen.setTargetPath( _screen, hashed_string( targetPath ) );
            _targetPath = targetPath;
        }
        if ( _screen != kInvalidUIScreenHandle )
        {
            offscreen.setView( _screen, _viewport, _textScale, _theme );
            if ( UIScreen* pScreen = offscreen.findScreen( _screen ) )
                pScreen->setReportsUnhandledCommands( false ); // 미리보기에는 게임 코드가 없어 명령을 받을 쪽이 없다
        }
    }

    void UIPreviewViewModel::syncTree( UIScreen& screen, bool bDirty )
    {
        // 문서를 다시 읽으면(저장, 에디터 밖 편집) 핫 리로드가 트리를 새로 지어 위젯 번호가 모두 바뀐다 — 고른 위젯은 문서 순서 번호로 이어 간다.
        WidgetTree&    tree   = screen.getTree();
        const Widget*  pRoot  = tree.getRoot();
        const WidgetID rootID = pRoot != nullptr ? pRoot->getID() : kInvalidWidgetID;
        if ( rootID == _seenRootID )
            return;
        const bool bRebuilt = _seenRootID != kInvalidWidgetID;
        _seenRootID         = rootID;
        _pointer.removeTree( tree );
        _focus.removeTree( tree );
        _pointerTracker.reset();
        ++_generation;
        _listBaseline.clear();
        _pendingPropertyEdit = nullopt; // 트리를 새로 지었다 — 옛 세대의 구간은 끊는다(옛 되돌리기 항목과 같은 규칙)
        _baselineWidget      = kInvalidWidgetID;
        _selected            = _selectedOrdinal.has_value() ? UIPreviewLogic::findWidgetByOrdinal( tree, *_selectedOrdinal ) : kInvalidWidgetID;
        if ( bRebuilt )
        {
            // 다시 만든 트리는 디스크 문서 그대로다 — 고친 값과 입력 흉내의 흔적이 모두 사라졌다. 재생기도 새것이라 멈춤 표시를 남기지 않는다.
            if ( bDirty )
                SW_LOG_WARNING_ID( "UIPreview.UnsavedEditsDiscarded", "UI Preview: unsaved edits of '%#' are discarded because the file changed on disk", _openedDocument.c_str() );
            _bMutated         = SW_FALSE;
            _bAnimationPaused = SW_FALSE;
            _animationScrub   = 0.0f;
            setDirty( false );
            if ( _bAwaitReload )
            {
                _bAwaitReload       = SW_FALSE;
                _bReloadedAfterSave = true;
            }
        }
    }

    void UIPreviewViewModel::syncLanguage( UIOffscreenScreensSubsystem& offscreen )
    {
        LocalizationSubsystem* pGame = editor::findSubsystem<LocalizationSubsystem>();
        if ( _listLanguage.empty() )
        {
            UIPreviewLogic::makeLanguageChoices( pGame != nullptr ? pGame->getAvailableLanguages() : vector<string>{}, _listLanguage );
        }
        if ( _language.empty() || pGame == nullptr )
        {
            if ( _pLocalization != nullptr )
            {
                offscreen.setLocalization( _screen, nullptr );
                _pLocalization.reset();
            }
            else if ( _bApplyLocalization && _screen != kInvalidUIScreenHandle )
            {
                offscreen.setLocalization( _screen, nullptr );
            }
            _bApplyLocalization = SW_FALSE;
            return;
        }

        // 문화권이 전역이라 게임 UI 의 언어는 건드리지 않는다 — 게임 관리자의 사본을 이 화면에만 적용한다. 게임 텍스트가 다시 읽히면(번역 핫 리로드) 사본도 다시 만든다.
        const uint32 gameRevision = pGame->getTextRevision();
        const bool   bNeedCopy    = _pLocalization == nullptr || gameRevision != _gameTextRevision;
        if ( bNeedCopy )
        {
            if ( _pLocalization == nullptr )
                _pLocalization = sw::make_unique<LocalizationSubsystem>();
            _pLocalization->copyStateFrom( *pGame );
            _gameTextRevision   = gameRevision;
            _bApplyLocalization = SW_TRUE;
        }
        if ( _pLocalization->getCurrentLanguage() != _language )
        {
            (void)_pLocalization->setCurrentLanguage( _language );
            _bApplyLocalization = SW_TRUE;
        }
        if ( _bApplyLocalization && _screen != kInvalidUIScreenHandle )
        {
            offscreen.setLocalization( _screen, _pLocalization.get() );
            _bApplyLocalization = SW_FALSE;
        }
    }

    void UIPreviewViewModel::selectLanguage( uint32 index )
    {
        if ( index >= _listLanguage.size() )
            return;
        _language      = _listLanguage[index];
        _languageIndex = index;
    }

    UIScreen* UIPreviewViewModel::findPreviewScreen() const
    {
        UIOffscreenScreensSubsystem* pOffscreen = editor::findSubsystem<UIOffscreenScreensSubsystem>();
        return pOffscreen != nullptr ? pOffscreen->findScreen( _screen ) : nullptr;
    }

    bool UIPreviewViewModel::canSaveDocument() const
    {
        return _bMutated == false && _screen != kInvalidUIScreenHandle && _openedDocument.empty() == false;
    }

    bool UIPreviewViewModel::saveDocument( AssetWriter& writer )
    {
        UIOffscreenScreensSubsystem* pOffscreen = editor::findSubsystem<UIOffscreenScreensSubsystem>();
        UIDocumentCacheSubsystem*    pDocuments = editor::findSubsystem<UIDocumentCacheSubsystem>();
        const UIScreen*              pScreen    = pOffscreen != nullptr ? pOffscreen->findScreen( _screen ) : nullptr;
        if ( pScreen == nullptr || pDocuments == nullptr )
            return false;
        const expected<string> text         = UIPreviewLogic::makeDocumentText( *pDocuments, *pScreen, _openedDocument, AssetFieldWrite::OmitDefaults );
        const expected<string> completeText = UIPreviewLogic::makeDocumentText( *pDocuments, *pScreen, _openedDocument, AssetFieldWrite::WriteAll );
        if ( text.has_value() == false || completeText.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UIPreviewViewModel.UIPreviewCannotSaved", "UI Preview: '%#' cannot be saved - %#: %#", _openedDocument.c_str(), ( text.has_value() ? completeText : text ).error().message(),
                             ( text.has_value() ? completeText : text ).error().detail() );
            return false;
        }
        const optional<DiskPath> path = editor::getSubsystem<AssetPaths>().toDiskPath( _openedDocument );
        // 미리보기 사본은 기기 견본의 태그로 합친 변형이다 — 그 태그로 원본의 조건(`_when`)을 되돌려 쓴다(FileUtil 로 바로 쓰면 푼 변형이 파일에 박힌다).
        const AssetWriteResult saved = path.has_value() ? writer.save( *path, [&]( const AbsolutePath& writable )
        { return AssetComposer::saveText( writable, AssetSaveText::makeWithComplete( *text, *completeText ), &pScreen->getAssetTagOverride() ); } )
                                                        : AssetWriteResult::Failed;
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "UIPreviewViewModel.UIPreviewCouldNot", "UI Preview: '%#' could not be written", _openedDocument.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "UIPreviewViewModel.UIPreviewSaved", "UI Preview: saved '%#'", _openedDocument.c_str() );
        _bAwaitReload       = SW_TRUE;
        _bReloadedAfterSave = false;
        return true;
    }

    void UIPreviewViewModel::select( WidgetID widget, uint32 ordinal )
    {
        _selected        = std::move( widget );
        _selectedOrdinal = ordinal;
    }

    void UIPreviewViewModel::selectAt( const WidgetTree& tree, const float2& point )
    {
        _selected        = UIPreviewLogic::findWidgetAt( tree, point );
        _selectedOrdinal = _selected != kInvalidWidgetID ? UIPreviewLogic::findWidgetOrdinal( tree, _selected ) : nullopt;
    }

    const vector<UIPreviewWidgetRow>& UIPreviewViewModel::getWidgetRows( const WidgetTree& tree )
    {
        // 행은 위젯 번호 · 깊이 · 타입 · 이름이라 구조(붙기 · 떨어지기 · 이름)가 바뀔 때만 다시 짓는다.
        const bool bRowsStale = _pRowTree != &tree || _rowTreeGeneration != tree.getStructureGeneration();
        if ( bRowsStale )
        {
            UIPreviewLogic::collectWidgetRows( tree, _listRow );
            _pRowTree          = &tree;
            _rowTreeGeneration = tree.getStructureGeneration();
        }
        return _listRow;
    }

    void UIPreviewViewModel::captureBaseline( const Widget& widget )
    {
        finishPropertyInteraction(); // 쥔 구간은 지금 기준 값(그 위젯)의 것이다 — 기준을 바꾸기 전에 맺는다
        _listBaseline.clear();
        _baselineWidget       = widget.getID();
        const TypeInfo* pType = widget.getTypeInfo();
        if ( pType == nullptr )
            return;
        for ( const PropertyInfo& prop : pType->getPropertiesWithBase() )
        {
            if ( prop._containerKind != ContainerKind::None )
                continue; // 컨테이너는 텍스트 한 줄로 되돌릴 수 없다
            BaselineValue value{};
            value._name = prop._name.c_str();
            value._text = UIPreviewLogic::formatWidgetProperty( widget, prop );
            _listBaseline.push_back( std::move( value ) );
        }
    }

    void UIPreviewViewModel::syncBaseline( const Widget& widget )
    {
        if ( _baselineWidget != widget.getID() )
            captureBaseline( widget );
    }

    void UIPreviewViewModel::onPropertyEdited( const PropertyInfo& prop )
    {
        UIScreen* pScreen = findPreviewScreen();
        Widget*   pWidget = pScreen != nullptr ? pScreen->getTree().findWidgetByID( _selected ) : nullptr;
        if ( pWidget == nullptr || _selectedOrdinal.has_value() == false )
            return;
        pWidget->notifyPropertyWritten( prop ); // 인스펙터는 칸에 바로 쓴다 — 파생 상태 · 이름 표 · 무효화를 맞춘다
        setDirty( true );
        if ( prop._containerKind != ContainerKind::None )
        {
            captureBaseline( *pWidget ); // 컨테이너 편집은 되돌리기 항목을 남기지 못한다 — 그 뒤의 값을 기준으로 잡는다
            return;
        }
        const string name    = prop._name.c_str();
        const string newText = UIPreviewLogic::formatWidgetProperty( *pWidget, prop );
        // 끌어 바꾸는 값은 프레임마다 알려 온다 — 구간(위젯 활성 ~ 해제) 동안 쥐고 끝에 항목 하나로 남긴다. 기준 값은 구간이 끝날 때 옮긴다.
        const bool bSameSpan = _pendingPropertyEdit.has_value() && _pendingPropertyEdit->_name == name && _pendingPropertyEdit->_ordinal == *_selectedOrdinal &&
                               _pendingPropertyEdit->_generation == _generation;
        if ( bSameSpan == false )
            finishPropertyInteraction(); // 다른 프로퍼티의 구간이 열려 있었다 — 먼저 맺는다
        for ( const BaselineValue& baseline : _listBaseline )
        {
            if ( baseline._name != name )
                continue;
            if ( baseline._text == newText )
            {
                _pendingPropertyEdit = nullopt; // 구간 전 값으로 돌아왔다 — 남길 것이 없다
                return;
            }
            _pendingPropertyEdit = PendingPropertyEdit{ name, baseline._text, newText, *_selectedOrdinal, _generation };
            return;
        }
    }

    void UIPreviewViewModel::finishPropertyInteraction()
    {
        if ( _pendingPropertyEdit.has_value() == false )
            return;
        const PendingPropertyEdit edit = std::move( *_pendingPropertyEdit );
        _pendingPropertyEdit           = nullopt;
        pushPropertyEdit( edit._generation, edit._ordinal, edit._name, edit._oldText, edit._newText );
        for ( BaselineValue& baseline : _listBaseline )
        {
            if ( baseline._name == edit._name )
                baseline._text = edit._newText;
        }
    }

    bool UIPreviewViewModel::commitSlotEdit( optional<uint32> ordinal, const string& oldText, const string& newText )
    {
        if ( ordinal.has_value() == false || newText == oldText )
            return false;
        pushPropertyEdit( _generation, *ordinal, "_slot", oldText, newText );
        setDirty( true );
        _baselineWidget = kInvalidWidgetID; // 인스펙터의 기준 값을 다시 잡는다
        return true;
    }

    void UIPreviewViewModel::pushPropertyEdit( uint32 generation, uint32 ordinal, const string& propertyName, const string& oldText, const string& newText )
    {
        EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        if ( propertyName == "_slot" )
            ++_slotEditCount;
        const shared_ptr<EditSession> pSession = _pSession;
        transaction.push( UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [pSession, generation, ordinal, propertyName, oldText]()
        {
            pSession->apply( generation, ordinal, propertyName, oldText );
        } ),
                                                   *_pUndoOwner, static_cast<uint64>( propertyName.size() + oldText.size() ) ),
                          UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [pSession, generation, ordinal, propertyName, newText]()
        {
            pSession->apply( generation, ordinal, propertyName, newText );
        } ),
                                                   *_pUndoOwner, static_cast<uint64>( propertyName.size() + newText.size() ) ),
                          "Edit UI Widget", *_pDocumentStack );
    }

    void UIPreviewViewModel::afterStructureEdit( UIScreen& screen, optional<uint32> selectedOrdinal )
    {
        // 위젯이 붙거나 떨어졌다 — 호버 경로가 옛 위젯 번호를 보관하고 있을 수 있어 비우고, 고름과 기준 값을 새 구조에 맞춘다.
        WidgetTree& tree = screen.getTree();
        _pointer.clearHover();
        _pointerTracker.removeInside();
        _baselineWidget  = kInvalidWidgetID;
        _selectedOrdinal = selectedOrdinal;
        _selected        = selectedOrdinal.has_value() ? UIPreviewLogic::findWidgetByOrdinal( tree, *selectedOrdinal ) : kInvalidWidgetID;
        setDirty( true );
    }

    void UIPreviewViewModel::refreshPalette()
    {
        TypeRegistry* pRegistry  = editor::findSubsystem<TypeRegistry>();
        const uint32  generation = TypeRegistry::getGeneration();
        if ( pRegistry != nullptr && ( _listPaletteType.empty() || generation != _paletteGeneration ) )
        {
            UIPreviewLogic::collectPaletteTypes( *pRegistry, _listPaletteType );
            _paletteGeneration = generation;
        }
    }

    bool UIPreviewViewModel::addWidget( UIScreen& screen, const hashed_string& typeName, Widget* pTarget )
    {
        EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        TypeRegistry*     pRegistry = editor::findSubsystem<TypeRegistry>();
        const TypeInfo*   pType     = pRegistry != nullptr ? pRegistry->findType( typeName ) : nullptr;
        WidgetTree&       tree      = screen.getTree();
        uint32            index{ 0 };
        PanelWidget*      pParent = UIPreviewLogic::findDropContainer( tree, pTarget, index );
        if ( pType == nullptr || pParent == nullptr )
            return false;
        const uint32 parentOrdinal = UIPreviewLogic::findWidgetOrdinal( tree, pParent->getID() ).value(); // 트리에서 찾은 패널이라 늘 있다
        Widget*      pAdded        = UIPreviewLogic::insertWidget( tree, *pType, parentOrdinal, index );
        if ( pAdded == nullptr )
        {
            SW_LOG_WARNING_ID( "UIPreviewViewModel.UIPreviewCannotAdded", "UI Preview: a '%#' cannot be added to '%#' (the panel takes no more children or the type cannot be built)", typeName.c_str(),
                               pParent->getName().c_str() );
            return false;
        }
        afterStructureEdit( screen, UIPreviewLogic::findWidgetOrdinal( tree, pAdded->getID() ) );
        const uint32                  generation = _generation;
        const shared_ptr<EditSession> pSession   = _pSession;
        transaction.push( UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [pSession, generation, parentOrdinal, index]()
        {
            pSession->detach( generation, parentOrdinal, index, shared_ptr<RemovedWidget>{} );
        } ),
                                                   *_pUndoOwner, 0u ),
                          UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [pSession, generation, typeName, parentOrdinal, index]()
        {
            pSession->insert( generation, typeName, parentOrdinal, index );
        } ),
                                                   *_pUndoOwner, static_cast<uint64>( typeName.size() ) ),
                          "Add UI Widget", *_pDocumentStack );
        return true;
    }

    bool UIPreviewViewModel::canAddWidget( WidgetTree& tree, const hashed_string& typeName, Widget* pTarget ) const
    {
        const TypeRegistry* pRegistry = editor::findSubsystem<TypeRegistry>();
        uint32              index{ 0 };
        return pRegistry != nullptr && pRegistry->findType( typeName ) != nullptr && UIPreviewLogic::findDropContainer( tree, pTarget, index ) != nullptr;
    }

    bool UIPreviewViewModel::canDeleteSelected( const WidgetTree& tree ) const
    {
        const Widget* pWidget = tree.findWidgetByID( _selected );
        return pWidget != nullptr && pWidget->getParent() != nullptr;
    }

    bool UIPreviewViewModel::deleteSelected( UIScreen& screen )
    {
        EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        WidgetTree&       tree    = screen.getTree();
        Widget*           pWidget = tree.findWidgetByID( _selected );
        if ( pWidget == nullptr || pWidget->getParent() == nullptr )
            return false; // 루트는 지우지 않는다(문서에는 루트가 있어야 한다)
        PanelWidget* pParent       = pWidget->getParent();
        const uint32 index         = pParent->findChildIndex( pWidget ).value();                          // 부모의 자식이라 늘 있다
        const uint32 parentOrdinal = UIPreviewLogic::findWidgetOrdinal( tree, pParent->getID() ).value(); // 트리 안 위젯의 부모라 늘 있다
        _pointer.clearHover();
        shared_ptr<RemovedWidget> pHolder = sw::make_shared<RemovedWidget>();
        pHolder->_pWidget                 = UIPreviewLogic::detachWidget( tree, parentOrdinal, index );
        if ( pHolder->_pWidget == nullptr )
            return false;
        afterStructureEdit( screen, parentOrdinal );
        const uint32                  generation = _generation;
        const shared_ptr<EditSession> pSession   = _pSession;
        const uint64                  heldBytes  = UIPreviewLogic::measureWidgetBytes( *pHolder->_pWidget ); // 두 단계가 한 트리를 함께 쥐어 되돌리기 쪽에만 적는다
        transaction.push( UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [pSession, generation, parentOrdinal, index, pHolder]()
        {
            pSession->reattach( generation, parentOrdinal, index, pHolder );
        } ),
                                                   *_pUndoOwner, heldBytes ),
                          UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [pSession, generation, parentOrdinal, index, pHolder]()
        {
            pSession->detach( generation, parentOrdinal, index, pHolder );
        } ),
                                                   *_pUndoOwner, 0u ),
                          "Delete UI Widget", *_pDocumentStack );
        return true;
    }

    void UIPreviewViewModel::reorderChild( uint32 parentOrdinal, uint32 fromIndex, uint32 toIndex )
    {
        EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        if ( applyMove( _generation, parentOrdinal, fromIndex, toIndex ) == false )
            return; // 옮기지 못했으면 되돌릴 것도 없다 — 항목을 남기면 Undo 가 빈 일을 하고 dirty 가 어긋난다
        ++_slotEditCount;
        const uint32                  generation = _generation;
        const shared_ptr<EditSession> pSession   = _pSession;
        transaction.push( UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [pSession, generation, parentOrdinal, fromIndex, toIndex]()
        {
            pSession->move( generation, parentOrdinal, toIndex, fromIndex );
        } ),
                                                   *_pUndoOwner, 0u ),
                          UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [pSession, generation, parentOrdinal, fromIndex, toIndex]()
        {
            pSession->move( generation, parentOrdinal, fromIndex, toIndex );
        } ),
                                                   *_pUndoOwner, 0u ),
                          "Reorder UI Widget", *_pDocumentStack );
    }

    bool UIPreviewViewModel::canMoveSelected( const WidgetTree& tree, int32 delta ) const
    {
        const Widget* pWidget = tree.findWidgetByID( _selected );
        uint32        fromIndex{ 0 };
        uint32        toIndex{ 0 };
        return pWidget != nullptr && UIPreviewLogic::findSiblingMove( *pWidget, delta, fromIndex, toIndex );
    }

    void UIPreviewViewModel::moveSelected( WidgetTree& tree, int32 delta )
    {
        const Widget* pWidget = tree.findWidgetByID( _selected );
        uint32        fromIndex{ 0 };
        uint32        toIndex{ 0 };
        if ( pWidget == nullptr || UIPreviewLogic::findSiblingMove( *pWidget, delta, fromIndex, toIndex ) == false )
            return;
        reorderChild( UIPreviewLogic::findWidgetOrdinal( tree, pWidget->getParent()->getID() ).value(), fromIndex, toIndex ); // 트리 안 위젯의 부모라 늘 있다
    }

    void UIPreviewViewModel::dropLayoutHandle( WidgetTree& tree, Widget& widget, const float2& point )
    {
        PanelWidget* pParent = widget.getParent();
        if ( const BoxPanel* pBox = castTo<const BoxPanel>( pParent ) )
        {
            // 상자: 분리해 다시 끼운다 — 구조 편집이라 부모 번호와 자식 번호로 되돌린다.
            uint32 fromIndex{ 0 };
            uint32 toIndex{ 0 };
            if ( UIPreviewLogic::findBoxReorder( *pBox, widget, point, fromIndex, toIndex ) )
                reorderChild( UIPreviewLogic::findWidgetOrdinal( tree, pParent->getID() ).value(), fromIndex, toIndex ); // 트리 안 위젯의 부모라 늘 있다
            return;
        }
        const GridPanel*    pGrid     = castTo<const GridPanel>( pParent );
        const PropertyInfo* pSlotProp = UIPreviewLogic::findWidgetProperty( widget, "_slot" );
        if ( pGrid == nullptr || pSlotProp == nullptr )
            return;
        // 격자: 슬롯 편집이라 캔버스 손잡이와 같이 `_slot` 텍스트 전후를 남긴다.
        const string     oldText = UIPreviewLogic::formatWidgetProperty( widget, *pSlotProp );
        WidgetLayoutSlot slot    = widget.getLayoutSlot();
        if ( UIPreviewLogic::applyGridDrop( *pGrid, slot, point ) == false )
            return;
        widget.setLayoutSlot( slot );
        (void)commitSlotEdit( _selectedOrdinal, oldText, UIPreviewLogic::formatWidgetProperty( widget, *pSlotProp ) ); // 같으면 남기지 않는다
    }

    void UIPreviewViewModel::applyInsert( uint32 generation, const hashed_string& typeName, uint32 parentOrdinal, uint32 index )
    {
        UIScreen*       pScreen   = generation == _generation ? findPreviewScreen() : nullptr;
        TypeRegistry*   pRegistry = editor::findSubsystem<TypeRegistry>();
        const TypeInfo* pType     = pRegistry != nullptr ? pRegistry->findType( typeName ) : nullptr;
        if ( pScreen == nullptr || pType == nullptr )
            return;
        Widget* pAdded = UIPreviewLogic::insertWidget( pScreen->getTree(), *pType, parentOrdinal, index );
        if ( pAdded != nullptr )
            afterStructureEdit( *pScreen, UIPreviewLogic::findWidgetOrdinal( pScreen->getTree(), pAdded->getID() ) );
    }

    void UIPreviewViewModel::applyDetach( uint32 generation, uint32 parentOrdinal, uint32 index, const shared_ptr<RemovedWidget>& pHolder )
    {
        UIScreen* pScreen = generation == _generation ? findPreviewScreen() : nullptr;
        if ( pScreen == nullptr )
            return;
        _pointer.clearHover();
        unique_ptr<Widget> removed = UIPreviewLogic::detachWidget( pScreen->getTree(), parentOrdinal, index );
        if ( removed == nullptr )
            return;
        if ( pHolder != nullptr )
            pHolder->_pWidget = std::move( removed ); // 지우기를 다시 하면 되돌릴 때 끼울 위젯을 다시 맡는다
        afterStructureEdit( *pScreen, parentOrdinal );
    }

    void UIPreviewViewModel::applyReattach( uint32 generation, uint32 parentOrdinal, uint32 index, const shared_ptr<RemovedWidget>& pHolder )
    {
        UIScreen*  pScreen             = generation == _generation ? findPreviewScreen() : nullptr;
        const bool bCannotAttachWidget = pScreen == nullptr || pHolder == nullptr || pHolder->_pWidget == nullptr;
        if ( bCannotAttachWidget )
            return;
        Widget* pAttached = UIPreviewLogic::attachWidget( pScreen->getTree(), std::move( pHolder->_pWidget ), parentOrdinal, index );
        if ( pAttached != nullptr )
            afterStructureEdit( *pScreen, UIPreviewLogic::findWidgetOrdinal( pScreen->getTree(), pAttached->getID() ) );
    }

    bool UIPreviewViewModel::applyMove( uint32 generation, uint32 parentOrdinal, uint32 fromIndex, uint32 toIndex )
    {
        UIScreen* pScreen = generation == _generation ? findPreviewScreen() : nullptr;
        if ( pScreen == nullptr || fromIndex == toIndex )
            return false;
        // 자식을 분리하고 끼워도 부모의 문서 순서 번호는 그대로다(부모가 자식보다 앞에 온다).
        WidgetTree& tree = pScreen->getTree();
        _pointer.clearHover();
        unique_ptr<Widget> moved = UIPreviewLogic::detachWidget( tree, parentOrdinal, fromIndex );
        if ( moved == nullptr )
            return false;
        Widget* pAttached = UIPreviewLogic::attachWidget( tree, std::move( moved ), parentOrdinal, toIndex );
        if ( pAttached == nullptr )
            return false;
        afterStructureEdit( *pScreen, UIPreviewLogic::findWidgetOrdinal( tree, pAttached->getID() ) );
        return true;
    }

    void UIPreviewViewModel::applyEditedText( uint32 generation, uint32 ordinal, const string& propertyName, const string& text )
    {
        if ( generation != _generation )
            return; // 그 뒤에 트리를 다시 지었다 — 옛 항목이 새 트리에 값을 쓰지 않는다
        UIScreen* pScreen = findPreviewScreen();
        if ( pScreen == nullptr )
            return;
        Widget* pWidget = pScreen->getTree().findWidgetByID( UIPreviewLogic::findWidgetByOrdinal( pScreen->getTree(), ordinal ) );
        if ( pWidget == nullptr )
            return;
        const PropertyInfo* pProp = UIPreviewLogic::findWidgetProperty( *pWidget, propertyName );
        if ( pProp == nullptr || UIPreviewLogic::applyWidgetProperty( *pWidget, *pProp, text ) == false )
        {
            SW_LOG_WARNING_ID( "UIPreviewViewModel.UIPreviewCouldNot2", "UI Preview: '%#' could not be restored to '%#'", propertyName.c_str(), text.c_str() );
            return;
        }
        setDirty( true );
        if ( _baselineWidget == pWidget->getID() )
        {
            for ( BaselineValue& baseline : _listBaseline )
            {
                if ( baseline._name == propertyName )
                    baseline._text = text;
            }
        }
    }

    void UIPreviewViewModel::setNavigationMode( bool bNavigation )
    {
        _bNavigationMode                        = bNavigation;
        UIOffscreenScreensSubsystem* pOffscreen = editor::findSubsystem<UIOffscreenScreensSubsystem>();
        if ( pOffscreen != nullptr )
            pOffscreen->setNavigationMode( _screen, bNavigation );
    }

    void UIPreviewViewModel::setInteracting( bool bInteract )
    {
        _bInteract = bInteract;
        setNavigationMode( false );
        if ( bInteract == false )
        {
            _pointer.clearHover();
            _pointerTracker.reset();
        }
    }

    bool UIPreviewViewModel::navigateFocus( UIScreen& screen, uint32 direction )
    {
        setNavigationMode( true );
        WidgetTree& tree = screen.getTree();
        if ( _focus.getFocusedTree() == &tree && tree.getFocusedWidget() != kInvalidWidgetID )
            return _focus.navigate( tree, static_cast<UINavigationDirection>( direction ) );
        // 포커스가 아직 없으면 탐색 방식은 기본 포커스부터 시작한다(게임 화면이 열릴 때와 같다) — 첫 포커스 위젯을 잡는다.
        vector<Widget*> listWidget;
        tree.collectWidgetsInDocumentOrder( listWidget );
        for ( const Widget* pWidget : listWidget )
        {
            if ( pWidget->supportsFocus() && _focus.setFocus( tree, pWidget->getID() ) )
                return true;
        }
        return false;
    }

    void UIPreviewViewModel::acceptFocus( UIScreen& screen )
    {
        WidgetTree&   tree     = screen.getTree();
        const Widget* pFocused = tree.findWidgetByID( tree.getFocusedWidget() );
        if ( pFocused == nullptr )
            return;
        UIPointerEvent event{};
        event._position = pFocused->getGeometry().computeScreenBounds().getCenter();
        event._kind     = UIPointerEventKind::Move;
        (void)_pointer.process( tree, event );
        event._kind = UIPointerEventKind::Down;
        (void)_pointer.process( tree, event );
        event._kind = UIPointerEventKind::Up;
        (void)_pointer.process( tree, event );
        _pointerTracker.recordPosition( event._position );
        markPreviewMutated();
    }

    void UIPreviewViewModel::feedPointer( UIScreen& screen, const UIPreviewPointerInput& input )
    {
        const UIPreviewPointerPlan plan = _pointerTracker.step( input );
        if ( plan._bMoved && _bNavigationMode )
            setNavigationMode( false ); // 마우스를 움직이면 포인터 방식으로 돌아간다(포커스 테두리를 숨긴다)
        WidgetTree& tree = screen.getTree();
        for ( const UIPointerEvent& event : plan._listEvent )
        {
            const UIPointerResult result = _pointer.process( tree, event );
            if ( event._kind == UIPointerEventKind::Down && result._focusRequest != kInvalidWidgetID )
                (void)_focus.setFocus( tree, result._focusRequest );
        }
        if ( plan._bClearHover )
            _pointer.clearHover();
        if ( plan._bMutates )
            markPreviewMutated();
    }

    const hashed_string& UIPreviewViewModel::syncAnimation( UIAnimationPlayer& player )
    {
        const vector<UIAnimation>& listAnimation = player.getAnimations();
        if ( listAnimation.empty() )
            return _animation;
        if ( _animation.empty() || player.findAnimation( _animation ) == nullptr )
            _animation = listAnimation[0]._name;
        return _animation;
    }

    void UIPreviewViewModel::chooseAnimation( UIAnimationPlayer& player, const hashed_string& name )
    {
        player.stopAll();
        _animation        = name;
        _bAnimationPaused = SW_FALSE; // 앞 애니메이션의 멈춤 · 시각을 새 애니메이션으로 끌고 가지 않는다
        _animationScrub   = 0.0f;
    }

    void UIPreviewViewModel::playAnimation( UIAnimationPlayer& player )
    {
        _bAnimationPaused = SW_FALSE;
        (void)player.play( _animation, 1.0f, _bAnimationLoop ? 0u : 1u );
        markPreviewMutated();
    }

    bool UIPreviewViewModel::isAnimationActive( const UIAnimationPlayer& player ) const
    {
        float32 time{ 0.0f };
        float32 duration{ 0.0f };
        return player.getPlaybackTime( _animation, time, duration );
    }

    void UIPreviewViewModel::togglePauseAnimation( UIAnimationPlayer& player )
    {
        if ( isAnimationActive( player ) == false )
            return; // 떠 있지 않은 애니메이션에는 멈출 것이 없다 — 표시만 "Resume" 으로 바뀌었다
        _bAnimationPaused = !_bAnimationPaused;
        player.setPaused( _animation, _bAnimationPaused );
    }

    void UIPreviewViewModel::stopAnimation( UIAnimationPlayer& player )
    {
        player.stop( _animation );
        _bAnimationPaused = SW_FALSE;
    }

    bool UIPreviewViewModel::readAnimationTime( const UIAnimationPlayer& player, float32& outTime, float32& outDuration )
    {
        outTime            = 0.0f;
        outDuration        = 0.0f;
        const bool bActive = player.getPlaybackTime( _animation, outTime, outDuration );
        if ( bActive )
        {
            _animationScrub = outTime;
            return true;
        }
        const UIAnimation* pChosen = player.findAnimation( _animation );
        outDuration                = pChosen != nullptr ? pChosen->computeDuration() : 0.0f;
        outTime                    = MathUtil::clamp( _animationScrub, 0.0f, outDuration );
        return false;
    }

    void UIPreviewViewModel::scrubAnimation( UIAnimationPlayer& player, float32 seconds )
    {
        _animationScrub   = seconds;
        _bAnimationPaused = SW_TRUE;
        (void)player.seek( _animation, seconds );
        markPreviewMutated();
    }

    void UIPreviewViewModel::updateWatchValues( const UIScreen* pScreen, bool bDirty, bool bTextureReady )
    {
        _watchValues = UIPreviewWatchValues{};
        if ( pScreen == nullptr )
            return;
        const WidgetTree& tree           = pScreen->getTree();
        _watchValues._bValid             = true;
        _watchValues._bDirty             = bDirty;
        _watchValues._bReloadedAfterSave = _bReloadedAfterSave;
        _watchValues._bTextureReady      = bTextureReady;
        _watchValues._languageIndex      = _languageIndex;
        const Widget* pRoot              = tree.getRoot();
        _watchValues._bRightToLeft       = pRoot != nullptr && pRoot->isRightToLeft();
        vector<Widget*> listWidget;
        tree.collectWidgetsInDocumentOrder( listWidget );
        _watchValues._widgetCount = static_cast<uint32>( listWidget.size() );
        for ( const Widget* pWidget : listWidget )
        {
            const TextWidget* pText = castTo<const TextWidget>( pWidget );
            if ( pText != nullptr )
            {
                _watchValues._firstTextBytes = static_cast<uint32>( pText->getDisplayText().size() );
                break;
            }
        }
        if ( _pointer.getHoverTree() == &tree )
        {
            const Widget* pHovered = tree.findWidgetByID( _pointer.getHoveredWidget() );
            if ( pHovered != nullptr )
            {
                const optional<uint32> hovered = UIPreviewLogic::findWidgetOrdinal( tree, pHovered->getID() );
                if ( hovered.has_value() )
                    _watchValues._hoveredOrdinal = static_cast<int32>( *hovered );
                _watchValues._bHoveredFocusable = pHovered->supportsFocus();
            }
        }
        if ( tree.getFocusedWidget() != kInvalidWidgetID )
        {
            const optional<uint32> focused = UIPreviewLogic::findWidgetOrdinal( tree, tree.getFocusedWidget() );
            if ( focused.has_value() )
                _watchValues._focusedOrdinal = static_cast<int32>( *focused );
        }
        const Widget* pSelected = tree.findWidgetByID( _selected );
        if ( pSelected != nullptr )
        {
            _watchValues._bSelectedValid     = true;
            _watchValues._selectedOpacity    = pSelected->getOpacity();
            _watchValues._bSlotEditable      = UIPreviewLogic::canEditSlotByHandle( *pSelected );
            _watchValues._selectedOffsetMinX = pSelected->getLayoutSlot()._offsetMin._x;
        }
        _watchValues._paletteCount  = static_cast<uint32>( _listPaletteType.size() );
        _watchValues._slotEditCount = _slotEditCount;
        float32 time{ 0.0f };
        float32 duration{ 0.0f };
        if ( pScreen->getAnimationPlayer().getPlaybackTime( _animation, time, duration ) )
        {
            _watchValues._animationTime     = time;
            _watchValues._bAnimationPlaying = _bAnimationPaused == false;
        }
    }

    RHITextureHandle UIPreviewViewModel::findTargetTexture() const
    {
        AssetManager* const    pAssets  = editor::findSubsystem<AssetManager>();
        const Texture2D* const pTexture = pAssets != nullptr && _targetPath.empty() == false ? pAssets->getAssetCache<TextureCache>().find( _targetPath ) : nullptr;
        return pTexture != nullptr && pTexture->isRHIValid() ? pTexture->getHandle() : RHITextureHandle{ 0 };
    }

    UISubsystem* UIPreviewViewModel::findUISystem()
    {
        return editor::findSubsystem<UISubsystem>();
    }

    UIThemeSubsystem& UIPreviewViewModel::getThemeController()
    {
        return editor::getSubsystem<UIThemeSubsystem>();
    }

    UIOffscreenScreensSubsystem& UIPreviewViewModel::getOffscreenScreens()
    {
        return editor::getSubsystem<UIOffscreenScreensSubsystem>();
    }
} // namespace sw::editor
